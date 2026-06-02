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
"""

import re
import time
from typing import Iterator

REGEX_PREFIX = "re:"


class CompanionMatcher:
    def __init__(self,
                 companions: dict[str, list[str]],
                 commands: dict[str, list[str]] | None = None,
                 cooldown: float = 3.0):
        self.cooldown = cooldown
        self._last_fire: dict[str, float] = {}
        # Compiled patterns and the kind ("CALL" or "CMD") per key. Commands
        # come first so they take priority when both could match.
        self._patterns: list[tuple[str, str, re.Pattern[str]]] = []
        for kind, table in (("CMD", commands or {}), ("CALL", companions)):
            for name, aliases in table.items():
                parts: list[str] = []
                for a in aliases:
                    if a.startswith(REGEX_PREFIX):
                        parts.append(a[len(REGEX_PREFIX):])
                    else:
                        parts.append(re.escape(a))
                alternation = "|".join(parts)
                pattern = re.compile(rf"\b(?:{alternation})\b", re.IGNORECASE)
                self._patterns.append((kind, name, pattern))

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
        # First pass: detect any CMD match (without yielding yet, so cooldowns
        # apply uniformly across passes).
        any_cmd = False
        for kind, _name, pattern in self._patterns:
            if kind == "CMD" and pattern.search(transcript):
                any_cmd = True
                break

        for kind, name, pattern in self._patterns:
            if not pattern.search(transcript):
                continue
            if any_cmd and kind == "CALL":
                continue  # suppress companion-name flip when a command is present
            key = f"{kind}:{name}"
            if now - self._last_fire.get(key, 0.0) < self.cooldown:
                continue
            self._last_fire[key] = now
            yield (kind, name)
