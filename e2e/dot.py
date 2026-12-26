"""A Kode Dot in Espressif's emulator, driven the way a hand and a voice would.

Buttons, touch and microphone sound go in over kode-emu's page protocol; the
screen, LED, vibration, speaker sound and console come out of it.
"""
import asyncio
import json
import re
import struct
import subprocess
import wave
from pathlib import Path

import aiohttp
import numpy as np
from PIL import Image

W, H = 410, 502
FB_RECT, LED, HAPTIC, PCM_OUT, MIC_START, MIC_STOP, TOUCH, BUTTONS, PCM_IN, MOTION = (
    0x10, 0x20, 0x21, 0x30, 0x31, 0x32, 0x80, 0x81, 0x82, 0x8D)
BLUE, RED, LEFT, RIGHT, UP, DOWN = (1 << i for i in range(6))
CRASH = re.compile(r"task_wdt|Guru Meditation|abort\(\)|assert(ion)? failed|Q_onError|stack overflow", re.I)


def image(build: Path, out: Path):
    """Bootloader, partition table and the app in the factory slot, as kode-emu itself lays them out."""
    app = (build / "pocket_pal.bin").read_bytes()
    img = bytearray(b"\xff" * (0x20000 + len(app)))
    for at, f in ((0x2000, "bootloader/bootloader.bin"), (0x8000, "partition_table/partition-table.bin")):
        data = (build / f).read_bytes()
        img[at:at + len(data)] = data
    img[0x20000:] = app
    out.write_bytes(img)


def card(folder: Path, out: Path, mb=256):
    out.unlink(missing_ok=True)
    subprocess.run(["mkfs.vfat", "-F", "32", "-C", str(out), str(mb * 1024)], check=True, capture_output=True)
    subprocess.run(["mcopy", "-s", "-i", str(out), *map(str, sorted(folder.iterdir())), "::/"], check=True)


def wav(path: Path, rate: int, pcm: np.ndarray):
    with wave.open(str(path), "wb") as w:
        w.setnchannels(1)
        w.setsampwidth(2)
        w.setframerate(rate)
        w.writeframes(pcm.astype("<i2").tobytes())


def red(led: bytes) -> bool:
    return len(led) >= 3 and led[0] > 60 and led[1] < 30 and led[2] < 30


class Dot:
    def __init__(self, exe: str, firmware: Path, sd: Path, out: Path, port=8790):
        self.out = out
        out.mkdir(parents=True, exist_ok=True)
        self._err = open(out / "emulator.log", "wb")
        self.proc = subprocess.Popen([exe, "run", "--no-open", "--firmware", str(firmware), "--sd", str(sd), "--port", str(port)],
                                     stdin=subprocess.DEVNULL, stdout=self._err, stderr=self._err)
        self.port = port
        self.fb = np.zeros((H, W), "<u2")
        self.lines: list[tuple[int, str]] = []
        self.sound: list[tuple[int, int, np.ndarray]] = []   # emulated ms, rate, samples
        self.led: list[tuple[int, bytes]] = []
        self.haptic = 0
        self.ms = 0
        self.mic_rate = 0
        self._new = asyncio.Event()
        self._buf = bytearray()

    async def start(self):
        self.http = aiohttp.ClientSession()
        for _ in range(300):
            try:
                self.ws = await self.http.ws_connect(f"http://127.0.0.1:{self.port}/ws", max_msg_size=0)
                break
            except aiohttp.ClientError:
                await asyncio.sleep(0.1)
        else:
            raise RuntimeError("the emulator did not start")
        self._task = asyncio.create_task(self._read())
        self._clock = asyncio.create_task(self._pace())

    async def stop(self):
        self._task.cancel()
        self._clock.cancel()
        await self.ws.close()
        await self.http.close()
        self.proc.terminate()
        self.proc.wait(20)
        (self.out / "console.log").write_text("".join(f"{t / 1000:9.3f}  {line}\n" for t, line in self.lines))

    async def _tell(self):
        async with self.http.get(f"http://127.0.0.1:{self.port}/api/stats") as r:
            self.ms = max(self.ms, (await r.json())["sim_ms"])

    async def _pace(self):
        while True:  # the emulator's own clock: it can run slower than ours
            await self._tell()
            self._new.set()
            await asyncio.sleep(0.03)

    async def _read(self):
        async for m in self.ws:
            if m.type == aiohttp.WSMsgType.TEXT:
                j = json.loads(m.data)
                if "console" in j:
                    self.lines.append((self.ms, j["console"]))
            elif m.type == aiohttp.WSMsgType.BINARY:
                self._buf += m.data
                while len(self._buf) >= 7 and self._buf[:2] == b"KD":
                    n = struct.unpack_from("<I", self._buf, 3)[0]
                    if len(self._buf) < 7 + n:
                        break
                    self._frame(self._buf[2], bytes(self._buf[7:7 + n]))
                    del self._buf[:7 + n]
            self._new.set()

    def _frame(self, t: int, p: bytes):
        if t == FB_RECT:
            x, y, w, h = struct.unpack_from("<4H", p)
            self.fb[y:y + h, x:x + w] = np.frombuffer(p, "<u2", w * h, 8).reshape(h, w)
        elif t == PCM_OUT:
            rate, ch = struct.unpack_from("<IB", p)
            a = np.frombuffer(p, "<i2", (len(p) - 5) // 2, 5)
            self.sound.append((self.ms, rate, a[::ch] if ch > 1 else a))
        elif t == MIC_START:
            self.mic_rate = struct.unpack_from("<I", p)[0]
        elif t == MIC_STOP:
            self.mic_rate = 0
        elif t == LED:
            self.led.append((self.ms, p))
        elif t == HAPTIC:
            self.haptic += 1

    # ---- what a person does ----

    async def _send(self, t: int, p: bytes):
        await self.ws.send_bytes(b"KD" + struct.pack("<BI", t, len(p)) + p)

    async def buttons(self, mask: int):
        await self._send(BUTTONS, bytes([mask]))

    async def press(self, mask: int, ms=120):
        await self.buttons(mask)
        await self.sleep(ms)
        await self.buttons(0)
        await self.sleep(150)

    async def touch(self, x: int, y: int, down=True):
        await self._send(TOUCH, struct.pack("<BHH", down, x, y))

    async def swipe(self, x0: int, x1: int, y=250):
        for i in range(7):
            await self.touch(x0 + (x1 - x0) * i // 6, y)
            await self.sleep(40)
        await self.touch(x1, y, False)
        await self.sleep(200)

    async def move(self, path):
        """Move the device: (ms, acceleration in mg, rotation in degrees a second), one after the other."""
        for ms, g, turn in path:
            await self._send(MOTION, struct.pack("<10i", *g, *(int(w * 1000) for w in turn), 200, 0, 400, 250))
            await self.sleep(ms)

    async def say(self, pcm48: np.ndarray, finger: tuple[int, int] | None = None):
        """Hold blue, or a finger on the glass, speak into the microphone at the emulator's own pace, release."""
        await self.ws.send_str(json.dumps({"mic": True}))
        lit = len(self.led)
        await (self.touch(*finger) if finger else self.buttons(BLUE))
        await self.until(lambda: any(red(p) for _, p in self.led[lit:]), 15, "the red light that says the microphone is open")
        await self.until(lambda: self.mic_rate, 5, "the microphone's rate")
        pcm = np.concatenate([np.zeros(14400, "<i2"), pcm48.astype("<i2"), np.zeros(14400, "<i2")])
        if self.mic_rate != 48000:
            pcm = np.interp(np.arange(0, len(pcm), 48000 / self.mic_rate), np.arange(len(pcm)), pcm).astype("<i2")
        await self._tell()
        t0 = self.ms
        for i in range(0, len(pcm), 960):
            while i * 1000 / self.mic_rate > self.ms - t0 + 420:  # it keeps half a second; a late piece is a hole in the sound
                await self._tell()
            await self._send(PCM_IN, pcm[i:i + 960].tobytes())
        await self.sleep(420)
        await (self.touch(*finger, False) if finger else self.buttons(0))
        await self.ws.send_str(json.dumps({"mic": False}))

    # ---- what a person sees and hears ----

    async def sleep(self, ms: int):
        end = self.ms + ms
        await self.until(lambda: self.ms >= end, 60 + ms / 100, "the emulated clock")

    async def until(self, ok, timeout: float, what: str):
        async def wait():
            while not ok():
                self.check()
                self._new.clear()
                await self._new.wait()
        try:
            await asyncio.wait_for(wait(), timeout)
        except asyncio.TimeoutError:
            tail = "\n".join(line for _, line in self.lines[-15:])
            raise AssertionError(f"waited {timeout:.0f} s for {what}; the console ends:\n{tail}") from None

    async def line(self, pattern: str, timeout=60, since=0) -> re.Match:
        rx = re.compile(pattern)
        hit = []

        def ok():
            for _, s in self.lines[since:]:
                if m := rx.search(s):
                    hit.append(m)
                    return True
            return False
        await self.until(ok, timeout, f"/{pattern}/")
        return hit[0]

    def check(self):
        for _, s in self.lines[-60:]:
            assert not CRASH.search(s), f"the firmware crashed: {s}"
        assert self.proc.poll() is None, "the emulator stopped"
        assert not self._task.done(), "the emulator dropped this page"

    def shot(self, name: str) -> Path:
        v = self.fb.astype(np.uint32)
        rgb = np.stack([(v >> 11 & 31) * 255 // 31, (v >> 5 & 63) * 255 // 63, (v & 31) * 255 // 31], -1).astype(np.uint8)
        p = self.out / f"{name}.png"
        Image.fromarray(rgb).save(p)
        return p

    def heard(self, since: int) -> tuple[int, np.ndarray]:
        parts = [(r, a) for _, r, a in self.sound[since:]]
        return (parts[0][0] if parts else 48000), (np.concatenate([a for _, a in parts]) if parts else np.zeros(0, "<i2"))
