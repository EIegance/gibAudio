cmake_minimum_required(VERSION 3.24)
project(gibAudio VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")  # static CRT: no redist needed

if(MSVC)
  add_compile_options(/permissive- /utf-8 /Zc:__cplusplus /MP)
  add_compile_options($<$<CONFIG:Release,RelWithDebInfo>:/O2>)
  add_compile_definitions(NOMINMAX WIN32_LEAN_AND_MEAN UNICODE _UNICODE _CRT_SECURE_NO_WARNINGS)
endif()

# ---------------------------------------------------------------- dependencies
include(FetchContent)
FetchContent_Declare(imgui
  GIT_REPOSITORY https://github.com/ocornut/imgui.git
  GIT_TAG        v1.91.8
  GIT_SHALLOW    TRUE)
FetchContent_MakeAvailable(imgui)

add_library(imgui STATIC
  ${imgui_SOURCE_DIR}/imgui.cpp
  ${imgui_SOURCE_DIR}/imgui_draw.cpp
  ${imgui_SOURCE_DIR}/imgui_tables.cpp
  ${imgui_SOURCE_DIR}/imgui_widgets.cpp
  ${imgui_SOURCE_DIR}/backends/imgui_impl_win32.cpp
  ${imgui_SOURCE_DIR}/backends/imgui_impl_dx11.cpp)
target_include_directories(imgui PUBLIC ${imgui_SOURCE_DIR} ${imgui_SOURCE_DIR}/backends)
target_compile_options(imgui PRIVATE /W0)

# RNNoise (Xiph, BSD-3-Clause): the AI noise removal stage. The release tarball ships the
# trained model (rnnoise_data.c). Pinned by hash.
FetchContent_Declare(rnnoise
  URL      https://github.com/xiph/rnnoise/releases/download/v0.2/rnnoise-0.2.tar.gz
  URL_HASH SHA256=90fce4b00b9ff24c08dbfe31b82ffd43bae383d85c5535676d28b0a2b11c0d37)
FetchContent_MakeAvailable(rnnoise)
set(RNN ${rnnoise_SOURCE_DIR}/src)
add_library(rnnoise STATIC
  ${RNN}/denoise.c ${RNN}/rnn.c ${RNN}/pitch.c ${RNN}/kiss_fft.c ${RNN}/celt_lpc.c
  ${RNN}/nnet.c ${RNN}/nnet_default.c ${RNN}/parse_lpcnet_weights.c
  ${RNN}/rnnoise_data.c ${RNN}/rnnoise_tables.c)
target_include_directories(rnnoise PUBLIC ${rnnoise_SOURCE_DIR}/include PRIVATE ${RNN})
target_compile_definitions(rnnoise PUBLIC RNNOISE_EXPORT= PRIVATE __SSE2__=1)   # x64: SSE2 is baseline; MSVC does not define it
target_compile_options(rnnoise PRIVATE /W0 $<$<CONFIG:Release,RelWithDebInfo>:/fp:fast>)

# Strict warnings for our own code only.
add_library(gib_warnings INTERFACE)
target_compile_options(gib_warnings INTERFACE /W4 /WX)

# ---------------------------------------------------------------- DSP core
add_library(gibdsp STATIC
  src/dsp/Biquad.cpp
  src/dsp/Denoiser.cpp
  src/dsp/AiDenoise.cpp
  src/dsp/Resampler.cpp
  src/dsp/Gate.cpp
  src/dsp/Equalizer.cpp
  src/dsp/Compressor.cpp
  src/dsp/Oversampler.cpp
  src/dsp/Saturator.cpp
  src/dsp/VoiceChain.cpp
  src/dsp/Playback.cpp
  src/dsp/Enhance.cpp
  src/dsp/EqImport.cpp
  src/engine/ParamsIO.cpp
  src/engine/SharedSection.cpp
  src/engine/PlaybackShared.cpp)
target_include_directories(gibdsp PUBLIC src)
target_link_libraries(gibdsp PUBLIC gib_warnings rnnoise advapi32 shell32 ole32)

# ---------------------------------------------------------------- APO (loaded by audiodg.exe)
add_library(gibAudioApo SHARED
  src/apo/GibApo.cpp
  src/apo/Dll.cpp
  src/apo/gibAudioApo.def)
target_link_libraries(gibAudioApo PRIVATE gibdsp propsys)

add_executable(apo_host_test tests/apo_host_test.cpp)
target_link_libraries(apo_host_test PRIVATE gibdsp ole32 propsys)
add_dependencies(apo_host_test gibAudioApo)

# Elevated configurator: install/uninstall the APO on endpoints.
add_executable(gibAudioApoSetup src/apo/ApoSetup.cpp src/apo/ApoSetup.manifest)
target_link_libraries(gibAudioApoSetup PRIVATE gib_warnings advapi32 ole32 shell32 uuid version)
target_link_options(gibAudioApoSetup PRIVATE /MANIFESTUAC:NO)   # UAC level comes from ApoSetup.manifest (asInvoker)
add_dependencies(gibAudioApoSetup gibAudioApo)

# Console check of a live APO install: is it loaded, processing, what levels.
add_executable(apo_monitor tests/apo_monitor.cpp src/host/ApoClient.cpp)
target_link_libraries(apo_monitor PRIVATE gibdsp)

# ---------------------------------------------------------------- app
option(GIB_BUILD_APP "Build the gibAudio app (UI + WASAPI host)" ON)
if(GIB_BUILD_APP)
file(GLOB GIB_UI_SOURCES CONFIGURE_DEPENDS src/ui/*.cpp)
add_executable(gibAudio WIN32
  src/host/WasapiEngine.cpp
  src/host/DemoSource.cpp
  src/host/ApoClient.cpp
  src/host/PlaybackClient.cpp
  src/host/MicProbe.cpp
  src/ui/res/app.rc
  ${GIB_UI_SOURCES})
target_link_libraries(gibAudio PRIVATE gibdsp imgui d3d11 dxgi avrt ole32 windowscodecs comdlg32 shell32)
# Version shown in the app, on the exe's Details tab and in the installer's name.
set(GIB_VERSION_LABEL "${PROJECT_VERSION}-beta.1")
configure_file(src/version.h.in ${CMAKE_BINARY_DIR}/generated/gib_version.h @ONLY)
target_include_directories(gibAudio PRIVATE ${CMAKE_BINARY_DIR}/generated ${CMAKE_SOURCE_DIR}/src/ui/res)
# Factory presets ship next to the exe.
add_custom_command(TARGET gibAudio POST_BUILD
  COMMAND ${CMAKE_COMMAND} -E copy_directory ${CMAKE_SOURCE_DIR}/presets $<TARGET_FILE_DIR:gibAudio>/presets)
endif()

# ---------------------------------------------------------------- tests / bench
add_executable(gibdsp_tests tests/dsp_tests.cpp)
target_link_libraries(gibdsp_tests PRIVATE gibdsp)
target_compile_definitions(gibdsp_tests PRIVATE GIB_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
# Drive module (Saturator): every style, smoothing, latency, presets, CPU per style.
add_executable(drive_tests tests/drive_tests.cpp)
target_link_libraries(drive_tests PRIVATE gibdsp)
target_compile_definitions(drive_tests PRIVATE GIB_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
add_executable(gibdsp_bench tests/dsp_bench.cpp)
target_link_libraries(gibdsp_bench PRIVATE gibdsp)
# Renders the synthetic voice through every preset and reports loudness/GR.
add_executable(preset_loudness tests/preset_loudness.cpp)
target_link_libraries(preset_loudness PRIVATE gibdsp)
target_compile_definitions(preset_loudness PRIVATE GIB_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
# Playback EQ: DSP, text format, Peace / Equalizer APO import.
add_executable(playback_tests tests/playback_tests.cpp)
target_link_libraries(playback_tests PRIVATE gibdsp)
target_compile_definitions(playback_tests PRIVATE GIB_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
# Playback enhancements (virtual speakers, footsteps, leveler, width): zero latency, CPU.
add_executable(ai_denoise_tests tests/ai_denoise_tests.cpp)
target_link_libraries(ai_denoise_tests PRIVATE gibdsp)

add_executable(enhance_tests tests/enhance_tests.cpp)
target_link_libraries(enhance_tests PRIVATE gibdsp)
