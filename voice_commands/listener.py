"""Microphone -> Vosk streaming recognizer -> companion-name detection.

Audio capture runs in sounddevice's background thread and pushes raw int16 PCM
into a queue. The main thread pulls blocks, feeds Vosk's KaldiRecognizer, and
checks both partial and final results against the matcher. The matcher's
cooldown prevents duplicate fires across the partial -> final transition.
"""

import json
import queue
import sys
from pathlib import Path

import sounddevice as sd
import vosk

import user_aliases
import custom_companions
from companions import COMPANIONS
from commands import COMMANDS
from matcher import CompanionMatcher
from sender import EventSender

SAMPLE_RATE = 16000
BLOCK_SIZE = 4000  # 250 ms at 16 kHz


def run(model_path: Path, device: int | None = None, debug: bool = False,
        cooldown: float = 3.0, sender: EventSender | None = None,
        device_label: str | None = None) -> None:
    # Line-buffer stdout/stderr so "DETECTED:"/"COMMAND:" lines appear live — in
    # the visible console (ShowWindow=true) and in the hidden-mode log file
    # (block-buffered output otherwise looks empty until the buffer fills).
    for _s in (sys.stdout, sys.stderr):
        try:
            _s.reconfigure(line_buffering=True)
        except Exception:
            pass
    vosk.SetLogLevel(-1)
    model = vosk.Model(str(model_path))
    rec = vosk.KaldiRecognizer(model, SAMPLE_RATE)

    # Merge any user-recorded pronunciations (from the trainer) on top of the
    # built-in alias tables before compiling the matcher.
    companions, commands = user_aliases.merge_into(COMPANIONS, COMMANDS)
    # Register custom companions (custom_companions.json): adds NEW names+aliases
    # for recognition and gives the sender each name's plugin+refID so the plugin
    # can resolve it. No rebuild needed to add a companion mod.
    custom_registry = custom_companions.merge_into(companions)
    if sender is not None:
        sender.custom = custom_registry
    matcher = CompanionMatcher(companions, commands, cooldown=cooldown)
    audio_q: queue.Queue[bytes] = queue.Queue()

    def callback(indata, frames, time_info, status):
        if status:
            print(f"[mic warning] {status}", file=sys.stderr)
        audio_q.put(bytes(indata))

    stream_kwargs = dict(
        samplerate=SAMPLE_RATE,
        blocksize=BLOCK_SIZE,
        dtype="int16",
        channels=1,
        callback=callback,
    )
    if device is not None:
        stream_kwargs["device"] = device

    label = device_label if device_label else ("default" if device is None else str(device))
    print(f"[listener] device=#{device if device is not None else '?'} ({label}) "
          f"sr={SAMPLE_RATE} cooldown={cooldown}s")
    if sender and sender.enabled:
        print(f"[listener] sending to {sender.host}:{sender.port}")
    print(f"[listener] watching: {', '.join(companions.keys())}")
    n_user = user_aliases.count()
    if n_user:
        print(f"[listener] + {n_user} custom pronunciation(s) from user_aliases.json")
    n_custom = custom_companions.count()
    if n_custom:
        print(f"[listener] + {n_custom} custom companion(s) from custom_companions.json")
    print("[listener] Ctrl+C to quit.\n")

    try:
        with sd.RawInputStream(**stream_kwargs):
            while True:
                data = audio_q.get()
                if rec.AcceptWaveform(data):
                    text = json.loads(rec.Result()).get("text", "")
                    _process(text, matcher, debug, sender, source="final")
                else:
                    partial = json.loads(rec.PartialResult()).get("partial", "")
                    if partial:
                        _process(partial, matcher, debug, sender, source="partial")
    except KeyboardInterrupt:
        print("\n[listener] stopped.")


def _process(text: str, matcher: CompanionMatcher, debug: bool,
             sender: EventSender | None, source: str) -> None:
    if not text:
        return
    if debug:
        print(f"  [{source:7s}] {text}")
    fired = list(matcher.matches(text))
    if any(kind == "CALL" for kind, _ in fired) and any(kind == "CMD" for kind, _ in fired):
        # In one utterance such as "take all my stuff to Codsworth", select the
        # named companion before the command so the command targets that actor.
        fired.sort(key=lambda item: 0 if item[0] == "CALL" else 1)
    for kind, name in fired:
        tag = "DETECTED" if kind == "CALL" else "COMMAND "
        print(f"{tag}: {name}   (heard: '{text}')")
        if sender:
            if kind == "CMD":
                sender.command(name)
            else:
                sender.call(name)
    # Always log finals (one per utterance) so users can see what Vosk heard
    # when an attempted companion name didn't match any alias. Partials are
    # too noisy unless --debug is set.
    if source == "final" and not fired:
        print(f"  (heard: '{text}' — no companion match)")
