@echo off
call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat"
cl /nologo /LD /std:c++17 /W4 /permissive- /EHsc /O2 esp.dll.cpp user32.lib gdi32.lib kernel32.lib /Fe:esp.dll
