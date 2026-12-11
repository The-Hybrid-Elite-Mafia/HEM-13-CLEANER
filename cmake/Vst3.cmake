# =============================================================================
#  HEM-13-CLEANER (GPT version) - VST3 plug-in (Steinberg VST3 SDK, no VSTGUI)
#  SDK: HEM13_VST3_SDK_DIR (local checkout) or FetchContent from
#  https://github.com/steinbergmedia/vst3sdk.git @ HEM13_VST3_SDK_TAG.
#  The SDK's own post-build step runs the Steinberg VST3 validator.
# =============================================================================
include(FetchContent)
set(SMTG_ENABLE_VST3_PLUGIN_EXAMPLES OFF CACHE BOOL "" FORCE)
set(SMTG_ENABLE_VST3_HOSTING_EXAMPLES OFF CACHE BOOL "" FORCE)
set(SMTG_ENABLE_VSTGUI_SUPPORT OFF CACHE BOOL "" FORCE)
set(SMTG_CREATE_PLUGIN_LINK OFF CACHE BOOL "" FORCE)
if(CMAKE_CROSSCOMPILING)
  set(SMTG_RUN_VST_VALIDATOR OFF CACHE BOOL "" FORCE)
else()
  set(SMTG_RUN_VST_VALIDATOR ON CACHE BOOL "" FORCE)
endif()

if(HEM13_VST3_SDK_DIR)
  set(_sdk ${HEM13_VST3_SDK_DIR})
else()
  FetchContent_Declare(vst3sdk
    GIT_REPOSITORY https://github.com/steinbergmedia/vst3sdk.git
    GIT_TAG ${HEM13_VST3_SDK_TAG}
    GIT_SHALLOW TRUE
    GIT_SUBMODULES base cmake pluginterfaces public.sdk doc
    GIT_SUBMODULES_RECURSE FALSE)
  FetchContent_GetProperties(vst3sdk)
  if(NOT vst3sdk_POPULATED)
    FetchContent_Populate(vst3sdk)
  endif()
  set(_sdk ${vst3sdk_SOURCE_DIR})
endif()
set(vst3sdk_SOURCE_DIR ${_sdk})
add_subdirectory(${_sdk} ${CMAKE_BINARY_DIR}/vst3sdk EXCLUDE_FROM_ALL)
smtg_enable_vst3_sdk()

if(MINGW)
  get_target_property(_sdk_srcs sdk SOURCES)
  list(FILTER _sdk_srcs EXCLUDE REGEX "dataexchange\\.cpp$")
  set_property(TARGET sdk PROPERTY SOURCES ${_sdk_srcs})
endif()
foreach(_t sdk sdk_common base pluginterfaces)
  if(TARGET ${_t})
    set_target_properties(${_t} PROPERTIES SYSTEM TRUE)
  endif()
endforeach()

set(_gpt_vst3_sources src/vst3/GptVst3.cpp src/vst3/GptVst3.hpp src/vst3/GptEntry.cpp
    ${_sdk}/public.sdk/source/vst/vstsinglecomponenteffect.cpp)
if(WIN32)
  list(APPEND _gpt_vst3_sources src/vst3/GptPlugView.cpp src/vst3/GptPlugView.hpp
       ${_sdk}/public.sdk/source/common/pluginview.cpp)
endif()

smtg_add_vst3plugin(HEM13CleanerGPT_VST3 PACKAGE_NAME "HEM13Cleaner-GPT" SOURCES_LIST ${_gpt_vst3_sources})
target_compile_features(HEM13CleanerGPT_VST3 PRIVATE cxx_std_23)
target_link_libraries(HEM13CleanerGPT_VST3 PRIVATE sdk hem13_core)
target_include_directories(HEM13CleanerGPT_VST3 SYSTEM PRIVATE ${_sdk})
hem_warnings(HEM13CleanerGPT_VST3)
if(WIN32)
  target_compile_definitions(HEM13CleanerGPT_VST3 PRIVATE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN)
  target_link_libraries(HEM13CleanerGPT_VST3 PRIVATE gdiplus user32 gdi32)
  if(MINGW)
    target_link_options(HEM13CleanerGPT_VST3 PRIVATE -static)
  endif()
endif()
smtg_target_add_plugin_resources(HEM13CleanerGPT_VST3
  RESOURCES ${CMAKE_CURRENT_SOURCE_DIR}/assets/faceplate.png ${CMAKE_CURRENT_SOURCE_DIR}/assets/control_atlas.png)

if(BUILD_TESTING)
  add_executable(hem13_gpt_vst3_selftest tests/vst3_selftest.cpp src/vst3/GptVst3.cpp src/vst3/GptEntry.cpp
    ${_sdk}/public.sdk/source/vst/vstsinglecomponenteffect.cpp
    ${_sdk}/public.sdk/source/vst/hosting/parameterchanges.cpp
    ${_sdk}/public.sdk/source/common/memorystream.cpp)
  if(WIN32)
    target_sources(hem13_gpt_vst3_selftest PRIVATE src/vst3/GptPlugView.cpp ${_sdk}/public.sdk/source/common/pluginview.cpp)
    target_compile_definitions(hem13_gpt_vst3_selftest PRIVATE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN)
    target_link_libraries(hem13_gpt_vst3_selftest PRIVATE gdiplus user32 gdi32)
  endif()
  target_compile_features(hem13_gpt_vst3_selftest PRIVATE cxx_std_23)
  target_include_directories(hem13_gpt_vst3_selftest SYSTEM PRIVATE ${_sdk})
  target_include_directories(hem13_gpt_vst3_selftest PRIVATE src/vst3)
  target_link_libraries(hem13_gpt_vst3_selftest PRIVATE sdk hem13_core)
  hem_warnings(hem13_gpt_vst3_selftest)
  if(NOT CMAKE_CROSSCOMPILING)
    add_test(NAME hem13_gpt_vst3_selftest COMMAND hem13_gpt_vst3_selftest)
    if(TARGET validator)
      get_target_property(_pkg HEM13CleanerGPT_VST3 SMTG_PLUGIN_PACKAGE_PATH)
      add_test(NAME hem13_gpt_vst3_validator COMMAND validator ${_pkg})
    endif()
  endif()
endif()
