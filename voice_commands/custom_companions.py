"""User-defined custom companions — add companion mods to the voice system
WITHOUT rebuilding. Drop a ``custom_companions.json`` next to voice_listener.exe:

    [
      {
        "name":    "Nova",
        "plugin":  "MyCompanionMod.esp",
        "refID":   "0x001234",
        "aliases": ["nova", "no va", "nove"]
      }
    ]

Fields per entry:
  name    - canonical companion name (what gets sent to the plugin / shown in logs)
  plugin  - the .esp/.esm the companion's PLACED reference lives in
  refID   - that placed reference's local (24-bit) FormID, hex ("0x12AB") or decimal
            (get it from FO4Edit: the companion's ACHR record, last 6 hex digits)
  aliases - spoken forms the recognizer should accept (what Vosk hears you say)

The listener registers the name + aliases for RECOGNITION, and hands the plugin
the plugin+refID over IPC when that companion is called, so the plugin resolves
it via LookupForm(refID, plugin) exactly like a built-in companion — no rebuild.

This is the one thing user_aliases.json can't do: add a BRAND-NEW name. (Aliases
only extend names the plugin already knows; custom companions carry their own
FormID so the plugin can resolve a name it's never heard of.)
"""

from __future__ import annotations

import json
import sys
from pathlib import Path

FILENAME = "custom_companions.json"


def path() -> Path:
    """Where custom_companions.json lives — next to the exe (frozen) or this script."""
    if getattr(sys, "frozen", False):
        return Path(sys.executable).parent / FILENAME
    return Path(__file__).resolve().parent / FILENAME


def load() -> list[dict]:
    """Return the validated list of entries (empty if no/invalid file)."""
    p = path()
    if not p.exists():
        return []
    try:
        # utf-8-sig tolerates a leading BOM — Notepad's "UTF-8" save adds one, and a
        # BOM makes plain json.loads throw → the file would silently load as empty.
        data = json.loads(p.read_text(encoding="utf-8-sig"))
    except Exception:
        return []
    out: list[dict] = []
    if not isinstance(data, list):
        return []
    for e in data:
        if not isinstance(e, dict):
            continue
        name = str(e.get("name", "")).strip()
        plugin = str(e.get("plugin", "")).strip()
        refid = str(e.get("refID", e.get("refid", ""))).strip()
        if not (name and plugin and refid):
            continue
        aliases = e.get("aliases", [])
        if not isinstance(aliases, list):
            aliases = []
        aliases = [str(a).strip() for a in aliases if str(a).strip()]
        out.append({"name": name, "plugin": plugin, "refID": refid, "aliases": aliases})
    return out


def merge_into(companions: dict[str, list[str]]) -> dict[str, tuple[str, str]]:
    """Register custom companions into ``companions`` for recognition (NEW names
    are added, not just extended). Returns {name: (plugin, refID)} for the sender
    to attach to a call so the plugin can resolve it.
    """
    registry: dict[str, tuple[str, str]] = {}
    for e in load():
        name = e["name"]
        forms = [name.lower()] + e["aliases"]
        bucket = companions.setdefault(name, [])
        for f in forms:
            if f not in bucket:
                bucket.append(f)
        registry[name] = (e["plugin"], e["refID"])
    return registry


def count() -> int:
    return len(load())
