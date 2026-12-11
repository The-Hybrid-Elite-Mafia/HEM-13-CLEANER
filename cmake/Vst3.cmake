# =============================================================================
#  HEM-13-CLEANER — VST3 plug-in (Steinberg VST3 SDK, no VSTGUI, no JUCE)
#  SDK source: HEM13_VST3_SDK_DIR (local checkout) or FetchContent from
#  https://github.com/steinbergmedia/vst3sdk.git @ HEM13_VST3_SDK_TAG.
#  The SDK's own post-build step runs the VST3 validator (SMTG_RUN_VST_VALIDATOR);
#  ctest "hem13_vst3_validator" re-runs it so the exit code is recorded.
# =============================================================================
set(SMTG_ENABLE_VST3_PLUGIN_EXAMPLES OFF CACHE BOOL "" FORCE)
set(SMTG_ENABLE_VST3_HOSTING_EXAMPLES OFF CACHE BOOL "" FORCE)
set(SMTG_ENABLE_VSTGUI_SUPPORT OFF CACHE BOOL "" FORCE)
set(SMTG_CREATE_PLUGIN_LINK OFF CACHE BOOL "" FORCE)
if(CMAKE_CROSSCOMPILING)
  set(SMTG_RUN_VST_VALIDATOR OFF CACHE BOOL "" FORCE)   # a Windows .exe cannot run on the Linux build host
else()
  set(SMTG_RUN_VST_VALIDATOR ON CACHE BOOL "" FORCE)
endif()

if(HEM13_VST3_SDK_DIR)
  set(_hem13_vst3_sdk ${HEM13_VST3_SDK_DIR})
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
  set(_hem13_vst3_sdk ${vst3sdk_SOURCE_DIR})
endif()

set(vst3sdk_SOURCE_DIR ${_hem13_vst3_sdk})
add_subdirectory(${_hem13_vst3_sdk} ${CMAKE_BINARY_DIR}/vst3sdk EXCLUDE_FROM_ALL)
smtg_enable_vst3_sdk()

if(MINGW)
  # MinGW cross-check only: the SDK's dataexchange.cpp uses std::aligned_alloc, which MinGW's CRT
  # lacks (MSVC takes the _aligned_malloc branch). HEM-13 does not use IDataExchange, so the
  # file is dropped from the SDK target for this toolchain; the SDK checkout is not modified.
  get_target_property(_sdk_srcs sdk SOURCES)
  list(FILTER _sdk_srcs EXCLUDE REGEX "dataexchange\\.cpp$")
  set_property(TARGET sdk PROPERTY SOURCES ${_sdk_srcs})
endif()

foreach(_t sdk sdk_common base pluginterfaces)
  if(TARGET ${_t})
    set_target_properties(${_t} PROPERTIES SYSTEM TRUE)   # SDK headers: no warnings in our TUs
  endif()
endforeach()

set(_hem13_vst3_sources
  src/vst3/Hem13Vst3.cpp
  src/vst3/Hem13Vst3.hpp
  src/vst3/Hem13Entry.cpp
  ${_hem13_vst3_sdk}/public.sdk/source/vst/vstsinglecomponenteffect.cpp)
if(WIN32)
  list(APPEND _hem13_vst3_sources
    src/vst3/Hem13PlugView.cpp src/vst3/Hem13PlugView.hpp
    src/win/Win32FaceplateWindow.cpp src/win/Win32FaceplateWindow.hpp
    ${_hem13_vst3_sdk}/public.sdk/source/common/pluginview.cpp)
endif()

smtg_add_vst3plugin(HEM13Cleaner_VST3 PACKAGE_NAME "HEM13Cleaner" SOURCES_LIST ${_hem13_vst3_sources})
target_compile_features(HEM13Cleaner_VST3 PRIVATE cxx_std_23)
target_link_libraries(HEM13Cleaner_VST3 PRIVATE sdk hem13_ui)
target_include_directories(HEM13Cleaner_VST3 SYSTEM PRIVATE ${_hem13_vst3_sdk})
hem13_warnings(HEM13Cleaner_VST3)
hem13_simd(HEM13Cleaner_VST3)
if(WIN32)
  target_compile_definitions(HEM13Cleaner_VST3 PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
  target_link_libraries(HEM13Cleaner_VST3 PRIVATE user32 gdi32)
  if(MINGW)
    target_link_options(HEM13Cleaner_VST3 PRIVATE -static)
  endif()
endif()
# Faceplate art inside the bundle (Contents/Resources) for the editor.
smtg_target_add_plugin_resources(HEM13Cleaner_VST3
  RESOURCES ${CMAKE_CURRENT_SOURCE_DIR}/assets/faceplate.png ${CMAKE_CURRENT_SOURCE_DIR}/assets/parts_sheet.png)

if(HEM13_BUILD_TESTS AND TARGET validator AND NOT CMAKE_CROSSCOMPILING)
  get_target_property(_hem13_pkg HEM13Cleaner_VST3 SMTG_PLUGIN_PACKAGE_PATH)
  add_test(NAME hem13_vst3_validator COMMAND validator ${_hem13_pkg})
endif()

# In-process VST3 contract self-test (links the plug-in sources directly).
if(HEM13_BUILD_TESTS)
  add_executable(hem13_vst3_selftest tests/hem13_vst3_selftest.cpp
    src/vst3/Hem13Vst3.cpp src/vst3/Hem13Entry.cpp
    ${_hem13_vst3_sdk}/public.sdk/source/vst/vstsinglecomponenteffect.cpp
    ${_hem13_vst3_sdk}/public.sdk/source/vst/hosting/parameterchanges.cpp
    ${_hem13_vst3_sdk}/public.sdk/source/common/memorystream.cpp)
  if(WIN32)
    target_sources(hem13_vst3_selftest PRIVATE src/vst3/Hem13PlugView.cpp src/win/Win32FaceplateWindow.cpp
      ${_hem13_vst3_sdk}/public.sdk/source/common/pluginview.cpp)
    target_link_libraries(hem13_vst3_selftest PRIVATE user32 gdi32)
  endif()
  target_compile_features(hem13_vst3_selftest PRIVATE cxx_std_23)
  target_include_directories(hem13_vst3_selftest SYSTEM PRIVATE ${_hem13_vst3_sdk})
  target_link_libraries(hem13_vst3_selftest PRIVATE sdk hem13_ui)
  hem13_warnings(hem13_vst3_selftest)
  if(NOT CMAKE_CROSSCOMPILING)
    add_test(NAME hem13_vst3_selftest COMMAND hem13_vst3_selftest)
  endif()
endif()
