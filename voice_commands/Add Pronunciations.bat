@echo off
REM Companion Voice Commands — pronunciation trainer.
REM Double-click this to teach the mod how YOU say a companion's name or a
REM command. Pick an entry from the menu, say it into your mic a few times,
REM and it saves what the speech engine hears as new accepted phrases
REM (user_aliases.json). Restart the game afterward for it to take effect.
cd /d "%~dp0"
"%~dp0voice_listener.exe" --configure-pronunciation
echo.
pause
