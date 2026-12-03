@echo off
cl /nologo /std:c++17 /W4 /permissive- /EHsc /O2 src\main.cpp user32.lib gdi32.lib kernel32.lib /Fe:ofx_esp.exe
