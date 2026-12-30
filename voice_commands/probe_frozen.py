"""Diagnose what the frozen exe sees at runtime. Not shipped."""
import sys, os, time
from pathlib import Path

print(f"sys.frozen          = {getattr(sys, 'frozen', False)}", flush=True)
print(f"sys.executable      = {sys.executable}", flush=True)
print(f"Path(__file__).parent = {Path(__file__).parent}", flush=True)
print(f"cwd                 = {os.getcwd()}", flush=True)

from download_model import _bundled_model_dir, ensure_model
bd = _bundled_model_dir()
print(f"_bundled_model_dir  = {bd}", flush=True)

if bd is not None:
    print(f"final.mdl exists?   = {(bd / 'am' / 'final.mdl').exists()}", flush=True)

print("calling ensure_model...", flush=True)
mp = ensure_model(Path(sys.executable).parent / "models")
print(f"resolved model_path = {mp}", flush=True)

print("importing vosk...", flush=True)
t0 = time.time()
import vosk
print(f"  imported in {time.time()-t0:.2f}s", flush=True)
vosk.SetLogLevel(-1)
print("calling vosk.Model(...)", flush=True)
t0 = time.time()
m = vosk.Model(str(mp))
print(f"  loaded in {time.time()-t0:.2f}s", flush=True)
print("DONE", flush=True)
