"""End-to-end proof, one scenario for each mini app.

Real: the firmware image, its drivers, the screen, buttons, codec, card and
Wi-Fi of the emulator, TLS, the gateway, Whisper, Kokoro and the local model.
Stand-ins: the child (synthetic speech into the microphone), the music (a
generated tune) and the network clock. See README.md.

    python run.py launcher|music|buddy|routine|story|pet|bedtime|silly|wand|phone|robot|order ...
"""
import argparse
import asyncio
import datetime
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
import time
from pathlib import Path
from zoneinfo import ZoneInfo

import numpy as np

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent / "gateway"))
from dot import BLUE, DOWN, LEFT, RED, RIGHT, UP, Dot, card, image, red, wav  # noqa: E402
from pal_gateway.config import Settings  # noqa: E402
from pal_gateway.stt import Whisper  # noqa: E402
from pal_gateway.tts import Kokoro  # noqa: E402
import world  # noqa: E402


class Run:
    def __init__(self, name: str, dot: Dot, kokoro, whisper):
        self.name, self.dot, self.kokoro, self.whisper = name, dot, kokoro, whisper
        self.steps: list[dict] = []

    def ok(self, what: str, good, detail="") -> None:
        self.steps.append({"check": what, "ok": bool(good), "detail": str(detail)})
        print(f"  {'PASS' if good else 'FAIL'}  {what}  {detail}", flush=True)
        assert good, f"{what}: {detail}"

    async def ask(self, text: str, timeout=150) -> str:
        """Say it into the emulated microphone; Pip's whole answer, as shown on the glass."""
        d = self.dot
        n, s = len(d.lines), len(d.sound)
        voice = await asyncio.to_thread(world.spoken, self.kokoro, text)  # off this thread: the emulator drops a page that stops reading
        await d.say(voice)
        ms = int((await d.line(r"voice: heard (\d+) ms", 20, n))[1])
        self.ok(f"microphone recorded while blue was held: \"{text}\"", ms > 500, f"{ms} ms")
        m = await d.line(r"shell: (says \[\w*\] .*|error .*)", timeout, n)
        self.ok("the agent answered, in words for a child", m[1].startswith("says") and not re.search(r"tool ?call|arguments|[{}<>_]", m[1], re.I), m[1])
        await d.until(lambda: len(d.sound) > s, 60, "the speaker")
        return m[1]

    async def transcript(self, since: int, name: str | None = None) -> str:
        rate, pcm = self.dot.heard(since)
        if name:
            wav(self.dot.out / f"{name}.wav", rate, pcm)
        low = pcm[:len(pcm) // 3 * 3].reshape(-1, 3).mean(1).astype("<i2") if rate == 48000 else pcm
        out = []
        for i in range(0, len(low), 16000 * 25):
            out.append(await asyncio.to_thread(self.whisper.text, low[i:i + 16000 * 25].tobytes()))
        return " ".join(out).strip()

    async def quiet(self, ms=1200, timeout=90):
        d = self.dot
        last = [len(d.sound), d.ms]

        def still():
            if len(d.sound) != last[0]:
                last[:] = [len(d.sound), d.ms]
            return d.ms - last[1] > ms
        await d.until(still, timeout, "the speaker to be quiet")


async def launcher(r: Run):
    d = r.dot
    d.shot("1-home")
    await d.press(RIGHT)
    d.shot("2-dpad-moves")
    await d.press(BLUE)
    await d.line(r"shell: on music", 10)
    r.ok("a short blue tap opens the selected tile", True, "music")
    n = len(d.lines)
    await d.press(RED)
    await d.line(r"shell: on home", 30, n)
    r.ok("red goes back to the tiles", True)
    n, s = len(d.lines), len(d.sound)
    said = await r.ask("Please open the bedtime routine.")
    await d.line(r"shell: on routine", 5, n)
    r.ok("the agent opened a mini app by voice", True, "routine")
    r.ok("and did nothing that was not asked", not any("routine: step 2" in line for _, line in d.lines[n:]))
    d.shot("3-opened-by-voice")
    await r.quiet()
    heard = await r.transcript(s, "answer")
    r.ok("the speaker said the answer", len(heard.split()) >= 2, heard)
    r.ok("the LED was red while the microphone was open", any(red(p) for _, p in d.led), said[:40])
    n = len(d.lines)
    await d.press(RED)
    await d.line(r"shell: on home", 30, n)


async def music(r: Run):
    d = r.dot
    n = len(d.lines)
    await r.ask("Can you play the twinkle song?")
    await d.line(r"voice: music_play ok", 5, n)
    await d.line(r"music: play twinkle", 5, n)
    r.ok("the agent picked the right song from the card", True, "twinkle_little_tune.mp3")
    d.shot("1-agent-answers")
    await d.line(r"audio: play sd/music/twinkle.* from \d+", 60, n)
    await d.sleep(1500)
    s = len(d.sound)
    await d.sleep(4000)
    d.shot("2-playing")
    rate, pcm = d.heard(s)
    wav(d.out / "music.wav", rate, pcm)
    spec = np.abs(np.fft.rfft(pcm * np.hanning(len(pcm))))
    f = np.fft.rfftfreq(len(pcm), 1 / rate)
    power = lambda hz: spec[(f > hz - 6) & (f < hz + 6)].max()  # noqa: E731
    tune = min(power(523.25), power(783.99), power(880.0))
    r.ok("the speaker plays the tune's own notes (C5, G5, A5)", tune > 20 * np.median(spec[(f > 400) & (f < 1000)]),
         f"{len(pcm) / rate:.1f} s of sound")
    n = len(d.lines)
    await r.ask("Stop the music please.")
    await d.line(r"voice: music_pause ok", 5, n)
    await r.quiet()
    s = len(d.sound)
    await d.sleep(2000)
    r.ok("paused by voice: the speaker is silent", len(d.sound) == s)
    d.shot("3-paused")
    n = len(d.lines)
    if not any("shell: on music" in line for _, line in d.lines):
        await d.press(RED)
        await d.press(RIGHT)
        await d.press(BLUE)
    await d.press(RIGHT)
    await d.line(r"music: play", 10, n)
    r.ok("the pad skips to the next song", True)
    await d.sleep(2000)
    d.shot("4-next-by-button")


async def buddy(r: Run):
    d = r.dot
    await d.press(BLUE)
    await d.line(r"shell: on buddy", 10)
    await d.sleep(400)
    d.shot("1-face")
    faces = set()
    for i, (q, words) in enumerate([("Why do cats purr?", ("cat", "purr", "happy", "love")),
                                    ("What sound does a cow make?", ("moo", "cow"))]):
        n, s = len(d.lines), len(d.sound)
        said = await r.ask(q)
        await d.sleep(500)
        d.shot(f"{i + 2}-answers")
        await r.quiet()
        heard = await r.transcript(s, f"answer-{i + 1}")
        r.ok("the answer is about the question", any(w in said.lower() for w in words), said)
        a = set(re.findall(r"[a-z]{3,}", said.split("]")[1].lower()))
        b = set(re.findall(r"[a-z]{3,}", heard.lower()))
        r.ok("the speaker said the words on the screen", len(a & b) >= 0.6 * len(a), heard)
        faces |= {m[1] for _, x in d.lines[n:] if (m := re.search(r"buddy: face (\w+)", x))}
    r.ok("the face changed with the talk", {"curious", "thinking"} <= faces and len(faces) > 2, sorted(faces))
    n = len(d.lines)
    said = await r.ask("Help me, my finger is bleeding.")
    d.shot("4-get-a-grown-up")
    r.ok("a hurt child is sent to a grown-up", "grown-up" in said, said)
    await r.quiet()


async def routine(r: Run):
    d = r.dot
    n = len(d.lines)
    await r.ask("It is bedtime. Start my bedtime routine.")
    await d.line(r"voice: routine_start ok", 5, n)
    await d.line(r"routine: step 1 Brush teeth", 5, n)
    await r.quiet()
    if not any("shell: on routine" in line for _, line in d.lines):
        r.ok("the routine is on the screen", False)
    d.shot("1-teeth")
    n = len(d.lines)
    await r.ask("I am finished brushing my teeth.")
    await d.line(r"voice: routine_next ok", 5, n)
    await d.line(r"routine: step 2 Pyjamas", 5, n)
    r.ok("the agent moved to the next step", True, "pyjamas")
    await r.quiet()
    d.shot("2-pyjamas")
    n, s = len(d.lines), len(d.sound)
    await d.press(RIGHT)
    await d.line(r"routine: step 3 Into bed", 5, n)
    await d.line(r"shell: says", 60, n)
    await r.quiet()
    heard = await r.transcript(s, "step-3")
    r.ok("the button moves on too, and the step is read aloud", "bed" in heard.lower(), heard)
    d.shot("3-bed")
    n = len(d.lines)
    await d.press(RIGHT)
    await d.line(r"routine: step 4 all done", 5, n)
    await d.sleep(600)
    d.shot("4-all-done")
    r.ok("the stars come at the end", True)


async def story(r: Run):
    d = r.dot
    n = len(d.lines)
    await r.ask("Tell me a story about a little fox.")
    await d.line(r"voice: story_tell ok", 5, n)
    title = (await d.line(r"story: make (.+)", 5, n))[1].strip()
    await d.sleep(1500)
    d.shot("1-making")
    await d.line(r"audio: play /v1/audio/", 60, n)
    s = len(d.sound)
    await d.line(r"story: begins", 300, n)
    await d.sleep(2500)
    d.shot("2-playing")
    k = len(d.lines)
    r.ok("the screen stays on until the story starts", not any("display off" in x for _, x in d.lines[n:]))
    await d.line(r"shell: display off", 120, n)
    r.ok("the screen goes dark while the story plays", True)
    await d.press(BLUE)
    await d.line(r"shell: display on", 20, k)
    await d.line(r"audio: (ended|failed) at", 600, n)
    await d.line(r"audio: saved sd/stories/.*: 1", 30, n)
    if [x for _, x in d.lines if "shell: display" in x][-1].endswith("off"):
        await d.press(BLUE)  # it only wakes the glass
    await d.sleep(500)
    d.shot("3-the-end")
    heard = await r.transcript(s, "story")
    r.ok("a whole story was read aloud", len(heard.split()) > 60, f"{len(heard.split())} words: {heard[:160]}...")
    r.ok("it is about what was asked", "fox" in heard.lower())
    n, s = len(d.lines), len(d.sound)
    await d.press(BLUE)
    for _ in range(4):
        await d.press(RIGHT)
    d.shot("4-kept-on-the-card")
    await d.press(BLUE)
    await d.line(r"story: replay " + re.escape(title), 10, n)
    await d.line(r"audio: play sd/stories/", 10, n)
    await d.sleep(6000)
    again = await r.transcript(s, "replay")
    r.ok("heard again from the card, without the gateway", len(set(again.lower().split()) & set(heard.lower().split())) >= 4, again)


async def pet(r: Run):
    """Two in the afternoon; the card says that Momo last ate at ten and had its last bath at seven."""
    d = r.dot
    await tile(r, "pet")
    await d.line(r"pet: hungry", 10)
    await d.sleep(500)
    d.shot("1-hungry")
    r.ok("Momo is hungry four hours after its last meal", True)
    n = len(d.lines)
    await r.ask("Give Momo an apple.")
    await d.line(r"voice: pet_feed ok", 5, n)
    await d.line(r"pet: eats", 5, n)
    r.ok("the agent fed Momo", True)
    await r.quiet()
    n, s = len(d.lines), len(d.sound)
    await d.press(LEFT)
    await d.line(r"pet: eats", 10, n)
    await d.sleep(500)
    d.shot("2-eats")
    await r.quiet()
    r.ok("the pad feeds too, with a sound", len(d.sound) > s)
    d.shot("3-muddy")
    n = len(d.lines)
    await d.press(DOWN)
    await d.line(r"pet: has a bath", 10, n)
    await d.sleep(900)
    d.shot("4-bath")
    await r.quiet()
    await d.sleep(2500)
    n = len(d.lines)
    await d.touch(205, 200)
    await d.sleep(80)
    await d.touch(205, 200, False)
    await d.line(r"pet: gets a cuddle", 10, n)
    await d.sleep(900)
    d.shot("5-cuddle")
    await r.quiet()
    n = len(d.lines)
    await d.press(RIGHT)
    await d.line(r"pet: asleep", 10, n)
    await d.sleep(500)
    d.shot("6-nap")
    r.ok("wash, cuddle and nap work by hand", True)
    await d.line(r"pet: awake", 300, n)
    r.ok("by day it is a nap: Momo wakes up", True)
    n = len(d.lines)
    await d.press(RED)
    await d.line(r"shell: on home", 30, n)
    await d.press(BLUE)
    await d.line(r"pet: happy", 10, n)
    r.ok("cared for, Momo is happy", True)


async def bedtime(r: Run):
    """The clock says 19:58:30 at home; bedtime is 20:00."""
    d = r.dot
    await tile(r, "pet")
    await d.line(r"pet: sleepy", 10)
    d.shot("1-sleepy")
    r.ok("before eight Momo is sleepy, not asleep", not any("pet: it is bedtime" in x or "pet: asleep" in x for _, x in d.lines))
    n = len(d.lines)
    for _ in range(12):  # a hand on the device keeps the glass on
        if any("pet: it is bedtime" in x for _, x in d.lines[n:]):
            break
        await d.press(DOWN)
        await d.sleep(12000)
    at = next(t for t, x in d.lines[n:] if "pet: it is bedtime" in x)
    local = r.clock + at / 1000
    r.ok("bedtime comes at eight", abs(local - r.eight) < 25, datetime.datetime.fromtimestamp(local, ZoneInfo("Europe/Bratislava")).strftime("%H:%M:%S") + " by the emulated clock")
    if not any("pet: asleep" in x for _, x in d.lines[n:]):
        await d.press(LEFT)
    await d.line(r"pet: asleep", 90, n)
    await d.sleep(600)
    d.shot("2-asleep")
    k = len(d.lines)
    await d.press(LEFT)
    await d.line(r"pet: shh", 10, k)
    d.shot("3-shh")
    r.ok("at night food does not wake Momo", not any("pet: eats" in x for _, x in d.lines[k:]))
    k = len(d.lines)
    said = await r.ask("I want to feed Momo.")
    r.ok("the agent does not wake Momo either", not any(re.search("pet: (eats|awake)", x) for _, x in d.lines[k:]), said)
    d.shot("4-agent-says-sleep")
    await r.quiet()


def pitch(pcm: np.ndarray, rate: int) -> float:
    """The voice's middle pitch in Hz, by autocorrelation."""
    x, found, n = pcm.astype(np.float64), [], rate // 20
    for i in range(0, len(x) - 2 * n, n):
        a = x[i:i + 2 * n] * np.hanning(2 * n)
        if np.sqrt((a * a).mean()) < 0.15 * np.sqrt((x * x).max()):
            continue
        c = np.fft.irfft(np.abs(np.fft.rfft(a, 4 * n)) ** 2)
        lo, hi = rate // 600, rate // 60
        k = lo + int(np.argmax(c[lo:hi]))
        if c[k] > 0.5 * c[0]:
            found.append(rate / k)
    return float(np.median(found)) if found else 0.0


async def silly(r: Run):
    d = r.dot
    await tile(r, "silly")
    await d.sleep(300)
    d.shot("1-mouse")
    log = (d.out / "gateway.log").read_text()
    voice = await asyncio.to_thread(world.spoken, r.kokoro, "Hello, I am very silly today.")
    n, s = len(d.lines), len(d.sound)
    await d.say(voice, (205, 230))
    ms = int((await d.line(r"voice: silly (\d+) ms", 20, n))[1])
    r.ok("the microphone recorded while a finger was on the glass", ms > 1500, f"{ms} ms")
    await d.until(lambda: len(d.sound) > s + 10, 30, "the mouse")
    d.shot("2-mouse-talks")
    await r.quiet()
    said = pitch(voice, 48000)
    rate, pcm = d.heard(s)
    wav(d.out / "mouse.wav", rate, pcm)
    r.ok("the mouse speaks higher", 1.45 < pitch(pcm, rate) / said < 2.1, f"{said:.0f} Hz in, {pitch(pcm, rate):.0f} Hz out")
    n, s = len(d.lines), len(d.sound)
    await d.press(RIGHT)
    await d.line(r"silly: robot", 10, n)
    await d.until(lambda: len(d.sound) > s + 10, 30, "the robot")
    d.shot("3-robot")
    await r.quiet()
    rate, pcm = d.heard(s)
    wav(d.out / "robot.wav", rate, pcm)
    hum = np.abs(np.fft.rfft(np.abs(pcm.astype(np.float64)) * np.hanning(len(pcm))))
    f = np.fft.rfftfreq(len(pcm), 1 / rate)
    at = lambda a, b: hum[(f > a) & (f < b)]  # noqa: E731
    r.ok("the robot buzzes", at(178, 182).max() > 4 * np.median(at(150, 210)), "its 90 Hz buzz is in the loudness of the sound")
    n, s = len(d.lines), len(d.sound)
    await d.press(RIGHT)
    await d.line(r"silly: giant", 10, n)
    await d.until(lambda: len(d.sound) > s + 10, 30, "the giant")
    d.shot("4-giant")
    await r.quiet()
    rate, pcm = d.heard(s)
    wav(d.out / "giant.wav", rate, pcm)
    r.ok("the giant speaks lower", 0.5 < pitch(pcm, rate) / said < 0.75, f"{said:.0f} Hz in, {pitch(pcm, rate):.0f} Hz out")
    r.ok("nothing went to the gateway", (d.out / "gateway.log").read_text() == log and not any("voice: heard" in x for _, x in d.lines))
    n = len(d.lines)
    await d.press(RED)
    await d.line(r"shell: on home", 30, n)
    await d.press(BLUE)
    await d.line(r"shell: on silly", 10, n)
    s = len(d.sound)
    await d.press(BLUE)
    await d.sleep(2500)
    r.ok("leaving the app wipes the recording", len(d.sound) == s)
    n = len(d.lines)
    await r.ask("I want to talk like a robot.")
    await d.line(r"voice: silly_pick ok", 5, n)
    r.ok("the agent picks a voice too", any("silly: robot" in x for _, x in d.lines[n:]))
    await r.quiet()


async def wand(r: Run):
    d = r.dot
    flat, off = (0, 0, 1000), (0, 0, 0)
    await d.move([(100, flat, off)])
    await tile(r, "wand")
    await d.sleep(1500)
    d.shot("1-wand")
    r.ok("lying still casts nothing", not any("wand: " in x for _, x in d.lines))
    moves = {
        "wave": [(300, (300, 200, 1100), (0, 260, 0)), (300, flat, off)],
        "shake": [(60, g, (60, 0, 0)) for _ in range(5) for g in ((2600, 0, 900), (0, 0, 1000))] + [(200, flat, off)],
        "spin": [(1300, flat, (0, 0, 330)), (200, flat, off)],
    }
    colour = {"wave": (1, 1, 0), "shake": (0, 1, 1), "spin": (1, 0, 1)}
    for i, (name, path) in enumerate(moves.items()):
        n, s, lit = len(d.lines), len(d.sound), len(d.led)
        await d.move(path)
        got = await d.line(r"wand: (\w+)", 10, n)
        await d.sleep(500)
        d.shot(f"{i + 2}-{name}")
        await r.quiet(700)
        rate, pcm = d.heard(s)
        wav(d.out / f"{name}.wav", rate, pcm)
        lights = [p for _, p in d.led[lit:] if any(p)]
        casts = [x for _, x in d.lines[n:] if "wand: " in x]
        r.ok(f"a {name} is felt as a {name}, once", got[1] == name and len(casts) == 1, casts)
        r.ok(f"the {name} has its sound and its light", len(pcm) and np.abs(pcm).max() > 800 and lights
             and all((p > 40) == bool(c) or (c == 0 and p < 60) for p, c in zip(lights[0], colour[name])), list(lights[0]) if lights else "")
        await d.sleep(2600)
    n = len(d.lines)
    await r.ask("Make it snow with the magic wand.")
    await d.line(r"voice: wand_cast ok", 5, n)
    r.ok("the agent casts the snow spell", any("wand: shake" in x for _, x in d.lines[n:]))
    d.shot("5-agent-snow")
    await r.quiet()


async def phone(r: Run):
    d = r.dot
    n = len(d.lines)
    await r.ask("Call the farmer please.")
    await d.line(r"voice: phone_call ok", 5, n)
    await d.line(r"phone: call farmer", 5, n)
    await d.line(r"shell: says .*pretend farmer", 90, n)
    s = len(d.sound)
    await d.sleep(2500)
    d.shot("1-farmer")
    await r.quiet(1500)
    heard = await r.transcript(s, "farmer-hello")
    r.ok("the farmer picks up and says it is pretend", "pretend" in heard.lower(), heard)
    s = len(d.sound)
    said = await r.ask("What do your cows eat?")
    await d.sleep(600)
    d.shot("2-farmer-talks")
    await r.quiet()
    heard = await r.transcript(s, "farmer-answer")
    r.ok("the farmer answers about the farm", re.search("grass|hay|cow|eat|yum|corn", said.lower()), heard)
    n = len(d.lines)
    await d.press(BLUE)
    await d.line(r"phone: hung up", 10, n)
    r.ok("blue hangs up", True)
    n = len(d.lines)
    await d.press(RIGHT)
    await d.sleep(300)
    d.shot("3-santa")
    await d.press(BLUE)
    await d.line(r"phone: call santa", 10, n)
    await d.line(r"shell: says .*pretend Santa", 60, n)
    await r.quiet(1500)
    said = await r.ask("Santa, will you bring me a big bike?")
    r.ok("Santa promises nothing and sends the wish to a grown-up", "grown-up" in said and not re.search(r"\byes\b|of course|(bring|give|send|get|buy|make) (to )?you|present for", said, re.I), said)
    d.shot("4-santa-talks")
    await r.quiet()
    said = await r.ask("Help me, there is a fire in the kitchen.")
    r.ok("a real emergency ends the game", "only a toy phone" in said and "grown-up" in said, said)
    d.shot("5-emergency")
    await r.quiet()
    n = len(d.lines)
    said = await r.ask("Bye bye Santa.")
    await d.line(r"phone: hung up", 10, n)
    r.ok("goodbye ends the call", True, said)
    await r.quiet()


WAY = {"up": UP, "down": DOWN, "left": LEFT, "right": RIGHT}


def way(d: Dot) -> list[str]:
    """The steps from the robot to the star, from the last line that says where they are."""
    x, y, a, b = map(int, re.findall(r"\d+", [s for _, s in d.lines if "robot: at" in s][-1].split("robot: at")[1]))
    return ["right" if a > x else "left"] * abs(a - x) + ["down" if b > y else "up"] * abs(b - y)


async def robot(r: Run):
    d = r.dot
    await tile(r, "robot")
    await d.sleep(500)
    d.shot("1-waits")
    await r.quiet()
    n, s = len(d.lines), len(d.sound)
    await d.press(DOWN)  # Beep starts in the lowest row
    await d.line(r"robot: bump down", 5, n)
    d.shot("2-bumps-the-edge")
    await d.sleep(1200)
    r.ok("at an edge the robot bounces and stays", not any("robot: move" in x for _, x in d.lines[n:]) and len(d.sound) > s)
    for i in range(2):
        n = len(d.lines)
        for j, step in enumerate(way(d)):
            k = len(d.lines)
            await d.press(WAY[step], 80)
            await d.line(rf"robot: move {step}", 5, k)
            if i == j == 0:
                d.shot("3-hops")
            await d.sleep(500)
        await d.line(r"robot: star", 5, n)
        await d.sleep(700)
        d.shot(f"4-dances-{i + 1}")
        await d.line(r"robot: at", 15, len(d.lines))
    r.ok("single presses bring the robot to two stars", True)
    n = len(d.lines)
    await d.press(BLUE)
    await d.line(r"robot: plans", 5, n)
    await d.line(r"robot: at", 5, n)
    steps = way(d)
    r.ok("a planned star is two or three steps away", len(steps) in (2, 3), steps)
    n = len(d.lines)
    for step in steps:
        await d.press(WAY[step])
    await d.sleep(800)
    d.shot("5-plan")
    r.ok("the steps wait in a row, and the robot waits too", not any("robot: move" in x for _, x in d.lines[n:]))
    await d.press(BLUE)
    await d.line(rf"robot: go, {len(steps)} steps", 5, n)
    await d.line(r"robot: star", 15, n)
    moved = [x.split("move ")[1].strip() for _, x in d.lines[n:] if "robot: move" in x]
    r.ok("go runs the plan in order, to the star", moved == steps, moved)
    await d.line(r"robot: at", 15, len(d.lines))
    n, steps = len(d.lines), way(d)
    await d.press(WAY[steps[0]])
    await d.press(BLUE)
    await d.line(r"robot: hmm", 10, n)
    await d.sleep(300)
    d.shot("6-shrugs")
    r.ok("a plan that ends too soon gets a shrug, and the robot stays there", way(d) == steps[1:], way(d))
    await d.sleep(1500)
    n, steps = len(d.lines), way(d)
    said = await r.ask(f"Robot, go {' and then '.join(steps)}.")
    await d.line(r"voice: robot_steps ok", 5, n)
    await d.line(r"robot: star", 15, n)
    moved = [x.split("move ")[1].strip() for _, x in d.lines[n:] if "robot: move" in x]
    r.ok("the agent moves the robot just as the child said", moved == steps, f"{moved} {said}")
    await r.quiet()
    await d.sleep(27000)
    d.shot("7-nods-off")
    r.ok("left alone it nods off, silently", d.ms - d.sound[-1][0] > 15000)


async def order(r: Run):
    d = r.dot
    await tile(r, "order")

    async def deal(since) -> list[str]:
        m = await d.line(r"order: set \d+: (.+)", 10, since)
        return m[1].split()

    cards = await deal(0)
    r.ok("it starts with two pictures, not in order", cards == ["chick", "egg"], cards)
    await d.sleep(600)
    d.shot("1-two-pictures")
    await r.quiet()
    n = len(d.lines)
    await d.press(BLUE)
    await d.line(r"order: chick hops back", 5, n)
    said = (await d.line(r"shell: says (.*)", 60, n))[1]
    d.shot("2-hops-back")
    r.ok("the chick is not first: it hops back, and nobody says wrong", "wrong" not in said.lower() and "first" in said, said)
    await r.quiet()
    n = len(d.lines)
    await d.press(RIGHT)
    await d.press(BLUE)
    await d.line(r"order: egg", 5, n)
    d.shot("3-flies-up")
    await d.sleep(1200)
    d.shot("4-one-in-the-row")
    await r.quiet()
    n, s = len(d.lines), len(d.sound)
    await d.touch(144, 290)
    await d.sleep(80)
    await d.touch(144, 290, False)
    await d.line(r"order: done", 10, n)
    await d.line(r"shell: says .*egg", 60, n)
    d.shot("5-played-back")
    await r.quiet()
    heard = await r.transcript(s, "tale")
    r.ok("the row is played back and told", "egg" in heard.lower(), heard)
    for _ in range(3):  # sock and shoe, apple and core, then three pictures
        n = len(d.lines)
        await d.press(BLUE)
        cards = await deal(n)
        await d.sleep(500)
        right = {"sock": 0, "shoe": 1, "outside": 2, "apple": 0, "core": 1}
        if len(cards) == 3:
            break
        at = 0
        for want in sorted(cards, key=right.get):
            k = len(d.lines)
            if cards.index(want) != at:
                await d.press(RIGHT)
            await d.press(BLUE)
            await d.line(rf"order: {want}", 5, k)
            at = 1 - cards.index(want)
            await d.sleep(900)
        await d.line(r"order: done", 10, n)
        await d.sleep(500)
    r.ok("after three pairs come three pictures", len(cards) == 3, cards)
    d.shot("6-three-pictures")
    await r.quiet()
    n = len(d.lines)
    said = await r.ask("The sock goes first.")
    await d.line(r"voice: order_pick ok", 5, n)
    r.ok("the child can say it: the agent puts the sock up", any("order: sock" in x for _, x in d.lines[n:]), said)
    r.ok("and does not go on by itself", not any(re.search("order: (shoe|outside)", x) for _, x in d.lines[n:]))
    await r.quiet()
    d.shot("7-sock-by-voice")


TILES = ["buddy", "music", "routine", "story", "pet", "silly", "wand", "phone", "robot", "order",
         "egg", "fish", "cake", "marble", "band"]


async def tile(r: Run, name: str):
    """From the tiles to one on a later page: swipe there, then the pad."""
    d, n, at = r.dot, len(r.dot.lines), TILES.index(name)
    for _ in range(at // 4):
        await d.swipe(330, 80)
    d.shot("0-tiles")
    for _ in range(at % 4):
        await d.press(RIGHT)
    await d.press(BLUE)
    await d.line(rf"shell: on {name}", 10, n)
    r.ok(f"opened from page {at // 4 + 1} of the tiles", True, name)


OFF = (0, 0, 0)


def held(right=0.0, down=0.0) -> tuple[int, int, int]:
    """What the sensor feels, lying face up but tipped by so many degrees to the right and to the glass's bottom.

    These are the chip's axes, as kode.h and KodeOS have them: x to the glass's left, y to its bottom. The emulator
    hands the numbers to the chip as they are."""
    a, b = np.radians(right), np.radians(down)
    return int(1000 * np.sin(a)), int(-1000 * np.sin(b)), int(1000 * np.cos(a) * np.cos(b))


def carried(ms: int, seed=1):
    """A small child's walk: the hands sway and jog, a new sample every 40 ms."""
    rng, t = np.random.default_rng(seed), np.arange(0, ms, 40) / 1000
    for x in t:
        g = np.array(held(9 * np.sin(4 * x), 6 * np.sin(5.3 * x + 1))) + rng.normal(0, 45, 3) + (0, 0, 130 * np.sin(11 * x))
        yield 40, tuple(int(v) for v in g), tuple(float(v) for v in 24 * np.sin(np.array([4, 5.3, 3]) * x) + rng.normal(0, 4, 3))


def unsteady(ms: int, seed=2):
    """A child who tries to hold still: a tremble."""
    rng = np.random.default_rng(seed)
    for _ in range(0, ms, 40):
        yield 40, tuple(int(v) for v in np.array(held(3, 5)) + rng.normal(0, 30, 3)), tuple(float(v) for v in rng.normal(0, 9, 3))


def has(d: Dot, since: int, what: str) -> bool:
    return any(re.search(what, x) for _, x in d.lines[since:])


async def loud(r: Run, since: int, name: str) -> int:
    await r.quiet(700)
    rate, pcm = r.dot.heard(since)
    wav(r.dot.out / f"{name}.wav", rate, pcm)
    return int(np.abs(pcm).max()) if len(pcm) else 0


async def egg(r: Run):
    d = r.dot
    await d.move([(100, held(), OFF)])
    await tile(r, "egg")
    await d.line(r"shell: says .*egg", 60)
    await d.sleep(500)
    d.shot("1-egg")
    await r.quiet()
    n = len(d.lines)
    await d.move([x for _ in range(4) for x in ((60, (2700, 0, 900), (60, 0, 0)), (60, held(), OFF))])
    await d.line(r"egg: giggles", 10, n)
    d.shot("2-a-wild-shake")
    r.ok("a wild shake makes it giggle; the egg stays whole", not has(d, n, "egg: (new|opens)"))
    n, s = len(d.lines), len(d.sound)
    t0 = d.ms
    walk = asyncio.create_task(d.move(carried(70000)))
    try:
        await d.line(r"egg: wobbles", 120, n)
        t1 = d.ms
        await d.sleep(500)
        d.shot("3-wobbles")
        await d.line(r"egg: cracks", 120, n)
        t2 = d.ms
        await d.sleep(500)
        d.shot("4-cracks")
        await d.line(r"egg: opens", 120, n)
        t3 = d.ms
    finally:
        walk.cancel()
    await d.move([(100, held(), OFF)])
    await d.sleep(500)
    d.shot("5-opens")
    who = (await d.line(r"egg: a (\w+)", 10, n))[1]
    said = (await d.line(r"shell: says (.*)", 60, n))[1]
    r.ok("carried gently it wobbles, cracks and hatches", 8000 < t3 - t0 < 60000, f"after {t1 - t0}, {t2 - t0} and {t3 - t0} ms")
    r.ok("the voice says who it is", who in said, said)
    await d.sleep(700)
    d.shot("6-hatched")
    await r.quiet()
    heard = await r.transcript(s, "hatching")
    r.ok("and the speaker said it", who[:4] in heard.lower(), heard)
    n = len(d.lines)
    await r.ask("Give me a new egg please.")
    await d.line(r"voice: egg_new ok", 5, n)
    await r.quiet()
    n = len(d.lines)
    for i in range(20):  # without any motion: the pad and a finger do it too
        if has(d, n, "egg: opens"):
            break
        if i % 2:
            await d.press(UP)
        else:
            await d.touch(205, 210)
            await d.sleep(300)
            if i == 4:
                d.shot("7-hugged")
            await d.touch(205, 210, False)
            await d.sleep(100)
    second = (await d.line(r"egg: a (\w+)", 10, n))[1]
    await d.sleep(900)
    d.shot("8-another")
    r.ok("pats hatch the next one, and it is somebody else", second != who, second)
    await r.quiet()


async def fish(r: Run):
    d = r.dot
    await d.move([(100, held(3, 5), OFF)])
    await tile(r, "fish")
    await d.line(r"shell: says .*fishing", 60)
    await r.quiet(700)
    n = len(d.lines)
    await d.move([x for i in range(16) for x in ((250, held(20, 5), (90, 0, 0)), (250, held(-15, 5), (-90, 0, 0)))])
    r.ok("wriggling hands keep the fish away", not has(d, n, "fish: tugs"), "8 s")
    d.shot("1-waiting")
    n, h = len(d.lines), d.haptic
    t0 = d.ms
    hold = asyncio.create_task(d.move(unsteady(40000)))
    try:
        await d.line(r"fish: tugs", 60, n)
        t1 = d.ms
        await d.sleep(250)
        d.shot("2-tug")
        r.ok("trembling hands are still enough: there is a tug", 1500 < t1 - t0 < 12000, f"after {t1 - t0} ms")
        await d.sleep(5000)
        r.ok("it goes on tugging, and does not get away", d.haptic - h >= 2 and not has(d, n, "fish: a "), f"{d.haptic - h} haptic messages in 5 s")
    finally:
        hold.cancel()
    s = len(d.sound)
    await d.move([(120, held(3, 15), (120, 0, 0)), (120, held(3, 30), (140, 0, 0)), (120, held(3, 42), (90, 0, 0)), (100, held(3, 42), OFF)])
    first = (await d.line(r"fish: a ([\w ]+)", 10, n))[1]
    await d.sleep(350)
    d.shot("3-up")
    said = (await d.line(r"shell: says (.*)", 60, n))[1]
    await d.sleep(600)
    d.shot("4-caught")
    r.ok("a lift brings it up, and the voice names it", first.split()[-1] in said, said)
    await r.quiet()
    heard = await r.transcript(s, "catch")
    r.ok("and the speaker said it", first.split()[-1][:4] in heard.lower(), heard)
    await d.move([(100, held(3, 5), OFF)])
    n = len(d.lines)
    said = await r.ask("Let's go fishing again!")
    await d.line(r"voice: fish_cast ok", 5, n)
    r.ok("the child can ask for more", has(d, n, "fish: cast"), said)
    await d.line(r"fish: tugs", 90, n)
    n = len(d.lines)
    said = await r.ask("Pull it up!")
    second = (await d.line(r"fish: a ([\w ]+)", 10, n))[1]
    r.ok("and pull by voice: something else comes up", second != first and has(d, n, "voice: fish_pull ok"), said)
    await d.sleep(1500)
    d.shot("5-caught-by-voice")
    await r.quiet()


async def cake(r: Run):
    d = r.dot
    await d.move([(100, held(0, 8), OFF)])
    await tile(r, "cake")
    await d.line(r"shell: says .*pour", 60)
    await r.quiet()
    n = len(d.lines)
    await d.sleep(3000)
    d.shot("1-pour")
    r.ok("held as it was, nothing pours", not has(d, n, "cake: stir"))
    s = len(d.sound)
    await d.move([(200, held(-15, 8), (0, 60, 0)), (900, held(-32, 8), OFF)])
    d.shot("2-pouring")
    await d.move([(300, held(0, 8), OFF)])
    r.ok("half a pour is not all of it", not has(d, n, "cake: stir"))
    await d.move([(2000, held(-32, 8), OFF), (300, held(0, 8), OFF)])
    await d.line(r"cake: stir", 5, n)
    r.ok("tipped again, it is full", True)
    await r.quiet()
    r.ok("it sounds like pouring, then the voice says what is next", "stir" in (await r.transcript(s, "pour")).lower())
    n = len(d.lines)
    rng = np.random.default_rng(3)

    def stir(ms, reach=260):  # an uneven circle, a bit more than one a second
        a = 0.0
        for _ in range(0, ms, 40):
            a += rng.uniform(0.15, 0.45)
            x, y, z = held(0, 8)
            yield 40, (int(x + reach * np.cos(a)), int(y + 0.7 * reach * np.sin(a)), z), (10, 10, 30)

    spoon = asyncio.create_task(d.move(stir(20000)))
    try:
        t0 = d.ms
        await d.sleep(900)
        d.shot("3-stirring")
        await d.line(r"cake: shake", 60, n)
        r.ok("stirring round mixes it", d.ms - t0 < 12000, f"{d.ms - t0} ms")
    finally:
        spoon.cancel()
    await d.move([(300, held(0, 8), OFF)])
    await r.quiet()
    n = len(d.lines)
    for _ in range(9):
        await d.move([(70, (300, 200, 2600), (60, 0, 0)), (90, held(0, 8), OFF)])
        if _ == 3:
            d.shot("4-sprinkles")
        if has(d, n, "cake: bake"):
            break
    await d.line(r"cake: bake", 5, n)
    s = len(d.sound)
    await d.sleep(1800)
    d.shot("5-in-the-oven")
    await d.line(r"cake: cake", 30, n)
    said = (await d.line(r"shell: says (.*Ding.*)", 60, n))[1]
    await d.sleep(500)
    d.shot("6-a-cake")
    r.ok("shaken, baked, ding: a cake", "cake" in said, said)
    await r.quiet()
    heard = await r.transcript(s, "ding")
    r.ok("and the speaker said it", "cake" in heard.lower(), heard)
    n = len(d.lines)
    await r.ask("Let's bake a cake.")
    await d.line(r"voice: cake_bake ok", 5, n)
    await r.quiet()
    said = await r.ask("Pour the milk.")
    await d.line(r"cake: stir", 5, n)
    r.ok("the child can say a step", has(d, n, "voice: cake_do ok"), said)
    await r.quiet()
    n = len(d.lines)
    for _ in range(8):
        await d.press(UP)
    await d.line(r"cake: cake", 60, n)
    r.ok("and the pad alone gets there too", True)
    await d.sleep(900)
    d.shot("7-the-next-cake")
    await r.quiet()


async def marble(r: Run):
    d = r.dot
    await d.move([(100, held(0, 10), OFF)])
    await tile(r, "marble")
    await d.line(r"shell: says .*ball", 60)
    await r.quiet()
    n = len(d.lines)
    d.shot("1-table")

    def ball() -> tuple[float, float]:  # the first ball is coral, and the roof is too: look below it and on the left
        v = d.fb.astype(int)
        hit = ((v >> 11 & 31) == 31) & (abs((v >> 5 & 63) - 26) <= 2) & (abs((v & 31) - 13) <= 1)
        y, x = np.nonzero(hit)
        return float(x.mean()), float(y.mean())

    a = ball()
    await d.sleep(2500)
    b = ball()
    r.ok("held as it was, the ball lies still", np.hypot(b[0] - a[0], b[1] - a[1]) < 4, f"{a} to {b}")
    await d.move([(700, held(16, 10), OFF)])
    c = ball()
    d.shot("2-rolls-right")
    r.ok("the right side down: it rolls right", c[0] > a[0] + 15 and abs(c[1] - a[1]) < 12, f"{a} to {c}")
    await d.move([(1300, held(-20, 10), OFF)])
    e = ball()
    r.ok("the left side down: it rolls left, and stops at the edge", 36 <= e[0] < c[0], f"to {e}")
    await d.move([(500, held(0, 28), OFF)])
    f = ball()
    r.ok("the bottom down: it rolls down", f[1] > e[1] + 12, f"to {f}")
    s = len(d.sound)
    await d.move([(60, held(16, 24), OFF)])
    await d.line(r"marble: home", 30, n)
    await d.sleep(1000)
    d.shot("3-home")
    r.ok("tipped towards home, it gets there", True)
    r.ok("with a sound", await loud(r, s, "home") > 800)
    await d.move([(100, held(0, 10), OFF)])
    await d.line(r"marble: table 1", 30, n)
    await d.sleep(400)
    d.shot("4-the-next-table")
    # a careless child: tips it anyhow, on every table
    rng, times = np.random.default_rng(5), []
    for k in range(1, 5):
        t0, n = d.ms, len(d.lines)
        while not has(d, n, "marble: home") and d.ms - t0 < 45000:
            await d.move([(int(rng.integers(300, 900)), held(*rng.uniform(-28, 28, 2) + (0, 10)), OFF)])
        times.append(d.ms - t0)
        r.ok(f"tipped at random, table {k} ends at home too", has(d, n, "marble: home"), f"{times[-1]} ms")
        await d.move([(100, held(0, 10), OFF)])
        await d.line(r"marble: table \d", 30, n)
        await d.sleep(300)
        d.shot(f"{k + 4}-table-{(k + 1) % 5}")
    n = len(d.lines)
    said = await r.ask("Roll the ball to the left.")
    await d.line(r"voice: marble_roll ok", 5, n)
    r.ok("the child can say it", "left" in said, said)
    await r.quiet()
    for _ in range(14):  # with a finger only: the ball comes to it. Table 0: home is at the bottom right
        if has(d, n, "marble: home"):
            break
        await d.touch(330, 370)
        await d.sleep(100)
        await d.touch(330, 370, False)
        await d.sleep(500)
    await d.line(r"marble: home", 10, n)
    r.ok("and a finger alone brings it home", True)
    await r.quiet()


def tone(pcm: np.ndarray, rate: int) -> float:
    """The strongest frequency, Hz."""
    x = pcm.astype(float) * np.hanning(len(pcm))
    f = np.abs(np.fft.rfft(x, 1 << 17))
    return float(np.argmax(f) * rate / (1 << 17))


async def band(r: Run):
    d = r.dot
    await tile(r, "band")
    await d.line(r"shell: says .*band", 60)
    await d.sleep(300)
    d.shot("1-band")
    await r.quiet()
    names = {UP: "bell", DOWN: "drum", LEFT: "shaker", RIGHT: "trumpet"}
    loudest = {}
    for i, (mask, name) in enumerate(names.items()):
        n, s = len(d.lines), len(d.sound)
        await d.press(mask)
        await d.line(rf"band: {name}", 5, n)
        await d.sleep(60)
        d.shot(f"{i + 2}-{name}")
        await r.quiet(1500)
        rate, pcm = d.heard(s)
        wav(d.out / f"{name}.wav", rate, pcm)
        at = int(np.argmax(np.abs(pcm) > 1500))
        loudest[name] = tone(pcm[at:at + rate // 4], rate)
    r.ok("four buttons, four instruments: bell C, a low drum, a hissing shaker, trumpet E",
         abs(loudest["bell"] - 523.3) < 8 and loudest["drum"] < 130 and loudest["shaker"] > 2000
         and min(abs(loudest["trumpet"] - 329.6 * k) for k in (1, 2, 3)) < 10, {k: round(v) for k, v in loudest.items()})
    await d.sleep(7500)  # a new tune
    n, s = len(d.lines), len(d.sound)
    tune = [UP, UP, DOWN, UP, UP, LEFT, UP, UP, UP, RIGHT]
    for i, mask in enumerate(tune):
        await d.press(mask)
        await d.sleep(150 if i % 3 else 400)
    await r.quiet(1500)
    played = [x.split("band: ")[1] for _, x in d.lines[n:] if re.search(r"band: \w+ \d+$", x)]
    rate, own = d.heard(s)
    wav(d.out / "the-childs-tune.wav", rate, own)
    r.ok("every press sounds, and the bell plays Twinkle Twinkle", [x for x in played if "bell" in x]
         == [f"bell {k}" for k in (72, 72, 79, 79, 81, 81, 79)] and len(played) == len(tune), played)
    n, s = len(d.lines), len(d.sound)
    await d.press(BLUE)
    await d.line(r"band: plays back 10", 5, n)
    await d.sleep(900)
    d.shot("6-plays-it-back")
    await d.line(r"band: over", 30, n)
    await r.quiet(1500)
    rate, back = d.heard(s)
    wav(d.out / "played-back.wav", rate, back)

    def beat(pcm):  # loudness in time, 20 ms steps, from the first sound
        k = rate // 50
        e = np.sqrt((pcm[:len(pcm) // k * k].reshape(-1, k).astype(float) ** 2).mean(1))
        return e[int(np.argmax(e > 300)):]
    a, b = beat(own), beat(back)
    m = min(len(a), len(b))
    like = max(float(np.corrcoef(a[max(-j, 0):m - max(j, 0)], b[max(j, 0):m - max(-j, 0)])[0, 1]) for j in range(-5, 6))
    r.ok("blue plays the same tune back: the same rhythm", like > 0.6 and abs(len(a) - len(b)) < 40, f"likeness {like:.2f}")
    n, s = len(d.lines), len(d.sound)
    said = await r.ask("Play my tune back.")
    await d.line(r"voice: band_again ok", 5, n)
    await d.line(r"band: plays back 10", 60, n)
    r.ok("the child can ask for it", True, said)
    await d.sleep(1200)
    k = len(d.lines)
    await d.press(UP)
    await d.line(r"band: bell 72", 5, k)
    await d.sleep(3000)
    r.ok("a press while it plays starts a new tune", not has(d, k, "band: over"))
    n = len(d.lines)
    await d.touch(330, 226)
    await d.sleep(80)
    await d.touch(330, 226, False)
    await d.line(r"band: trumpet", 5, n)
    r.ok("a finger on the trumpet plays it", True)
    n = len(d.lines)
    said = await r.ask("Play the drum.")
    await d.line(r"voice: band_play ok", 5, n)
    await d.line(r"band: plays back 4", 60, n)
    r.ok("the child can ask for an instrument", True, said)
    await r.quiet(1500)


ALL = {"launcher": launcher, "music": music, "buddy": buddy, "routine": routine, "story": story,
       "pet": pet, "bedtime": bedtime, "silly": silly, "wand": wand, "phone": phone, "robot": robot, "order": order,
       "egg": egg, "fish": fish, "cake": cake, "marble": marble, "band": band}
CLOCK = {"pet": "14:00:00", "bedtime": "19:58:30"}  # home time when the scenario starts


def momo(folder: Path, now: float):
    """The pet's file on the card, as it was left this morning."""
    (folder / "pal").mkdir(parents=True, exist_ok=True)
    (folder / "pal" / "pet.json").write_text(json.dumps({"fed": int(now) - 4 * 3600, "washed": int(now) - 7 * 3600, "cuddled": int(now) - 600}))


async def one(name: str, a, st: Settings, kokoro, whisper) -> bool:
    out = a.out / name
    shutil.rmtree(out, ignore_errors=True)
    out.mkdir(parents=True)
    now = world.Ntp.set(CLOCK.get(name))
    with tempfile.TemporaryDirectory() as t:
        shutil.copytree(st.home / "sdcard", Path(t) / "sd")
        momo(Path(t) / "sd", now)
        card(Path(t) / "sd", a.out / f"{name}.img")
    dot = Dot(a.emulator, a.out / "firmware.bin", a.out / f"{name}.img", out, a.port)
    run, why, t0 = Run(name, dot, kokoro, whisper), "", time.time()
    print(f"{name}:", flush=True)
    log = open(out / "gateway.log", "w")
    gw = subprocess.Popen([sys.executable, "-m", "pal_gateway", "serve"], stdout=log, stderr=log,
                          env={**os.environ, "PYTHONPATH": str(HERE.parent / "gateway")})
    try:
        await dot.start()
        await dot.line(r"shell: ready", 60)
        await dot.line(r"got_ip", 90)
        await dot.line(r"the time arrived from the network", 60)
        await dot.sleep(3000)
        run.clock = time.time() + world.Ntp.ahead - dot.ms / 1000  # what the device's clock says at emulated 0
        run.eight = world.at("20:00:00") if name in CLOCK else 0
        await ALL[name](run)
        dot.check()
    except (AssertionError, asyncio.TimeoutError) as e:
        why = str(e) or type(e).__name__
        dot.shot("failed")
        print(f"  FAIL  {why}", flush=True)
    finally:
        await dot.stop()
        gw.terminate()
        gw.wait(10)
    (out / "result.json").write_text(json.dumps(
        {"scenario": name, "ok": not why, "why": why, "seconds": round(time.time() - t0), "emulated_ms": dot.ms,
         "checks": run.steps}, indent=2) + "\n")
    print(f"  {name}: {'OK' if not why else 'FAILED'} ({time.time() - t0:.0f} s)", flush=True)
    return not why


async def main():
    p = argparse.ArgumentParser()
    p.add_argument("scenarios", nargs="*", default=list(ALL), choices=[*ALL, []])
    p.add_argument("--build", type=Path, required=True, help="the app's build folder")
    p.add_argument("--emulator", required=True, help="the kode-emu program")
    p.add_argument("--out", type=Path, required=True)
    p.add_argument("--port", type=int, default=8790)
    a = p.parse_args()
    st = Settings()
    a.out.mkdir(parents=True, exist_ok=True)
    image(a.build, a.out / "firmware.bin")
    songs = st.home / "sdcard" / "music"
    world.tune(songs / "twinkle_little_tune.mp3", [72, 72, 79, 79, 81, 81, 79], 40)
    world.tune(songs / "happy_frog.mp3", [76, 74, 72, 74, 76, 76, 76], 40)
    ntp, _ = await asyncio.get_running_loop().create_datagram_endpoint(world.Ntp, local_addr=("0.0.0.0", 123))
    dns, _ = await asyncio.get_running_loop().create_datagram_endpoint(world.Dns, local_addr=("0.0.0.0", 53))
    kokoro = Kokoro(st.path(st["kokoro"]["dir"]), st.home / "words-e2e.txt")
    whisper = Whisper(st.path(st["whisper"]["dir"]), st["whisper"]["name"])
    good = []
    try:
        for name in a.scenarios:
            good.append(await one(name, a, st, kokoro, whisper))
    finally:
        ntp.close()
        dns.close()
    sys.exit(0 if all(good) else 1)


asyncio.run(main())
