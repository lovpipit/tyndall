@echo off
rem A plug-in for pluginval only, in its own folder (build-validation): it opens with the samples named by
rem GSS_VALIDATION_SAMPLE_A / _B loaded and a note held, so the host checks reach the analysis and the engine;
rem GSS_VALIDATION_WAIT=1 makes it wait for the analysis as a bounce does; GSS_VALIDATION_LOG names a file
rem each instance adds a line to on closing (blocks, sounding blocks, non-finite, loudest). ARCHITECTURE 11.8.
rem Never shipped or copied to the VST3 folder.
setlocal
set TMP=E:\AudioDev\gss_tmp
set TEMP=E:\AudioDev\gss_tmp
call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
cd /d "E:\AudioDev\granular spectral synth\plugin"
cmake -S . -B build-validation -G Ninja -DCMAKE_BUILD_TYPE=Release -DGSS_VALIDATION_BUILD=ON -DGSS_BUILD_BENCH=OFF >nul || exit /b 3
cmake --build build-validation --target GranularSpectralSynth_VST3 > build-validation\build.log 2>&1
set rc=%errorlevel%
findstr /i /c:"error" /c:"warning C" /c:"FAILED" build-validation\build.log
exit /b %rc%
