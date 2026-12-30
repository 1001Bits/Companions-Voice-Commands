"""Interactive microphone picker.

Run via `voice_listener.exe --configure-mic` (the bundled "Choose Microphone.bat"
double-clicks this). Lists input-capable audio devices, lets the user choose one,
probe-tests that it accepts a 16 kHz mono stream, and writes the choice into
CompanionVoiceCommands.toml so the next game launch uses that mic.

We only ever rewrite the single `Command = ...` line in the TOML; every comment
and other setting is preserved byte-for-byte.
"""

from __future__ import annotations

import re
import sys
from pathlib import Path

import mic_picker


def _toml_path() -> Path | None:
    """Locate CompanionVoiceCommands.toml relative to this exe/script.

    Frozen layout: ...\\Plugins\\CompanionVoiceCommands\\voice_listener.exe with
    the TOML one directory up at ...\\Plugins\\CompanionVoiceCommands.toml.
    """
    if getattr(sys, "frozen", False):
        cand = Path(sys.executable).parent.parent / "CompanionVoiceCommands.toml"
        return cand
    # Running from source — point at the repo's authored copy.
    cand = (Path(__file__).resolve().parent.parent
            / "MultiRuntime-OG-NG-VR" / "data" / "Data" / "F4SE" / "Plugins"
            / "CompanionVoiceCommands.toml")
    return cand if cand.exists() else None


def _exe_path() -> str:
    if getattr(sys, "frozen", False):
        return str(Path(sys.executable))
    # Source run — best-effort path the override would use in a real install.
    return r"<install>\Data\F4SE\Plugins\CompanionVoiceCommands\voice_listener.exe"


# Generic PortAudio aggregate entries — they just proxy the Windows default,
# which is already offered as menu option 0. Hide them so the list shows real
# microphones only.
_MENU_SKIP = ("sound mapper", "primary sound capture")


def _unique_inputs() -> list[tuple[str, int, dict]]:
    """Input-capable devices, de-duplicated by name (the picker resolves the
    best host-API copy from a name match, so one entry per name is enough)."""
    devices = mic_picker._devices()
    seen: dict[str, tuple[int, dict]] = {}
    order: list[str] = []
    for idx, d in enumerate(devices):
        if not mic_picker._has_input(d):
            continue
        name = str(d.get("name", "")).strip()
        if name.lower().startswith(_MENU_SKIP) or any(s in name.lower() for s in _MENU_SKIP):
            continue
        if name and name not in seen:
            seen[name] = (idx, d)
            order.append(name)
    return [(name, seen[name][0], seen[name][1]) for name in order]


def _current_command(toml_path: Path | None) -> str:
    if not toml_path or not toml_path.exists():
        return ""
    for line in toml_path.read_text(encoding="utf-8", errors="replace").splitlines():
        m = re.match(r"\s*Command\s*=\s*(.*)$", line)
        if m:
            return m.group(1).strip()
    return ""


def _write_command(toml_path: Path, new_value: str) -> None:
    """Replace the `Command = ...` line's value, preserving everything else."""
    text = toml_path.read_text(encoding="utf-8")
    pattern = re.compile(r"^(\s*Command\s*=\s*).*$", re.MULTILINE)
    if pattern.search(text):
        text = pattern.sub(lambda m: m.group(1) + new_value, text, count=1)
    else:
        # No Command line (unusual) — append under [VoiceListener] or at EOF.
        if "[VoiceListener]" in text:
            text = text.replace("[VoiceListener]",
                                f"[VoiceListener]\nCommand = {new_value}", 1)
        else:
            text = text.rstrip() + f"\n\nCommand = {new_value}\n"
    toml_path.write_text(text, encoding="utf-8")


def run() -> int:
    toml_path = _toml_path()
    print("=" * 64)
    print(" Companion Voice Commands — Microphone Picker")
    print("=" * 64)

    try:
        inputs = _unique_inputs()
    except Exception as e:
        print(f"\nERROR enumerating audio devices: {e}")
        return 1

    if not inputs:
        print("\nNo input-capable microphones were found. Check Windows")
        print("Settings > Sound > Input, then run this again.")
        return 1

    default_hit = mic_picker._system_default(mic_picker._devices())
    default_name = str(default_hit[1].get("name", "")) if default_hit else None

    cur = _current_command(toml_path) or "'' (auto / Windows default)"
    print(f"\nConfig file: {toml_path if toml_path else '(not found)'}")
    print(f"Current setting: {cur}")
    print("\nAvailable microphones:\n")
    for i, (name, idx, d) in enumerate(inputs, start=1):
        api = mic_picker._hostapi_name(d) or "?"
        tag = "  [Windows default]" if name == default_name else ""
        print(f"  {i:>2}. {name}  ({api}){tag}")
    print("\n   0. Use Windows default / auto-pick (clears any override)")
    print("   q. Quit without changing anything")

    while True:
        choice = input("\nPick a microphone by number: ").strip().lower()
        if choice in ("q", "quit", "exit"):
            print("No changes made.")
            return 0
        if choice == "0":
            sel_name = None
            break
        if choice.isdigit() and 1 <= int(choice) <= len(inputs):
            sel_name, sel_idx, _sel_d = inputs[int(choice) - 1]
            break
        print("  Not a valid choice — enter a number from the list, 0, or q.")

    if not toml_path:
        print("\nCould not locate CompanionVoiceCommands.toml next to this program.")
        print("Make sure you're running the copy inside your installed mod folder.")
        return 1

    if sel_name is None:
        _write_command(toml_path, "''")
        print("\nDone — cleared the override. The mod will use the Windows default")
        print("(and prefer a VR headset mic automatically in Fallout 4 VR).")
        return 0

    # Probe the chosen device so the user finds out *now* if it won't open,
    # rather than discovering silence in-game.
    print(f"\nTesting '{sel_name}' ...")
    err = mic_picker._try_open(sel_idx)
    if err is not None:
        print(f"  WARNING: that device could not be opened at 16 kHz mono ({err}).")
        ans = input("  Save it anyway? [y/N]: ").strip().lower()
        if ans not in ("y", "yes"):
            print("No changes made.")
            return 0
    else:
        print("  OK — device opened successfully.")

    if "'" in sel_name:
        # Single quotes can't live inside a TOML literal string; such names are
        # rare. Fall back to the numeric index for this one case.
        value = f"'\"{_exe_path()}\" --device {sel_idx}'"
    else:
        value = f"'\"{_exe_path()}\" --device-name \"{sel_name}\"'"
    _write_command(toml_path, value)

    print(f"\nDone — '{sel_name}' saved.")
    print("Restart the game (or relaunch through MO2) for it to take effect.")
    return 0
