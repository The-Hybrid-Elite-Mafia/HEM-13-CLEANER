# =============================================================================
#  HEM-13-CLEANER — 13-Stem Multi-Analysis Rack (The Hybrid Elite Mafia)
#  C++23, zero-JUCE, built on vendored Hybrid Core 2.0 (vendor/hybridcore).
#  Targets:
#    hem13_core          static library: manifest, bridge, 8 engines, sensors, advisor, presets
#    hem13_ui            static library: instanced-quad software faceplate renderer + hit-test
#    hem13_cli           offline WAV processing, faceplate PNG render, manifest emitter (all OSes)
#    HEM13Cleaner        Windows x64 standalone (Win32 window + WASAPI / optional ASIO live output)
#    HEM13Cleaner.vst3   VST3 effect (Steinberg VST3 SDK via FetchContent)
#    hem13_verification  verification harness (ctest)
# =============================================================================
cmake_minimum_required(VERSION 3.25)
project(HEM13Cleaner VERSION 0.2.2 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

option(ENABLE_AI_WORKER   "Compile the optional (non-blocking) AI worker hook. Never on the audio path." OFF)
option(HEM13_BUILD_VST3   "Build the VST3 plug-in (fetches the Steinberg VST3 SDK)" ON)
option(HEM13_BUILD_TESTS  "Build the verification harness" ON)
option(HEM13_RT_WRAP_GUARD "Link-time --wrap guard for malloc/mutex/fopen in the test binary (GNU ld)" ON)
set(HEM13_VST3_SDK_DIR "" CACHE PATH "Use a local VST3 SDK checkout instead of FetchContent")
set(HEM13_VST3_SDK_TAG "v3.8.1_build_84" CACHE STRING "VST3 SDK git tag")

include(FetchContent)
FetchContent_Declare(stb
  GIT_REPOSITORY https://github.com/nothings/stb.git
  GIT_TAG f58f558c120e9b32c217290b80bad1a0729fbb2c
  GIT_SHALLOW FALSE)
FetchContent_MakeAvailable(stb)

# ---- warnings -----------------------------------------------------------------
function(hem13_warnings tgt)
  if(MSVC)
    target_compile_options(${tgt} PRIVATE /W4 /permissive- /utf-8 /Zc:__cplusplus /fp:precise)
  else()
    target_compile_options(${tgt} PRIVATE -Wall -Wextra -Wpedantic -Wshadow -Wnon-virtual-dtor -Wold-style-cast
                                          -Wcast-align -Woverloaded-virtual -Wnull-dereference)
  endif()
endfunction()
function(hem13_simd tgt)
  if(MSVC)
    target_compile_options(${tgt} PRIVATE /arch:AVX2)
  elseif(CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64|AMD64|amd64")
    target_compile_options(${tgt} PRIVATE -mavx2 -mfma)
  endif()
endfunction()

# ---- embedded set files (single source: presets/*.preset) ---------------------
set(HEM13_GEN_DIR ${CMAKE_CURRENT_BINARY_DIR}/generated)
file(MAKE_DIRECTORY ${HEM13_GEN_DIR})
set(_presets ${CMAKE_CURRENT_SOURCE_DIR}/presets/vocal_clean.preset
             ${CMAKE_CURRENT_SOURCE_DIR}/presets/drums_tight.preset
             ${CMAKE_CURRENT_SOURCE_DIR}/presets/pad_debleed.preset)
add_custom_command(
  OUTPUT ${HEM13_GEN_DIR}/hem13_presets_embedded.hpp
  COMMAND ${CMAKE_COMMAND} -DSRC=${CMAKE_CURRENT_SOURCE_DIR}/presets -DOUT=${HEM13_GEN_DIR}/hem13_presets_embedded.hpp
          -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/EmbedPresets.cmake
  DEPENDS ${_presets} ${CMAKE_CURRENT_SOURCE_DIR}/cmake/EmbedPresets.cmake
  COMMENT "Embedding HEM-13 set files")

# ---- Hybrid Core 2.0 (vendored, header-only parts) ----------------------------
add_library(hybridcore INTERFACE)
target_include_directories(hybridcore SYSTEM INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/vendor/hybridcore/include)

# ---- core ---------------------------------------------------------------------
add_library(hem13_core STATIC
  src/core/RackEngine.cpp
  src/core/Advisor.cpp
  src/core/Presets.cpp
  src/core/RackController.cpp
  ${HEM13_GEN_DIR}/hem13_presets_embedded.hpp)
target_include_directories(hem13_core PUBLIC include PRIVATE ${HEM13_GEN_DIR})
target_link_libraries(hem13_core PUBLIC hybridcore)
target_compile_definitions(hem13_core PUBLIC HEM13_ENABLE_AI_WORKER=$<BOOL:${ENABLE_AI_WORKER}>)
find_package(Threads REQUIRED)
target_link_libraries(hem13_core PUBLIC Threads::Threads)
hem13_warnings(hem13_core)
hem13_simd(hem13_core)

# ---- UI (software instanced-quad renderer) -----------------------------------
add_library(hem13_ui STATIC src/ui/SoftRaster.cpp src/ui/Faceplate.cpp src/ui/stb_impl.cpp)
target_include_directories(hem13_ui PUBLIC include)
target_include_directories(hem13_ui SYSTEM PRIVATE ${stb_SOURCE_DIR})
target_link_libraries(hem13_ui PUBLIC hem13_core)
hem13_warnings(hem13_ui)
set_source_files_properties(src/ui/stb_impl.cpp PROPERTIES COMPILE_OPTIONS "$<$<NOT:$<CXX_COMPILER_ID:MSVC>>:-w>")

# ---- CLI (all platforms) ------------------------------------------------------
add_executable(hem13_cli src/app/hem13_cli.cpp)
target_link_libraries(hem13_cli PRIVATE hem13_ui)
hem13_warnings(hem13_cli)

set(HEM13_ASSET_DIR ${CMAKE_CURRENT_SOURCE_DIR}/assets)
set(HEM13_PRESET_DIR ${CMAKE_CURRENT_SOURCE_DIR}/presets)

# ---- Windows standalone ------------------------------------------------------
if(WIN32)
  set(HC_ASIO_SDK_DIR "${CMAKE_CURRENT_SOURCE_DIR}/vendor/hybridcore/external/asiosdk/sdk" CACHE PATH "Steinberg ASIO SDK folder")
  include(vendor/hybridcore/cmake/asio.cmake)
  add_executable(HEM13Cleaner WIN32
    src/app/hem13_standalone_win.cpp src/win/Win32FaceplateWindow.cpp
    vendor/hybridcore/src/platform/wasapi_output.cpp vendor/hybridcore/src/platform/asio_output.cpp
    ${HC_ASIO_SOURCES})
  target_include_directories(HEM13Cleaner PRIVATE src/app ${HC_ASIO_INCLUDES})
  target_link_libraries(HEM13Cleaner PRIVATE hem13_ui ole32 avrt winmm comdlg32 shell32 uuid)
  target_compile_definitions(HEM13Cleaner PRIVATE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN)
  if(HC_WITH_ASIO)
    target_compile_definitions(HEM13Cleaner PRIVATE HC_HAS_ASIO_SDK)
  endif()
  if(MINGW)
    target_link_options(HEM13Cleaner PRIVATE -municode -static)
  endif()
  set_target_properties(HEM13Cleaner PROPERTIES OUTPUT_NAME "HEM13Cleaner")
  add_custom_command(TARGET HEM13Cleaner POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_directory ${HEM13_ASSET_DIR} $<TARGET_FILE_DIR:HEM13Cleaner>/assets
    COMMAND ${CMAKE_COMMAND} -E copy_directory ${HEM13_PRESET_DIR} $<TARGET_FILE_DIR:HEM13Cleaner>/presets)
endif()

# ---- VST3 ----------------------------------------------------------------------
if(HEM13_BUILD_VST3)
  include(cmake/Vst3.cmake)
endif()

# ---- Plug-in rack: host the user's VST3 plug-ins inside the standalone ------
set(HEM_HOST_APP_NAME "Hybrid Elite Mafia - HEM-13-CLEANER Claude")
if(HEM13_VST3_SDK_DIR)
  set(HEM_HOST_SDK_DIR "${HEM13_VST3_SDK_DIR}")
elseif(DEFINED _hem13_vst3_sdk)
  set(HEM_HOST_SDK_DIR "${_hem13_vst3_sdk}")
endif()
include(cmake/HemVst3Host.cmake)
if(WIN32)
  target_link_libraries(HEM13Cleaner PRIVATE hem_vst_host)
endif()
if(HEM13_BUILD_TESTS AND HEM13_BUILD_VST3 AND NOT CMAKE_CROSSCOMPILING)
  enable_testing()
  get_target_property(_hem13_rack_pkg HEM13Cleaner_VST3 SMTG_PLUGIN_PACKAGE_PATH)
  add_test(NAME hem13_plugin_rack_host COMMAND hem_host_selftest ${_hem13_rack_pkg} $<TARGET_FILE:hem_vst3_probe>)
endif()

# ---- verification ---------------------------------------------------------------
if(HEM13_BUILD_TESTS)
  add_executable(hem13_control_sweep tests/hem13_control_sweep.cpp)
  target_link_libraries(hem13_control_sweep PRIVATE hem13_ui)
  target_compile_definitions(hem13_control_sweep PRIVATE HEM13_ASSET_DIR_DEFAULT="${HEM13_ASSET_DIR}")
  hem13_warnings(hem13_control_sweep)
endif()
if(HEM13_BUILD_TESTS)
  enable_testing()
  add_executable(hem13_verification tests/hem13_verification.cpp ${HEM13_GEN_DIR}/hem13_presets_embedded.hpp)
  target_link_libraries(hem13_verification PRIVATE hem13_ui)
  target_include_directories(hem13_verification PRIVATE ${HEM13_GEN_DIR})
  target_compile_definitions(hem13_verification PRIVATE
    HEM13_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
  hem13_warnings(hem13_verification)
  if(HEM13_RT_WRAP_GUARD AND CMAKE_SYSTEM_NAME STREQUAL "Linux" AND CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_definitions(hem13_verification PRIVATE HEM13_HAVE_WRAP_GUARD=1)
    target_link_options(hem13_verification PRIVATE
      -Wl,--wrap=malloc -Wl,--wrap=calloc -Wl,--wrap=realloc -Wl,--wrap=free
      -Wl,--wrap=pthread_mutex_lock -Wl,--wrap=pthread_mutex_trylock -Wl,--wrap=fopen -Wl,--wrap=fwrite)
  endif()
  add_test(NAME hem13_verification COMMAND hem13_verification)
  add_test(NAME hem13_control_sweep COMMAND hem13_control_sweep)
  add_test(NAME hem13_manifest_parity
    COMMAND hem13_cli emit-manifest --check ${CMAKE_CURRENT_SOURCE_DIR}/manifest/hem_13_cleaner_manifest.json)
  add_test(NAME hem13_cli_offline_render
    COMMAND ${CMAKE_COMMAND} -DCLI=$<TARGET_FILE:hem13_cli> -DOUT=${CMAKE_CURRENT_BINARY_DIR}/cli_test
            -DSRC=${CMAKE_CURRENT_SOURCE_DIR} -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/cli_offline_test.cmake)
endif()
