@echo off
REM Companion Voice Commands — microphone picker.
REM Double-click this to choose which microphone the mod listens to.
REM It lists your input devices, lets you pick one, tests it, and saves the
REM choice to CompanionVoiceCommands.toml. Restart the game afterward.
cd /d "%~dp0"
"%~dp0voice_listener.exe" --configure-mic
echo.
pause
