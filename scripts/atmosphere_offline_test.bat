@echo off
setlocal enabledelayedexpansion
rem Build and run the atmosphere offline test (no game needed): atmosphere.cpp's
rem shader patcher, shaders and passes on a real D3D9 device. The game's particle
rem shaders are copied out of the client's MPQs first (atmosphere_fixtures.py).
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
if not exist out\atmos_test mkdir out\atmos_test
python scripts\atmosphere_fixtures.py out\atmos_test\fixtures || (popd & exit /b 1)
cl /nologo /O2 /MT /W3 /EHsc /Fo:out\atmos_test\ /Fe:out\atmos_test\AtmosOfflineTest.exe ^
   scripts\atmosphere_offline_test.cpp /link /SUBSYSTEM:CONSOLE || (popd & exit /b 1)
pushd out\atmos_test
.\AtmosOfflineTest.exe
set RC=!errorlevel!
popd
popd
exit /b !RC!
