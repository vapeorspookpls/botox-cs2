@echo off
rem depth passes under smoke, flash white and the sniper lens on a software gpu. usage: checks\scene_cover_test.bat
call "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat" >nul 2>nul
cd /d "%~dp0.."
set OUT=%TEMP%\scene_cover_test
if not exist "%OUT%" mkdir "%OUT%"
python -c "import re,sys;o=sys.argv[1];p='core/features/';cut=lambda s:re.sub(r'#include \x22\.\./[^\n]*\n','',s);s=cut(open(p+'screen/fx.cpp').read()).replace('#include \x22fx.h\x22','#include \x22../core/features/screen/fx.h\x22');open(o+'/fx_under_test.cpp','w').write(s);s=open(p+'screen/scene_cover.cpp').read();s=re.sub(r'#include \x22[^\n]*\n','',s).replace('safe_release','drop_ref');k=open(p+'world/vp_sky.cpp').read();rows=re.search(r'void n_vp_sky::scope_rows.*?\n}\n',k,re.S).group(0);clamp=re.search(r'\tfloat clampf\([^\n]*\n',k).group(0);open(o+'/scene_cover_under_test.cpp','w').write(clamp+rows+s)" "%OUT%" || exit /b 1
cl /nologo /std:c++latest /EHsc /O2 /I checks /I "%OUT%" checks\scene_cover_test.cpp /Fo"%OUT%\\" /Fe"%OUT%\t.exe" /link d3d11.lib || exit /b 1
"%OUT%\t.exe" %*
