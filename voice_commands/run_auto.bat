@echo off
:: Auto-start variant of run.bat (no console echo, no pause).
:: Invoked by the F4SE plugin's Launcher via: cmd.exe /c run_auto.bat <args>
:: We activate the venv first so PATH includes the system Python install dir —
:: required for the venv's python.exe to locate python312.dll.

if not exist "%~dp0venv" (
    echo run_auto.bat: venv not found at %~dp0venv 1>&2
    echo run_auto.bat: run voice_commands\run.bat once manually to create it 1>&2
    exit /b 1
)

call "%~dp0venv\Scripts\activate.bat"
set PYTHONUNBUFFERED=1
python -u "%~dp0main.py" %*
exit /b %errorlevel%
