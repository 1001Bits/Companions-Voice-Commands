"""Map a Vosk transcript to companion names or commands, with per-key cooldown.

Aliases are normally literal phrases. An alias starting with ``re:`` is treated
as a regex fragment instead — useful for names with many phonetic variants
(e.g. Vosk transcribes "Codsworth" as god/god's + a different word every time).
All aliases for a name are joined with ``|`` inside ``\\b(?:...)\\b``, so word
boundaries always apply at the start and end of the match.

Two kinds of matches:
  - companion name (e.g. "Dogmeat") → IPC kind "CALL"
  - command (e.g. "TakeJunk")       → IPC kind "CMD"

We compile both into the same matcher but tag each pattern with its kind so
the listener picks the right wire prefix. Commands are checked FIRST every
tick — a transcript like "take my junk" must not also fire the "Cait" alias
"kate" by accident, even though regex literally wouldn't, because some
commands include sound-alike fragments.

STRICT SINGLE-WORD MATCHING
---------------------------
Aliases are matched with ``search()``, so a hit anywhere in the transcript
counts. That is right for a distinctive multi-word phrase, but wrong for a
one-word alias that is also ordinary English: many companion aliases are
everyday words ("get" → Cait, "make" → MacCready, "look" → Luke), so any
sentence containing that word anywhere used to fire a real command. The
microphone is open continuously and picks up game audio and room noise, not
just deliberate speech, so those fired on their own.

So single-word literal aliases are now STRICT: they only count when the whole
transcript is at most ``strict_max_words`` words, i.e. when the alias is
essentially the entire utterance. Saying just "Cait" still works; "I need to
get going" no longer summons her. Multi-word literals and ``re:`` regexes are
unchanged — they carry enough context to be safe anywhere in the transcript.
"""

import re
import time
from typing import Iterator

REGEX_PREFIX = "re:"

# A single-word alias only counts when the transcript is no longer than this.
# 3 leaves room for a natural lead-in ("hey Cait", "okay Piper now") while still
# excluding the alias turning up mid-sentence.
STRICT_MAX_WORDS = 3

_WORD_RE = re.compile(r"[a-z0-9']+")


def _word_count(text: str) -> int:
    return len(_WORD_RE.findall(text.lower()))


class CompanionMatcher:
    def __init__(self,
                 companions: dict[str, list[str]],
                 commands: dict[str, list[str]] | None = None,
                 cooldown: float = 3.0,
                 strict_max_words: int = STRICT_MAX_WORDS):
        self.cooldown = cooldown
        self.strict_max_words = strict_max_words
        self._last_fire: dict[str, float] = {}
        # Per key: the kind ("CALL"/"CMD"), plus up to two compiled patterns —
        # `loose` (multi-word literals and regexes, matched anywhere) and
        # `strict` (single-word literals, matched only in a short transcript).
        # Commands come first so they take priority when both could match.
        self._patterns: list[tuple[str, str, re.Pattern[str] | None, re.Pattern[str] | None]] = []
        for kind, table in (("CMD", commands or {}), ("CALL", companions)):
            for name, aliases in table.items():
                loose_parts: list[str] = []
                strict_parts: list[str] = []
                for a in aliases:
                    if a.startswith(REGEX_PREFIX):
                        loose_parts.append(a[len(REGEX_PREFIX):])
                    elif len(a.split()) == 1:
                        strict_parts.append(re.escape(a))
                    else:
                        loose_parts.append(re.escape(a))

                def _compile(parts: list[str]) -> re.Pattern[str] | None:
                    if not parts:
                        return None
                    return re.compile(rf"\b(?:{'|'.join(parts)})\b", re.IGNORECASE)

                self._patterns.append((kind, name, _compile(loose_parts), _compile(strict_parts)))

    def _hit(self, loose: re.Pattern[str] | None, strict: re.Pattern[str] | None,
             transcript: str, n_words: int) -> bool:
        """True if this key matches, honouring the strict rule for single words."""
        if loose is not None and loose.search(transcript):
            return True
        if strict is not None and n_words <= self.strict_max_words and strict.search(transcript):
            return True
        return False

    def matches(self, transcript: str) -> Iterator[tuple[str, str]]:
        """Yield (kind, name) for each match; kind is "CALL" or "CMD".

        Commands take priority and SUPPRESS companion-name CALLs in the same
        transcript. Rationale: "go there" can transcribe as "go three" via
        Vosk, and 'three' is one of Curie's aliases (her name has many
        phonetic neighbours we have to cover). Without this rule the CALL
        would flip g_lastCommandedFid to Curie behind the user's back. With
        it, a transcript that contains any command is treated as ONLY a
        command on the previously-named companion. To switch companions
        the player must say JUST the new companion's name (no command
        words on the same transcript).
        """
        now = time.monotonic()
        n_words = _word_count(transcript)

        # First pass: detect any CMD match (without yielding yet, so cooldowns
        # apply uniformly across passes).
        any_cmd = False
        for kind, _name, loose, strict in self._patterns:
            if kind == "CMD" and self._hit(loose, strict, transcript, n_words):
                any_cmd = True
                break

        for kind, name, loose, strict in self._patterns:
            if not self._hit(loose, strict, transcript, n_words):
                continue
            if any_cmd and kind == "CALL":
                continue  # suppress companion-name flip when a command is present
            key = f"{kind}:{name}"
            if now - self._last_fire.get(key, 0.0) < self.cooldown:
                continue
            self._last_fire[key] = now
            yield (kind, name)
