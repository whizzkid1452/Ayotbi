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
FetchContent_Declare(signalsmith-linear
  URL https://github.com/Signalsmith-Audio/linear/archive/refs/tags/0.6.6.tar.gz
  URL_HASH SHA256=e6d6a914189894fd728111b2a3209445ecd065aa9a5c1958f41b64ac3cef8b32)
FetchContent_Declare(signalsmith-stretch
  URL https://github.com/Signalsmith-Audio/signalsmith-stretch/archive/88061fd4eda56a2353c5d65c74aa3f4ccf76f9da.tar.gz
  URL_HASH SHA256=4dc468e46f208415ca66567cacfd8fb22b01d321fcdb4c2452278fee2426b09d)
FetchContent_MakeAvailable(JUCE httplib signalsmith-linear signalsmith-stretch)
add_library(AyotbiSampleDsp STATIC native/sample-dsp/sample-dsp.cpp)
target_link_libraries(AyotbiSampleDsp PRIVATE signalsmith-stretch)
target_include_directories(AyotbiSampleDsp PUBLIC native/sample-dsp)
juce_add_gui_app(AyotbiBridge PRODUCT_NAME "Ayotbi Bridge" BUNDLE_ID "com.ayotbi.bridge.phase0")
juce_add_bundle_resources_directory(AyotbiBridge "${CMAKE_CURRENT_SOURCE_DIR}/licenses")
target_sources(AyotbiBridge PRIVATE
  native/bridge/main.cpp
  native/bridge/bridge-session.cpp
  native/bridge/bridge-ai-plans.cpp
  native/ai-plan/ai-plan.cpp
  native/bridge/command-ledger.cpp
  native/plugin-host/host-events.cpp native/plugin-host/hosted-plugin.cpp
  native/plugin-host/host-ipc.cpp
  native/plugin-host/worker-process.cpp
  native/bridge/bridge-project-files.cpp
  native/project-package/project-package.cpp
  native/project-format/project-format.cpp
  native/project-format/plugin-access.cpp
  native/bridge/branch-commands.cpp
  native/branch-sampler/candidate-plan.cpp
  native/branch-sampler/branch-comparison.cpp
  native/bridge/bridge-http-server.cpp
  native/assets/asset-store.cpp
  native/sample-dsp/sample-edit-state.cpp
  native/sequencer/sequence-preparation.cpp
  native/intent-locks/intent-lock-guard.cpp
  native/intent-locks/intent-lock-protocol.cpp
  native/sequencer/sequence-document.cpp
  native/sequencer/sequence-renderer.cpp
  native/audio-engine/audio-engine.cpp
  native/mixer/stereo-mixer.cpp
  native/mixer/track-plugin-rack.cpp
  native/render/offline-render.cpp
  native/render/track-render-source.cpp)
target_compile_definitions(AyotbiBridge PRIVATE
  JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JUCE_PLUGINHOST_VST3=0
  JUCE_PLUGINHOST_AU=0 JUCE_PLUGINHOST_LADSPA=0)
target_link_libraries(AyotbiBridge PRIVATE
  juce::juce_audio_utils juce::juce_audio_processors juce::juce_cryptography httplib::httplib AyotbiSampleDsp
  juce::juce_recommended_config_flags)
enable_testing()

juce_add_console_app(AyotbiCommandLedgerTests PRODUCT_NAME "Ayotbi Command Ledger Tests")
target_sources(AyotbiCommandLedgerTests PRIVATE native/bridge/command-ledger.cpp native/bridge/command-ledger.test.cpp)
target_compile_definitions(AyotbiCommandLedgerTests PRIVATE JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0)
target_link_libraries(AyotbiCommandLedgerTests PRIVATE juce::juce_core juce::juce_recommended_config_flags)
add_test(NAME command-ledger COMMAND AyotbiCommandLedgerTests)

juce_add_console_app(AyotbiRenderTests PRODUCT_NAME "Ayotbi Render Tests")
target_sources(AyotbiRenderTests PRIVATE
  native/plugin-host/host-events.cpp native/plugin-host/hosted-plugin.cpp native/plugin-host/host-ipc.cpp native/plugin-host/worker-process.cpp
  native/render/offline-render.cpp native/render/offline-render.test.cpp
  native/branch-sampler/branch-comparison.cpp native/branch-sampler/branch-comparison.test.cpp
  native/render/track-render-source.cpp native/mixer/stereo-mixer.cpp
  native/mixer/track-plugin-rack.cpp native/sequencer/sequence-renderer.cpp)
target_compile_definitions(AyotbiRenderTests PRIVATE
  JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JUCE_PLUGINHOST_VST3=0
  JUCE_PLUGINHOST_AU=0 JUCE_PLUGINHOST_LADSPA=0)
target_link_libraries(AyotbiRenderTests PRIVATE
  juce::juce_audio_formats juce::juce_audio_processors juce::juce_recommended_config_flags)
add_test(NAME offline-render COMMAND AyotbiRenderTests)
add_executable(AyotbiSampleDspTests native/sample-dsp/sample-dsp.test.cpp)
target_link_libraries(AyotbiSampleDspTests PRIVATE AyotbiSampleDsp)
add_test(NAME sample-dsp COMMAND AyotbiSampleDspTests)
add_executable(AyotbiSequenceTests native/sequencer/sequence-renderer.cpp native/sequencer/sequence-renderer.test.cpp)
add_test(NAME sequencer COMMAND AyotbiSequenceTests)

add_executable(AyotbiStereoMixerTests native/mixer/stereo-mixer.cpp native/mixer/stereo-mixer.test.cpp)
add_test(NAME stereo-mixer COMMAND AyotbiStereoMixerTests)

juce_add_console_app(AyotbiSequencePreparationTests PRODUCT_NAME "Ayotbi Sequence Preparation Tests")
target_sources(AyotbiSequencePreparationTests PRIVATE
  native/sequencer/sequence-preparation.cpp
  native/sequencer/sequence-document.cpp
  native/sequencer/sequence-renderer.cpp
  native/sequencer/sequence-preparation.test.cpp
  native/sample-dsp/sample-edit-state.cpp)
target_compile_definitions(AyotbiSequencePreparationTests PRIVATE JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0)
target_link_libraries(AyotbiSequencePreparationTests PRIVATE
  juce::juce_audio_formats juce::juce_cryptography AyotbiSampleDsp juce::juce_recommended_config_flags)
add_test(NAME sequence-preparation COMMAND AyotbiSequencePreparationTests)
juce_add_console_app(AyotbiPackageTests PRODUCT_NAME "Ayotbi Package Tests")
target_sources(AyotbiPackageTests PRIVATE
  native/project-package/project-package.cpp native/project-package/project-package.test.cpp)
target_compile_definitions(AyotbiPackageTests PRIVATE JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0)
target_link_libraries(AyotbiPackageTests PRIVATE
  juce::juce_audio_formats juce::juce_cryptography juce::juce_recommended_config_flags)
add_test(NAME project-package COMMAND AyotbiPackageTests)
add_executable(AyotbiIntentLockTests native/intent-locks/intent-lock-guard.cpp native/intent-locks/intent-lock-guard.test.cpp)
add_test(NAME intent-locks COMMAND AyotbiIntentLockTests)
add_executable(AyotbiCandidateTests native/branch-sampler/candidate-plan.cpp native/branch-sampler/candidate-plan.test.cpp)
add_test(NAME candidate-plans COMMAND AyotbiCandidateTests)

# VST3 discovery and execution load only in this helper process.
juce_add_gui_app(AyotbiPluginWorker PRODUCT_NAME "Ayotbi Plugin Worker" BUNDLE_ID "com.ayotbi.plugin-worker")
target_sources(AyotbiPluginWorker PRIVATE native/plugin-host/plugin-worker.cpp native/plugin-host/host-ipc.cpp)
target_compile_definitions(AyotbiPluginWorker PRIVATE JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JUCE_PLUGINHOST_VST3=1 JUCE_PLUGINHOST_AU=0 JUCE_PLUGINHOST_LADSPA=0)
target_link_libraries(AyotbiPluginWorker PRIVATE juce::juce_audio_utils juce::juce_audio_processors juce::juce_recommended_config_flags)
add_dependencies(AyotbiBridge AyotbiPluginWorker)
add_custom_command(TARGET AyotbiBridge POST_BUILD
  COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_BUNDLE_DIR:AyotbiBridge>/Contents/Helpers"
  COMMAND ${CMAKE_COMMAND} -E copy "$<TARGET_FILE:AyotbiPluginWorker>" "$<TARGET_BUNDLE_DIR:AyotbiBridge>/Contents/Helpers/Ayotbi Plugin Worker")

juce_add_console_app(AyotbiHostIpcTests PRODUCT_NAME "Ayotbi Host IPC Tests")
target_sources(AyotbiHostIpcTests PRIVATE native/plugin-host/host-ipc.cpp native/plugin-host/worker-process.cpp native/plugin-host/host-ipc.test.cpp)
target_compile_definitions(AyotbiHostIpcTests PRIVATE JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0)
target_link_libraries(AyotbiHostIpcTests PRIVATE juce::juce_core juce::juce_recommended_config_flags)
target_compile_options(AyotbiHostIpcTests PRIVATE "$<$<COMPILE_LANG_AND_ID:CXX,Clang,AppleClang,GNU>:-UNDEBUG>")
add_test(NAME plugin-host-supervisor COMMAND AyotbiHostIpcTests "$<TARGET_FILE:AyotbiPluginWorker>")

juce_add_console_app(AyotbiHostedPluginTests PRODUCT_NAME "Ayotbi Hosted Plugin Tests")
target_sources(AyotbiHostedPluginTests PRIVATE native/plugin-host/hosted-plugin.test.cpp
  native/plugin-host/host-events.cpp native/plugin-host/hosted-plugin.cpp native/plugin-host/host-ipc.cpp native/plugin-host/worker-process.cpp)
target_compile_definitions(AyotbiHostedPluginTests PRIVATE AYOTBI_HOST_TESTS=1 JUCE_PLUGINHOST_VST3=1 JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0)
target_link_libraries(AyotbiHostedPluginTests PRIVATE juce::juce_audio_utils juce::juce_audio_processors juce::juce_recommended_config_flags)
target_compile_options(AyotbiHostedPluginTests PRIVATE "$<$<COMPILE_LANG_AND_ID:CXX,Clang,AppleClang,GNU>:-UNDEBUG>")
add_test(NAME plugin-host-audio COMMAND AyotbiHostedPluginTests)
set_tests_properties(plugin-host-audio PROPERTIES ENVIRONMENT "AYOTBI_PLUGIN_WORKER_PATH=$<TARGET_FILE:AyotbiPluginWorker>")
juce_add_console_app(AyotbiProjectFormatTests PRODUCT_NAME "Ayotbi Project Format Tests")
target_sources(AyotbiProjectFormatTests PRIVATE native/project-format/project-format.cpp native/project-format/project-format.test.cpp native/project-package/project-package.cpp)
target_compile_definitions(AyotbiProjectFormatTests PRIVATE JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0)
target_link_libraries(AyotbiProjectFormatTests PRIVATE juce::juce_audio_formats juce::juce_cryptography juce::juce_recommended_config_flags)
add_test(NAME project-format COMMAND AyotbiProjectFormatTests)

juce_add_console_app(AyotbiProjectFormatEngineTests PRODUCT_NAME "Ayotbi Project Format Engine Tests")
target_sources(AyotbiProjectFormatEngineTests PRIVATE
  native/project-format/project-format-engine.test.cpp native/project-format/project-format.cpp native/project-format/plugin-access.cpp
  native/plugin-host/host-events.cpp native/plugin-host/hosted-plugin.cpp native/plugin-host/host-ipc.cpp native/plugin-host/worker-process.cpp
  native/project-package/project-package.cpp native/assets/asset-store.cpp
  native/audio-engine/audio-engine.cpp native/mixer/track-plugin-rack.cpp native/mixer/stereo-mixer.cpp
  native/sequencer/sequence-document.cpp native/sequencer/sequence-renderer.cpp native/sequencer/sequence-preparation.cpp
  native/sample-dsp/sample-edit-state.cpp native/intent-locks/intent-lock-protocol.cpp native/intent-locks/intent-lock-guard.cpp
  native/render/offline-render.cpp native/render/track-render-source.cpp)
target_compile_definitions(AyotbiProjectFormatEngineTests PRIVATE JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JUCE_PLUGINHOST_VST3=0 JUCE_PLUGINHOST_AU=0 JUCE_PLUGINHOST_LADSPA=0)
target_link_libraries(AyotbiProjectFormatEngineTests PRIVATE juce::juce_audio_utils juce::juce_audio_processors juce::juce_cryptography AyotbiSampleDsp juce::juce_recommended_config_flags)
add_test(NAME project-format-engine COMMAND AyotbiProjectFormatEngineTests)

add_dependencies(AyotbiProjectFormatEngineTests AyotbiPluginWorker)
set_tests_properties(project-format-engine PROPERTIES ENVIRONMENT "AYOTBI_PLUGIN_WORKER_PATH=$<TARGET_FILE:AyotbiPluginWorker>")
