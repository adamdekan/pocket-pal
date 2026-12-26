"""What stands in for the world outside the device: a network clock, test music, and a child's voice."""
import asyncio
import datetime
import struct
import subprocess
import time
from pathlib import Path
from zoneinfo import ZoneInfo

import numpy as np


class Dns(asyncio.DatagramProtocol):
    """Answers every name with this machine, as the emulated network calls it."""

    def connection_made(self, transport):
        self.transport = transport

    def datagram_received(self, data, addr):
        end = data.index(0, 12) + 5
        a = data[end - 4:end - 2] == bytes([0, 1])
        self.transport.sendto(data[:2] + struct.pack("!5H", 0x8180, 1, int(a), 0, 0) + data[12:end]
                              + (struct.pack("!3HIH", 0xC00C, 1, 1, 60, 4) + bytes([192, 168, 4, 1]) if a else b""), addr)


def at(clock: str, zone="Europe/Bratislava") -> float:
    """Tomorrow at hh:mm:ss, home time, as Unix time."""
    now = datetime.datetime.now(ZoneInfo(zone))
    return datetime.datetime.combine(now.date() + datetime.timedelta(1), datetime.time.fromisoformat(clock), now.tzinfo).timestamp()


class Ntp(asyncio.DatagramProtocol):
    """The network clock, from this machine: the test network has none. A scenario may ask for another time of day."""

    ahead = 0.0

    @classmethod
    def set(cls, clock: str | None, zone="Europe/Bratislava"):
        """Tomorrow at hh:mm:ss, home time; None is now."""
        cls.ahead = at(clock, zone) - time.time() if clock else 0.0
        return time.time() + cls.ahead

    def connection_made(self, transport):
        self.transport = transport

    def datagram_received(self, data, addr):
        t = time.time() + self.ahead + 2208988800
        stamp = struct.pack("!II", int(t), int((t % 1) * 2**32))
        self.transport.sendto(struct.pack("!BBbb11I", 0x24, 1, 4, -20, 0, 0, 0x4C4F434C, *struct.unpack("!II", stamp),
                                          *struct.unpack("!II", data[40:48]), *struct.unpack("!II", stamp),
                                          *struct.unpack("!II", stamp)), addr)


def tune(path: Path, notes: list[int], seconds: float, rate=44100):
    """A tune made of sine waves, as an MP3: ours, so there is no licence to ask for."""
    out = []
    t = np.arange(int(rate * 0.4)) / rate
    while sum(map(len, out)) < rate * seconds:
        for n in notes:
            f = 440 * 2 ** ((n - 69) / 12)
            env = np.minimum(t / 0.02, 1) * np.exp(-t * 4)
            out.append((np.sin(2 * np.pi * f * t) + 0.4 * np.sin(4 * np.pi * f * t)) * env * 0.5)
    pcm = (np.concatenate(out) * 32000 / 1.4).astype("<i2").tobytes()
    subprocess.run(["ffmpeg", "-y", "-loglevel", "error", "-f", "s16le", "-ar", str(rate), "-ac", "1", "-i", "-",
                    "-b:a", "128k", str(path)], input=pcm, check=True)


def spoken(kokoro, text: str, speaker=2) -> np.ndarray:
    """A sentence as 48 kHz sound, in another voice than Pip's."""
    a = np.frombuffer(kokoro.make(text, speaker, 0.95), "<i2").astype(np.float32)
    up = np.interp(np.arange(len(a) * 2) / 2, np.arange(len(a)), a)
    return (up / np.abs(up).max() * 16000).astype("<i2")
