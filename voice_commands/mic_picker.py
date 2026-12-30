"""Pick a usable input device across systems.

The original setup hardcoded `--device 2`. The sounddevice index is not stable
across machines or driver reshuffles, so we resolve at startup instead.

Priority order (first match wins):
  1. Explicit `--device <int>` from the user (manual override).
  2. Explicit `--device-name <substring>` (case-insensitive contains match).
  3. `--prefer vr`: search for a VR-headset microphone by name. Falls through
     if none is found.
  4. The Windows default input device, if it actually exposes input channels.
  5. The first device with `max_input_channels > 0`.

We return (device_index, label) so the listener can log what it chose.
"""

from __future__ import annotations

import sys
from typing import Iterable

import sounddevice as sd

# Substrings (case-insensitive) typical of consumer VR headset microphones.
# Order matters: more specific names first so we don't accidentally match a
# generic "USB Audio" device that happens to ship with the headset.
VR_HEADSET_HINTS = (
    "valve index",
    "index hmd",
    "vive pro",
    "vive",
    "quest 2",
    "quest 3",
    "quest pro",
    "oculusvad",        # Oculus virtual audio device — exact driver name
    "oculus",
    "rift",
    "reverb",
    "pimax",
    "varjo",
    "pico",
    "virtual desktop",  # Quest-via-VirtualDesktop streaming mic
    "headset",
    "hmd",
    "openxr",
    "vr ",              # trailing space avoids matching e.g. "VRChat"
)


def _devices() -> list[dict]:
    # sounddevice returns a DeviceList; iterating yields dicts with `name`,
    # `max_input_channels`, `hostapi`, etc.
    return list(sd.query_devices())


# Names that look like input-capable devices in enumeration but are actually
# render-loopback or output entries we shouldn't try to record from.
_NON_CAPTURE_HINTS = ("speaker", "loopback", "output", "render", "stereo mix")


def _has_input(d: dict) -> bool:
    if int(d.get("max_input_channels", 0)) <= 0:
        return False
    name = str(d.get("name", "")).lower()
    return not any(h in name for h in _NON_CAPTURE_HINTS)


def _hostapi_name(d: dict) -> str:
    try:
        return str(sd.query_hostapis()[int(d["hostapi"])].get("name", ""))
    except Exception:
        return ""


# Order: more reliable / better resampling first. MME auto-resamples to any
# requested rate; DirectSound usually does. WASAPI requires exact rate or
# shared-mode resampling. WDM-KS is exclusive and unforgiving — keep it last.
_HOSTAPI_PRIORITY = ("MME", "Windows DirectSound", "Windows WASAPI", "Windows WDM-KS")


def _hostapi_rank(d: dict) -> int:
    name = _hostapi_name(d)
    for i, h in enumerate(_HOSTAPI_PRIORITY):
        if h in name:
            return i
    return len(_HOSTAPI_PRIORITY)


def _find_by_name(devices: list[dict], needle: str) -> tuple[int, dict] | None:
    """Find the best-ranked input device whose name contains `needle`."""
    needle = needle.lower()
    candidates = [
        (idx, d) for idx, d in enumerate(devices)
        if _has_input(d) and needle in str(d.get("name", "")).lower()
    ]
    if not candidates:
        return None
    candidates.sort(key=lambda c: _hostapi_rank(c[1]))
    return candidates[0]


def _find_all_by_name(devices: list[dict], needle: str) -> list[tuple[int, dict]]:
    needle = needle.lower()
    hits = [
        (idx, d) for idx, d in enumerate(devices)
        if _has_input(d) and needle in str(d.get("name", "")).lower()
    ]
    hits.sort(key=lambda c: _hostapi_rank(c[1]))
    return hits


def _find_by_hints(devices: list[dict], hints: Iterable[str]) -> tuple[int, dict] | None:
    for hint in hints:
        hit = _find_by_name(devices, hint)
        if hit is not None:
            return hit
    return None


def _find_all_by_hints(devices: list[dict], hints: Iterable[str]) -> list[tuple[int, dict]]:
    """Every input device matching any hint, ordered by hint priority then host API rank."""
    seen: set[int] = set()
    out: list[tuple[int, dict]] = []
    for hint in hints:
        for idx, d in _find_all_by_name(devices, hint):
            if idx in seen:
                continue
            seen.add(idx)
            out.append((idx, d))
    return out


def _system_default(devices: list[dict]) -> tuple[int, dict] | None:
    # sd.default.device is a (input_idx, output_idx) tuple; -1 if unset.
    try:
        in_idx = int(sd.default.device[0])
    except (TypeError, ValueError, IndexError):
        return None
    if in_idx < 0 or in_idx >= len(devices):
        return None
    d = devices[in_idx]
    return (in_idx, d) if _has_input(d) else None


def _first_input(devices: list[dict]) -> tuple[int, dict] | None:
    for idx, d in enumerate(devices):
        if _has_input(d):
            return idx, d
    return None


def _candidate_chain(devices: list[dict],
                     explicit_index: int | None,
                     device_name: str | None,
                     prefer: str | None) -> list[tuple[str, int, dict]]:
    """Build the ranked candidate list (label, index, device-dict) we'll try
    to open in order. Earlier entries are higher priority. Filters out
    duplicates so each device is tried at most once.
    """
    out: list[tuple[str, int, dict]] = []
    seen: set[int] = set()

    def add(label: str, idx: int, d: dict) -> None:
        if idx in seen:
            return
        seen.add(idx)
        out.append((label, idx, d))

    if explicit_index is not None and 0 <= explicit_index < len(devices) \
            and _has_input(devices[explicit_index]):
        add(f"explicit index {explicit_index}", explicit_index, devices[explicit_index])

    if device_name:
        for idx, d in _find_all_by_name(devices, device_name):
            add(f"name~={device_name!r}", idx, d)

    if prefer == "vr":
        for idx, d in _find_all_by_hints(devices, VR_HEADSET_HINTS):
            add("VR headset", idx, d)

    sd_hit = _system_default(devices)
    if sd_hit is not None:
        name = str(sd_hit[1].get("name", "")).lower()
        looks_virtual = (prefer != "vr") and any(h in name for h in VR_HEADSET_HINTS)
        if not looks_virtual:
            add("system default", *sd_hit)

    for idx, d in _find_all_by_hints(devices, ("microphone array", "realtek", "microphone")):
        name = str(d.get("name", "")).lower()
        if any(h in name for h in VR_HEADSET_HINTS) and prefer != "vr":
            continue
        add("real-mic", idx, d)

    if sd_hit is not None:
        add("system default (last)", *sd_hit)

    for idx, d in enumerate(devices):
        if _has_input(d):
            add("first-input fallback", idx, d)

    return out


def _try_open(idx: int, samplerate: int = 16000) -> str | None:
    """Try to open `idx` as a 16 kHz mono int16 input and immediately close.
    Returns None on success, or the PortAudio error string on failure.
    """
    try:
        stream = sd.RawInputStream(samplerate=samplerate, blocksize=4000,
                                   dtype="int16", channels=1, device=idx)
        stream.close()
        return None
    except Exception as e:  # PortAudioError, OSError, etc.
        return str(e)


def pick(explicit_index: int | None = None,
         device_name: str | None = None,
         prefer: str | None = None,
         probe: bool = True) -> tuple[int, str]:
    """Resolve a usable input device.

    Candidates are ranked, then (when probe=True) each is opened+closed to
    confirm it actually accepts a 16 kHz int16 mono stream. We fall through
    on PortAudio -9996 / similar so a phantom enumeration entry doesn't break
    the listener.
    """
    devices = _devices()
    candidates = _candidate_chain(devices, explicit_index, device_name, prefer)

    chain: list[str] = []
    for label, idx, d in candidates:
        api = _hostapi_name(d) or "?"
        if probe:
            err = _try_open(idx)
            if err is not None:
                chain.append(f"{label} #{idx} [{api}] {d['name']!r} REJECTED ({err})")
                continue
        chain.append(f"{label} -> #{idx} [{api}] {d['name']!r}")
        print("[mic] " + " | ".join(chain), file=sys.stderr)
        return idx, str(d["name"])

    print("[mic] " + " | ".join(chain), file=sys.stderr)
    raise RuntimeError("no input-capable audio device could be opened")
