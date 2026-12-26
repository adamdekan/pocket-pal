"""The gateway against stand-ins: a fake ElevenLabs, a fake Claude, a fake Whisper and Kokoro."""
import asyncio
import hashlib
import json
import struct

import anthropic
import pytest
from aiohttp import web
from aiohttp.test_utils import TestClient, TestServer

from pal_gateway import agent, guard, setup, stories
from pal_gateway.config import Settings, secret
from pal_gateway.server import Gateway
from pal_gateway.tts import Voices
from pal_gateway.words import Words

TOKEN = "test-token"
MANIFEST = {"actions": [{"name": "music_play", "about": "Play", "properties": {"song": {"type": "string"}}, "required": []}],
            "state": {"on_screen": "home"}}
STORY_TEXT = "\n\n".join(["Little Fox had a soft red blanket. Little Fox hugged it and smiled at the moon."] * 6)


@pytest.fixture
def st(tmp_path):
    (tmp_path / "device_token.sha256").write_text(hashlib.sha256(TOKEN.encode()).hexdigest())
    s = Settings(tmp_path)
    s.change(lambda d: d.update(agent="claude", story_words=80))
    return s


class Ear:
    text_ = "play music"

    def text(self, pcm):
        return self.text_


class FakeKokoro:
    said = None

    def __init__(self):
        self.said = []

    def learn(self, text):
        pass

    async def speak(self, text, cfg):
        self.said.append(text)
        yield b"\x01\x00" * 100


class FakeAgent:
    turns = 0

    def __init__(self, steps, writes=()):
        self.steps, self.writes, self.got = list(steps), list(writes), []

    async def hear(self, heard, manifest):
        self.turns += 1
        return self.steps.pop(0)

    async def results(self, results):
        self.got.append(results)
        return self.steps.pop(0)

    async def write(self, system, user):
        return self.writes.pop(0)


def gateway(st, fake_agent, ear=None):
    voices = Voices(st, lambda *a, **k: None)
    voices._kokoro = FakeKokoro()
    return Gateway(st, whisper=ear or Ear(), voices=voices, make_agent=lambda who="": fake_agent)


def turn_body(manifest=MANIFEST, pcm=b"\0\0" * 8000):
    m = json.dumps(manifest).encode()
    return struct.pack("<I", len(m)) + m + pcm


def with_client(gw, fn, token=TOKEN):
    async def go():
        async with TestClient(TestServer(gw.app()), headers={"Authorization": f"Bearer {token}"} if token else {}) as c:
            await fn(c)
    asyncio.run(go())


# ---- the door ----

@pytest.mark.parametrize("token", [None, "wrong", ""])
def test_no_token_no_answer(st, token):
    async def fn(c):
        for call in (c.post("/v1/turn", data=turn_body()), c.post("/v1/say", json={"text": "hi"}), c.get("/v1/audio/x"), c.get("/")):
            assert (await call).status == 401
    with_client(gateway(st, FakeAgent([])), fn, token)


@pytest.mark.parametrize("body", [b"", b"\xff\xff\xff\xff{}", struct.pack("<I", 2) + b"[]", struct.pack("<I", 3) + b"nop",
                                  turn_body({"actions": [{"name": "../x", "properties": {}}]}), turn_body(pcm=b"\0")])
def test_bad_turns_are_refused(st, body):
    async def fn(c):
        assert (await c.post("/v1/turn", data=body)).status == 400
    with_client(gateway(st, FakeAgent([])), fn)


def test_rate_limit_and_size(st):
    async def fn(c):
        assert (await c.post("/v1/turn", data=bytes(2_000_000))).status == 413
        codes = [(await c.post("/v1/say", json={"text": "hi"})).status for _ in range(45)]
        assert codes[0] == 200 and codes[-1] == 429
    with_client(gateway(st, FakeAgent([])), fn)


# ---- a turn ----

def test_turn_acts_then_speaks(st):
    a = FakeAgent([agent.Step("", [{"id": "c1", "name": "music_play", "args": {}}]), agent.Step("[excited] Here is your song!")])
    gw = gateway(st, a)

    async def fn(c):
        j = await (await c.post("/v1/turn", data=turn_body())).json()
        assert j["calls"][0]["name"] == "music_play"
        assert (await c.post("/v1/turn/deadbeef", json=[])).status == 409
        r = [{"id": "c1", "ok": True, "result": "playing"}]
        k = await (await c.post(f"/v1/turn/{j['turn']}", json=r)).json()
        assert (k["mood"], k["say"], k["calls"]) == ("excited", "Here is your song!", [])
        whole = await (await c.get(k["audio"])).read()
        assert len(whole) == 200 and await (await c.get(k["audio"] + "?from=50")).read() == whole[50:]
        assert (await c.post(f"/v1/turn/{j['turn']}", json=r)).status == 409  # used up
    with_client(gw, fn)
    assert a.got == [[{"id": "c1", "ok": True, "result": "playing"}]]


def test_danger_never_reaches_the_model(st):
    ear = Ear()
    ear.text_ = "My arm hurts"

    async def fn(c):
        assert "grown-up" in (await (await c.post("/v1/turn", data=turn_body())).json())["say"]
    with_client(gateway(st, FakeAgent([]), ear), fn)


def test_log_keeps_no_words(st):
    ear = Ear()
    ear.text_ = "purple elephants"

    async def fn(c):
        await c.post("/v1/turn", data=turn_body())
    with_client(gateway(st, FakeAgent([agent.Step("[happy] Elephants are big.")]), ear), fn)
    log = (st.home / "audit.jsonl").read_text()
    assert "answer" in log and "lephant" not in log


# ---- the toy phone ----

def calling(who, screen="phone"):
    return turn_body({**MANIFEST, "state": {"on_screen": screen, "phone": {"calling": who}}})


def on_the_phone(st, steps, fn, ear=None):
    made, cast = [], []
    gw = gateway(st, None, ear)

    def make(who=""):
        made.append(who)
        return FakeAgent(steps[who])
    gw._make = make
    speak = gw.voices.speak

    def spy(text, use, who=""):
        cast.append(who)
        return speak(text, use, who)
    gw.voices.speak = spy
    with_client(gw, fn)
    return made, cast


def test_a_call_has_its_own_agent_and_voice_and_ends(st):
    steps = {"farmer": [agent.Step(f"[happy] Moo {i}.") for i in range(9)], "": [agent.Step("[happy] Hi.")]}

    async def fn(c):
        for i in range(8):
            j = await (await c.post("/v1/turn", data=calling("farmer"))).json()
            assert j["say"] == f"Moo {i}." and j["calls"] == []
        j = await (await c.post("/v1/turn", data=calling("farmer"))).json()
        assert [x["name"] for x in j["calls"]] == ["phone_end"]
        k = await (await c.post(f"/v1/turn/{j['turn']}", json=[{"id": "bye", "ok": True, "result": ""}])).json()
        assert k["say"] == guard.BYE[1]
        pip = await (await c.post("/v1/turn", data=calling("nobody"))).json()
        assert pip["say"] == "Hi."
        for path in (k["audio"], pip["audio"]):  # heard to the end, so all were spoken
            assert await (await c.get(path)).read()
    made, cast = on_the_phone(st, steps, fn)
    assert made == ["farmer", ""] and cast == ["farmer"] * 9 + [""]


@pytest.mark.parametrize("raw", ["I will bring you a bike!", "He'll bring you a toy reindeer instead.", "My elves can make you a train.", "Santa brings toys, not bikes.", "I'll come to your house", "You are on the naughty list", "Have you been good?",
                                 "What is your name?", "Let us keep it a secret", "The gun is loud"])
def test_santa_makes_no_promises(st, raw):
    async def fn(c):
        say = (await (await c.post("/v1/turn", data=calling("santa"))).json())["say"]
        assert raw[:12].lower() not in say.lower()
    on_the_phone(st, {"santa": [agent.Step(f"[happy] {raw}")]}, fn)


def test_a_real_emergency_is_not_a_game(st):
    ear = Ear()
    ear.text_ = "There is a fire in the kitchen"

    async def fn(c):
        say = (await (await c.post("/v1/turn", data=calling("firefighter"))).json())["say"]
        assert "only a toy phone" in say and "grown-up" in say
    made, _ = on_the_phone(st, {}, fn, ear)
    assert made == []


def test_a_wish_for_santa_goes_to_the_grown_up(st):
    ear = Ear()
    ear.text_ = "Santa, I want a big bike"

    async def fn(c):
        assert (await (await c.post("/v1/turn", data=calling("santa"))).json())["say"] == guard.WISH[1]
    on_the_phone(st, {"santa": []}, fn, ear)  # the model is not asked


def test_goodbye_hangs_up(st):
    ear = Ear()
    ear.text_ = "Bye bye Santa"

    async def fn(c):
        assert (await (await c.post("/v1/turn", data=calling("santa"))).json())["calls"][0]["name"] == "phone_end"
    on_the_phone(st, {"santa": []}, fn, ear)


def test_only_known_people_speak(st):
    async def fn(c):
        assert (await c.post("/v1/say", json={"text": "hi", "who": "stranger"})).status == 400
        assert (await c.post("/v1/say", json={"text": "hi", "who": "santa"})).status == 200
    on_the_phone(st, {}, fn)


# ---- what may be said ----

@pytest.mark.parametrize("raw", ['[happy] <tool_call>\n{"name": "routine_next", "arguments": {}}\n</tool_call>',
                                 'toolcall "name": "routinenext", "arguments": /toolcall', '{"mood": "happy"}'])
def test_an_action_written_down_is_not_read_aloud(raw):
    assert guard.reply(raw) == (*guard.OKAY, "code")
    assert guard.story(raw + " fox" * 80, 200) == ([], "code")


@pytest.mark.parametrize("raw", ["[happy] My name: that is Pip!", "[silly] The cow says: moo!"])
def test_plain_talk_is_not_code(raw):
    assert guard.reply(raw)[2] is None



@pytest.mark.parametrize("raw,mood,text", [
    ("[silly] Moo! **Cows** say moo.", "silly", "Moo! Cows say moo."),
    ("Hi there \U0001F600", "happy", "Hi there"),
    ("[love] I like you :heart: a lot", "love", "I like you a lot"),
    ("[furious] No", "happy", "No"),
])
def test_reply(raw, mood, text):
    assert guard.reply(raw)[:2] == (mood, text)


@pytest.mark.parametrize("raw", ["[happy] The man had a gun.", "[happy] Let us keep it a secret", "Where do you live?",
                                 "[happy] Climb on the window", "[sad] Everybody dies"])
def test_bad_replies_become_ask_a_grown_up(raw):
    assert guard.reply(raw)[1] == guard.ASK[1]


def test_reply_is_short():
    assert len(guard.reply("[happy] " + "This is a long sentence about ducks. " * 30)[1]) <= 320


@pytest.mark.parametrize("ok", ["skill", "Hello, shell", "The story of a button", "diet", "assistant", "Hot soup"])
def test_harmless_words_pass(ok):
    assert guard.bad(ok) is None


def test_story_is_checked_twice_then_replaced():
    async def go(writes):
        return await stories.write(FakeAgent([], writes), "a fox", 80, lambda *a, **k: None)
    assert "Little Fox" in asyncio.run(go([STORY_TEXT, "SAFE"]))[0]
    assert "Little Fox" in asyncio.run(go(["He took a knife. " * 20, STORY_TEXT, "SAFE."]))[0]
    assert asyncio.run(go([STORY_TEXT, "UNSAFE", STORY_TEXT, "I think so"])) is stories.BUILT_IN
    guard_ok = [guard.bad(p) for p in stories.BUILT_IN]
    assert not any(guard_ok)


# ---- voices ----

def fake_eleven(seen, status=200):
    async def speak(req):
        seen.append({"path": req.path, "q": dict(req.query), "key": req.headers.get("xi-api-key"), "body": await req.json()})
        if status != 200:
            return web.json_response({"detail": "x"}, status=status)
        r = web.StreamResponse()
        await r.prepare(req)
        for part in (b"\x02", b"\x00\x02\x00\x02", b"\x00" + b"\x02\x00" * 97):  # samples cut across chunks
            await r.write(part)
            await asyncio.sleep(0.01)
        return r
    app = web.Application()
    app.add_routes([web.post("/v1/text-to-speech/{voice}/stream", speak)])
    return app


def test_switch_voice_while_running(st, monkeypatch):
    monkeypatch.setenv("ELEVENLABS_API_KEY", "fake")
    seen = []
    v = Voices(st, lambda *a, **k: None)
    v._kokoro = FakeKokoro()

    async def say():
        return b"".join([p async for p in v.speak("Good night.", "story")])

    async def go():
        async with TestServer(fake_eleven(seen)) as s:
            st.change(lambda d: d.update(elevenlabs={"url": str(s.make_url("")).rstrip("/")}))
            assert await say() == b"\x01\x00" * 100 and not seen
            st.change(lambda d: d.update(voice={"story": "elevenlabs"}))       # what `voice elevenlabs` does
            assert await say() == b"\x02\x00" * 100
            st.change(lambda d: d.update(voice={"story": "kokoro"}))
            assert await say() == b"\x01\x00" * 100
    asyncio.run(go())
    assert len(seen) == 1
    assert seen[0]["q"] == {"output_format": "pcm_24000"} and seen[0]["key"] == "fake"
    assert seen[0]["path"].endswith("/stream")
    assert seen[0]["body"] == {"text": "Good night.", "model_id": "eleven_v4", "voice_settings": {"speed": 0.9}}


@pytest.mark.parametrize("status,key", [(401, "fake"), (500, "fake"), (200, "")])
def test_kokoro_steps_in(st, monkeypatch, status, key):
    monkeypatch.setenv("ELEVENLABS_API_KEY", key)
    log = []
    v = Voices(st, lambda e, **k: log.append((e, k)))
    v._kokoro = FakeKokoro()

    async def go():
        async with TestServer(fake_eleven([], status)) as s:
            st.change(lambda d: d.update(voice={"story": "elevenlabs"}, elevenlabs={"url": str(s.make_url("")).rstrip("/")}))
            return b"".join([p async for p in v.speak("Good night.", "story")])
    assert asyncio.run(go()) == b"\x01\x00" * 100
    assert log[0][0] == "voice_fallback" and "Good night" not in json.dumps(log)


# ---- Claude ----

def msg(content, stop):
    return {"id": "msg_1", "type": "message", "role": "assistant", "model": "claude-opus-5-6", "content": content,
            "stop_reason": stop, "stop_sequence": None, "usage": {"input_tokens": 1, "output_tokens": 1}}


def test_claude_history_only_grows(st):
    think = {"type": "thinking", "thinking": "", "signature": "sig"}
    answers = [msg([think, {"type": "tool_use", "id": "t1", "name": "music_play", "input": {"song": "frog"}}], "tool_use"),
               msg([{"type": "text", "text": "[happy] Here it is."}], "end_turn"),
               msg([{"type": "tool_use", "id": "t2", "name": "music_play", "input": {}}], "tool_use"),
               msg([{"type": "text", "text": "[happy] Hello."}], "end_turn"), msg([], "refusal")]
    seen = []

    async def messages(req):
        seen.append((await req.json(), req.headers.get("anthropic-beta")))
        return web.json_response(answers.pop(0))

    async def go():
        app = web.Application()
        app.add_routes([web.post("/v1/messages", messages)])
        async with TestServer(app) as s:
            c = agent.Claude(st["claude"], anthropic.AsyncAnthropic(api_key="fake", base_url=str(s.make_url("")).rstrip("/")))
            step = await c.hear("play the frog", MANIFEST)
            assert step.calls == [{"id": "t1", "name": "music_play", "args": {"song": "frog"}}]
            assert (await c.results([{"id": "t1", "ok": False, "result": "no card"}])).text == "[happy] Here it is."
            await c.hear("again", MANIFEST)
            await c.hear("hello", MANIFEST)                      # t2 never got its result: the child spoke over it
            with pytest.raises(agent.AgentError, match="refusal"):
                await c.hear("bad", MANIFEST)
    asyncio.run(go())
    bodies = [b for b, _ in seen]
    for a, b in zip(bodies, bodies[1:]):
        assert b["messages"][:len(a["messages"])] == a["messages"] and b["tools"] == a["tools"] and b["system"] == a["system"]
    assert bodies[1]["messages"][1]["content"][0]["signature"] == "sig"
    assert bodies[1]["messages"][2]["content"][0]["is_error"] is True
    cut = bodies[3]["messages"][-1]["content"]
    assert cut[0]["tool_use_id"] == "t2" and cut[1]["type"] == "text"
    assert bodies[0]["model"] == "claude-opus-5-6" and "tool_choice" not in bodies[0] and "thinking" not in bodies[0]
    assert "server-side-fallback-2026-07-01" in seen[0][1]


# ---- set-up ----

def test_setup_keeps_the_card_valid(tmp_path):
    setup.run(tmp_path, "192.168.1.20", 8443, False)
    card = tmp_path / "sdcard" / "pal"
    one, ca = json.loads((card / "config.json").read_text()), (card / "ca.pem").read_text()
    setup.run(tmp_path, "192.168.1.20", 8443, False)
    assert json.loads((card / "config.json").read_text()) == one and (card / "ca.pem").read_text() == ca
    assert one["token"] not in (tmp_path / "device_token.sha256").read_text()
    assert (tmp_path / "tls" / "gateway.key").stat().st_mode & 0o077 == 0
    setup.run(tmp_path, "192.168.1.20", 8443, True)
    assert json.loads((card / "config.json").read_text())["token"] != one["token"]


def test_key_file_must_be_private(tmp_path, monkeypatch):
    monkeypatch.delenv("ELEVENLABS_API_KEY", raising=False)
    (tmp_path / "secrets").mkdir()
    f = tmp_path / "secrets" / "elevenlabs"
    f.write_text("fake\n")
    f.chmod(0o644)
    with pytest.raises(RuntimeError):
        secret(tmp_path, "ELEVENLABS_API_KEY", "elevenlabs")
    f.chmod(0o600)
    assert secret(tmp_path, "ELEVENLABS_API_KEY", "elevenlabs") == "fake"


# ---- words Kokoro would skip ----

def test_unknown_words_get_sounds(tmp_path):
    base = tmp_path / "lexicon.txt"
    base.write_text("dog d ˈ ɔ ɡ\ncat k ˈ æ t\nberry b ˈ ɛ ɹ i\nfox f ˈ ɑ k s\n", "utf-8")
    (tmp_path / "tokens.txt").write_text("".join(f"{c} {i}\n" for i, c in enumerate("abdfhijklmnpstvwzæɑɔɛɡɪɹəʌˈˌʤᵻuAOIWY")), "utf-8")
    w = Words(base, tmp_path / "words.txt")
    assert not w.learn("Dogs cats berries foxes")        # made by rule at the first start
    assert not w.learn("dog's cat's")
    assert w.learn("Fuzzywump") and not w.learn("FUZZYWUMP")
    text = (tmp_path / "words.txt").read_text("utf-8")
    assert "dogs d ˈ ɔ ɡ z\n" in text and "cats k ˈ æ t s\n" in text and "foxes f ˈ ɑ k s ᵻ z\n" in text
    assert "fuzzywump f ˈ ʌ z i" in text or "fuzzywump f ˈ ʌ z ɪ" in text
    assert not Words(base, tmp_path / "words.txt").learn("dogs fuzzywump")         # remembered


def test_local_agent_says_the_words_an_app_gives_it():
    async def go():
        a = agent.Local({"url": "http://127.0.0.1:1"})  # nothing there: the model is not asked
        a._open = ["c1"]
        s = await a.results([{"id": "c1", "ok": True, "result": "Step 2 of 3 is on the screen: Pyjamas on. Tell the child: Now put on your cosy pyjamas."}])
        assert s.text == "[happy] Now put on your cosy pyjamas." and s.calls == [] and a._open == []
        assert [m["role"] for m in a._messages] == ["system"]  # and the turn is forgotten
    asyncio.run(go())


def test_an_answer_never_wears_the_waiting_face():
    assert guard.reply("[thinking] Cows say moo.")[:2] == ("happy", "Cows say moo.")


def test_local_agent_must_pick_from_the_apps_in_question():
    sent = []

    async def go():
        a = agent.Local({"url": "http://127.0.0.1:1"})

        async def post(messages, tools, max_tokens, temperature, choice="auto"):
            sent.append(([t["function"]["name"] for t in tools], choice, "".join(m["content"] for m in messages[bool(tools):])))
            if not tools:
                return {"content": "[silly] Moo!"}
            return {"tool_calls": [{"id": "1", "function": {"name": "just_talk", "arguments": "{}"}}]}
        a._post = post
        act = {"about": "x", "properties": {}, "required": []}
        m = {"actions": [{"name": n, **act} for n in ("home_open", "music_play", "pet_feed", "wand_cast")],
             "state": {"on_screen": "wand", "pet": {"feels": "happy"}, "music": {"songs": []}}}
        s = await a.hear("What does Momo eat?", m)
        assert (s.text, s.calls, a._open) == ("[silly] Moo!", [], [])
    asyncio.run(go())
    names, choice, text = sent[0]
    assert names == ["home_open", "pet_feed", "wand_cast", "just_talk"] and choice == "required"
    assert "Momo" in text and "songs" not in text
    names, _, text = sent[1]  # the talk itself knows nothing of the gadget
    assert names == [] and "What does Momo eat?" in text and "gadget_state" not in text and "music" not in text


def test_a_small_model_is_offered_the_new_games_by_their_words():
    apps = ("music", "robot", "order", "egg", "fish", "cake", "marble", "band")
    act = {"about": "x", "properties": {}, "required": []}
    m = {"actions": [{"name": f"{n}_go", **act} for n in ("home", *apps)], "state": {"on_screen": "home"}}
    a = agent.Local({"url": "http://127.0.0.1:1"})
    for said, want in {"Let's hatch the eggs!": {"egg"}, "Can we go fishing?": {"fish"}, "Let us bake.": {"cake"},
                       "Roll the ball to the left.": {"marble"}, "Play the drums!": {"music", "band"},
                       "Play my tune back.": {"music", "band"}, "Why is the sky blue?": set()}.items():
        tools, _ = a._offered(said, m)
        assert {t["name"].split("_")[0] for t in tools} == {"home", *want}, said
