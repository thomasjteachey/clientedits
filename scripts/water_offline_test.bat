@echo off
setlocal enabledelayedexpansion
rem Build and run the water offline test (no game needed): water.cpp's
rem real shaders, redraw and composite on a synthetic lake, on a real D3D9 device.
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
if not exist out\water_test mkdir out\water_test
cl /nologo /O2 /MT /W3 /EHsc /Fo:out\water_test\ /Fe:out\water_test\WaterOfflineTest.exe ^
   scripts\water_offline_test.cpp /link /SUBSYSTEM:CONSOLE || (popd & exit /b 1)
pushd out\water_test
.\WaterOfflineTest.exe
set RC=!errorlevel!
popd
popd
exit /b !RC!
