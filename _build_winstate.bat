@echo off
call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat" >nul
cd /d C:\Users\pc\Documents\mygame\marvel-esp
if not exist obj_ws mkdir obj_ws
cl.exe /nologo /EHsc /O2 /MD /std:c++17 /W1 /D_CRT_SECURE_NO_WARNINGS /DWIN32_LEAN_AND_MEAN /DNOMINMAX win_state.cpp /Fe:win_state.exe /Fo:obj_ws\ /link user32.lib gdi32.lib psapi.lib
echo EXIT=%ERRORLEVEL%
