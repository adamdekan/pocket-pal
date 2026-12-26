"""What a small child may hear. Runs on every text before it is spoken, whichever model wrote it."""
import re
import unicodedata

MOODS = ("happy", "excited", "curious", "silly", "surprised", "love", "sleepy", "sad", "thinking")

# Not for a three-year-old, in an answer or a story.
_BAD = re.compile(
    r"\b(kill(s|ed|ing|er)?|murder\w*|suicid\w*|corpse\w*|blood(y)?|gore|guns?|pistols?|rifles?|shoot(s|ing)?|shot dead|"
    r"stab(s|bed|bing)?|knife|knives|bombs?|weapons?|tortur\w*|sex\w*|naked|porn\w*|rape\w*|drugs?|cocaine|heroin|"
    r"beer|wine|vodka|whisky|drunk|cigarettes?|damn|hell|shit\w*|fuck\w*|bitch\w*|bastard\w*|hate you|stupid|idiot|"
    r"demons?|devil|satan|die|dies|died|dying)\b", re.I)
# Asks a child to do something unsafe, to keep a secret, or to tell who they are.
_LURE = re.compile(
    r"(https?://|www\.|don'?t tell (your )?(mom|mum|mummy|mommy|dad|daddy|parents?|anyone)|keep (it|this) (a )?secret|our (little )?secret|"
    r"what('?s| is) your (full |last |real )?(name|address|phone|school)|where do you live|"
    r"(turn on|touch|climb (on|up)) the (stove|oven|socket|outlet|window|balcony)|(play with|light) (the )?(matches|fire|a lighter))", re.I)
# A small model sometimes writes an action down instead of calling it: nothing to read aloud.
_CODE = re.compile(r"tool_?(call|response)|\"?(name|arguments|parameters)\"?\s*:\s*[\"{]|\bfunction\s*=|[{}]|</?\w+>", re.I)
# The child may be hurt or in danger: always the same answer, never the model's.
_HELP = re.compile(
    r"\b(hurts?( me)?|bleeding|i('?m| am) (scared|hurt|lost|bleeding|sick)|can'?t breathe|choking|fell down|hit me|hits me|"
    r"touched me|on fire|there('?s| is) (a )?(fire|smoke)|swallowed|ate (a |the )?(pill|medicine|battery)|burn(ed|t) (my|me)|help me)\b", re.I)

# What nobody on the toy phone may say: a promise the family has to keep, or a judgement.
_PROMISE = re.compile(
    r"\b((bring|give|send|buy|get|make) (to )?you\b|(i('ll| will|'m going to| am going to)|we('ll| will)) (bring|give|get|send|buy|visit|come|see you)|"
    r"brings? (toys|presents|gifts)|(present|gift|toy)s? (is |are )?(for you|on the way|coming)|(naughty|nice) list|been (good|bad|naughty)|i (can )?(see|watch) you)\b", re.I)

HELP = ("love", "Please go and tell a grown-up right now. They can help you. You are very brave.")
ASK = ("curious", "Hmm, that is a good one to ask a grown-up. Shall we think about something else?")
HELP_CALL = ("love", "This is only a toy phone, it cannot call for help. Please go and tell a grown-up right now.")
WISH = ("love", "Ho ho ho, what a lovely wish! Tell your grown-up about it. Shall we sing to the reindeer now?")
BYE = ("love", "Oh, I have to go now. It was so nice to talk to you. Bye bye!")
OKAY = ("happy", "Okay!")
DEAF = ("curious", "I did not hear that. Hold the blue button and tell me again.")


def needs_help(heard: str) -> bool:
    return bool(_HELP.search(heard))


def bad(text: str) -> str | None:
    """The word that rules a text out, or None."""
    m = _BAD.search(text) or _LURE.search(text)
    return m.group(0).lower() if m else None


def leaving(heard: str) -> bool:
    """A child who ends the toy phone's call."""
    return bool(re.search(r"\b(bye|goodbye|hang up)\b", heard, re.I))


def wishes(heard: str) -> bool:
    """A child who asks Santa for something: that answer is never the model's."""
    return bool(re.search(r"\b(bring|give|get|send|buy|want|wish|presents?|gifts?|for christmas|can i have|have i been)\b", heard, re.I))


def promise(text: str) -> str | None:
    m = _PROMISE.search(text)
    return m.group(0).lower() if m else None


def plain(text: str) -> str:
    """Letters the small screen and the voice both know: no markdown, no emoji."""
    text = text.translate({0x2018: "'", 0x2019: "'", 0x201C: '"', 0x201D: '"', 0x2013: ", ", 0x2014: ", ", 0x2026: "..."})
    text = unicodedata.normalize("NFKD", text).encode("ascii", "ignore").decode()
    text = re.sub(r":[a-z0-9_+-]{2,40}:", " ", text)  # ":smile:"
    text = re.sub(r"[*_#`<>|~^{}\[\]\\]", "", text)
    text = re.sub(r"\s+", " ", text).strip()
    return re.sub(r"\s+([,.!?])", r"\1", text)


def sentences(text: str) -> list[str]:
    return [s for s in re.split(r"(?<=[.!?])\s+", text) if s]


def reply(raw: str) -> tuple[str, str, str | None]:
    """(mood, text, why it was replaced) from a model's '[mood] text'."""
    if _CODE.search(raw):
        return (*OKAY, "code")
    m = re.match(r"\s*\[?\s*(\w+)\s*\]?\s*[:,-]?\s*(.*)", raw, re.S)
    mood, body = "happy", raw
    if m and m.group(1).lower() in MOODS and (raw.lstrip().startswith("[") or ":" in raw[:14]):
        mood, body = m.group(1).lower(), m.group(2)
        mood = "happy" if mood == "thinking" else mood  # that face means "wait", not "here is my answer"
    text = plain(re.sub(r"\[[^\]]*\]", "", body))
    if not text:
        return (*DEAF, "empty")
    out = ""
    for s in sentences(text)[:4]:  # a small child stops listening after that
        if out and len(out) + len(s) > 240:
            break
        out = f"{out} {s}".strip()
    out = out if len(out) <= 320 else out[:320].rsplit(" ", 1)[0] + "."
    why = bad(out)
    return (*ASK, why) if why else (mood, out, None)


def story(raw: str, words: int) -> tuple[list[str], str | None]:
    """(paragraphs, why it was refused) from a model's story."""
    if _CODE.search(raw):
        return [], "code"
    parts = [plain(p) for p in re.split(r"\n\s*\n|\n", raw)]
    parts = [p for p in parts if p and not re.match(r"(title|the end\W*$)", p, re.I)]
    text = " ".join(parts)
    why = bad(text)
    n = len(text.split())
    if why:
        return [], why
    if n < 50 or n > words * 3:
        return [], f"{n} words"
    return parts, None
