@echo off
rem Builds the plug-in's tests with fused multiply-adds (/fp:contract: one rounding for a product
rem and a sum, what clang does by itself on Apple Silicon) and runs the test that must catch it.
rem The real builds do not fuse (CMakeLists.txt: -ffp-contract=off off Windows; MSVC never does
rem unless asked), so here testParametersOnTheirGrid has to FAIL: that is this script's success.
rem Also the way to see a Mac's rounding on this machine: the first Mac run's five failures
rem were the same five here, line for line. Any other test, by name:
rem   build-contract\gss_plugin_tests_artefacts\Release\gss_plugin_tests.exe testABPlugin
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
set CL=/fp:contract
cmake -S . -B build-contract -G Ninja -DCMAKE_BUILD_TYPE=Release -DGSS_BUILD_BENCH=OFF || exit /b 1
cmake --build build-contract --target gss_plugin_tests || exit /b 1
set OUT=build-contract\test_contract_output.txt
build-contract\gss_plugin_tests_artefacts\Release\gss_plugin_tests.exe testParametersOnTheirGrid > "%OUT%" 2>&1
set RESULT=%errorlevel%
type "%OUT%"
rem (The test ran to its end and it was its own check that failed: not a crash, not a test gone.)
findstr /C:"parameters on their grid:" "%OUT%" >nul || goto :notrun
findstr /C:"FAILED (1 failures)" "%OUT%" >nul || goto :passed
if not "%RESULT%"=="1" goto :notrun
echo As it should be: with fused rounding the parameters miss their grid, and the test says so.
exit /b 0
:passed
echo The test passed WITH fused rounding: it no longer catches what it is there for.
exit /b 1
:notrun
echo The test did not run to its end (exit %RESULT%): nothing is shown either way.
exit /b 1
