cmake_minimum_required(VERSION 3.25)

project(Ayotbi VERSION 0.1.11 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
if(MSVC)
    add_compile_options(/utf-8)
endif()

option(AYOTBI_BUILD_DESKTOP "Build the JUCE desktop application" ON)
set(AYOTBI_COLLABORATION_ORIGIN "" CACHE STRING "Default HTTPS origin for Ayotbi accounts and hosted AI")
if(AYOTBI_COLLABORATION_ORIGIN AND NOT AYOTBI_COLLABORATION_ORIGIN MATCHES "^https://[A-Za-z0-9.-]+(:[0-9]+)?$")
    message(FATAL_ERROR "AYOTBI_COLLABORATION_ORIGIN must be an HTTPS origin without a path")
endif()

include(CTest)
include(cmake/Dependencies.cmake)

ayotbi_load_json_dependency()
add_library(ayotbi_project STATIC src/project/Project.cpp src/project/ProjectJson.cpp src/project/Editor.cpp src/project/ProjectDiff.cpp src/project/ProjectMerge.cpp src/project/MusicDiff.cpp src/project/AudioClipEdit.cpp src/project/ClipSelection.cpp src/project/TrackFolderEdit.cpp src/project/SongForm.cpp src/project/ClipConsolidation.cpp src/project/TimeGrid.cpp src/project/MidiEdit.cpp src/project/MidiQuantize.cpp src/project/TakeEdit.cpp src/project/PunchEdit.cpp src/project/RoutingEdit.cpp src/project/PluginChainEdit.cpp src/project/MissingPlugins.cpp src/project/AutomationEdit.cpp src/project/LatencyPlan.cpp src/project/RenderPlan.cpp src/project/TrackBounce.cpp)
target_include_directories(ayotbi_project PUBLIC src)
target_link_libraries(ayotbi_project PRIVATE nlohmann_json::nlohmann_json)
target_compile_features(ayotbi_project PUBLIC cxx_std_20)
if(MSVC)
    target_compile_options(ayotbi_project PRIVATE /W4 /WX)
else()
    target_compile_options(ayotbi_project PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()

ayotbi_load_hash_dependency()
ayotbi_load_sqlite_dependency()
add_library(ayotbi_storage STATIC src/storage/FileIO.cpp src/storage/ProjectStore.cpp src/storage/SnapshotSave.cpp src/storage/PluginPreset.cpp src/storage/RecoveryStore.cpp src/storage/LocalCache.cpp)
target_include_directories(ayotbi_storage PUBLIC src)
target_link_libraries(ayotbi_storage PUBLIC ayotbi_project PRIVATE nlohmann_json::nlohmann_json picosha2 SQLite::SQLite3)
if(MSVC)
    target_compile_options(ayotbi_storage PRIVATE /W4 /WX)
else()
    target_compile_options(ayotbi_storage PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()

add_library(ayotbi_session STATIC src/session/ProjectSession.cpp)
target_include_directories(ayotbi_session PUBLIC src)
target_link_libraries(ayotbi_session PUBLIC ayotbi_storage)

add_library(ayotbi_process STATIC src/process/Command.cpp)
target_include_directories(ayotbi_process PUBLIC src)
if(MSVC)
    target_compile_options(ayotbi_process PRIVATE /W4 /WX)
else()
    target_compile_options(ayotbi_process PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()
add_library(ayotbi_version STATIC src/version/GitRepository.cpp src/version/GitLayout.cpp src/version/BranchWorkspace.cpp src/version/GitMerge.cpp src/version/GitPull.cpp src/version/RemoteSync.cpp)
target_include_directories(ayotbi_version PUBLIC src)
target_link_libraries(ayotbi_version PUBLIC ayotbi_storage ayotbi_process PRIVATE nlohmann_json::nlohmann_json picosha2)
if(MSVC)
    target_compile_options(ayotbi_version PRIVATE /W4 /WX)
else()
    target_compile_options(ayotbi_version PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()
if(BUILD_TESTING)
    add_executable(ayotbi-git-merge-tests tests/GitMergeTests.cpp)
    target_link_libraries(ayotbi-git-merge-tests PRIVATE ayotbi_version)
    add_test(NAME project-git-merge COMMAND ayotbi-git-merge-tests)
    set_tests_properties(project-git-merge PROPERTIES TIMEOUT 90)
    add_executable(ayotbi-git-pull-tests tests/GitPullTests.cpp)
    target_link_libraries(ayotbi-git-pull-tests PRIVATE ayotbi_version)
    add_test(NAME project-git-pull COMMAND ayotbi-git-pull-tests)
    set_tests_properties(project-git-pull PROPERTIES TIMEOUT 90)
    add_executable(ayotbi-branch-tests tests/BranchWorkspaceTests.cpp)
    target_link_libraries(ayotbi-branch-tests PRIVATE ayotbi_version nlohmann_json::nlohmann_json)
    add_test(NAME project-branches COMMAND ayotbi-branch-tests)
    if(WIN32)
        # The Debug suite materialises and validates a multi-megabyte Git snapshot.
        set_tests_properties(project-branches PROPERTIES TIMEOUT 180)
    else()
        set_tests_properties(project-branches PROPERTIES TIMEOUT 120)
    endif()
    add_executable(ayotbi-git-tests tests/GitRepositoryTests.cpp)
    target_link_libraries(ayotbi-git-tests PRIVATE ayotbi_version nlohmann_json::nlohmann_json)
    add_test(NAME project-git COMMAND ayotbi-git-tests)
    set_tests_properties(project-git PROPERTIES TIMEOUT 90)
    add_executable(ayotbi-process-fixture tests/ProcessFixture.cpp)
    target_link_libraries(ayotbi-process-fixture PRIVATE ayotbi_process nlohmann_json::nlohmann_json)
    add_executable(ayotbi-process-tests tests/ProcessTests.cpp)
    target_link_libraries(ayotbi-process-tests PRIVATE ayotbi_process nlohmann_json::nlohmann_json)
    target_compile_definitions(ayotbi-process-tests PRIVATE AYOTBI_PROCESS_FIXTURE="$<TARGET_FILE:ayotbi-process-fixture>")
    add_dependencies(ayotbi-process-tests ayotbi-process-fixture)
    add_test(NAME process-command COMMAND ayotbi-process-tests)
    set_tests_properties(process-command PROPERTIES TIMEOUT 15)
endif()

configure_file(cmake/BuildInfo.h.in generated/ayotbi/BuildInfo.h @ONLY)

add_executable(ayotbi-project src/tools/ProjectMain.cpp)
target_link_libraries(ayotbi-project PRIVATE ayotbi_storage nlohmann_json::nlohmann_json picosha2)
add_executable(ayotbi-version src/tools/VersionMain.cpp)
target_link_libraries(ayotbi-version PRIVATE ayotbi_version nlohmann_json::nlohmann_json)

add_executable(ayotbi-build-info src/tools/BuildInfoMain.cpp)
target_include_directories(ayotbi-build-info PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/generated")
target_compile_features(ayotbi-build-info PRIVATE cxx_std_20)

if(AYOTBI_BUILD_DESKTOP)
    if(NOT APPLE AND NOT WIN32)
        message(FATAL_ERROR "Desktop builds currently target macOS and Windows. Use -DAYOTBI_BUILD_DESKTOP=OFF for headless tools.")
    endif()

    ayotbi_load_audio_dependencies()
    if(APPLE)
        ayotbi_load_macos_vst3_sdk()
        include(cmake/MacUpdates.cmake)
    endif()

    juce_add_gui_app(Ayotbi
        PRODUCT_NAME "Ayotbi"
        COMPANY_NAME "Ayotbi"
        BUNDLE_ID "com.ayotbi.desktop"
        VERSION "${PROJECT_VERSION}"
        ICON_BIG "${CMAKE_CURRENT_SOURCE_DIR}/assets/branding/app-icon.png"
        MICROPHONE_PERMISSION_ENABLED TRUE
        MICROPHONE_PERMISSION_TEXT "오디오 녹음과 사용자가 켠 입력 모니터링에 마이크를 사용합니다."
        PLIST_TO_MERGE "${ayotbi_mac_update_plist}"
    )
    if(APPLE)
        ayotbi_add_mac_updates(Ayotbi)
    endif()
    include(cmake/BrandFonts.cmake)
    ayotbi_add_brand_fonts(Ayotbi)
    add_library(ayotbi_control_wire STATIC src/control/ControlWire.cpp)
    target_include_directories(ayotbi_control_wire PUBLIC src)
    target_compile_definitions(ayotbi_control_wire PRIVATE JUCE_USE_CURL=0)
    target_link_libraries(ayotbi_control_wire PUBLIC ayotbi_project nlohmann_json::nlohmann_json juce::juce_core)
    if(APPLE)
        target_link_libraries(ayotbi_control_wire PRIVATE "-framework Security")
    elseif(WIN32)
        target_link_libraries(ayotbi_control_wire PRIVATE bcrypt advapi32)
    endif()

    add_executable(ayotbi-control src/tools/ControlMain.cpp)
    target_compile_definitions(ayotbi-control PRIVATE JUCE_USE_CURL=0)
    target_link_libraries(ayotbi-control PRIVATE ayotbi_control_wire)

    target_sources(Ayotbi PRIVATE src/desktop/Main.cpp src/desktop/AudioImport.cpp
        src/desktop/AudioClipPeak.cpp
        src/desktop/AssistantPanel.cpp src/desktop/AssistantDiagnostics.cpp src/desktop/ControlServer.cpp src/desktop/ControlCommands.cpp src/control/EditCommands.cpp
        src/desktop/DesktopController.cpp
        src/desktop/TransportController.cpp src/desktop/Timeline.cpp src/desktop/TimelineClipDrop.cpp src/desktop/MarkerPanel.cpp src/desktop/TakePanel.cpp src/desktop/TakeLanes.cpp src/desktop/Workspace.cpp src/desktop/ShortcutSettings.cpp src/desktop/ProjectTemplates.cpp src/desktop/WorkspaceLayouts.cpp
        src/desktop/MixerController.cpp src/desktop/MixerPanel.cpp src/desktop/RoutingPanel.cpp src/desktop/MidiController.cpp src/desktop/MidiFileExchange.cpp
        src/desktop/AutomationController.cpp src/desktop/AutomationPanel.cpp src/desktop/AutomationCurveView.cpp
        src/desktop/PluginController.cpp src/desktop/PresetController.cpp src/desktop/PluginLatencyPanel.cpp src/desktop/NativePluginEditor.cpp src/desktop/RecoveryController.cpp src/desktop/RecoveryPanel.cpp src/desktop/MediaRepairPanel.cpp
        src/desktop/MidiInputPanel.cpp src/desktop/PianoRoll.cpp src/desktop/PianoRollPanel.cpp src/desktop/MidiStepCapture.cpp src/desktop/AudioInputPanel.cpp
        src/engine/TracktionPluginStateSource.cpp src/engine/TracktionProjectRuntime.cpp src/engine/WarpAudio.cpp
        src/engine/MixerRuntime.cpp src/engine/RoutingRuntime.cpp src/engine/AutomationRuntime.cpp src/engine/PluginLatency.cpp src/engine/LevelTap.cpp src/engine/AudioRecording.cpp src/engine/MidiRecording.cpp src/engine/MidiRecoveryCapture.cpp
        src/plugins/PluginCatalogue.cpp src/plugins/PluginAvailability.cpp src/plugin_probe/ChildRunner.cpp)
    target_sources(Ayotbi PRIVATE src/render/RenderJob.cpp src/desktop/RenderController.cpp src/desktop/RenderPanel.cpp)
    target_sources(Ayotbi PRIVATE src/desktop/VersionController.cpp src/desktop/VersionPanel.cpp)
    target_sources(Ayotbi PRIVATE src/desktop/BranchController.cpp src/desktop/BranchPanel.cpp src/desktop/VersionReviewController.cpp src/desktop/VersionReviewPanel.cpp)
    target_sources(Ayotbi PRIVATE src/desktop/GitHubReviews.cpp src/desktop/CollaborationPanel.cpp src/desktop/RemoteSyncPanel.cpp src/desktop/RemoteSyncController.cpp src/desktop/ReviewListPanel.cpp src/desktop/SourceControlPanel.cpp src/collaboration/NativeAccount.cpp src/collaboration/CredentialStore.cpp)
    target_sources(Ayotbi PRIVATE src/desktop/AyotbiLook.cpp src/desktop/ShellParts.cpp src/desktop/BrowserPanel.cpp src/desktop/SplicePanel.cpp src/splice/SpliceClient.cpp src/desktop/SampleMetadata.cpp src/desktop/SamplePreview.cpp src/desktop/ControlBar.cpp src/desktop/MeterMenu.cpp src/desktop/ClipDetail.cpp src/desktop/ScmChanges.cpp src/desktop/QuickPick.cpp src/desktop/GitOutputPanel.cpp src/desktop/CompareEditor.cpp)
    if(APPLE)
        target_sources(Ayotbi PRIVATE src/desktop/MacWindowAppearance.mm src/desktop/SamtdiPublishPanel.cpp)
        find_package(CURL REQUIRED)
        target_link_libraries(Ayotbi PRIVATE "-framework Security" CURL::libcurl)
    elseif(WIN32)
        target_link_libraries(Ayotbi PRIVATE bcrypt advapi32)
    endif()
    target_include_directories(Ayotbi PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/generated")
    target_compile_definitions(Ayotbi PRIVATE JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0
        JUCE_PLUGINHOST_VST=0 JUCE_PLUGINHOST_VST3=1 JUCE_PLUGINHOST_AU=0
        TRACKTION_ENABLE_TIMESTRETCH_SOUNDTOUCH=1 TRACKTION_LOG_ENABLED=1)
    target_link_libraries(Ayotbi PRIVATE
        ayotbi_control_wire ayotbi_session ayotbi_version tracktion::tracktion_engine juce::juce_audio_utils juce::juce_cryptography nlohmann_json::nlohmann_json
        juce::juce_recommended_config_flags
        juce::juce_recommended_warning_flags
    )

    juce_add_gui_app(AyotbiAudioProbe
        PRODUCT_NAME "Ayotbi Audio Probe"
        COMPANY_NAME "Ayotbi"
        BUNDLE_ID "com.ayotbi.audio-probe"
        VERSION "${PROJECT_VERSION}"
        MICROPHONE_PERMISSION_ENABLED TRUE
        MICROPHONE_PERMISSION_TEXT "Audio input is used only when explicitly selected for a diagnostic probe."
    )
    target_sources(AyotbiAudioProbe PRIVATE src/audio_probe/Main.cpp)
    target_include_directories(AyotbiAudioProbe PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/generated")
    target_compile_definitions(AyotbiAudioProbe PRIVATE
        JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0
        JUCE_PLUGINHOST_VST=0 JUCE_PLUGINHOST_VST3=0 JUCE_PLUGINHOST_AU=0
        TRACKTION_ENABLE_TIMESTRETCH_SOUNDTOUCH=0
    )
    target_link_libraries(AyotbiAudioProbe PRIVATE
        tracktion::tracktion_engine
        juce::juce_recommended_config_flags
    )

    juce_add_gui_app(AyotbiPluginProbe
        PRODUCT_NAME "Ayotbi Plugin Probe" COMPANY_NAME "Ayotbi"
        BUNDLE_ID "com.ayotbi.plugin-probe" VERSION "${PROJECT_VERSION}")
    target_sources(AyotbiPluginProbe PRIVATE src/plugin_probe/Main.cpp src/plugin_probe/ChildRunner.cpp)
    target_include_directories(AyotbiPluginProbe PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/generated")
    target_compile_definitions(AyotbiPluginProbe PRIVATE JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0
        JUCE_PLUGINHOST_VST=0 JUCE_PLUGINHOST_VST3=1 JUCE_PLUGINHOST_AU=$<BOOL:${APPLE}>)
    target_link_libraries(AyotbiPluginProbe PRIVATE juce::juce_audio_processors juce::juce_recommended_config_flags)

    if(APPLE)
        target_link_libraries(AyotbiPluginProbe PRIVATE "-framework CoreAudioKit")
    endif()

    juce_add_plugin(AyotbiSine
        COMPANY_NAME "Ayotbi" BUNDLE_ID "com.ayotbi.sine"
        PLUGIN_MANUFACTURER_CODE Aytb PLUGIN_CODE Atsn
        FORMATS VST3 PRODUCT_NAME "Ayotbi Sine" COPY_PLUGIN_AFTER_BUILD FALSE
        IS_SYNTH TRUE NEEDS_MIDI_INPUT TRUE NEEDS_MIDI_OUTPUT FALSE)
    target_sources(AyotbiSine PRIVATE src/plugins/SineProcessor.cpp)
    target_compile_definitions(AyotbiSine PUBLIC JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JUCE_VST3_CAN_REPLACE_VST2=0)
    target_link_libraries(AyotbiSine PRIVATE juce::juce_audio_processors juce::juce_recommended_config_flags)
    juce_add_gui_app(AyotbiRenderWorker
        PRODUCT_NAME "Ayotbi Render Worker" COMPANY_NAME "Ayotbi"
        BUNDLE_ID "com.ayotbi.render-worker" VERSION "${PROJECT_VERSION}"
        PLIST_TO_MERGE "<plist><dict><key>LSBackgroundOnly</key><true/></dict></plist>")
    target_sources(AyotbiRenderWorker PRIVATE src/render/WorkerMain.cpp src/render/RenderJob.cpp src/plugins/PluginAvailability.cpp src/plugin_probe/ChildRunner.cpp
        src/engine/TracktionPluginStateSource.cpp src/engine/TracktionProjectRuntime.cpp src/engine/WarpAudio.cpp src/engine/MixerRuntime.cpp
        src/engine/RoutingRuntime.cpp src/engine/AutomationRuntime.cpp src/engine/PluginLatency.cpp src/engine/LevelTap.cpp)
    target_include_directories(AyotbiRenderWorker PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/generated")
    target_compile_definitions(AyotbiRenderWorker PRIVATE JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JUCE_ASIO=0
        JUCE_PLUGINHOST_VST=0 JUCE_PLUGINHOST_VST3=1 JUCE_PLUGINHOST_AU=0 TRACKTION_ENABLE_TIMESTRETCH_SOUNDTOUCH=1)
    target_link_libraries(AyotbiRenderWorker PRIVATE ayotbi_session tracktion::tracktion_engine juce::juce_cryptography
        nlohmann_json::nlohmann_json juce::juce_recommended_config_flags)
    add_dependencies(Ayotbi AyotbiPluginProbe AyotbiSine_VST3 AyotbiRenderWorker)

    add_custom_target(dev-staging
        COMMAND "${CMAKE_COMMAND}" -E env "AYOTBI_COLLABORATION_ORIGIN=https://samat.studio" "$<TARGET_FILE:Ayotbi>"
        DEPENDS Ayotbi
        USES_TERMINAL
        VERBATIM
    )

    set(ayotbi_package_tools ayotbi-project ayotbi-version ayotbi-build-info ayotbi-control)
    set(ayotbi_sine_package "${CMAKE_CURRENT_BINARY_DIR}/AyotbiSine_artefacts/$<CONFIG>/VST3/Ayotbi Sine.vst3")
    if(APPLE)
        set_property(TARGET Ayotbi PROPERTY INSTALL_RPATH "@executable_path/../Frameworks")
        set_property(TARGET AyotbiAudioProbe AyotbiRenderWorker APPEND PROPERTY INSTALL_RPATH "@executable_path/../../../../Frameworks")

        install(TARGETS Ayotbi BUNDLE DESTINATION "." COMPONENT Desktop)
        install(TARGETS AyotbiAudioProbe AyotbiPluginProbe AyotbiRenderWorker
            BUNDLE DESTINATION "Ayotbi.app/Contents/Helpers" COMPONENT Desktop)
        install(TARGETS ${ayotbi_package_tools} RUNTIME DESTINATION "Ayotbi.app/Contents/Helpers" COMPONENT Desktop)
        install(DIRECTORY "${ayotbi_sine_package}" DESTINATION "Ayotbi.app/Contents/PlugIns" COMPONENT Desktop)
        ayotbi_install_macos_dependency_notices()
    elseif(WIN32)
        install(TARGETS Ayotbi AyotbiAudioProbe AyotbiPluginProbe AyotbiRenderWorker ${ayotbi_package_tools}
            RUNTIME DESTINATION "." COMPONENT Desktop)
        install(DIRECTORY "${ayotbi_sine_package}" DESTINATION "Plugins" COMPONENT Desktop)
    endif()

    juce_add_gui_app(AyotbiEngineProbe
        PRODUCT_NAME "Ayotbi Engine Probe" COMPANY_NAME "Ayotbi"
        BUNDLE_ID "com.ayotbi.engine-probe" VERSION "${PROJECT_VERSION}")
    target_sources(AyotbiEngineProbe PRIVATE src/engine_probe/Main.cpp src/engine/TracktionPluginStateSource.cpp src/engine/TracktionProjectRuntime.cpp src/engine/WarpAudio.cpp src/engine/MixerRuntime.cpp src/engine/RoutingRuntime.cpp src/engine/AutomationRuntime.cpp src/engine/PluginLatency.cpp src/engine/LevelTap.cpp)
    target_include_directories(AyotbiEngineProbe PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/generated")
    target_compile_definitions(AyotbiEngineProbe PRIVATE JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0
        JUCE_PLUGINHOST_VST=0 JUCE_PLUGINHOST_VST3=1 JUCE_PLUGINHOST_AU=0 JUCE_ASIO=0
        TRACKTION_ENABLE_TIMESTRETCH_SOUNDTOUCH=1)
    target_link_libraries(AyotbiEngineProbe PRIVATE ayotbi_session tracktion::tracktion_engine juce::juce_recommended_config_flags)

    if(BUILD_TESTING)
        target_compile_definitions(ayotbi-control PRIVATE AYOTBI_CONTROL_TESTING=1)
        target_link_libraries(ayotbi-control PRIVATE ayotbi_process ayotbi_storage)
        add_test(NAME desktop-control COMMAND ayotbi-control --verify "$<TARGET_FILE:Ayotbi>")
        set_tests_properties(desktop-control PROPERTIES TIMEOUT 60)
        add_dependencies(Ayotbi ayotbi-process-fixture)
        target_sources(Ayotbi PRIVATE tests/RenderWorkflow.cpp tests/SongWorkflow.cpp tests/ProductionWorkflow.cpp)
        target_sources(Ayotbi PRIVATE tests/VersionWorkflow.cpp tests/UiSnapshot.cpp tests/SourceControlWorkflow.cpp)
        target_sources(Ayotbi PRIVATE tests/BranchWorkflow.cpp tests/VersionMergeWorkflow.cpp)
        target_compile_definitions(Ayotbi PRIVATE AYOTBI_PROCESS_FIXTURE="$<TARGET_FILE:ayotbi-process-fixture>")
        target_sources(Ayotbi PRIVATE tests/DesktopWorkflow.cpp tests/RecordingWorkflow.cpp tests/MixedRecordingWorkflow.cpp tests/MidiWorkflow.cpp tests/MidiStepWorkflow.cpp tests/MixerWorkflow.cpp tests/RoutingWorkflow.cpp tests/AutomationWorkflow.cpp tests/PdcWorkflow.cpp tests/RecoveryWorkflow.cpp)
        target_include_directories(Ayotbi PRIVATE tests)
        target_compile_definitions(Ayotbi PRIVATE AYOTBI_DESKTOP_TESTING=1)
        juce_add_plugin(AyotbiTestGain
            COMPANY_NAME "Ayotbi" BUNDLE_ID "com.ayotbi.test-gain"
            PLUGIN_MANUFACTURER_CODE Aytb PLUGIN_CODE Atgn
            FORMATS VST3 PRODUCT_NAME "Ayotbi Test Gain" COPY_PLUGIN_AFTER_BUILD FALSE
            IS_SYNTH FALSE NEEDS_MIDI_INPUT FALSE NEEDS_MIDI_OUTPUT FALSE)
        target_sources(AyotbiTestGain PRIVATE tests/plugins/GainProcessor.cpp)
        target_compile_definitions(AyotbiTestGain PUBLIC JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JUCE_VST3_CAN_REPLACE_VST2=0)
        target_link_libraries(AyotbiTestGain PRIVATE juce::juce_audio_processors juce::juce_recommended_config_flags)
        juce_add_plugin(AyotbiTestDelay
            COMPANY_NAME "Ayotbi" BUNDLE_ID "com.ayotbi.test-delay"
            PLUGIN_MANUFACTURER_CODE Aytb PLUGIN_CODE Atdl
            FORMATS VST3 PRODUCT_NAME "Ayotbi Test Delay" COPY_PLUGIN_AFTER_BUILD FALSE
            IS_SYNTH FALSE NEEDS_MIDI_INPUT FALSE NEEDS_MIDI_OUTPUT FALSE)
        target_sources(AyotbiTestDelay PRIVATE tests/plugins/DelayProcessor.cpp)
        target_compile_definitions(AyotbiTestDelay PUBLIC JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JUCE_VST3_CAN_REPLACE_VST2=0)
        target_link_libraries(AyotbiTestDelay PRIVATE juce::juce_audio_processors juce::juce_recommended_config_flags)
        juce_add_plugin(AyotbiTestSidechain
            COMPANY_NAME "Ayotbi" BUNDLE_ID "com.ayotbi.test-sidechain"
            PLUGIN_MANUFACTURER_CODE Aytb PLUGIN_CODE Atsc
            FORMATS VST3 PRODUCT_NAME "Ayotbi Test Sidechain" COPY_PLUGIN_AFTER_BUILD FALSE
            IS_SYNTH FALSE NEEDS_MIDI_INPUT FALSE NEEDS_MIDI_OUTPUT FALSE)
        target_sources(AyotbiTestSidechain PRIVATE tests/plugins/SidechainProcessor.cpp)
        target_compile_definitions(AyotbiTestSidechain PUBLIC JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JUCE_VST3_CAN_REPLACE_VST2=0)
        target_link_libraries(AyotbiTestSidechain PRIVATE juce::juce_audio_processors juce::juce_recommended_config_flags)
        get_target_property(AYOTBI_TEST_SIDECHAIN_BUNDLE AyotbiTestSidechain_VST3 JUCE_PLUGIN_ARTEFACT_FILE)
        set_source_files_properties(tests/RenderWorkflow.cpp tests/UiSnapshot.cpp PROPERTIES
            COMPILE_DEFINITIONS "AYOTBI_TEST_SIDECHAIN_BUNDLE=\"${AYOTBI_TEST_SIDECHAIN_BUNDLE}\"")
        juce_add_plugin(AyotbiTestMultiOutput
            COMPANY_NAME "Ayotbi" BUNDLE_ID "com.ayotbi.test-multi-output"
            PLUGIN_MANUFACTURER_CODE Aytb PLUGIN_CODE Atmo
            FORMATS VST3 PRODUCT_NAME "Ayotbi Test Multi Output" COPY_PLUGIN_AFTER_BUILD FALSE
            IS_SYNTH TRUE NEEDS_MIDI_INPUT TRUE NEEDS_MIDI_OUTPUT FALSE)
        target_sources(AyotbiTestMultiOutput PRIVATE tests/plugins/MultiOutputProcessor.cpp)
        target_compile_definitions(AyotbiTestMultiOutput PUBLIC JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JUCE_VST3_CAN_REPLACE_VST2=0)
        target_link_libraries(AyotbiTestMultiOutput PRIVATE juce::juce_audio_processors juce::juce_recommended_config_flags)
        get_target_property(AYOTBI_TEST_MULTI_OUTPUT_BUNDLE AyotbiTestMultiOutput_VST3 JUCE_PLUGIN_ARTEFACT_FILE)
        set_property(SOURCE tests/RenderWorkflow.cpp tests/UiSnapshot.cpp APPEND PROPERTY
            COMPILE_DEFINITIONS "AYOTBI_TEST_MULTI_OUTPUT_BUNDLE=\"${AYOTBI_TEST_MULTI_OUTPUT_BUNDLE}\"")
        add_dependencies(Ayotbi AyotbiTestGain_VST3 AyotbiTestDelay_VST3 AyotbiTestSidechain_VST3 AyotbiTestMultiOutput_VST3)
    endif()

    set(AYOTBI_ASIO_SDK_PATH "" CACHE PATH "ASIO SDK directory for Windows audio probes")
    if(WIN32 AND AYOTBI_ASIO_SDK_PATH)
        if(NOT EXISTS "${AYOTBI_ASIO_SDK_PATH}/common/iasiodrv.h")
            message(FATAL_ERROR "ASIO SDK must contain common/iasiodrv.h")
        endif()
        target_include_directories(AyotbiAudioProbe PRIVATE "${AYOTBI_ASIO_SDK_PATH}/common")
        target_include_directories(Ayotbi PRIVATE "${AYOTBI_ASIO_SDK_PATH}/common")
        target_compile_definitions(AyotbiAudioProbe PRIVATE JUCE_ASIO=1)
        target_compile_definitions(Ayotbi PRIVATE JUCE_ASIO=1)
    else()
        target_compile_definitions(AyotbiAudioProbe PRIVATE JUCE_ASIO=0)
        target_compile_definitions(Ayotbi PRIVATE JUCE_ASIO=0)
    endif()
endif()

if(BUILD_TESTING)
    add_executable(ayotbi-render-plan-tests tests/RenderPlanTests.cpp)
    target_link_libraries(ayotbi-render-plan-tests PRIVATE ayotbi_project)
    add_test(NAME render-plan COMMAND ayotbi-render-plan-tests)
    add_executable(ayotbi-recovery-tests tests/RecoveryTests.cpp)
    target_link_libraries(ayotbi-recovery-tests PRIVATE ayotbi_storage SQLite::SQLite3)
    target_compile_definitions(ayotbi-recovery-tests PRIVATE AYOTBI_EXPECTED_SQLITE_VERSION="${AYOTBI_SQLITE_VERSION}")
    add_test(NAME project-recovery COMMAND ayotbi-recovery-tests)
    set_tests_properties(project-recovery PROPERTIES TIMEOUT 30)
    add_executable(ayotbi-latency-plan-tests tests/LatencyPlanTests.cpp)
    target_link_libraries(ayotbi-latency-plan-tests PRIVATE ayotbi_project)
    add_test(NAME latency-plan COMMAND ayotbi-latency-plan-tests)
    set_tests_properties(latency-plan PROPERTIES TIMEOUT 10)
    add_executable(ayotbi-automation-edit-tests tests/AutomationEditTests.cpp)
    target_link_libraries(ayotbi-automation-edit-tests PRIVATE ayotbi_project)
    add_test(NAME automation-edit COMMAND ayotbi-automation-edit-tests)
    set_tests_properties(automation-edit PROPERTIES TIMEOUT 10)
    add_executable(ayotbi-routing-edit-tests tests/RoutingEditTests.cpp)
    target_link_libraries(ayotbi-routing-edit-tests PRIVATE ayotbi_project)
    add_test(NAME routing-edit COMMAND ayotbi-routing-edit-tests)
    set_tests_properties(routing-edit PROPERTIES TIMEOUT 10)
    add_executable(ayotbi-midi-edit-tests tests/MidiEditTests.cpp)
    target_link_libraries(ayotbi-midi-edit-tests PRIVATE ayotbi_project)
    add_test(NAME midi-edit COMMAND ayotbi-midi-edit-tests)
    set_tests_properties(midi-edit PROPERTIES TIMEOUT 10)
    add_executable(ayotbi-clip-edit-tests tests/AudioClipEditTests.cpp)
    target_link_libraries(ayotbi-clip-edit-tests PRIVATE ayotbi_project)
    add_test(NAME audio-clip-edit COMMAND ayotbi-clip-edit-tests)
    set_tests_properties(audio-clip-edit PROPERTIES TIMEOUT 10)
    add_executable(ayotbi-session-tests tests/SessionTests.cpp)
    target_link_libraries(ayotbi-session-tests PRIVATE ayotbi_session)
    add_test(NAME project-session COMMAND ayotbi-session-tests)
    set_tests_properties(project-session PROPERTIES TIMEOUT 10)
    add_executable(ayotbi-snapshot-tests tests/SnapshotTests.cpp)
    target_link_libraries(ayotbi-snapshot-tests PRIVATE ayotbi_storage)
    add_test(NAME project-snapshot COMMAND ayotbi-snapshot-tests)
    set_tests_properties(project-snapshot PROPERTIES TIMEOUT 20)
    add_executable(ayotbi-diff-tests tests/ProjectDiffTests.cpp)
    target_link_libraries(ayotbi-diff-tests PRIVATE ayotbi_project)
    add_test(NAME project-diff COMMAND ayotbi-diff-tests)
    set_tests_properties(project-diff PROPERTIES TIMEOUT 10)
    add_executable(ayotbi-music-diff-tests tests/MusicDiffTests.cpp)
    target_link_libraries(ayotbi-music-diff-tests PRIVATE ayotbi_project)
    add_test(NAME music-diff COMMAND ayotbi-music-diff-tests)
    add_test(NAME project-cli COMMAND "${CMAKE_COMMAND}"
        "-DPROGRAM=$<TARGET_FILE:ayotbi-project>"
        "-DFIXTURES=${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/project-tools"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/VerifyProjectTool.cmake")
    set_tests_properties(project-cli PROPERTIES TIMEOUT 20)
    add_executable(ayotbi-storage-tests tests/StorageTests.cpp)
    target_link_libraries(ayotbi-storage-tests PRIVATE ayotbi_storage)
    add_test(NAME project-storage COMMAND ayotbi-storage-tests)
    set_tests_properties(project-storage PROPERTIES TIMEOUT 30)
    add_executable(ayotbi-editor-tests tests/EditorTests.cpp)
    target_link_libraries(ayotbi-editor-tests PRIVATE ayotbi_project)
    add_test(NAME project-editor COMMAND ayotbi-editor-tests)
    set_tests_properties(project-editor PROPERTIES TIMEOUT 10)
    add_executable(ayotbi-project-tests tests/ProjectTests.cpp)
    target_link_libraries(ayotbi-project-tests PRIVATE ayotbi_project)
    add_test(NAME project-model COMMAND ayotbi-project-tests)
    set_tests_properties(project-model PROPERTIES TIMEOUT 10)
    add_test(NAME build-info
        COMMAND "${CMAKE_COMMAND}"
            "-DPROGRAM=$<TARGET_FILE:ayotbi-build-info>"
            "-DEXPECTED_VERSION=${PROJECT_VERSION}"
            "-DEXPECTED_JUCE_REVISION=${AYOTBI_JUCE_REVISION}"
            "-DEXPECTED_TRACKTION_REVISION=${AYOTBI_TRACKTION_REVISION}"
            "-DEXPECTED_TRACKTION_PATCH_SHA256=${AYOTBI_TRACKTION_PATCH_SHA256}"
            "-DEXPECTED_SQLITE_VERSION=${AYOTBI_SQLITE_VERSION}" "-DEXPECTED_SQLITE_SHA256=${AYOTBI_SQLITE_SHA256}"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/VerifyBuildInfo.cmake")
    set_tests_properties(build-info PROPERTIES TIMEOUT 10)
    if(TARGET Ayotbi)
        add_test(NAME recovery-workflow COMMAND Ayotbi --recovery-workflow-test)
        set_tests_properties(recovery-workflow PROPERTIES TIMEOUT 45)
        add_test(NAME routing-workflow COMMAND Ayotbi --routing-workflow-test)
        set_tests_properties(routing-workflow PROPERTIES TIMEOUT 45)
        add_test(NAME mixer-workflow COMMAND Ayotbi --mixer-workflow-test)
        set_tests_properties(mixer-workflow PROPERTIES TIMEOUT 25)
        add_test(NAME midi-workflow COMMAND Ayotbi --midi-workflow-test)
        if(APPLE)
            add_test(NAME midi-step-workflow COMMAND Ayotbi --midi-step-workflow-test)
            set_tests_properties(midi-step-workflow PROPERTIES TIMEOUT 20)
        endif()
        set_tests_properties(midi-workflow PROPERTIES TIMEOUT 40 PASS_REGULAR_EXPRESSION "retrospective performance, two-pad drum performance, and three loop passes passed")
        add_test(NAME audio-recording-workflow COMMAND Ayotbi --recording-workflow-test)
        add_test(NAME audio-recording-count-in-workflow COMMAND Ayotbi --recording-count-in-workflow-test)
        add_test(NAME mixed-recording-workflow COMMAND Ayotbi --mixed-recording-workflow-test)
        set_tests_properties(audio-recording-workflow audio-recording-count-in-workflow mixed-recording-workflow PROPERTIES TIMEOUT 30)
        add_test(NAME desktop-workflow COMMAND Ayotbi --workflow-test)
        set_tests_properties(desktop-workflow PROPERTIES TIMEOUT 30)
        add_test(NAME desktop-startup COMMAND Ayotbi --smoke-test)
        set_tests_properties(desktop-startup PROPERTIES TIMEOUT 20)
        get_target_property(AYOTBI_TEST_GAIN_BUNDLE AyotbiTestGain_VST3 JUCE_PLUGIN_ARTEFACT_FILE)
        get_target_property(AYOTBI_TEST_DELAY_BUNDLE AyotbiTestDelay_VST3 JUCE_PLUGIN_ARTEFACT_FILE)
        add_test(NAME pdc-workflow COMMAND Ayotbi --pdc-workflow-test "${AYOTBI_TEST_DELAY_BUNDLE}")
        set_tests_properties(pdc-workflow PROPERTIES TIMEOUT 45)
        add_test(NAME automation-workflow COMMAND Ayotbi --automation-workflow-test "${AYOTBI_TEST_GAIN_BUNDLE}")
        add_test(NAME plugin-handoff COMMAND Ayotbi --plugin-handoff-workflow-test "${AYOTBI_TEST_GAIN_BUNDLE}")
        set_tests_properties(plugin-handoff PROPERTIES TIMEOUT 60 PASS_REGULAR_EXPRESSION "[0-9]+ missing-plugin handoff checks passed")
        add_test(NAME render-workflow COMMAND Ayotbi --render-workflow-test "${AYOTBI_TEST_GAIN_BUNDLE}")
        add_test(NAME version-workflow COMMAND Ayotbi --version-workflow-test)
        add_test(NAME source-control-workflow COMMAND Ayotbi --source-control-workflow-test)
        add_test(NAME version-merge-workflow COMMAND Ayotbi --version-merge-workflow-test)
        set_tests_properties(version-merge-workflow PROPERTIES TIMEOUT 100)
        add_test(NAME branch-workflow COMMAND Ayotbi --branch-workflow-test)
        set_tests_properties(branch-workflow PROPERTIES TIMEOUT 100)
        set_tests_properties(version-workflow PROPERTIES TIMEOUT 75)
        set_tests_properties(source-control-workflow PROPERTIES TIMEOUT 200)
        add_test(NAME production-workflow COMMAND Ayotbi --production-workflow-test)
        # The native keyboard-focus assertions require the test window to own focus.
        set_tests_properties(production-workflow PROPERTIES
            TIMEOUT 90 RUN_SERIAL TRUE PASS_REGULAR_EXPRESSION "One song passed:")
        add_test(NAME song-workflow COMMAND Ayotbi --song-workflow-test)
        set_tests_properties(song-workflow PROPERTIES TIMEOUT 60)
        set_tests_properties(render-workflow PROPERTIES TIMEOUT 120)
        set_tests_properties(automation-workflow PROPERTIES TIMEOUT 45)
        add_test(NAME engine-model-probe
            COMMAND "${CMAKE_COMMAND}" "-DPROGRAM=$<TARGET_FILE:AyotbiEngineProbe>"
                "-DPLUGIN=${AYOTBI_TEST_GAIN_BUNDLE}"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/VerifyEngineProbe.cmake")
        set_tests_properties(engine-model-probe PROPERTIES TIMEOUT 60)
        add_test(NAME plugin-probe
            COMMAND "${CMAKE_COMMAND}" "-DPROGRAM=$<TARGET_FILE:AyotbiPluginProbe>"
                "-DPLUGIN=${AYOTBI_TEST_GAIN_BUNDLE}" "-DAPPLE_HOST=${APPLE}"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/VerifyPluginProbe.cmake")
        set_tests_properties(plugin-probe PROPERTIES TIMEOUT 45)
        if(APPLE)
            add_test(NAME audio-unit-probe
                COMMAND "${CMAKE_COMMAND}" "-DPROGRAM=$<TARGET_FILE:AyotbiPluginProbe>"
                    -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/VerifyAudioUnitProbe.cmake")
            set_tests_properties(audio-unit-probe PROPERTIES TIMEOUT 20)
        endif()
        add_test(NAME audio-probe-startup
            COMMAND "${CMAKE_COMMAND}" "-DPROGRAM=$<TARGET_FILE:AyotbiAudioProbe>"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/VerifyAudioProbe.cmake")
        set_tests_properties(audio-probe-startup PROPERTIES TIMEOUT 30)
    endif()
endif()

if(MSVC)
    get_property(ayotbi_targets DIRECTORY PROPERTY BUILDSYSTEM_TARGETS)
    foreach(target IN LISTS ayotbi_targets)
        get_target_property(target_type "${target}" TYPE)
        if(target_type STREQUAL "EXECUTABLE")
            target_sources("${target}" PRIVATE cmake/WindowsLongPaths.manifest)
        endif()
    endforeach()
endif()
