"""Locate the Vosk small English model, downloading on first run if needed.

Lookup order:
  1. Frozen builds (PyInstaller): a `model/` directory next to the executable.
     The packager unpacks the model there so testers don't need internet.
  2. Dev/source runs: `<repo>/voice_commands/models/vosk-model-small-en-us-0.15/`.
  3. Fall back to downloading from alphacephei.com.
"""

import sys
import zipfile
from pathlib import Path
from urllib.request import urlopen

# Larger model (~128 MB) — much better accent robustness than the 40 MB small
# model, still reasonable to bundle. The bundled `model/` dir (frozen builds) is
# model-agnostic, so swapping the bundle contents is enough there; this name
# governs dev/source runs and first-run downloads.
MODEL_NAME = "vosk-model-en-us-0.22-lgraph"
MODEL_URL = f"https://alphacephei.com/vosk/models/{MODEL_NAME}.zip"

# Older small model kept as a recognized fallback directory name for dev trees
# that still have it extracted.
FALLBACK_MODEL_NAME = "vosk-model-small-en-us-0.15"


def _is_valid_model(d: Path) -> bool:
    return (d / "am" / "final.mdl").exists()


def _bundled_model_dir() -> Path | None:
    # When frozen by PyInstaller, sys.executable is the .exe path. We ship the
    # model in a sibling `model/` folder so it stays out of the PyInstaller
    # archive (faster startup, smaller exe, easier swap to a larger model).
    if getattr(sys, "frozen", False):
        exe_dir = Path(sys.executable).parent
        candidate = exe_dir / "model"
        if _is_valid_model(candidate):
            return candidate
        # Also accept the named-subdirectory variant for backwards compat.
        candidate = exe_dir / "model" / MODEL_NAME
        if _is_valid_model(candidate):
            return candidate
    return None


def ensure_model(models_dir: Path) -> Path:
    # Bundled model takes priority — testers should never trigger a download.
    bundled = _bundled_model_dir()
    if bundled is not None:
        return bundled

    model_dir = models_dir / MODEL_NAME
    if _is_valid_model(model_dir):
        return model_dir

    # Accept an already-extracted older small model rather than forcing a
    # re-download in dev trees that still have it.
    fallback = models_dir / FALLBACK_MODEL_NAME
    if _is_valid_model(fallback):
        return fallback

    models_dir.mkdir(parents=True, exist_ok=True)
    zip_path = models_dir / f"{MODEL_NAME}.zip"

    print(f"[setup] Downloading {MODEL_NAME} (~128 MB)...")
    _download(MODEL_URL, zip_path)
    print("[setup] Extracting...")
    with zipfile.ZipFile(zip_path) as z:
        z.extractall(models_dir)
    zip_path.unlink()

    if not _is_valid_model(model_dir):
        raise RuntimeError(f"Extraction produced unexpected layout at {model_dir}")

    print(f"[setup] Model ready at {model_dir}")
    return model_dir


def _download(url: str, dest: Path) -> None:
    with urlopen(url) as resp:
        total = int(resp.headers.get("Content-Length", "0"))
        downloaded = 0
        chunk = 64 * 1024
        with open(dest, "wb") as f:
            while True:
                data = resp.read(chunk)
                if not data:
                    break
                f.write(data)
                downloaded += len(data)
                if total:
                    pct = 100.0 * downloaded / total
                    sys.stdout.write(
                        f"\r  {downloaded // 1024} / {total // 1024} KB ({pct:.1f}%)"
                    )
                    sys.stdout.flush()
        sys.stdout.write("\n")
