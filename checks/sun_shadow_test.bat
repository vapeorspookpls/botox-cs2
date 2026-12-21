@echo off
rem sun angle: live shadows while turned, map light back after. usage: checks\sun_shadow_test.bat
call "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat" >nul 2>nul
cd /d "%~dp0.."
set OUT=%TEMP%\sun_shadow_test
if not exist "%OUT%" mkdir "%OUT%"
cl /nologo /std:c++latest /EHsc /O2 /MD /utf-8 checks\sun_shadow_test.cpp /Fo"%OUT%\\" /Fe"%OUT%\t.exe" || exit /b 1
"%OUT%\t.exe"
