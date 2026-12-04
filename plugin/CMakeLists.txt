cmake_minimum_required(VERSION 3.24)
project(GranularSpectralSynth VERSION 0.5.1 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# One rounding per operation, on every compiler. Clang and GCC may fuse a multiply and an add
# into one instruction with one rounding (always there on arm64, with -mfma on x86); MSVC does
# not unless asked (/fp:contract). The plug-in is written and tested against MSVC's arithmetic,
# and it asks "is this exactly 0?" of values a fused rounding leaves a hair beside it: JUCE's
# snapping of a parameter to its steps answers 0.0000015 for 0 on a range from -100 in steps
# of 0.1, and B's share of a layer, a pan, a stretch are then "there" at 0 (the first Mac run:
# five plug-in checks failed, all from this). So: the compiler fuses nothing by itself, in
# JUCE's code neither. (Where the code asks for a fused multiply-add by name, the AVX2 and NEON
# paths of the core and of pffft, it still gets one: those are the same on every compiler.)
# (tests: testParametersOnTheirGrid; test_contract.bat builds the plug-in's tests WITH fusing
# on Windows, where that test and those five checks must fail.)
if(NOT MSVC)
  add_compile_options(-ffp-contract=off)
endif()

option(GSS_BUILD_PLUGIN "Build the JUCE VST3 / Standalone plug-in" ON)
option(GSS_BUILD_BENCH "Build the stage-2 benchmarks" ON)
option(GSS_ASAN "Build the core and its tests with AddressSanitizer" OFF)
option(GSS_FORCE_SCALAR "Build the core without AVX2, to test the portable paths (arm64) on x86" OFF)
option(GSS_VALIDATION_BUILD "A plug-in for pluginval only (tools/build_validation.bat): it opens with a sample loaded and a note held; never shipped" OFF)
include(CTest)

# --- Third-party: pffft (BSD-like licence, extern/pffft) ----------------------------------------
set(GSS_PFFFT_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../extern/pffft")
add_library(gss_pffft STATIC
  ${GSS_PFFFT_DIR}/src/pffft.c
  ${GSS_PFFFT_DIR}/src/pffft_common.c)
target_include_directories(gss_pffft PUBLIC ${GSS_PFFFT_DIR}/include/pffft PRIVATE ${GSS_PFFFT_DIR}/src)
target_compile_definitions(gss_pffft PUBLIC PFFFT_STATIC_DEFINE)
# pffft only uses NEON when told to (and only on arm64); without it Apple Silicon falls back to
# scalar code. Defined unconditionally because universal builds have one CMAKE_SYSTEM_PROCESSOR.
target_compile_definitions(gss_pffft PRIVATE PFFFT_ENABLE_NEON=1)
if(MSVC)
  target_compile_options(gss_pffft PRIVATE /W0)
endif()

# --- JUCE-independent DSP core -------------------------------------------------------------
add_library(gss_core STATIC
  src/core/Scale.cpp
  src/core/dsp/RealFft.cpp
  src/core/dsp/Fog.cpp
  src/core/dsp/Strings.cpp
  src/core/dsp/Glass.cpp
  src/core/dsp/GlassTypes.cpp
  src/core/asset/SlotAsset.cpp
  src/core/asset/KeyDetect.cpp
  src/core/asset/AssetFile.cpp
  src/core/asset/Transients.cpp
  src/core/asset/Nmf.cpp
  src/core/engine/TileEngine.cpp
  src/core/engine/LayerStream.cpp
  src/core/engine/GrainEngine.cpp
  src/core/engine/GrainLevel.cpp
  src/core/engine/TimeBands.cpp
  src/core/engine/Curves.cpp
  src/core/engine/TimeVoice.cpp
  src/core/engine/TransientStream.cpp
  src/core/engine/RealtimeWorkers.cpp
  src/core/engine/Instrument.cpp
  src/core/engine/InstrumentTimeline.cpp
  src/core/engine/InstrumentNoteSetup.cpp
  src/core/engine/InstrumentDisplay.cpp)
target_include_directories(gss_core PUBLIC src)
find_package(Threads REQUIRED)
target_link_libraries(gss_core PUBLIC gss_pffft Threads::Threads)
if(MSVC)
  target_compile_options(gss_core PRIVATE /W4 /permissive- /utf-8)
  # AVX2 (with F16C) for the asset readers. PUBLIC: everything that links the core is built for
  # AVX2 with it (the whole plug-in, its JUCE included), so nothing of it may run before the
  # processor has been asked: the shell and the application's entry below (architecture §13.6).
  if(NOT GSS_FORCE_SCALAR)
    target_compile_options(gss_core PUBLIC /arch:AVX2)
  endif()
else()
  target_compile_options(gss_core PRIVATE -Wall -Wextra -Wpedantic)
  # Not for universal macOS builds: the flags would reach the arm64 slice too.
  if(CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64|AMD64" AND NOT CMAKE_OSX_ARCHITECTURES MATCHES "arm64" AND NOT GSS_FORCE_SCALAR)
    target_compile_options(gss_core PUBLIC -mavx2 -mf16c -mfma)
  endif()
endif()
if(GSS_ASAN)
  foreach(target gss_core gss_pffft)
    if(MSVC)
      target_compile_options(${target} PUBLIC /fsanitize=address /Zi)
    else()
      target_compile_options(${target} PUBLIC -fsanitize=address -fno-omit-frame-pointer)
      target_link_options(${target} PUBLIC -fsanitize=address)
    endif()
  endforeach()
endif()

if(BUILD_TESTING)
  add_executable(gss_core_tests tests/CoreTests.cpp)
  target_link_libraries(gss_core_tests PRIVATE gss_core)
  if(MSVC)
    target_compile_options(gss_core_tests PRIVATE /W4 /permissive- /utf-8)
  else()
    target_compile_options(gss_core_tests PRIVATE -Wall -Wextra -Wpedantic)
    # (The tests' small lambdas name what they read, the constants among it: clang counts those.)
    target_compile_options(gss_core_tests PRIVATE $<$<CXX_COMPILER_ID:Clang,AppleClang>:-Wno-unused-lambda-capture>)
  endif()
  target_compile_definitions(gss_core_tests PRIVATE GSS_TEST_DATA_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/golden")
  add_test(NAME gss_core_tests COMMAND gss_core_tests)
endif()

# --- Plug-in ----------------------------------------------------------------------------------
if(GSS_BUILD_PLUGIN)
  set(GSS_JUCE_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../.deps/JUCE" CACHE PATH "Local JUCE checkout")
  if(NOT EXISTS "${GSS_JUCE_SOURCE_DIR}/CMakeLists.txt")
    message(FATAL_ERROR "JUCE not found at ${GSS_JUCE_SOURCE_DIR}")
  endif()
  add_subdirectory("${GSS_JUCE_SOURCE_DIR}" "${CMAKE_BINARY_DIR}/juce" EXCLUDE_FROM_ALL)

  # The product: Tyndall, by Marlou Audio (named 2026-11-13, ARCHITECTURE 13.19; the targets and
  # the code keep their working names, GranularSpectralSynth / gss). Another name, vendor or code
  # is another plug-in to every host: projects saved with the one before do not find it.
  set(GSS_PRODUCT_NAME "Tyndall")
  # The whole plug-in as the file the shell loads (below), next to the shell in the VST3 folder.
  set(GSS_ENGINE_FILE "engine-avx2.dll")

  # macOS: an AU too. It is the format Logic takes, and the only one in which a host can give the
  # plug-in its audio workgroup (ARCHITECTURE 13.35: the VST3 interface has no word for it).
  set(GSS_FORMATS VST3 Standalone)
  if(APPLE)
    list(APPEND GSS_FORMATS AU)
  endif()
  juce_add_plugin(GranularSpectralSynth
    COMPANY_NAME "Marlou Audio"
    BUNDLE_ID com.marlouaudio.tyndall
    PLUGIN_MANUFACTURER_CODE Marl
    PLUGIN_CODE Tynd
    FORMATS ${GSS_FORMATS}
    PRODUCT_NAME "${GSS_PRODUCT_NAME}"
    IS_SYNTH TRUE
    NEEDS_MIDI_INPUT TRUE
    NEEDS_MIDI_OUTPUT FALSE
    IS_MIDI_EFFECT FALSE
    COPY_PLUGIN_AFTER_BUILD FALSE
    VST3_CATEGORIES Instrument Synth Sampler)

  # The interface's font (stage 4, ART_DIRECTION §5): Inter, SIL OFL 1.1 (resources/fonts/Inter-LICENSE.txt), embedded.
  juce_add_binary_data(gss_fonts NAMESPACE GssFonts SOURCES resources/fonts/Inter-Regular.ttf resources/fonts/Inter-SemiBold.ttf)

  target_sources(GranularSpectralSynth PRIVATE
    src/plugin/PluginProcessor.cpp src/plugin/ProcessorParameters.cpp src/plugin/ProcessorState.cpp src/plugin/ProcessorAnalysis.cpp
    src/plugin/PluginEditor.cpp src/plugin/EditorContent.cpp src/plugin/EditorLayout.cpp src/plugin/EditorRefresh.cpp src/plugin/EditorMacros.cpp src/plugin/EditorRoutes.cpp src/plugin/EditorPresets.cpp src/plugin/EditorSimple.cpp src/plugin/EditorScene.cpp
    src/plugin/ThreadPriority.cpp
    src/plugin/Ui.cpp src/plugin/Theme.cpp src/plugin/Settings.cpp src/plugin/MacroLinks.cpp src/plugin/ProcessorParts.cpp src/plugin/TrackStrip.cpp src/plugin/GrainGlimpse.cpp
    src/plugin/VisualModel.cpp src/plugin/Layout.cpp
    src/plugin/ResinRenderer.cpp src/plugin/LiveLight.cpp src/plugin/SpaceView.cpp src/plugin/SpaceObjects.cpp
    src/plugin/SpaceWidgets.cpp src/plugin/SpaceControls.cpp
    src/plugin/SpaceBuildSpace.cpp src/plugin/SpaceBuildFx.cpp src/plugin/SpacePanelStrip.cpp
    src/plugin/AnalysisCache.cpp src/plugin/TestRecorder.cpp)

  target_compile_definitions(GranularSpectralSynth PUBLIC
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    JUCE_VST3_CAN_REPLACE_VST2=0
    JUCE_USE_MP3AUDIOFORMAT=1)

  target_link_libraries(GranularSpectralSynth
    PRIVATE
      gss_core
      juce::juce_audio_utils
      juce::juce_dsp
      juce::juce_opengl
      gss_fonts
    PUBLIC
      juce::juce_recommended_config_flags
      juce::juce_recommended_lto_flags
      juce::juce_recommended_warning_flags)
  if(MSVC)
    target_compile_options(GranularSpectralSynth PRIVATE /utf-8)
  endif()
  if(GSS_VALIDATION_BUILD)
    target_compile_definitions(GranularSpectralSynth PRIVATE GSS_VALIDATION_BUILD=1)
  endif()

  # The factory's presets (2026-11-23): in the bundle's Resources/Presets, where the plug-in reads
  # them (GssAudioProcessor::factoryPresetFolder). Windows: the assembled VST3 (below) gets them;
  # elsewhere each bundle JUCE makes, and beside the application.
  set(GSS_FACTORY_PRESETS "${CMAKE_CURRENT_SOURCE_DIR}/presets/Factory")
  if(NOT MSVC)
    foreach(format IN LISTS GSS_FORMATS)
      if(format STREQUAL "Standalone")
        continue()
      endif()
      add_custom_command(TARGET GranularSpectralSynth_${format} POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_directory "${GSS_FACTORY_PRESETS}" "$<TARGET_BUNDLE_DIR:GranularSpectralSynth_${format}>/Contents/Resources/Presets"
        VERBATIM)
    endforeach()
  endif()
  if(APPLE)
    # (the application a bundle too: found as the plug-ins' are, in Contents/Resources)
    add_custom_command(TARGET GranularSpectralSynth_Standalone POST_BUILD
      COMMAND ${CMAKE_COMMAND} -E copy_directory "${GSS_FACTORY_PRESETS}" "$<TARGET_BUNDLE_DIR:GranularSpectralSynth_Standalone>/Contents/Resources/Presets"
      VERBATIM)
  else()
    add_custom_command(TARGET GranularSpectralSynth_Standalone POST_BUILD
      COMMAND ${CMAKE_COMMAND} -E copy_directory "${GSS_FACTORY_PRESETS}" "$<TARGET_FILE_DIR:GranularSpectralSynth_Standalone>/Presets"
      VERBATIM)
  endif()

endif()

# --- A processor without AVX2 (architecture §13.6) ----------------------------------------------
# Everything above is built for AVX2, so on a processor without it the plug-in would stop with an
# illegal instruction somewhere in its first call. What a host loads is therefore the shell: a
# second, small plug-in with the same identity, built for any 64-bit processor. It asks the
# processor; where the engine can run it loads it (the VST3 above, as GSS_ENGINE_FILE next to it)
# and hands the host's calls on; where it cannot it is a silent plug-in that says why.
# The application asks in its entry point, before the C++ runtime starts.
# (Windows only so far. pluginval's build, tools/build_validation.bat, uses the engine directly.)
if(GSS_BUILD_PLUGIN AND MSVC AND NOT GSS_FORCE_SCALAR)
  set(GSS_HAS_SHELL TRUE)
  juce_add_plugin(GssShell
    COMPANY_NAME "Marlou Audio"
    BUNDLE_ID com.marlouaudio.tyndall
    PLUGIN_MANUFACTURER_CODE Marl
    PLUGIN_CODE Tynd
    FORMATS VST3
    PRODUCT_NAME "${GSS_PRODUCT_NAME}"
    IS_SYNTH TRUE
    NEEDS_MIDI_INPUT TRUE
    NEEDS_MIDI_OUTPUT FALSE
    IS_MIDI_EFFECT FALSE
    COPY_PLUGIN_AFTER_BUILD FALSE
    VST3_AUTO_MANIFEST FALSE
    VST3_CATEGORIES Instrument Synth Sampler)
  target_sources(GssShell PRIVATE src/shell/Notice.cpp src/shell/NoticeMain.cpp)
  target_include_directories(GssShell PRIVATE src)
  # (The same as the engine's wherever a definition reaches what the host is told: the class ids.)
  target_compile_definitions(GssShell PUBLIC
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    JUCE_VST3_CAN_REPLACE_VST2=0
    GSS_ENGINE_FILE="${GSS_ENGINE_FILE}")
  target_link_libraries(GssShell
    PRIVATE
      juce::juce_audio_processors
      juce::juce_gui_basics
      gss_fonts
    PUBLIC
      juce::juce_recommended_config_flags
      juce::juce_recommended_lto_flags
      juce::juce_recommended_warning_flags)
  target_compile_options(GssShell PRIVATE /utf-8)

  # The module's three entry points are the shell's own (ShellEntry.cpp); JUCE's, which serve the
  # notice, are compiled under other names.
  target_sources(GssShell_VST3 PRIVATE src/shell/ShellEntry.cpp)
  target_include_directories(GssShell_VST3 PRIVATE src)
  target_compile_definitions(GssShell_VST3 PRIVATE
    GetPluginFactory=gssNoticeGetPluginFactory
    InitDll=gssNoticeInitDll
    ExitDll=gssNoticeExitDll)
  target_compile_options(GssShell_VST3 PRIVATE /utf-8)
  # Maps: tools/check_baseline.py reads which object every function came from.
  target_link_options(GssShell_VST3 PRIVATE "/MAP:${CMAKE_BINARY_DIR}/GssShell.map")
  target_link_options(GranularSpectralSynth_VST3 PRIVATE "/MAP:${CMAKE_BINARY_DIR}/GssEngine.map")

  # The application: its entry point is the question (StandaloneGate.cpp), compiled on its own
  # without AVX2 and without the stack check the runtime has not set up yet.
  add_library(gss_standalone_gate OBJECT src/shell/StandaloneGate.cpp)
  target_include_directories(gss_standalone_gate PRIVATE src)
  target_compile_definitions(gss_standalone_gate PRIVATE GSS_PRODUCT_NAME="${GSS_PRODUCT_NAME}")
  target_compile_options(gss_standalone_gate PRIVATE /W4 /permissive- /utf-8 /GS-)
  target_sources(GranularSpectralSynth_Standalone PRIVATE $<TARGET_OBJECTS:gss_standalone_gate>)
  target_link_options(GranularSpectralSynth_Standalone PRIVATE /ENTRY:gssStandaloneEntry "/MAP:${CMAKE_BINARY_DIR}/GssStandalone.map")

  # The VST3 as it is installed and shipped: the shell under the plug-in's name, the engine next to
  # it, and the engine's description of itself for hosts that read it instead of loading.
  set(GSS_VST3_DIR "${CMAKE_BINARY_DIR}/vst3/${GSS_PRODUCT_NAME}.vst3")
  set(GSS_VST3_FILE "${GSS_VST3_DIR}/Contents/x86_64-win/${GSS_PRODUCT_NAME}.vst3")
  add_custom_target(gss_vst3 ALL
    COMMAND ${CMAKE_COMMAND} -E make_directory "${GSS_VST3_DIR}/Contents/x86_64-win" "${GSS_VST3_DIR}/Contents/Resources"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:GssShell_VST3>" "${GSS_VST3_FILE}"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:GranularSpectralSynth_VST3>" "${GSS_VST3_DIR}/Contents/x86_64-win/${GSS_ENGINE_FILE}"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE_DIR:GranularSpectralSynth_VST3>/../Resources/moduleinfo.json"
            "${GSS_VST3_DIR}/Contents/Resources/moduleinfo.json"
    COMMAND ${CMAKE_COMMAND} -E copy_directory "${GSS_FACTORY_PRESETS}" "${GSS_VST3_DIR}/Contents/Resources/Presets"
    DEPENDS GssShell_VST3 GranularSpectralSynth_VST3
    COMMENT "Assembling ${GSS_PRODUCT_NAME}.vst3 (shell + engine)"
    VERBATIM)
  add_dependencies(gss_vst3 GssShell_VST3 GranularSpectralSynth_VST3)

  if(BUILD_TESTING)
    # The assembled VST3 loaded the way a host loads it: with AVX2 pretended away, as it is, and
    # with the engine's file missing.
    add_executable(gss_shell_smoke tests/ShellSmoke.cpp)
    target_include_directories(gss_shell_smoke PRIVATE src)
    target_include_directories(gss_shell_smoke SYSTEM PRIVATE "${GSS_JUCE_SOURCE_DIR}/modules/juce_audio_processors_headless/format_types/VST3_SDK")
    target_compile_options(gss_shell_smoke PRIVATE /W4 /permissive- /utf-8)
    add_dependencies(gss_shell_smoke gss_vst3)
    add_test(NAME gss_shell_smoke COMMAND gss_shell_smoke "${GSS_VST3_FILE}" "${GSS_ENGINE_FILE}")

    # No machine without AVX2 to try it on, so the disassembly is read instead: nothing of the
    # shell's own (the C++ runtime's dispatched routines aside) may use AVX or later, and neither
    # may the application's entry. And the reader is shown the engine, where it has to find them.
    find_package(Python3 COMPONENTS Interpreter)
    if(Python3_FOUND)
      get_filename_component(GSS_MSVC_TOOLS_DIR "${CMAKE_LINKER}" DIRECTORY)
      set(GSS_CHECK_BASELINE Python3::Interpreter "${CMAKE_CURRENT_SOURCE_DIR}/tools/check_baseline.py" --dumpbin "${GSS_MSVC_TOOLS_DIR}/dumpbin.exe")
      add_test(NAME gss_shell_baseline
               COMMAND ${GSS_CHECK_BASELINE} --map "${CMAKE_BINARY_DIR}/GssShell.map" "${GSS_VST3_FILE}")
      add_test(NAME gss_standalone_entry_baseline
               COMMAND ${GSS_CHECK_BASELINE} --map "${CMAKE_BINARY_DIR}/GssStandalone.map" --entry gssStandaloneEntry --object StandaloneGate
                       "$<TARGET_FILE:GranularSpectralSynth_Standalone>")
      add_test(NAME gss_baseline_check_finds_avx2
               COMMAND ${GSS_CHECK_BASELINE} --map "${CMAKE_BINARY_DIR}/GssEngine.map" --expect-wide "$<TARGET_FILE:GranularSpectralSynth_VST3>")
    else()
      message(WARNING "Python 3 not found: the baseline checks of the shell (tools/check_baseline.py) are not registered as tests")
    endif()
  endif()
endif()

# --- Plug-in tests: the processor headless (loading, analysis hand-over, MIDI, state) ---------
if(GSS_BUILD_PLUGIN)
  # The processor's sources compiled into the test itself (the plug-in's shared code keeps its
  # JUCE modules private).
  juce_add_console_app(gss_plugin_tests PRODUCT_NAME "gss_plugin_tests")
  target_sources(gss_plugin_tests PRIVATE
    tests/PluginTests.cpp
    bench/BenchAutomation.cpp
    src/plugin/PluginProcessor.cpp src/plugin/ProcessorParameters.cpp src/plugin/ProcessorState.cpp src/plugin/ProcessorAnalysis.cpp
    src/plugin/PluginEditor.cpp src/plugin/EditorContent.cpp src/plugin/EditorLayout.cpp src/plugin/EditorRefresh.cpp src/plugin/EditorMacros.cpp src/plugin/EditorRoutes.cpp src/plugin/EditorPresets.cpp src/plugin/EditorSimple.cpp src/plugin/EditorScene.cpp
    src/plugin/ThreadPriority.cpp
    src/plugin/Ui.cpp src/plugin/Theme.cpp src/plugin/Settings.cpp src/plugin/MacroLinks.cpp src/plugin/ProcessorParts.cpp src/plugin/TrackStrip.cpp src/plugin/GrainGlimpse.cpp
    src/plugin/VisualModel.cpp src/plugin/Layout.cpp
    src/plugin/ResinRenderer.cpp src/plugin/LiveLight.cpp src/plugin/SpaceView.cpp src/plugin/SpaceObjects.cpp
    src/plugin/SpaceWidgets.cpp src/plugin/SpaceControls.cpp
    src/plugin/SpaceBuildSpace.cpp src/plugin/SpaceBuildFx.cpp src/plugin/SpacePanelStrip.cpp
    src/plugin/AnalysisCache.cpp src/plugin/TestRecorder.cpp
    src/shell/Notice.cpp)
  if(APPLE)
    target_sources(gss_plugin_tests PRIVATE tests/MacWorkgroup.mm)  # a real audio workgroup for testHelpersWorkgroup
  endif()
  target_include_directories(gss_plugin_tests PRIVATE src)
  target_compile_definitions(gss_plugin_tests PRIVATE JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JUCE_USE_MP3AUDIOFORMAT=1 JUCE_MODAL_LOOPS_PERMITTED=1
                             JucePlugin_Name="${GSS_PRODUCT_NAME}" JucePlugin_VersionString="${PROJECT_VERSION}"
                             GSS_ENGINE_FILE="${GSS_ENGINE_FILE}")
  target_link_libraries(gss_plugin_tests PRIVATE gss_core gss_fonts juce::juce_audio_utils juce::juce_dsp juce::juce_opengl
                        juce::juce_recommended_config_flags juce::juce_recommended_lto_flags)
  if(MSVC)
    target_compile_options(gss_plugin_tests PRIVATE /utf-8)
  endif()
  add_test(NAME gss_plugin_tests COMMAND gss_plugin_tests)
endif()

# --- The visualization on its own (S3-8): the GPU renderer with a synthetic scene, saving PNGs ---
if(GSS_BUILD_PLUGIN)
  juce_add_gui_app(gss_view_demo PRODUCT_NAME "gss_view_demo")
  target_sources(gss_view_demo PRIVATE demo/ViewDemo.cpp src/plugin/VisualModel.cpp src/plugin/Layout.cpp src/plugin/ResinRenderer.cpp)
  target_include_directories(gss_view_demo PRIVATE src)
  target_compile_definitions(gss_view_demo PRIVATE JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JucePlugin_Name="gss_view_demo")
  target_link_libraries(gss_view_demo PRIVATE gss_core juce::juce_audio_utils juce::juce_dsp juce::juce_opengl
                        juce::juce_recommended_config_flags juce::juce_recommended_lto_flags)
  if(MSVC)
    target_compile_options(gss_view_demo PRIVATE /utf-8)
  endif()
endif()

# --- Benchmarks (stage 2 measurements K1..K9) --------------------------------------------------
if(GSS_BUILD_PLUGIN AND GSS_BUILD_BENCH)
  juce_add_console_app(gss_bench_fft PRODUCT_NAME "gss_bench_fft")
  target_sources(gss_bench_fft PRIVATE bench/BenchFft.cpp)
  target_compile_definitions(gss_bench_fft PRIVATE JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0)
  target_link_libraries(gss_bench_fft PRIVATE gss_core juce::juce_core juce::juce_dsp
                        juce::juce_recommended_config_flags juce::juce_recommended_lto_flags)
  if(MSVC)
    target_compile_options(gss_bench_fft PRIVATE /utf-8)
  endif()

  juce_add_console_app(gss_bench_tiles PRODUCT_NAME "gss_bench_tiles")
  target_sources(gss_bench_tiles PRIVATE bench/BenchTiles.cpp)
  target_compile_definitions(gss_bench_tiles PRIVATE JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0)
  target_link_libraries(gss_bench_tiles PRIVATE gss_core juce::juce_core juce::juce_audio_formats
                        juce::juce_recommended_config_flags juce::juce_recommended_lto_flags)
  if(MSVC)
    target_compile_options(gss_bench_tiles PRIVATE /utf-8)
  endif()

  juce_add_console_app(gss_bench_grains PRODUCT_NAME "gss_bench_grains")
  target_sources(gss_bench_grains PRIVATE bench/BenchGrains.cpp)
  target_compile_definitions(gss_bench_grains PRIVATE JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0)
  target_link_libraries(gss_bench_grains PRIVATE gss_core juce::juce_core juce::juce_audio_formats
                        juce::juce_recommended_config_flags juce::juce_recommended_lto_flags)
  if(MSVC)
    target_compile_options(gss_bench_grains PRIVATE /utf-8)
  endif()

  juce_add_console_app(gss_bench_noteon PRODUCT_NAME "gss_bench_noteon")
  target_sources(gss_bench_noteon PRIVATE bench/BenchNoteOn.cpp)
  target_compile_definitions(gss_bench_noteon PRIVATE JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0)
  target_link_libraries(gss_bench_noteon PRIVATE gss_core juce::juce_core juce::juce_audio_formats
                        juce::juce_recommended_config_flags juce::juce_recommended_lto_flags)
  if(MSVC)
    target_compile_options(gss_bench_noteon PRIVATE /utf-8)
  endif()

  juce_add_console_app(gss_render_onsets PRODUCT_NAME "gss_render_onsets")
  target_sources(gss_render_onsets PRIVATE bench/RenderOnsets.cpp)
  target_compile_definitions(gss_render_onsets PRIVATE JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0)
  target_link_libraries(gss_render_onsets PRIVATE gss_core juce::juce_core juce::juce_audio_formats
                        juce::juce_recommended_config_flags juce::juce_recommended_lto_flags)
  if(MSVC)
    target_compile_options(gss_render_onsets PRIVATE /utf-8)
  endif()

  juce_add_console_app(gss_bench_instrument PRODUCT_NAME "gss_bench_instrument")
  target_sources(gss_bench_instrument PRIVATE bench/BenchInstrument.cpp)
  target_compile_definitions(gss_bench_instrument PRIVATE JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0)
  target_link_libraries(gss_bench_instrument PRIVATE gss_core juce::juce_core juce::juce_audio_formats
                        juce::juce_recommended_config_flags juce::juce_recommended_lto_flags)
  if(MSVC)
    target_compile_options(gss_bench_instrument PRIVATE /utf-8)
  endif()

  juce_add_console_app(gss_bench_combos PRODUCT_NAME "gss_bench_combos")
  target_sources(gss_bench_combos PRIVATE bench/BenchCombos.cpp)
  target_compile_definitions(gss_bench_combos PRIVATE JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0)
  target_link_libraries(gss_bench_combos PRIVATE gss_core juce::juce_core juce::juce_audio_formats
                        juce::juce_recommended_config_flags juce::juce_recommended_lto_flags)
  if(MSVC)
    target_compile_options(gss_bench_combos PRIVATE /utf-8)
  endif()

  juce_add_console_app(gss_bench_memory PRODUCT_NAME "gss_bench_memory")
  target_sources(gss_bench_memory PRIVATE bench/BenchMemory.cpp)
  target_compile_definitions(gss_bench_memory PRIVATE JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0)
  target_link_libraries(gss_bench_memory PRIVATE gss_core juce::juce_core juce::juce_audio_formats
                        juce::juce_recommended_config_flags juce::juce_recommended_lto_flags)
  if(MSVC)
    target_compile_options(gss_bench_memory PRIVATE /utf-8)
    target_link_libraries(gss_bench_memory PRIVATE psapi)
  endif()

  juce_add_console_app(gss_bench_analysis PRODUCT_NAME "gss_bench_analysis")
  target_sources(gss_bench_analysis PRIVATE bench/BenchAnalysis.cpp)
  target_compile_definitions(gss_bench_analysis PRIVATE JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0)
  target_link_libraries(gss_bench_analysis PRIVATE gss_core juce::juce_core juce::juce_audio_formats
                        juce::juce_recommended_config_flags juce::juce_recommended_lto_flags)
  if(MSVC)
    target_compile_options(gss_bench_analysis PRIVATE /utf-8)
    target_link_libraries(gss_bench_analysis PRIVATE psapi)
  endif()

  juce_add_console_app(gss_render_compare PRODUCT_NAME "gss_render_compare")
  target_sources(gss_render_compare PRIVATE bench/RenderCompare.cpp)
  target_compile_definitions(gss_render_compare PRIVATE JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0)
  target_link_libraries(gss_render_compare PRIVATE gss_core juce::juce_core juce::juce_audio_formats
                        juce::juce_recommended_config_flags juce::juce_recommended_lto_flags)
  if(MSVC)
    target_compile_options(gss_render_compare PRIVATE /utf-8)
  endif()

  juce_add_console_app(gss_bench_layers PRODUCT_NAME "gss_bench_layers")
  target_sources(gss_bench_layers PRIVATE bench/BenchLayers.cpp)
  target_compile_definitions(gss_bench_layers PRIVATE JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0)
  target_link_libraries(gss_bench_layers PRIVATE gss_core juce::juce_core juce::juce_audio_formats
                        juce::juce_recommended_config_flags juce::juce_recommended_lto_flags)
  if(MSVC)
    target_compile_options(gss_bench_layers PRIVATE /utf-8)
  endif()
endif()
