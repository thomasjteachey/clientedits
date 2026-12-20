@echo off
setlocal enabledelayedexpansion
rem Build and run the lighting offline test (no game needed): lighting.cpp's
rem real shaders and pass setup on a synthetic ground + box scene.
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
if not exist out\lighting_test mkdir out\lighting_test
cl /nologo /O2 /MT /W3 /EHsc /Fo:out\lighting_test\ /Fe:out\lighting_test\LightingOfflineTest.exe ^
   scripts\lighting_offline_test.cpp src\renderscale.cpp /link /SUBSYSTEM:CONSOLE /MAP:out\lighting_test\LightingOfflineTest.map || (popd & exit /b 1)
pushd out\lighting_test
rem "bench" as the argument: GPU time per quality level instead of the checks
if "%~1"=="bench" (
  .\LightingOfflineTest.exe bench
  popd
  popd
  exit /b !errorlevel!
)
.\LightingOfflineTest.exe
set RC=!errorlevel!
.\LightingOfflineTest.exe low
if errorlevel 1 set RC=1
popd
popd
exit /b !RC!
