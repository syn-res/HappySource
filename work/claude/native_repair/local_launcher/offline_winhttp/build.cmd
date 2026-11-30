@echo off
call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvarsall.bat" x86 >nul
cd /d "%~dp0"
cl /nologo /O2 /LD /MT offline_winhttp.c /link /DEF:winhttp.def /OUT:winhttp.dll kernel32.lib
