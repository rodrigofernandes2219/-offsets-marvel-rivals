@echo off
setlocal enabledelayedexpansion
set VS=C:\Program Files\Microsoft Visual Studio\18\Community
call "!VS!\VC\Auxiliary\Build\vcvars64.bat" >nul 2>&1
set ROOT=C:\Users\pc\Documents\mygame\marvel-esp
cd /d "%ROOT%"
if not exist obj mkdir obj

set IMGUI=%ROOT%\imgui
set SRC=%ROOT%\main.cpp %ROOT%\comm.cpp %ROOT%\aimbot.cpp ^
  "%IMGUI%\imgui.cpp" "%IMGUI%\imgui_draw.cpp" "%IMGUI%\imgui_tables.cpp" "%IMGUI%\imgui_widgets.cpp" ^
  "%IMGUI%\imgui_impl_win32.cpp" "%IMGUI%\imgui_impl_dx11.cpp"

cl.exe /nologo /EHsc /O2 /std:c++17 /W3 /MT ^
  /DUNICODE /D_UNICODE /D_CRT_SECURE_NO_WARNINGS ^
  /DWIN32_LEAN_AND_MEAN /DNOMINMAX ^
  /I"%ROOT%" /I"%IMGUI%" ^
  %SRC% ^
  /Fe:"%ROOT%\marvel-esp.exe" /Fo:"obj\\" ^
  /link /SUBSYSTEM:WINDOWS user32.lib gdi32.lib d3d11.lib dxgi.lib dwmapi.lib advapi32.lib dcomp.lib ole32.lib gdiplus.lib

echo EXIT=!ERRORLEVEL!
