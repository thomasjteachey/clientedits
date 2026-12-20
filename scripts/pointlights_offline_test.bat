@echo off
setlocal enabledelayedexpansion
rem Build and run the point-light offline test (no game needed): lighting.cpp's
rem harvest, view-space conversion and pass on a synthetic ground.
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
if not exist out\pointlights_test mkdir out\pointlights_test
cl /nologo /O2 /MT /W3 /EHsc /Fo:out\pointlights_test\ /Fe:out\pointlights_test\PointLightsOfflineTest.exe ^
   scripts\pointlights_offline_test.cpp src\renderscale.cpp /link /SUBSYSTEM:CONSOLE || (popd & exit /b 1)
pushd out\pointlights_test
.\PointLightsOfflineTest.exe
set RC=!errorlevel!
popd
popd
exit /b !RC!
