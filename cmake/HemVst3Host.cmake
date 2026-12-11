# =============================================================================
#  HEM plug-in rack: VST3 *hosting* (load other plug-ins inside this app).
#  Same host code as RiffForge Studio (host/vst), built against the official
#  Steinberg VST3 SDK (MIT licensed since 3.8.0). Only the host-side SDK
#  sources are compiled; VSTGUI, samples and the SDK's own CMake are unused.
#
#  Set HEM_HOST_SDK_DIR to an existing SDK checkout to reuse it; otherwise
#  the SDK is fetched at HEM_HOST_SDK_TAG.
#
#  Targets:  hem_vst3sdk_host  (Steinberg host sources, static)
#            hem_vst_host      (host/vst + host/rack, static)
#            hem_vst3_probe    (helper process used by the scanner in tests)
# =============================================================================
include(FetchContent)
set(HEM_HOST_SDK_TAG "v3.8.1_build_84" CACHE STRING "VST3 SDK tag used for hosting")

if(NOT HEM_HOST_SDK_DIR)
  FetchContent_Declare(hem_host_vst3sdk
    GIT_REPOSITORY https://github.com/steinbergmedia/vst3sdk.git
    GIT_TAG        ${HEM_HOST_SDK_TAG}
    GIT_SHALLOW    TRUE
    GIT_SUBMODULES "base" "pluginterfaces" "public.sdk"
    GIT_SUBMODULES_RECURSE FALSE
    SOURCE_SUBDIR  hem-no-sdk-cmake)
  FetchContent_MakeAvailable(hem_host_vst3sdk)
  set(HEM_HOST_SDK_DIR "${hem_host_vst3sdk_SOURCE_DIR}")
endif()
if(NOT EXISTS "${HEM_HOST_SDK_DIR}/public.sdk/source/vst/hosting/module.cpp")
  message(FATAL_ERROR "VST3 SDK hosting sources not found under ${HEM_HOST_SDK_DIR}")
endif()
set(_S "${HEM_HOST_SDK_DIR}")

set(_hem_host_sdk_sources
  ${_S}/base/source/baseiids.cpp
  ${_S}/base/source/fbuffer.cpp
  ${_S}/base/source/fdebug.cpp
  ${_S}/base/source/fdynlib.cpp
  ${_S}/base/source/fobject.cpp
  ${_S}/base/source/fstreamer.cpp
  ${_S}/base/source/fstring.cpp
  ${_S}/base/source/timer.cpp
  ${_S}/base/source/updatehandler.cpp
  ${_S}/base/thread/source/fcondition.cpp
  ${_S}/base/thread/source/flock.cpp
  ${_S}/pluginterfaces/base/conststringtable.cpp
  ${_S}/pluginterfaces/base/coreiids.cpp
  ${_S}/pluginterfaces/base/funknown.cpp
  ${_S}/pluginterfaces/base/ustring.cpp
  ${_S}/public.sdk/source/common/commoniids.cpp
  ${_S}/public.sdk/source/common/commonstringconvert.cpp
  ${_S}/public.sdk/source/common/memorystream.cpp
  ${_S}/public.sdk/source/vst/utility/stringconvert.cpp
  ${_S}/public.sdk/source/vst/vstinitiids.cpp
  ${_S}/public.sdk/source/vst/hosting/hostclasses.cpp
  ${_S}/public.sdk/source/vst/hosting/module.cpp
  ${_S}/public.sdk/source/vst/hosting/pluginterfacesupport.cpp)
if(WIN32)
  list(APPEND _hem_host_sdk_sources ${_S}/public.sdk/source/vst/hosting/module_win32.cpp)
else()
  list(APPEND _hem_host_sdk_sources ${_S}/public.sdk/source/vst/hosting/module_linux.cpp)
endif()

add_library(hem_vst3sdk_host STATIC ${_hem_host_sdk_sources})
target_include_directories(hem_vst3sdk_host SYSTEM PUBLIC "${_S}")
target_compile_definitions(hem_vst3sdk_host PUBLIC RELEASE=1)
target_compile_features(hem_vst3sdk_host PUBLIC cxx_std_23)
if(WIN32)
  target_compile_definitions(hem_vst3sdk_host PUBLIC UNICODE _UNICODE NOMINMAX)
endif()
if(MSVC)
  target_compile_options(hem_vst3sdk_host PRIVATE /w)
else()
  target_compile_options(hem_vst3sdk_host PRIVATE -w)
endif()
set_target_properties(hem_vst3sdk_host PROPERTIES POSITION_INDEPENDENT_CODE ON)
find_package(Threads REQUIRED)
target_link_libraries(hem_vst3sdk_host PUBLIC Threads::Threads ${CMAKE_DL_LIBS})
if(WIN32)
  target_link_libraries(hem_vst3sdk_host PUBLIC ole32 shell32 user32 gdi32)
endif()

set(_hem_host_sources
  ${CMAKE_CURRENT_SOURCE_DIR}/host/vst/Vst3Module.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/host/vst/Vst3Scanner.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/host/vst/Vst3Plugin.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/host/vst/Vst3EditorWindow.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/host/vst/InsertChain.cpp)
if(WIN32)
  list(APPEND _hem_host_sources ${CMAKE_CURRENT_SOURCE_DIR}/host/rack/PluginRackWindow.cpp)
endif()
add_library(hem_vst_host STATIC ${_hem_host_sources})
target_include_directories(hem_vst_host PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/host)
target_compile_features(hem_vst_host PUBLIC cxx_std_23)
target_link_libraries(hem_vst_host PRIVATE hem_vst3sdk_host)
set_target_properties(hem_vst_host PROPERTIES POSITION_INDEPENDENT_CODE ON)
if(WIN32)
  target_compile_definitions(hem_vst_host PRIVATE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN)
  target_link_libraries(hem_vst_host PUBLIC user32 gdi32 comctl32 shell32 ole32)
endif()
if(HEM_HOST_APP_NAME)
  target_compile_definitions(hem_vst_host PRIVATE "HEM_VST3_HOST_NAME=\"${HEM_HOST_APP_NAME}\"")
endif()

add_executable(hem_vst3_probe ${CMAKE_CURRENT_SOURCE_DIR}/host/vst/Vst3ProbeMain.cpp)
target_link_libraries(hem_vst3_probe PRIVATE hem_vst_host)

# Self-test: host the given .vst3 (see tests/host_selftest.cpp).
add_executable(hem_host_selftest ${CMAKE_CURRENT_SOURCE_DIR}/tests/host_selftest.cpp)
target_link_libraries(hem_host_selftest PRIVATE hem_vst_host)
