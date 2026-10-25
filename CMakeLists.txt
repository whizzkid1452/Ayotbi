cmake_minimum_required(VERSION 3.24)
project(Ayotbi VERSION 0.1.0 LANGUAGES C CXX)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
include(FetchContent)
FetchContent_Declare(JUCE
  URL https://github.com/juce-framework/JUCE/archive/refs/tags/9.0.4.tar.gz
  URL_HASH SHA256=e2bee25d5c776118aea550ad168a3dc9520c0669a79bd9f5a72b9f404ee1c40a)
FetchContent_Declare(httplib
  URL https://github.com/yhirose/cpp-httplib/archive/refs/tags/v0.61.0.tar.gz
  URL_HASH SHA256=f03bdb0bee4911d6db0335bc103f0f441ae70c527e993c1f4b3f177586b042d3)
set(HTTPLIB_USE_OPENSSL_IF_AVAILABLE OFF CACHE BOOL "" FORCE)
set(HTTPLIB_USE_ZLIB_IF_AVAILABLE OFF CACHE BOOL "" FORCE)
set(HTTPLIB_USE_BROTLI_IF_AVAILABLE OFF CACHE BOOL "" FORCE)
set(HTTPLIB_USE_ZSTD_IF_AVAILABLE OFF CACHE BOOL "" FORCE)
FetchContent_MakeAvailable(JUCE httplib)
juce_add_gui_app(AyotbiBridge PRODUCT_NAME "Ayotbi Bridge" BUNDLE_ID "com.ayotbi.bridge.phase0")
target_sources(AyotbiBridge PRIVATE
  native/bridge/main.cpp
  native/bridge/bridge-session.cpp
  native/bridge/bridge-http-server.cpp
  native/assets/asset-store.cpp
  native/audio-engine/audio-engine.cpp
  native/render/offline-render.cpp)
target_compile_definitions(AyotbiBridge PRIVATE
  JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JUCE_PLUGINHOST_VST3=1
  JUCE_PLUGINHOST_AU=0 JUCE_PLUGINHOST_LADSPA=0)
target_link_libraries(AyotbiBridge PRIVATE
  juce::juce_audio_utils juce::juce_audio_processors juce::juce_cryptography httplib::httplib
  juce::juce_recommended_config_flags)
enable_testing()

juce_add_console_app(AyotbiRenderTests PRODUCT_NAME "Ayotbi Render Tests")
target_sources(AyotbiRenderTests PRIVATE
  native/render/offline-render.cpp native/render/offline-render.test.cpp)
target_compile_definitions(AyotbiRenderTests PRIVATE
  JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JUCE_PLUGINHOST_VST3=1
  JUCE_PLUGINHOST_AU=0 JUCE_PLUGINHOST_LADSPA=0)
target_link_libraries(AyotbiRenderTests PRIVATE
  juce::juce_audio_formats juce::juce_audio_processors juce::juce_recommended_config_flags)
add_test(NAME offline-render COMMAND AyotbiRenderTests)
