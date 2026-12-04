@echo off
rem A distribution build: the C++ runtime linked in (no Visual C++ redistributable needed), its own build folder.
rem Exits with the build's own code: 0 only when everything built and the shell's checks passed. The full log is build-dist\build.log.
rem What to ship (ARCHITECTURE 13.6): the VST3 is the assembled folder build-dist\vst3\Tyndall.vst3
rem (the shell + engine-avx2.dll + moduleinfo.json), not the one under GranularSpectralSynth_artefacts (the engine alone).
setlocal
set TMP=E:\AudioDev\gss_tmp
set TEMP=E:\AudioDev\gss_tmp
call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
cd /d "%~dp0.."
cmake -S . -B build-dist -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_POLICY_DEFAULT_CMP0091=NEW "-DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreaded" >nul || exit /b 3
cmake --build build-dist --target gss_vst3 GranularSpectralSynth_Standalone gss_shell_smoke > build-dist\build.log 2>&1
set rc=%errorlevel%
findstr /i /c:"error" /c:"FAILED" build-dist\build.log
if not "%rc%"=="0" echo Distribution build FAILED (exit code %rc%), see build-dist\build.log
if not "%rc%"=="0" exit /b %rc%
rem The shipped binaries themselves: loaded as a host loads them, and read for AVX in what runs before the processor is asked.
ctest --test-dir build-dist -R "gss_shell_smoke|baseline" --output-on-failure >> build-dist\build.log 2>&1
set rc=%errorlevel%
if not "%rc%"=="0" echo The shell's checks FAILED on the distribution build (exit code %rc%), see build-dist\build.log
exit /b %rc%
