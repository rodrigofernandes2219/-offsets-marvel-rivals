@echo off
setlocal
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat" >nul 2>&1
cd /d C:\Users\pc\Documents\mygame\marvel-esp
if not exist obj mkdir obj
cl /nologo /EHsc /O2 /std:c++17 /DUNICODE /D_UNICODE /D_CRT_SECURE_NO_WARNINGS /DWIN32_LEAN_AND_MEAN /DNOMINMAX /I. ^
  probe_aim_selftest.cpp aimbot.cpp /Fe:probe_aim_selftest.exe /Fo:obj\ ^
  /link user32.lib
if errorlevel 1 (echo FALHOU & exit /b 1)
echo BUILD OK
REM roda em scratch: o aimbot escreve aimbot_debug.log no CWD — nao apagar o log vivo
if not exist "%TEMP%\aimselftest" mkdir "%TEMP%\aimselftest"
cd /d "%TEMP%\aimselftest"
del aimbot_debug.log >nul 2>&1
REM um processo por caso: o ganho/amostras sao estaticos do aimbot e o boot real
REM comeca sempre no seed. Log de cada caso fica em aimbot_debug_casoN.log.
set RC=0
for %%N in (1 2 3 4) do (
  C:\Users\pc\Documents\mygame\marvel-esp\probe_aim_selftest.exe %%N
  if errorlevel 1 set RC=1
  copy /y aimbot_debug.log aimbot_debug_caso%%N.log >nul
)
echo EXIT=%RC%
exit /b %RC%
