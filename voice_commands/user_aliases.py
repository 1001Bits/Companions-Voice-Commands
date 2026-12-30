"""User-defined pronunciation overrides, loaded at runtime and merged on top of
the built-in companions.py / commands.py alias tables.

The built-in tables are baked into the frozen exe and can't be edited by testers.
This module persists *extra* aliases a user records with the pronunciation trainer
(``voice_listener.exe --configure-pronunciation``) into a plain JSON file that
sits next to the exe, and merges them in when the listener starts.

File format (``user_aliases.json``)::

    {
      "companions": { "Curie": ["three", "really"] },
      "commands":   { "GoHome": ["go away"] }
    }

Keys must match existing companion / command names exactly — the plugin only
knows how to act on names it already maps to a FormID, so the trainer only ever
offers existing entries to extend.
"""

from __future__ import annotations

import json
import sys
from pathlib import Path

FILENAME = "user_aliases.json"


def aliases_path() -> Path:
    """Where user_aliases.json lives — next to the exe (frozen) or this script."""
    if getattr(sys, "frozen", False):
        return Path(sys.executable).parent / FILENAME
    return Path(__file__).resolve().parent / FILENAME


def load() -> dict[str, dict[str, list[str]]]:
    """Return {"companions": {...}, "commands": {...}}; empty if no/invalid file."""
    path = aliases_path()
    empty = {"companions": {}, "commands": {}}
    if not path.exists():
        return empty
    try:
        data = json.loads(path.read_text(encoding="utf-8-sig"))   # tolerate a BOM (Notepad)
    except Exception:
        return empty
    out = dict(empty)
    for cat in ("companions", "commands"):
        section = data.get(cat, {})
        if isinstance(section, dict):
            out[cat] = {
                str(k): [str(p) for p in v if str(p).strip()]
                for k, v in section.items()
                if isinstance(v, list)
            }
    return out


def save(data: dict[str, dict[str, list[str]]]) -> None:
    aliases_path().write_text(
        json.dumps(data, indent=2, ensure_ascii=False), encoding="utf-8"
    )


def add(category: str, name: str, phrases: list[str]) -> int:
    """Add ``phrases`` to ``name`` under "companions" or "commands".

    De-duplicates case-insensitively against what's already stored. Returns the
    number of genuinely new phrases written.
    """
    if category not in ("companions", "commands"):
        raise ValueError(f"bad category {category!r}")
    data = load()
    existing = data[category].get(name, [])
    have = {p.lower() for p in existing}
    added = 0
    for p in phrases:
        p = p.strip()
        if p and p.lower() not in have:
            existing.append(p)
            have.add(p.lower())
            added += 1
    if added:
        data[category][name] = existing
        save(data)
    return added


def merge_into(
    companions: dict[str, list[str]],
    commands: dict[str, list[str]],
) -> tuple[dict[str, list[str]], dict[str, list[str]]]:
    """Return copies of the two tables with user aliases appended.

    Originals are not mutated. Unknown names (not in the built-in table) are
    ignored for companions/commands alike, since the plugin can't act on them.
    """
    data = load()
    merged_comp = {k: list(v) for k, v in companions.items()}
    merged_cmd = {k: list(v) for k, v in commands.items()}
    for name, phrases in data["companions"].items():
        if name in merged_comp:
            merged_comp[name].extend(phrases)
    for name, phrases in data["commands"].items():
        if name in merged_cmd:
            merged_cmd[name].extend(phrases)
    return merged_comp, merged_cmd


def count() -> int:
    """Total number of user-added phrases across both categories."""
    data = load()
    return sum(len(v) for v in data["companions"].values()) + sum(
        len(v) for v in data["commands"].values()
    )
