@echo off
setlocal enabledelayedexpansion
rem Build and run the materials offline test (no game needed): materials.cpp's
rem real shaders and pass on a striped wall, on a real D3D9 device.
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
if not exist out\materials_test mkdir out\materials_test
cl /nologo /O2 /MT /W3 /EHsc /Fo:out\materials_test\ /Fe:out\materials_test\MaterialsOfflineTest.exe ^
   scripts\materials_offline_test.cpp scripts\normalmaps_offline_part.cpp /link /SUBSYSTEM:CONSOLE || (popd & exit /b 1)
pushd out\materials_test
.\MaterialsOfflineTest.exe
set RC=!errorlevel!
popd
popd
exit /b !RC!
