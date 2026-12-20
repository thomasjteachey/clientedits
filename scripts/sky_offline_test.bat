@echo off
setlocal enabledelayedexpansion
rem Build and run the sky offline test (no game needed): sky.cpp's pass and
rem shaders on a real D3D9 device.
set "PF=%ProgramFiles%"
set "VCVARS="
for %%p in (
  "!PF!\Microsoft Visual Studio\2022\Community"
  "!PF!\Microsoft Visual Studio\2022\Professional"
  "!PF!\Microsoft Visual Studio\2022\Enterprise"
) do if exist "%%~p\VC\Auxiliary\Build\vcvars32.bat" set "VCVARS=%%~p\VC\Auxiliary\Build\vcvars32.bat"
if not defined VCVARS (
  echo ERROR: vcvars32.bat not found
  exit /b 1
)
call "%VCVARS%" >nul
pushd "%~dp0.."
if not exist out\sky_test mkdir out\sky_test
cl /nologo /O2 /MT /W3 /EHsc /Fo:out\sky_test\ /Fe:out\sky_test\SkyOfflineTest.exe ^
   scripts\sky_offline_test.cpp /link /SUBSYSTEM:CONSOLE || (popd & exit /b 1)
pushd out\sky_test
.\SkyOfflineTest.exe %*
set RC=!errorlevel!
popd
popd
exit /b !RC!
