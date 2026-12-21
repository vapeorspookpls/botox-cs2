@echo off
rem emphasize, show depth, adaptive fog, depth distort, depth based channel shift on a software gpu. usage: checks\depth_fx_test.bat
call "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat" >nul 2>nul
cd /d "%~dp0.."
set OUT=%TEMP%\depth_fx_test
if not exist "%OUT%" mkdir "%OUT%"
python -c "import re,sys;s=open('core/features/screen/fx.cpp').read();s=re.sub(r'#include \x22\.\./[^\n]*\n','',s).replace('#include \x22fx.h\x22','#include \x22../core/features/screen/fx.h\x22');open(sys.argv[1]+'/fx_under_test.cpp','w').write(s);s=open('core/features/screen/depth_fx.cpp').read();s=re.sub(r'#include \x22\.\./[^\n]*\n','',s);s=s.replace('#include \x22','#include \x22../core/features/screen/').replace('g_compiling','g_waiting').replace('g_no_depth','g_missing');open(sys.argv[1]+'/depth_fx_under_test.cpp','w').write(s)" "%OUT%" || exit /b 1
cl /nologo /std:c++latest /EHsc /O2 /bigobj /D_CRT_SECURE_NO_WARNINGS /I checks /I "%OUT%" checks\depth_fx_test.cpp /Fo"%OUT%\\" /Fe"%OUT%\t.exe" /link d3d11.lib user32.lib || exit /b 1
"%OUT%\t.exe" %*
