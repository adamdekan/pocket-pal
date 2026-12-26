"""Text to speech: Kokoro on this machine or ElevenLabs in the cloud, both as 24 kHz 16-bit mono."""
import asyncio
import re
import threading
from pathlib import Path
from typing import AsyncIterator, Callable
from urllib.parse import quote

import aiohttp
import numpy as np
import sherpa_onnx

from .config import Settings, secret
from .words import Words

RATE = 24000


class VoiceError(Exception):
    pass


class Kokoro:
    name = "kokoro"

    def __init__(self, folder: Path, extra: Path, threads: int = 4):
        self._dir, self._extra, self._threads = Path(folder), Path(extra), threads
        self._words = Words(self._dir / "lexicon-us-en.txt", self._extra)
        self._lock = threading.Lock()
        self._load()

    def _load(self):
        d = self._dir
        k = sherpa_onnx.OfflineTtsKokoroModelConfig(
            model=str(d / "model.onnx"), voices=str(d / "voices.bin"), tokens=str(d / "tokens.txt"),
            data_dir=str(d / "espeak-ng-data"), lexicon=f"{d / 'lexicon-us-en.txt'},{self._extra}")
        self._tts = sherpa_onnx.OfflineTts(sherpa_onnx.OfflineTtsConfig(
            model=sherpa_onnx.OfflineTtsModelConfig(kokoro=k, num_threads=self._threads)))

    def learn(self, text: str):
        """New words are learnt in one go: the model reads its word list only when it is loaded."""
        with self._lock:
            if self._words.learn(text):
                self._load()

    def make(self, text: str, speaker: int, speed: float) -> bytes:
        text = re.sub(r"(?<![A-Za-z])'|'(?![A-Za-z])|\"", "", text)  # a quote on a word hides it from the word list
        self.learn(text)
        with self._lock:
            a = self._tts.generate(text, sid=speaker, speed=speed)
        if a.sample_rate != RATE or not len(a.samples):
            raise VoiceError("Kokoro gave no sound")
        return (np.clip(np.asarray(a.samples), -1, 1) * 32767).astype("<i2").tobytes()

    async def speak(self, text: str, cfg: dict) -> AsyncIterator[bytes]:
        yield await asyncio.to_thread(self.make, text, int(cfg["speaker"]), float(cfg["speed"]))


class ElevenLabs:
    """Gets the text of an answer or a story only: never the child's voice, words or name."""
    name = "elevenlabs"

    def __init__(self, key: str):
        self._key = key

    async def speak(self, text: str, cfg: dict) -> AsyncIterator[bytes]:
        url = f"{cfg['url'].rstrip('/')}/v1/text-to-speech/{quote(cfg['voice_id'], safe='')}/stream"
        body = {"text": text, "model_id": cfg["model"], "voice_settings": {"speed": cfg["speed"]}}
        odd = b""
        got = 0
        try:
            async with aiohttp.ClientSession(timeout=aiohttp.ClientTimeout(total=120, sock_read=30)) as s:
                async with s.post(url, params={"output_format": f"pcm_{RATE}"}, json=body,
                                  headers={"xi-api-key": self._key}, allow_redirects=False) as r:
                    if r.status != 200:
                        raise VoiceError(f"ElevenLabs answered {r.status}")  # its body can echo the text: not logged
                    async for chunk in r.content.iter_chunked(8192):
                        chunk = odd + chunk
                        odd = chunk[len(chunk) & ~1:]
                        chunk = chunk[:len(chunk) & ~1]
                        got += len(chunk)
                        if chunk:
                            yield chunk
        except (aiohttp.ClientError, asyncio.TimeoutError) as e:
            raise VoiceError(f"ElevenLabs: {type(e).__name__}") from e
        if got == 0:
            raise VoiceError("ElevenLabs gave no sound")


class Voices:
    """Picks the voice the settings name now; when the cloud fails, Kokoro finishes the job."""

    def __init__(self, settings: Settings, log: Callable[..., None]):
        self._set = settings
        self._log = log
        self._kokoro = None
        self._lock = threading.Lock()

    def kokoro(self) -> Kokoro:
        with self._lock:
            if self._kokoro is None:
                self._kokoro = Kokoro(self._set.path(self._set["kokoro"]["dir"]), self._set.home / "words.txt")
        return self._kokoro

    async def prepare(self, texts: list[str], use: str):
        """Learn a whole story's words at once, before its first sentence."""
        if self._set["voice"][use] == "kokoro":
            await asyncio.to_thread(lambda: self.kokoro().learn(" ".join(texts)))

    async def speak(self, text: str, use: str, who: str = "") -> AsyncIterator[bytes]:
        part = self._set["cast"].get(who, {})
        want = self._set["voice"][use]
        if want == "elevenlabs":
            sent = False
            try:
                key = secret(self._set.home, "ELEVENLABS_API_KEY", "elevenlabs")
                if not key:
                    raise VoiceError("no ElevenLabs key")
                async for pcm in ElevenLabs(key).speak(text, {**self._set["elevenlabs"], **({"voice_id": part["voice_id"]} if part.get("voice_id") else {})}):
                    sent = True
                    yield pcm
                self._log("voice", use=use, provider="elevenlabs", chars=len(text))
                return
            except (VoiceError, RuntimeError) as e:
                self._log("voice_fallback", use=use, why=str(e))
                if sent:  # part of it was heard: saying it again would be odd
                    return
        engine = await asyncio.to_thread(self.kokoro)
        async for pcm in engine.speak(text, {**self._set["kokoro"], **({"speaker": part["speaker"]} if part else {})}):
            yield pcm
        self._log("voice", use=use, provider="kokoro", chars=len(text))
