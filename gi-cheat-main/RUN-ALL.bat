@echo off
cd /d "%~dp0"
set LOG=%~dp0run-all.log
echo [%date% %time%] start >> "%LOG%"
net session >nul 2>&1
if %errorlevel% NEQ 0 (
  echo [%date% %time%] not elevated, relaunching >> "%LOG%"
  powershell -NoProfile -Command "Start-Process -FilePath '%~f0' -Verb RunAs"
  exit /b
)
echo [%date% %time%] elevated >> "%LOG%"
set GAME=C:\Program Files\HoYoPlay\games\Genshin Impact game\GenshinImpact.exe
tasklist /fi "imagename eq GenshinImpact.exe" | find /i "GenshinImpact.exe" >nul
if errorlevel 1 (
  echo [%date% %time%] launching game >> "%LOG%"
  start "" "%GAME%"
)
:wait
tasklist /fi "imagename eq GenshinImpact.exe" | find /i "GenshinImpact.exe" >nul
if errorlevel 1 (
  timeout /t 2 /nobreak >nul
  goto wait
)
echo [%date% %time%] game up, waiting for GameAssembly >> "%LOG%"
timeout /t 20 /nobreak >nul
echo [%date% %time%] starting hack.exe >> "%LOG%"
"%~dp0build-fixed\hack.exe"
echo [%date% %time%] hack.exe exited with %errorlevel% >> "%LOG%"
pause
