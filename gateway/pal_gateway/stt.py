"""Speech to text on this machine: Whisper through sherpa-onnx. Nothing is sent away or kept."""
import re
import threading

import numpy as np
import sherpa_onnx

RATE = 16000


class Whisper:
    def __init__(self, folder, name: str, threads: int = 4):
        f = f"{folder}/{name}"
        self._rec = sherpa_onnx.OfflineRecognizer.from_whisper(
            encoder=f"{f}-encoder.int8.onnx", decoder=f"{f}-decoder.int8.onnx", tokens=f"{f}-tokens.txt",
            language="en", task="transcribe", num_threads=threads,
            tail_paddings=3000)  # with less silence after it, Whisper stutters on short sentences
        self._lock = threading.Lock()

    def text(self, pcm: bytes) -> str:
        a = np.frombuffer(pcm, dtype="<i2").astype(np.float32) / 32768
        peak = float(np.abs(a).max()) if a.size else 0.0
        if peak < 0.004:
            return ""
        a = a * min(0.7 / peak, 8.0)  # a small voice, brought up
        with self._lock:
            s = self._rec.create_stream()
            s.set_option("max_tokens_per_second", "15")  # the default of 6 cuts a quick sentence
            s.accept_waveform(RATE, np.concatenate([a, np.zeros(RATE // 2, np.float32)]))
            self._rec.decode_stream(s)
            t = s.result.text.strip()
        t = re.sub(r"[\[(].*?[\])]", "", t).strip()  # "[BLANK_AUDIO]", "(music)"
        return t if re.search(r"[A-Za-z]{2}", t) else ""
