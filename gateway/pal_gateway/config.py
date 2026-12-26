"""Settings in one JSON file, read again whenever it changes: no restart to switch a voice."""
import copy
import json
import os
from pathlib import Path

DEFAULTS = {
    "agent": "claude",                 # "claude" or "local"
    "voice": {"story": "kokoro", "replies": "kokoro"},  # "kokoro" or "elevenlabs"
    "claude": {"model": "claude-opus-5-6", "effort": "low"},
    "local": {"url": "http://127.0.0.1:8090/v1"},       # any OpenAI-compatible server, such as llama.cpp
    "kokoro": {"dir": "models/kokoro-multi-lang-v1_0", "speaker": 3, "speed": 0.9},
    "elevenlabs": {
        "url": "https://api.elevenlabs.io",
        "model": "eleven_v4",
        "voice_id": "JBFqnCBsd6RMkjVDRZzb",
        "speed": 0.9,
    },
    # Who speaks on the toy phone: a Kokoro speaker, and an ElevenLabs voice ("" is Pip's).
    "cast": {
        "firefighter": {"speaker": 16, "voice_id": ""},
        "farmer": {"speaker": 26, "voice_id": ""},
        "santa": {"speaker": 19, "voice_id": ""},
    },
    "whisper": {"dir": "models/sherpa-onnx-whisper-base.en", "name": "base.en"},
    "story_words": 220,
    "listen": {"host": "0.0.0.0", "port": 8443},
    "log_text": False,                 # true also logs what was said; keep false with a child
}
VOICES = ("kokoro", "elevenlabs")


def home() -> Path:
    return Path(os.environ.get("PAL_HOME", Path.home() / ".pocket-pal"))


def _merge(base: dict, over: dict) -> dict:
    out = copy.deepcopy(base)
    for k, v in over.items():
        out[k] = _merge(out[k], v) if isinstance(v, dict) and isinstance(out.get(k), dict) else v
    return out


class Settings:
    def __init__(self, folder: Path | None = None):
        self.home = Path(folder or home())
        self.file = self.home / "settings.json"
        self._stamp = None
        self._data = DEFAULTS

    @property
    def data(self) -> dict:
        try:
            stamp = self.file.stat().st_mtime_ns
        except FileNotFoundError:
            return DEFAULTS
        if stamp != self._stamp:
            try:
                self._data = _merge(DEFAULTS, json.loads(self.file.read_text()))
                self._stamp = stamp
            except ValueError as e:  # half-saved by an editor: the last good one stays
                print(f"settings.json is not valid JSON, keeping the last one: {e}")
        return self._data

    def __getitem__(self, key):
        return self.data[key]

    def path(self, value: str) -> Path:
        p = Path(value).expanduser()
        return p if p.is_absolute() else self.home / p

    def change(self, fn) -> None:
        own = json.loads(self.file.read_text()) if self.file.exists() else {}
        fn(own)
        tmp = self.file.with_suffix(".tmp")
        tmp.write_text(json.dumps(own, indent=2) + "\n")
        os.replace(tmp, self.file)


def secret(folder: Path, env: str, name: str) -> str | None:
    """A provider's key: from the environment, or from a file only its owner can read."""
    if os.environ.get(env):
        return os.environ[env].strip()
    f = folder / "secrets" / name
    if not f.exists():
        return None
    if os.name == "posix" and f.stat().st_mode & 0o077:
        raise RuntimeError(f"{f} can be read by other users: run chmod 600 on it")
    return f.read_text().strip()
