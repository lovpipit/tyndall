@echo off
rem Builds the DSP core and its tests with AddressSanitizer (no JUCE) and runs them.
rem Catches heap overruns the normal build would not notice, e.g. in the eight-lane windows.
setlocal
set VSWHERE="%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
set VSPATH=
for /f "usebackq tokens=*" %%i in (`%VSWHERE% -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set VSPATH=%%i
if "%VSPATH%"=="" (
  echo Visual Studio with the C++ tools was not found
  exit /b 1
)
call "%VSPATH%\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
cd /d "%~dp0"
cmake -S . -B build-asan -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo -DGSS_BUILD_PLUGIN=OFF -DGSS_BUILD_BENCH=OFF -DGSS_ASAN=ON || exit /b 1
cmake --build build-asan || exit /b 1
ctest --test-dir build-asan --output-on-failure || exit /b 1
