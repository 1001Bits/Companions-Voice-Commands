"""Entry point: ensure the Vosk model is present, then run the listener."""

import argparse
import sys
from pathlib import Path

# When frozen by PyInstaller and stdout is redirected to a pipe (the plugin's
# Launcher does this), Python defaults to full-buffer mode and the listener
# looks dead even though it's running. Force line-buffered writes so progress
# messages and DETECTED lines reach auto.log in real time.
try:
    sys.stdout.reconfigure(write_through=True, line_buffering=True)
    sys.stderr.reconfigure(write_through=True, line_buffering=True)
except Exception:
    pass

# Belt-and-braces: monkeypatch print so every call flushes. Some Windows/PyInstaller
# combinations ignore the reconfigure above.
import builtins as _b
_orig_print = _b.print
def _flushed_print(*args, **kwargs):
    kwargs.setdefault("flush", True)
    return _orig_print(*args, **kwargs)
_b.print = _flushed_print

HERE = Path(__file__).parent
sys.path.insert(0, str(HERE))

from download_model import ensure_model
from listener import run
from mic_picker import pick as pick_mic
from sender import DEFAULT_HOST, DEFAULT_PORT, EventSender


def main() -> None:
    p = argparse.ArgumentParser(description="Fallout 4 companion-call voice listener")
    p.add_argument("--debug", action="store_true", help="print every partial transcript")
    p.add_argument("--device", type=int, default=None, help="input device index (overrides auto-pick)")
    p.add_argument("--device-name", default=None, help="case-insensitive substring of device name to pick")
    p.add_argument("--prefer", choices=["vr"], default=None,
                   help="prefer a class of device — currently 'vr' (looks for headset mics by name)")
    p.add_argument("--list-devices", action="store_true", help="list audio input devices and exit")
    p.add_argument("--configure-mic", action="store_true",
                   help="interactive menu to choose a microphone and save it to the TOML, then exit")
    p.add_argument("--configure-pronunciation", action="store_true",
                   help="interactive trainer to record your own pronunciations for "
                        "companions/commands into user_aliases.json, then exit")
    p.add_argument("--cooldown", type=float, default=3.0, help="per-companion fire cooldown (seconds)")
    p.add_argument("--no-send", action="store_true", help="disable TCP send to F4SE plugin")
    p.add_argument("--host", default=DEFAULT_HOST, help=f"F4SE plugin host (default {DEFAULT_HOST})")
    p.add_argument("--port", type=int, default=DEFAULT_PORT, help=f"F4SE plugin port (default {DEFAULT_PORT})")
    args = p.parse_args()

    if args.list_devices:
        import sounddevice as sd
        print(sd.query_devices())
        return

    if args.configure_mic:
        import mic_config
        sys.exit(mic_config.run())

    if args.configure_pronunciation:
        import pronounce_config
        sys.exit(pronounce_config.run())

    device_idx, device_label = pick_mic(
        explicit_index=args.device,
        device_name=args.device_name,
        prefer=args.prefer,
    )

    sender = EventSender(host=args.host, port=args.port, enabled=not args.no_send)
    model_path = ensure_model(HERE / "models")
    run(model_path, device=device_idx, device_label=device_label,
        debug=args.debug, cooldown=args.cooldown, sender=sender)


if __name__ == "__main__":
    main()
