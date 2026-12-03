@echo off
cd /d "%~dp0"
net session >nul 2>&1
if %errorlevel% NEQ 0 (
  powershell -NoProfile -Command "Start-Process -FilePath '%~f0' -Verb RunAs"
  exit /b
)
set LOG=%~dp0reload.log
echo [%date% %time%] start >> "%LOG%"
taskkill /f /im hack.exe >nul 2>&1
echo [%date% %time%] unload old driver >> "%LOG%"
tools\drvctl.exe unload >> "%LOG%" 2>&1
timeout /t 2 /nobreak >nul
copy /y driver\kmem.sys build-fixed\driver\kmem.sys >nul
echo [%date% %time%] load new driver >> "%LOG%"
tools\drvctl.exe load driver\kmem.sys >> "%LOG%" 2>&1
timeout /t 2 /nobreak >nul
for /f "tokens=2 delims=," %%p in ('tasklist /fi "imagename eq GenshinImpact.exe" /fo csv ^| find /i "GenshinImpact.exe"') do set GPID=%%~p
if not defined GPID (echo no game >> "%LOG%" & pause & exit /b)
echo [%date% %time%] injecting pid %GPID% >> "%LOG%"
tools\inject_grant.exe %GPID% "%~dp0internal\esp.dll" >> "%LOG%" 2>&1
echo [%date% %time%] done >> "%LOG%"
type "%LOG%"
pause
