"""Fetch the speech models from sherpa-onnx's releases, checked against pinned hashes."""
import hashlib
import tarfile
import urllib.request
from pathlib import Path

BASE = "https://github.com/k2-fsa/sherpa-onnx/releases/download"
FILES = [
    ("asr-models/sherpa-onnx-whisper-base.en.tar.bz2", "475bc7052ce299c007f6d5d5407ba8601f819a2867f6eecee510ed17df581542"),
    ("tts-models/kokoro-multi-lang-v1_0.tar.bz2", "60703707bc05ccd48d60e1eb723f38b07d6e474795a0b6a588d7220400e0f7a4"),
]


def fetch(home: Path):
    out = home / "models"
    out.mkdir(parents=True, exist_ok=True)
    for rel, sha in FILES:
        name = rel.split("/")[1]
        if (out / name.removesuffix(".tar.bz2")).exists():
            print(f"{name}: already here")
            continue
        print(f"{name}: downloading")
        tmp, h = out / name, hashlib.sha256()
        with urllib.request.urlopen(f"{BASE}/{rel}", timeout=60) as r, open(tmp, "wb") as f:
            while b := r.read(1 << 20):
                h.update(b)
                f.write(b)
        if h.hexdigest() != sha:
            tmp.unlink()
            raise SystemExit(f"{name}: wrong checksum, deleted")
        with tarfile.open(tmp) as t:
            t.extractall(out, filter="data")
        tmp.unlink()
