@echo off
call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat" >nul 2>&1
cd /d C:\Users\pc\Documents\mygame\marvel-esp
cl /nologo /EHsc /O2 /std:c++17 /DUNICODE /D_UNICODE /D_CRT_SECURE_NO_WARNINGS /DWIN32_LEAN_AND_MEAN /DNOMINMAX /I. probe_psfix.cpp comm.cpp /Fe:probe_psfix.exe /Fo:obj\ /link user32.lib advapi32.lib
if errorlevel 1 (echo FALHOU & exit /b 1)
echo BUILD OK
probe_psfix.exe
echo EXIT=!ERRORLEVEL!
