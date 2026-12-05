@echo off
cd /d "%~dp0"
inject.exe > inject.log 2>&1
echo EXIT=%ERRORLEVEL% >> inject.log
