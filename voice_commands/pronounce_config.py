"""Interactive pronunciation trainer.

Run via ``voice_listener.exe --configure-pronunciation`` (the bundled
"Add Pronunciations.bat" double-clicks this). Lets a user pick a companion name
or a command, say it into the mic a few times, and saves whatever the speech
engine actually hears as extra accepted phrases in user_aliases.json. The
listener merges that file on top of the built-in alias tables at startup, so the
new phrases work on the next game launch.

Why this exists: the bundled aliases are guesses tuned to a few testers. Accents
and mics vary wildly, and the Vosk model often can't reproduce a name's real
spelling (e.g. "Curie"), so the only reliable aliases are the ones measured on
the user's own voice. This tool measures them.
"""

from __future__ import annotations

import sys
from pathlib import Path

from commands import COMMANDS
from companions import COMPANIONS

# Short, human descriptions for the command keys (which are internal CamelCase).
_CMD_HINTS = {
    "TakeJunk": "take items from the player",
    "GiveAll": "give the player their items",
    "Wait": "stop and wait here",
    "Follow": "follow me / join up",
    "MoveAside": "step out of the way",
    "Heal": "heal the player",
    "HackTerminal": "use the nearest terminal",
    "OpenDoor": "open the nearest door",
    "GoThere": "go where I'm pointing",
    "LetsTalk": "open the dialogue menu",
    "Trade": "open the trade menu",
    "GoHome": "dismiss / go home",
}

SAMPLE_RATE = 16000
BLOCK_SIZE = 4000


def _here() -> Path:
    if getattr(sys, "frozen", False):
        return Path(sys.executable).parent
    return Path(__file__).resolve().parent


def _configured_device() -> tuple[int | None, str]:
    """Use the same mic the game is configured to use, so captures match
    in-game recognition. Falls back to auto-pick."""
    import re

    import mic_config
    import mic_picker

    name = None
    idx = None
    try:
        tp = mic_config._toml_path()
        cmd = mic_config._current_command(tp) if tp else ""
        m = re.search(r'--device-name\s+"([^"]+)"', cmd)
        if m:
            name = m.group(1)
        m2 = re.search(r"--device\s+(\d+)", cmd)
        if m2:
            idx = int(m2.group(1))
    except Exception:
        pass
    try:
        return mic_picker.pick(explicit_index=idx, device_name=name)
    except Exception:
        return None, "default"


def _capture(model, device: int | None, target: int = 5,
             max_seconds: float = 15.0) -> list[str]:
    """Record from the mic until ``target`` non-empty transcripts are heard or
    ``max_seconds`` elapses. Returns the list of raw transcripts (with repeats)."""
    import json
    import queue
    import time

    import sounddevice as sd
    import vosk

    rec = vosk.KaldiRecognizer(model, SAMPLE_RATE)
    audio_q: queue.Queue[bytes] = queue.Queue()

    def cb(indata, frames, time_info, status):
        audio_q.put(bytes(indata))

    kwargs = dict(samplerate=SAMPLE_RATE, blocksize=BLOCK_SIZE,
                  dtype="int16", channels=1, callback=cb)
    if device is not None:
        kwargs["device"] = device

    heard: list[str] = []
    deadline = time.monotonic() + max_seconds
    try:
        with sd.RawInputStream(**kwargs):
            while time.monotonic() < deadline and len(heard) < target:
                try:
                    data = audio_q.get(timeout=0.3)
                except queue.Empty:
                    continue
                if rec.AcceptWaveform(data):
                    txt = json.loads(rec.Result()).get("text", "").strip()
                    if txt:
                        heard.append(txt)
                        print(f"      heard: '{txt}'")
            txt = json.loads(rec.FinalResult()).get("text", "").strip()
            if txt:
                heard.append(txt)
                print(f"      heard: '{txt}'")
    except Exception as e:
        print(f"    (capture error: {e})")
    return heard


def _pick_entry(category: str) -> tuple[str, str] | None:
    """Show the companion/command list and return (display_name, key), or None
    to go back."""
    if category == "companions":
        entries = [(name, name) for name in COMPANIONS]
    else:
        entries = [
            (f"{_CMD_HINTS.get(key, key)}", key) for key in COMMANDS
        ]

    print()
    # Two-column layout to keep the (long) companion list compact.
    for i, (label, _key) in enumerate(entries, start=1):
        col = f"{i:>3}. {label}"
        if i % 2 == 0:
            print(col)
        else:
            print(f"{col:<38}", end="")
    if len(entries) % 2 == 1:
        print()

    while True:
        choice = input("\nPick a number (or 'b' to go back): ").strip().lower()
        if choice in ("b", "back", "q", "quit"):
            return None
        if choice.isdigit() and 1 <= int(choice) <= len(entries):
            label, key = entries[int(choice) - 1]
            return label, key
        print("  Enter a number from the list, or 'b' to go back.")


def _train_one(model, device: int | None, category: str,
               display: str, key: str) -> None:
    spoken = display if category == "companions" else f'the "{display}" command'
    print(f"\n--- Teaching: {display}  ({key}) ---")
    print(f"When recording starts, say {spoken!r} clearly a few times,")
    print("pausing briefly between each. We'll collect up to 5 samples.")
    input("Press Enter to start recording... ")
    print("  [recording] speak now...")
    heard = _capture(model, device)

    # Dedupe case-insensitively, preserve order.
    seen: set[str] = set()
    phrases: list[str] = []
    for t in heard:
        tl = t.lower()
        if tl and tl not in seen:
            seen.add(tl)
            phrases.append(t)

    if not phrases:
        print("\n  Didn't catch anything. Check your mic (try 'Choose Microphone.bat')")
        print("  and try again — speak a bit louder and leave gaps between words.")
        return

    while True:
        print("\n  Captured phrases:")
        for i, p in enumerate(phrases, start=1):
            print(f"    {i}. '{p}'")
        print("\n  [Enter] save all   |   r N = remove #N   |   c = cancel")
        ans = input("  Choice: ").strip().lower()
        if ans in ("c", "cancel", "q"):
            print("  Cancelled — nothing saved.")
            return
        if ans == "":
            break
        if ans.startswith("r"):
            rest = ans[1:].strip()
            if rest.isdigit() and 1 <= int(rest) <= len(phrases):
                removed = phrases.pop(int(rest) - 1)
                print(f"  removed '{removed}'")
                if not phrases:
                    print("  Nothing left — cancelled.")
                    return
                continue
        print("  Didn't understand that.")

    import user_aliases
    added = user_aliases.add(category, key, phrases)
    total = user_aliases.count()
    print(f"\n  Saved {added} new phrase(s) for {display}.")
    print(f"  ({total} custom phrase(s) total in {user_aliases.aliases_path()})")
    print("  Restart the game (or relaunch through MO2) for it to take effect.")


def run() -> int:
    print("=" * 64)
    print(" Companion Voice Commands — Pronunciation Trainer")
    print("=" * 64)
    print("\nTeach the listener how YOU say a companion's name or a command.")
    print("Pick an entry, say it a few times, and we'll add what the speech")
    print("engine hears as new accepted phrases (saved to user_aliases.json).")

    from download_model import ensure_model

    device, label = _configured_device()
    print(f"\nMicrophone: {label}")
    print("Loading speech model (this can take a few seconds)...")
    try:
        import vosk
        vosk.SetLogLevel(-1)
        model = vosk.Model(str(ensure_model(_here() / "models")))
    except Exception as e:
        print(f"\nERROR loading speech model: {e}")
        return 1

    while True:
        print("\n" + "-" * 40)
        print(" 1. Companion names")
        print(" 2. Commands")
        print(" q. Quit")
        sel = input("\nPick a category: ").strip().lower()
        if sel in ("q", "quit", "exit"):
            print("\nDone.")
            return 0
        if sel == "1":
            category = "companions"
        elif sel == "2":
            category = "commands"
        else:
            print("  Enter 1, 2, or q.")
            continue

        picked = _pick_entry(category)
        if picked is None:
            continue
        display, key = picked
        _train_one(model, device, category, display, key)


if __name__ == "__main__":
    sys.exit(run())
