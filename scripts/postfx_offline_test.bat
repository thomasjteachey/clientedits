@echo off
setlocal enabledelayedexpansion
rem Build and run the postfx offline test (no game needed): postfx.cpp's
rem real shaders and pass on synthetic edges, on a real D3D9 device.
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
if not exist out\postfx_test mkdir out\postfx_test
cl /nologo /O2 /MT /W3 /EHsc /Fo:out\postfx_test\ /Fe:out\postfx_test\PostFxOfflineTest.exe ^
   scripts\postfx_offline_test.cpp src\renderscale.cpp /link /SUBSYSTEM:CONSOLE || (popd & exit /b 1)
pushd out\postfx_test
.\PostFxOfflineTest.exe
set RC=!errorlevel!
popd
popd
exit /b !RC!
