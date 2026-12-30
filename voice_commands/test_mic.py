"""Pre-flight: capture from the chosen mic and print live volume + Vosk transcript.

Run before launching the game to confirm the auto-picker resolved a usable
device and that audio actually reaches Vosk. Two display columns:

  vol  — peak amplitude of the current 250 ms block as a horizontal bar
  ----
  text — Vosk partial transcript whenever recognition has something

Usage:
    voice_commands\\run.bat test           # flat mode
    voice_commands\\run.bat test --prefer vr   # pretend we're in VR
    voice_commands\\run.bat test --device 2    # force an index

Stop with Ctrl+C. No game / no TCP send happens here.
"""

from __future__ import annotations

import argparse
import json
import queue
import sys
import time
from pathlib import Path

import sounddevice as sd
import vosk

HERE = Path(__file__).parent
sys.path.insert(0, str(HERE))

from download_model import ensure_model
from mic_picker import pick as pick_mic

SAMPLE_RATE = 16000
BLOCK_SIZE = 4000  # 250 ms
BAR_WIDTH = 40


def _peak(pcm: bytes) -> int:
    # int16 little-endian peak amplitude. Avoids numpy dep.
    n = len(pcm) // 2
    if n == 0:
        return 0
    peak = 0
    for i in range(0, len(pcm), 2):
        s = pcm[i] | (pcm[i + 1] << 8)
        if s >= 0x8000:
            s -= 0x10000
        a = -s if s < 0 else s
        if a > peak:
            peak = a
    return peak


def _bar(peak: int) -> str:
    # Map 0..32767 onto BAR_WIDTH characters. Log-ish for visibility.
    if peak <= 0:
        return ""
    frac = min(1.0, (peak / 32767.0) ** 0.5)
    return "#" * int(frac * BAR_WIDTH)


def main() -> None:
    p = argparse.ArgumentParser(description="Mic + Vosk pre-flight check")
    p.add_argument("--device", type=int, default=None)
    p.add_argument("--device-name", default=None)
    p.add_argument("--prefer", choices=["vr"], default=None)
    p.add_argument("--seconds", type=int, default=0,
                   help="auto-stop after N seconds (0 = run until Ctrl+C)")
    p.add_argument("--no-vosk", action="store_true",
                   help="just show volume; skip the recognizer")
    args = p.parse_args()

    idx, name = pick_mic(explicit_index=args.device,
                         device_name=args.device_name,
                         prefer=args.prefer)
    print(f"[test] picked device #{idx}: {name!r}")
    print(f"[test] sample rate {SAMPLE_RATE} Hz, block {BLOCK_SIZE} samples ({BLOCK_SIZE * 1000 // SAMPLE_RATE} ms)")
    print("[test] speak into the mic — the bar should move. Ctrl+C to quit.")
    print()

    rec = None
    if not args.no_vosk:
        vosk.SetLogLevel(-1)
        rec = vosk.KaldiRecognizer(vosk.Model(str(ensure_model(HERE / "models"))), SAMPLE_RATE)

    audio_q: queue.Queue[bytes] = queue.Queue()

    def cb(indata, frames, time_info, status):
        if status:
            print(f"[mic warning] {status}", file=sys.stderr)
        audio_q.put(bytes(indata))

    start = time.monotonic()
    last_text = ""
    try:
        with sd.RawInputStream(samplerate=SAMPLE_RATE, blocksize=BLOCK_SIZE,
                               dtype="int16", channels=1, device=idx, callback=cb):
            while True:
                if args.seconds and (time.monotonic() - start) > args.seconds:
                    break
                data = audio_q.get()
                peak = _peak(data)
                line = f"vol {peak:5d} |{_bar(peak):<{BAR_WIDTH}}|"
                if rec is not None:
                    if rec.AcceptWaveform(data):
                        text = json.loads(rec.Result()).get("text", "")
                        if text:
                            line += f"  final: {text!r}"
                            last_text = ""
                    else:
                        partial = json.loads(rec.PartialResult()).get("partial", "")
                        if partial and partial != last_text:
                            line += f"  partial: {partial!r}"
                            last_text = partial
                print(line, flush=True)
    except KeyboardInterrupt:
        print("\n[test] stopped.")


if __name__ == "__main__":
    main()
