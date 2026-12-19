@echo off
rem screen passes on an msaa hud target, software gpu. usage: checks\msaa_target_test.bat [legacy_sniper_scope ps .dxbc]
call "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat" >nul 2>nul
cd /d "%~dp0.."
set OUT=%TEMP%\msaa_target_test
if not exist "%OUT%" mkdir "%OUT%"
python -c "import re,sys;s=open('core/features/screen/fx.cpp').read();s=re.sub(r'#include \x22\.\./[^\n]*\n','',s).replace('#include \x22fx.h\x22','#include \x22../core/features/screen/fx.h\x22');open(sys.argv[1],'w').write(s)" "%OUT%\fx_under_test.cpp" || exit /b 1
cl /nologo /std:c++latest /EHsc /O2 /I "%OUT%" /I checks checks\msaa_target_test.cpp /Fo"%OUT%\\" /Fe"%OUT%\t.exe" /link d3d11.lib || exit /b 1
"%OUT%\t.exe" %*
