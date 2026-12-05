@echo off
cd /d "%~dp0"

net session >nul 2>&1
if %errorlevel% neq 0 (
  echo xin admin...
  powershell -NoProfile -Command "Start-Process '%~f0' -Verb RunAs"
  exit /b
)

sc query HoYoProtect 2>nul | findstr /i "RUNNING" >nul
if %errorlevel% equ 0 (
  echo.
  echo HOYOPROTECT DANG CHAY - chua the inject.
  echo chay lenh nay truoc, roi REBOOT:
  echo   sc stop HoYoProtect
  echo   sc config HoYoProtect start= disabled
  echo   ren C:\Windows\System32\HoYoKProtect.sys HoYoKProtect.sys.bak
  echo.
  pause
  exit /b 3
)

inject.exe
if errorlevel 1 (
  echo.
  echo inject that bai - kiem tra game dang mo va driver da tat.
  pause
  exit /b 1
)
echo injected. F12 = menu.
pause
