@echo off
rem celerity / velocity / murky / nonagon hud styles on software gpu. usage: checks\hud_styles_test.bat [raw dump dir]
call "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat" >nul 2>nul
cd /d "%~dp0.."
set OUT=%TEMP%\hud_styles_test
if not exist "%OUT%" mkdir "%OUT%"
python checks\hud_styles_cut.py "%OUT%" || exit /b 1
cl /nologo /MP4 /MD /std:c++latest /EHsc /O2 /w /D_CRT_SECURE_NO_WARNINGS /I "%OUT%" /I checks /I ext\freetype\include checks\hud_styles_test.cpp ext\imgui\imgui.cpp ext\imgui\imgui_draw.cpp ext\imgui\imgui_tables.cpp ext\imgui\imgui_widgets.cpp ext\imgui\imgui_freetype.cpp ext\imgui\imgui_impl_dx11.cpp /Fo"%OUT%\\" /Fe"%OUT%\t.exe" /link ext\freetype\freetype.lib d3d11.lib d3dcompiler.lib user32.lib || exit /b 1
"%OUT%\t.exe" %1
