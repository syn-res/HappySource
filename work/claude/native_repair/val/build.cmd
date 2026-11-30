@echo off
rem Build the x86 validation target for hwrepair.py (MSVC, from this folder).
call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars32.bat" >nul
cd /d "%~dp0"
cl /nologo /O1 int2d_target.c
