@echo off
rem csgo crosshair blend check, software gpu. usage: checks\csgo_crosshair_test.bat [folder for raw 64x64 rgb shots]
call "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat" >nul 2>nul
cd /d "%~dp0.."
set OUT=%TEMP%\csgo_crosshair_test
if not exist "%OUT%" mkdir "%OUT%"
python -c "import sys;s=open('core/features/hud/crosshair.cpp').read();c=lambda a,b:s[s.index(a):s.index(b)];open(sys.argv[1],'w').write('namespace {\n'+c('\t/* hazard: mirrors the head','\t/* modes 2+: krita')+'}\n'+c('/* ==== csgo default crosshair','namespace\n{\n\tstd::atomic< bool > s_stock_hidden'))" "%OUT%\crosshair_under_test.cpp" || exit /b 1
cl /nologo /std:c++latest /EHsc /O2 /I "%OUT%" checks\csgo_crosshair_test.cpp /Fo"%OUT%\\" /Fe"%OUT%\t.exe" /link d3d11.lib d3dcompiler.lib dxgi.lib user32.lib || exit /b 1
for %%m in (flip blt deep) do "%OUT%\t.exe" %%m %* || exit /b 1
echo all ok
