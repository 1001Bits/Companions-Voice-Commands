# PyInstaller spec for the Companion Voice Commands listener.
# Build with:  pyinstaller voice_listener.spec --clean --noconfirm
# Output: dist/voice_listener/voice_listener.exe  (ONEFILE — no _internal dir).
# The Vosk model is expected at a sibling `model/` next to the exe.
#
# ONEFILE rationale: MO2 (and many VR setups) place the game on a SUBST'd or
# virtual drive (e.g. S:\common\Fallout 4 VR). PyInstaller's onedir bootstrap
# calls os.path.realpath() on its _internal folder; the underlying Win32
# _getfinalpathname throws WinError 31 ("General failure") on SUBST drives,
# crashing the listener before it starts. Onefile extracts to %TEMP% (a real
# path) at runtime, so the bootstrap never canonicalizes a path on the
# virtual drive. Model reads from the S: sibling still work (plain file I/O
# is fine on SUBST drives; only realpath canonicalization fails).

# vosk ships libvosk.dll plus a couple of native deps that PyInstaller's auto
# detection sometimes misses on Windows. sounddevice carries a portaudio.dll.
# We list them explicitly so a stripped build still works.

import os
from pathlib import Path

from PyInstaller.utils.hooks import collect_all, collect_dynamic_libs, collect_submodules

here = Path(os.getcwd())

block_cipher = None

# vosk's __init__.py calls os.add_dll_directory(<package-path>) to locate
# libvosk.dll. PyInstaller's default flatten-into-_internal loses that
# package directory, which makes vosk import fail at runtime. collect_all
# preserves the package tree under _internal/vosk/ so add_dll_directory
# resolves to a real folder.
vosk_datas, vosk_binaries, vosk_hidden = collect_all("vosk")
sd_datas, sd_binaries, sd_hidden       = collect_all("sounddevice")

# _sounddevice_data is where portaudio.dll lives in the wheel.
try:
    _, _sd_data_binaries, _ = collect_all("_sounddevice_data")
except Exception:
    _sd_data_binaries = []

binaries = vosk_binaries + sd_binaries + _sd_data_binaries
hidden = vosk_hidden + sd_hidden + ["cffi", "mic_config",
                                    "pronounce_config", "user_aliases"]
datas = vosk_datas + sd_datas

a = Analysis(
    ["main.py"],
    pathex=[str(here)],
    binaries=binaries,
    datas=datas,
    hiddenimports=hidden,
    hookspath=[],
    runtime_hooks=[],
    excludes=[
        "tkinter", "matplotlib", "numpy.testing", "PIL", "PyQt5", "PySide2",
        "PySide6", "IPython", "pytest", "sphinx",
    ],
    cipher=block_cipher,
    noarchive=False,
)

pyz = PYZ(a.pure, a.zipped_data, cipher=block_cipher)

# ONEFILE: pass binaries/zipfiles/datas straight into EXE (no COLLECT step).
exe = EXE(
    pyz,
    a.scripts,
    a.binaries,
    a.zipfiles,
    a.datas,
    [],
    name="voice_listener",
    debug=False,
    bootloader_ignore_signals=False,
    strip=False,
    upx=False,
    runtime_tmpdir=None,  # extract to default %TEMP%/_MEIxxxx (real path)
    console=True,         # listener prints status; keep stdout visible
    disable_windowed_traceback=False,
    target_arch=None,
    codesign_identity=None,
    entitlements_file=None,
)
