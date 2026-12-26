"""Words Kokoro does not know, which it would silently leave out of a sentence.

Its word list has "dog" but not "dogs" or "the bear's". Plurals and
possessives are made by rule from the words it has; any other word, such as
a made-up name in a story, gets its sounds from espeak-ng.
"""
import re
from pathlib import Path

_IPA = [("a^ɪ^ə", "Iə"), ("a^ʊ^ə", "Wə"), ("a^ɪ", "I"), ("aɪ", "I"), ("a^ʊ", "W"), ("aʊ", "W"), ("d^ʒ", "ʤ"), ("dʒ", "ʤ"),
        ("e^ɪ", "A"), ("eɪ", "A"), ("o^ʊ", "O"), ("oʊ", "O"), ("ɔ^ɪ", "Y"), ("ɔɪ", "Y"), ("t^ʃ", "ʧ"), ("tʃ", "ʧ"), ("ə^l", "ᵊl"),
        ("ɚ", "əɹ"), ("ɝ", "ɜɹ"), ("ɜː", "ɜɹ"), ("ɐ", "ə"), ("e", "A"), ("r", "ɹ"), ("x", "k"), ("ɬ", "l"), ("ʔ", "t"), ("g", "ɡ"), ("o", "ɔ"),
        ("ː", ""), ("^", ""), ("̩", ""), ("ʲ", "")]
WORD = re.compile(r"[A-Za-z]+(?:'[A-Za-z]+)*")


def _add_s(ph: list[str]) -> list[str]:
    if ph[-1] in "szʃʒʧʤ":
        return [*ph, "ᵻ", "z"]
    return [*ph, "s" if ph[-1] in "ptkfθ" else "z"]


def _stems(w: str):
    if w.endswith("'s"):
        yield w[:-2]
    elif w.endswith("ies") and len(w) > 4:
        yield w[:-3] + "y"
    elif w.endswith("es") and len(w) > 4:
        yield w[:-1]
        yield w[:-2]
    elif w.endswith("s") and len(w) > 3 and not w.endswith("ss"):
        yield w[:-1]


class Words:
    def __init__(self, base: Path, extra: Path):
        self._extra = extra
        self._tokens = {line.rsplit(" ", 1)[0] for line in (base.parent / "tokens.txt").read_text("utf-8").splitlines()}
        self._known: dict[str, list[str]] = {}
        for f in (base, extra):
            if f.exists():
                for line in f.read_text("utf-8").splitlines():
                    w, *ph = line.split()
                    self._known.setdefault(w.lower(), ph)
        if not extra.exists():
            extra.parent.mkdir(parents=True, exist_ok=True)
            more = {}
            for w, ph in self._known.items():
                if w.isalpha() and 2 < len(w) < 12 and not w.endswith("s"):
                    plural = w[:-1] + "ies" if w[-1] == "y" and w[-2] not in "aeiou" else w + "es" if w.endswith(("x", "z", "ch", "sh")) else w + "s"
                    for new in (plural, w + "'s"):
                        if new not in self._known:
                            more[new] = _add_s(ph)
            self._save(more)
        self._espeak = None

    def _save(self, words: dict):
        self._known.update(words)
        with open(self._extra, "a", encoding="utf-8") as f:
            f.writelines(f"{w} {' '.join(ph)}\n" for w, ph in words.items())

    def _sound_out(self, w: str) -> list[str]:
        if self._espeak is None:
            import espeakng_loader
            from phonemizer.backend import EspeakBackend
            from phonemizer.backend.espeak.wrapper import EspeakWrapper
            EspeakWrapper.set_library(espeakng_loader.get_library_path())
            EspeakWrapper.set_data_path(espeakng_loader.get_data_path())
            self._espeak = EspeakBackend("en-us", with_stress=True, tie="^")
        ipa = self._espeak.phonemize([w], strip=True)[0]
        for a, b in _IPA:
            ipa = ipa.replace(a, b)
        return [c for c in ipa if c in self._tokens]

    def learn(self, text: str) -> bool:
        """Make every word of a text known. True when some were not."""
        new = {}
        for w in {m.lower() for m in WORD.findall(text)}:
            if w in self._known or w in new:
                continue
            stem = next((s for s in _stems(w) if s in self._known), None)
            ph = _add_s(self._known[stem]) if stem else self._sound_out(w)
            if ph:
                new[w] = ph
        if new:
            self._save(new)
        return bool(new)
