@echo off
rem wireframe in smoke / when flashed: the real pass on a software gpu over a real map. writes %TEMP%\blind_wire_test\*.bmp
call "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat" >nul 2>nul
cd /d "%~dp0.."
set OUT=%TEMP%\blind_wire_test
set Z=core\features\world\map_geo\zstd
set G=core\features\world\map_geo
if not exist "%OUT%" mkdir "%OUT%"
python tools\vpk_extract.py "C:\Program Files (x86)\Steam\steamapps\common\Counter-Strike Global Offensive\game\csgo\maps\de_mirage.vpk" maps/de_mirage/world_physics.vmdl_c "%OUT%\map.vmdl_c" >nul || exit /b 1
python -c "import re,sys;s=open('core/features/screen/fx.cpp').read();s=re.sub(r'#include \x22\.\./[^\n]*\n','',s).replace('#include \x22fx.h\x22','#include \x22../core/features/screen/fx.h\x22');open(sys.argv[1],'w').write(s)" "%OUT%\fx_under_test.cpp" || exit /b 1
cl /nologo /c /std:c17 /O2 %Z%\common\*.c %Z%\decompress\*.c /Fo"%OUT%\\" >nul || exit /b 1
cl /nologo /std:c++latest /EHsc /O2 /DBOTOX_MAPGEO_OFFLINE /I "%OUT%" /I checks checks\blind_wire_test.cpp %G%\resource_geometry.cpp %G%\geometry_view.cpp "%OUT%\debug.obj" "%OUT%\entropy_common.obj" "%OUT%\error_private.obj" "%OUT%\fse_decompress.obj" "%OUT%\xxhash.obj" "%OUT%\zstd_common.obj" "%OUT%\huf_decompress.obj" "%OUT%\zstd_ddict.obj" "%OUT%\zstd_decompress_block.obj" "%OUT%\zstd_decompress.obj" /Fo"%OUT%\\" /Fe"%OUT%\t.exe" /link d3d11.lib || exit /b 1
"%OUT%\t.exe" "%OUT%"
