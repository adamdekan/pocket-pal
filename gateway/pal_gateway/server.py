"""The HTTPS server the device talks to."""
import asyncio
import hashlib
import hmac
import json
import secrets
import ssl
import struct
import time
from collections import deque

from aiohttp import web

from . import agent as agents
from . import guard, stories
from .config import Settings
from .stt import Whisper
from .tts import RATE, Voices

PCM_MAX = 16000 * 2 * 16          # 16 s of what the microphone heard
HEAD_MAX = 64 * 1024
KEEP_S = 1800                     # how long a sound can be fetched again
KEEP_N = 24
IDLE_S = 600                      # after this the conversation starts anew
TURNS_MAX = 24
ROUNDS_MAX = 5
CALL_TURNS = 8                    # a toy phone call is short
PER_MINUTE = 40


class Sound:
    """PCM that grows while it is made; read from any byte."""

    def __init__(self):
        self.data = bytearray()
        self.done = self.failed = False
        self.born = time.monotonic()
        self._more = asyncio.Condition()

    async def add(self, pcm: bytes):
        async with self._more:
            self.data += pcm
            self._more.notify_all()

    async def end(self, failed=False):
        async with self._more:
            self.done, self.failed = True, failed
            self._more.notify_all()

    async def read(self, at: int, size=16384) -> bytes:
        async with self._more:
            await self._more.wait_for(lambda: len(self.data) > at or self.done)
        return bytes(self.data[at:at + size])


class Gateway:
    def __init__(self, settings: Settings, whisper=None, voices=None, make_agent=None):
        self.set = settings
        self.whisper = whisper or Whisper(settings.path(settings["whisper"]["dir"]), settings["whisper"]["name"])
        self.voices = voices or Voices(settings, self.log)
        self._make = make_agent or (lambda who="": agents.make(settings, who))
        self._token = (settings.home / "device_token.sha256").read_text().strip()
        self._sounds: dict[str, Sound] = {}
        self._agent = None
        self._agent_kind = None
        self._call = ("", None)      # who is on the toy phone, and the agent that plays them
        self._turn = None
        self._rounds = 0
        self._bye = ""
        self._last = 0.0
        self._calls: deque = deque()
        self._busy = asyncio.Lock()
        self._tasks: set = set()

    # ---- log: what happened and how long it took, not what was said ----

    def log(self, event: str, **kw):
        line = json.dumps({"t": time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime()), "event": event, **kw})
        print(line, flush=True)
        with open(self.set.home / "audit.jsonl", "a") as f:
            f.write(line + "\n")

    def _said(self, **kw) -> dict:
        return kw if self.set["log_text"] else {}

    # ---- sound ----

    def _sound(self, texts, use: str, who: str = "") -> str:
        """Start speaking texts; the path where the device hears them, at once."""
        now = time.monotonic()
        for k in [k for k, s in self._sounds.items() if s.done and now - s.born > KEEP_S]:
            del self._sounds[k]
        while len(self._sounds) >= KEEP_N:
            del self._sounds[min(self._sounds, key=lambda k: self._sounds[k].born)]
        key, snd = secrets.token_hex(16), Sound()
        self._sounds[key] = snd
        self._spawn(self._speak(snd, texts, use, who))
        return f"/v1/audio/{key}"

    def _spawn(self, coro):
        t = asyncio.create_task(coro)
        self._tasks.add(t)
        t.add_done_callback(self._tasks.discard)

    async def _speak(self, snd: Sound, texts, use: str, who: str):
        try:
            if callable(texts):
                texts = await texts()
            await self.voices.prepare(texts, use)
            for i, text in enumerate(texts):
                if i:
                    await snd.add(bytes(int(RATE * 0.6) * 2))  # a breath between paragraphs
                async for pcm in self.voices.speak(text, use, who):
                    await snd.add(pcm)
            await snd.end()
        except Exception as e:  # whatever it was, the device must not wait for ever
            self.log("sound_failed", why=type(e).__name__)
            await snd.end(failed=True)

    # ---- the agent ----

    def _current(self):
        kind = self.set["agent"]
        old = time.monotonic() - self._last > IDLE_S
        if self._agent is None or old or kind != self._agent_kind or self._agent.turns >= TURNS_MAX:
            self._agent, self._agent_kind = self._make(), kind
        self._last = time.monotonic()
        return self._agent

    def _answer(self, mood: str, text: str, who: str = "") -> dict:
        return {"calls": [], "say": text, "mood": mood, "audio": self._sound([text], "replies", who)}

    async def _on_call(self, who: str, heard: str, t0: float) -> dict:
        """One turn of a pretend call: another agent, no actions, and stricter words."""
        if self._call[0] != who or time.monotonic() - self._last > IDLE_S:
            self._call = (who, self._make(who))
        self._last = time.monotonic()
        talker = self._call[1]
        if talker.turns >= CALL_TURNS or guard.leaving(heard):
            self._call = ("", None)
            self.log("call_over", who=who)
            self._turn = secrets.token_hex(16)
            self._bye = who
            return {"turn": self._turn, "calls": [{"id": "bye", "name": "phone_end", "args": {}}]}
        if who == "santa" and guard.wishes(heard):
            self.log("wish")
            return self._answer(*guard.WISH, who)
        step = await talker.hear(heard, {})
        mood, text, why = guard.reply(step.text)
        if promised := guard.promise(text):
            mood, text, why = "silly", "Ho ho, that is a funny idea! What do you like to play?", promised
        self.log("answer", who=who, mood=mood, replaced=why, ms=int((time.monotonic() - t0) * 1000), **self._said(say=text))
        return self._answer(mood, text, who)

    def _next(self, step: agents.Step, t0: float) -> dict:
        if step.calls and self._rounds < ROUNDS_MAX:
            self._rounds += 1
            self._turn = secrets.token_hex(16)
            self.log("act", calls=[c["name"] for c in step.calls], ms=int((time.monotonic() - t0) * 1000))
            return {"turn": self._turn, "calls": step.calls}
        self._turn = None
        mood, text, why = guard.reply(step.text)
        if why == "empty":  # it acted, or not, and found no words
            mood, text = guard.OKAY if self._rounds else guard.ASK
        self.log("answer", mood=mood, replaced=why, ms=int((time.monotonic() - t0) * 1000), **self._said(say=text))
        return self._answer(mood, text)

    def _trouble(self, e: Exception) -> dict:
        self._agent, self._turn, self._call = None, None, ("", None)
        self.log("agent_failed", why=str(e))
        return self._answer("sleepy", "Oh, my head is a bit foggy. Let us try again in a moment.")

    async def turn(self, req: web.Request) -> web.Response:
        body = await req.read()
        if len(body) < 4:
            raise web.HTTPBadRequest()
        n = struct.unpack_from("<I", body)[0]
        pcm = body[4 + n:]
        if n > HEAD_MAX or 4 + n > len(body) or len(pcm) > PCM_MAX or len(pcm) % 2:
            raise web.HTTPBadRequest()
        try:
            manifest = json.loads(body[4:4 + n])
            agents.tools_of(manifest)
        except (ValueError, AttributeError, TypeError):
            raise web.HTTPBadRequest()
        t0 = time.monotonic()
        async with self._busy:
            heard = await asyncio.to_thread(self.whisper.text, pcm)
            self.log("heard", audio_ms=len(pcm) // 32, words=len(heard.split()), ms=int((time.monotonic() - t0) * 1000),
                     **self._said(heard=heard))
            self._turn, self._rounds, self._bye = None, 0, ""
            if not heard:
                return web.json_response(self._answer(*guard.DEAF))
            state = manifest.get("state", {})
            phone = state.get("phone", {}).get("calling", "") if state.get("on_screen") == "phone" else ""
            who = phone if phone in agents.ROLES else ""
            if guard.needs_help(heard):
                self.log("help")
                return web.json_response(self._answer(*(guard.HELP_CALL if who else guard.HELP)))
            try:
                if who:
                    return web.json_response(await self._on_call(who, heard, t0))
                self._call = ("", None)
                return web.json_response(self._next(await self._current().hear(heard, manifest), t0))
            except agents.AgentError as e:
                return web.json_response(self._trouble(e))

    async def results(self, req: web.Request) -> web.Response:
        t0 = time.monotonic()
        try:
            got = [{"id": str(r["id"]), "ok": r["ok"] is True, "result": str(r["result"])[:2000]} for r in await req.json()]
        except (ValueError, KeyError, TypeError):
            raise web.HTTPBadRequest()
        async with self._busy:
            if self._turn is None or not hmac.compare_digest(self._turn, req.match_info["turn"]):
                raise web.HTTPConflict()
            self.log("acted", ok=[r["ok"] for r in got])
            if self._bye:
                who, self._bye, self._turn = self._bye, "", None
                return web.json_response(self._answer(*guard.BYE, who))
            try:
                return web.json_response(self._next(await self._agent.results(got), t0))
            except agents.AgentError as e:
                return web.json_response(self._trouble(e))

    async def _text(self, req: web.Request, key: str) -> str:
        try:
            v = (await req.json())[key]
        except (ValueError, KeyError, TypeError):
            raise web.HTTPBadRequest()
        if not isinstance(v, str) or not 0 < len(v) <= 300:
            raise web.HTTPBadRequest()
        return v

    async def say(self, req: web.Request) -> web.Response:
        text = await self._text(req, "text")
        who = (await req.json()).get("who", "")
        if who and who not in agents.ROLES:
            raise web.HTTPBadRequest()
        return web.json_response(self._answer("happy", guard.reply(text)[1], who))

    async def story(self, req: web.Request) -> web.Response:
        topic = await self._text(req, "topic")
        writer = self._make()
        self.log("story", provider=self.set["voice"]["story"], **self._said(topic=topic))

        async def texts():
            t0 = time.monotonic()
            parts = await stories.write(writer, topic, int(self.set["story_words"]), self.log)
            self.log("story_ready", words=sum(len(p.split()) for p in parts), built_in=parts is stories.BUILT_IN,
                     ms=int((time.monotonic() - t0) * 1000), **self._said(story=parts))
            return parts
        return web.json_response({"audio": self._sound(texts, "story")})

    async def audio(self, req: web.Request) -> web.StreamResponse:
        snd = self._sounds.get(req.match_info["key"])
        try:
            at = int(req.query.get("from", "0"))
        except ValueError:
            raise web.HTTPBadRequest()
        if snd is None or at < 0 or at % 2:
            raise web.HTTPNotFound()
        r = web.StreamResponse(headers={"Content-Type": "application/octet-stream", "Cache-Control": "no-store"})
        await r.prepare(req)
        while pcm := await snd.read(at):
            await r.write(pcm)
            at += len(pcm)
        if snd.failed:
            req.transport.abort()  # the device sees a cut, not an end
        else:
            await r.write_eof()
        return r

    # ---- the door ----

    @web.middleware
    async def door(self, req: web.Request, handler):
        auth = req.headers.get("Authorization", "")
        ok = auth.startswith("Bearer ") and hmac.compare_digest(
            hashlib.sha256(auth[7:].encode()).hexdigest(), self._token)
        if not ok:
            self.log("refused", ip=req.remote)
            raise web.HTTPUnauthorized()
        if req.method == "POST":
            now = time.monotonic()
            while self._calls and now - self._calls[0] > 60:
                self._calls.popleft()
            if len(self._calls) >= PER_MINUTE:
                raise web.HTTPTooManyRequests()
            self._calls.append(now)
        return await handler(req)

    def app(self) -> web.Application:
        app = web.Application(middlewares=[self.door], client_max_size=PCM_MAX + HEAD_MAX + 4)
        app.add_routes([web.post("/v1/turn", self.turn), web.post("/v1/turn/{turn}", self.results),
                        web.post("/v1/say", self.say), web.post("/v1/story", self.story),
                        web.get("/v1/audio/{key}", self.audio)])
        return app


def serve(settings: Settings):
    ctx = ssl.create_default_context(ssl.Purpose.CLIENT_AUTH)
    ctx.minimum_version = ssl.TLSVersion.TLSv1_2
    ctx.load_cert_chain(settings.home / "tls" / "gateway.pem", settings.home / "tls" / "gateway.key")

    async def make():
        gw = Gateway(settings)
        if "kokoro" in settings["voice"].values():
            await asyncio.to_thread(gw.voices.kokoro)  # loaded now, not during the first question
        return gw.app()
    web.run_app(make(), host=settings["listen"]["host"], port=settings["listen"]["port"], ssl_context=ctx, access_log=None)
