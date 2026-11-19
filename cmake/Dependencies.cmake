include_guard(GLOBAL)

# Tracktion v3.2.0 and the exact JUCE submodule recorded by that release.
set(AYOTBI_TRACKTION_REVISION "0a5f4e6a5f53d09c89b414a44386a12df7fa1ec6")
set(AYOTBI_JUCE_REVISION "19edd538429c93d277bf95b55aaa7e3eb545f951")
set(AYOTBI_SQLITE_VERSION "3.54.1")
set(AYOTBI_SQLITE_SHA256 "0a9c8e34352dad46006aa82836d5383bff9dc6bc9ce5a60553c05aa30e6ad1f9")
set(AYOTBI_TRACKTION_PATCH "${CMAKE_CURRENT_LIST_DIR}/../patches/tracktion-midi-device-flush.patch")
set(AYOTBI_TRACKTION_MIDI_PATCH "${CMAKE_CURRENT_LIST_DIR}/../patches/tracktion-hosted-midi-offset.patch")
set(AYOTBI_TRACKTION_WAVE_PATCH "${CMAKE_CURRENT_LIST_DIR}/../patches/tracktion-wave-recording-block-position.patch")
set(AYOTBI_TRACKTION_COUNT_IN_PATCH "${CMAKE_CURRENT_LIST_DIR}/../patches/tracktion-count-in-meter.patch")
set(AYOTBI_TRACKTION_CYCLE_PATCH "${CMAKE_CURRENT_LIST_DIR}/../patches/tracktion-keep-cycle-recording-source.patch")
set(AYOTBI_TRACKTION_SIDECHAIN_PATCH "${CMAKE_CURRENT_LIST_DIR}/../patches/tracktion-sidechain-output-tap.patch")
set(AYOTBI_TRACKTION_INSTRUMENT_OUTPUT_PATCH "${CMAKE_CURRENT_LIST_DIR}/../patches/tracktion-instrument-output-routing.patch")
set(AYOTBI_TRACKTION_FREEZE_PATCH "${CMAKE_CURRENT_LIST_DIR}/../patches/tracktion-skip-frozen-plugins.patch")
set(AYOTBI_TRACKTION_RENDER_SOURCE_END_PATCH "${CMAKE_CURRENT_LIST_DIR}/../patches/tracktion-render-source-end.patch")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
    "${AYOTBI_TRACKTION_PATCH}" "${AYOTBI_TRACKTION_MIDI_PATCH}" "${AYOTBI_TRACKTION_WAVE_PATCH}" "${AYOTBI_TRACKTION_COUNT_IN_PATCH}" "${AYOTBI_TRACKTION_CYCLE_PATCH}"
    "${AYOTBI_TRACKTION_SIDECHAIN_PATCH}" "${AYOTBI_TRACKTION_INSTRUMENT_OUTPUT_PATCH}" "${AYOTBI_TRACKTION_FREEZE_PATCH}" "${AYOTBI_TRACKTION_RENDER_SOURCE_END_PATCH}")
file(SHA256 "${AYOTBI_TRACKTION_PATCH}" tracktion_flush_patch_hash)
file(SHA256 "${AYOTBI_TRACKTION_MIDI_PATCH}" tracktion_midi_patch_hash)
file(SHA256 "${AYOTBI_TRACKTION_WAVE_PATCH}" tracktion_wave_patch_hash)
file(SHA256 "${AYOTBI_TRACKTION_COUNT_IN_PATCH}" tracktion_count_in_patch_hash)
file(SHA256 "${AYOTBI_TRACKTION_CYCLE_PATCH}" tracktion_cycle_patch_hash)
file(SHA256 "${AYOTBI_TRACKTION_SIDECHAIN_PATCH}" tracktion_sidechain_patch_hash)
file(SHA256 "${AYOTBI_TRACKTION_INSTRUMENT_OUTPUT_PATCH}" tracktion_instrument_output_patch_hash)
file(SHA256 "${AYOTBI_TRACKTION_FREEZE_PATCH}" tracktion_freeze_patch_hash)
file(SHA256 "${AYOTBI_TRACKTION_RENDER_SOURCE_END_PATCH}" tracktion_render_source_end_patch_hash)
string(SHA256 AYOTBI_TRACKTION_PATCH_SHA256 "${tracktion_flush_patch_hash}:${tracktion_midi_patch_hash}:${tracktion_wave_patch_hash}:${tracktion_count_in_patch_hash}:${tracktion_cycle_patch_hash}:${tracktion_sidechain_patch_hash}:${tracktion_instrument_output_patch_hash}:${tracktion_freeze_patch_hash}:${tracktion_render_source_end_patch_hash}")

function(ayotbi_apply_tracktion_patch source patch)
    get_filename_component(source_parent "${source}" DIRECTORY)
    # Stop git at FetchContent's parent so ignored dependency files are patched.
    set(patch_command "${CMAKE_COMMAND}" -E env "GIT_CEILING_DIRECTORIES=${source_parent}"
        "${GIT_EXECUTABLE}" -c core.autocrlf=false apply)
    execute_process(COMMAND ${patch_command} --reverse --check "${patch}"
        WORKING_DIRECTORY "${source}" RESULT_VARIABLE patch_applied OUTPUT_QUIET ERROR_QUIET)
    if(NOT patch_applied EQUAL 0)
        execute_process(COMMAND ${patch_command} --check "${patch}"
            WORKING_DIRECTORY "${source}" RESULT_VARIABLE patch_clean OUTPUT_QUIET ERROR_QUIET)
        if(NOT patch_clean EQUAL 0)
            message(FATAL_ERROR "Pinned Tracktion sources do not match ${patch}")
        endif()
        execute_process(COMMAND ${patch_command} "${patch}"
            WORKING_DIRECTORY "${source}" COMMAND_ERROR_IS_FATAL ANY)
    endif()
endfunction()

function(ayotbi_load_json_dependency)
    include(FetchContent)
    set(JSON_BuildTests OFF CACHE BOOL "" FORCE)
    set(JSON_Install OFF CACHE BOOL "" FORCE)
    FetchContent_Declare(nlohmann_json
        URL "https://codeload.github.com/nlohmann/json/tar.gz/55f93686c01528224f448c19128836e7df245f72"
        URL_HASH SHA256=67f4cdd9ca930c9c1e130af4a437c7fc98fab77a2846fc2d2a14b4943831f8ef
        DOWNLOAD_EXTRACT_TIMESTAMP FALSE
    )
    FetchContent_MakeAvailable(nlohmann_json)
endfunction()

function(ayotbi_load_sqlite_dependency)
    include(FetchContent)
    FetchContent_Declare(sqlite_amalgamation
        URL "https://www.sqlite.org/2026/sqlite-amalgamation-3540100.zip"
        URL_HASH "SHA256=${AYOTBI_SQLITE_SHA256}"
        DOWNLOAD_EXTRACT_TIMESTAMP FALSE
    )
    FetchContent_MakeAvailable(sqlite_amalgamation)
    find_package(Threads REQUIRED)
    add_library(ayotbi_sqlite STATIC "${sqlite_amalgamation_SOURCE_DIR}/sqlite3.c")
    target_include_directories(ayotbi_sqlite SYSTEM PUBLIC "${sqlite_amalgamation_SOURCE_DIR}")
    target_compile_definitions(ayotbi_sqlite PRIVATE SQLITE_THREADSAFE=1 SQLITE_OMIT_LOAD_EXTENSION=1 SQLITE_DQS=0)
    target_link_libraries(ayotbi_sqlite PUBLIC Threads::Threads)
    set_target_properties(ayotbi_sqlite PROPERTIES POSITION_INDEPENDENT_CODE ON)
    add_library(SQLite::SQLite3 ALIAS ayotbi_sqlite)
endfunction()

function(ayotbi_load_audio_dependencies)
    include(FetchContent)
    FetchContent_Declare(juce
        URL "https://codeload.github.com/juce-framework/JUCE/tar.gz/${AYOTBI_JUCE_REVISION}"
        URL_HASH SHA256=5be3406ca3c7e4e757b1ca4d8e9083024563ce05a3a675597adadbcc8f334e82
        DOWNLOAD_EXTRACT_TIMESTAMP FALSE
    )
    FetchContent_MakeAvailable(juce)

    # Only register modules. The upstream root also builds examples and benchmarks.
    FetchContent_Declare(tracktion_engine
        URL "https://codeload.github.com/Tracktion/tracktion_engine/tar.gz/${AYOTBI_TRACKTION_REVISION}"
        URL_HASH SHA256=06536e8d5d68a22100bab0c8db59402638eded4b7c7decce19d71b511d587238
        DOWNLOAD_EXTRACT_TIMESTAMP FALSE
        SOURCE_SUBDIR modules
    )
    FetchContent_MakeAvailable(tracktion_engine)
    find_package(Git REQUIRED)
    ayotbi_apply_tracktion_patch("${tracktion_engine_SOURCE_DIR}" "${AYOTBI_TRACKTION_PATCH}")
    ayotbi_apply_tracktion_patch("${tracktion_engine_SOURCE_DIR}" "${AYOTBI_TRACKTION_MIDI_PATCH}")
    ayotbi_apply_tracktion_patch("${tracktion_engine_SOURCE_DIR}" "${AYOTBI_TRACKTION_WAVE_PATCH}")
    ayotbi_apply_tracktion_patch("${tracktion_engine_SOURCE_DIR}" "${AYOTBI_TRACKTION_COUNT_IN_PATCH}")
    ayotbi_apply_tracktion_patch("${tracktion_engine_SOURCE_DIR}" "${AYOTBI_TRACKTION_CYCLE_PATCH}")
    ayotbi_apply_tracktion_patch("${tracktion_engine_SOURCE_DIR}" "${AYOTBI_TRACKTION_SIDECHAIN_PATCH}")
    ayotbi_apply_tracktion_patch("${tracktion_engine_SOURCE_DIR}" "${AYOTBI_TRACKTION_INSTRUMENT_OUTPUT_PATCH}")
    ayotbi_apply_tracktion_patch("${tracktion_engine_SOURCE_DIR}" "${AYOTBI_TRACKTION_FREEZE_PATCH}")
    ayotbi_apply_tracktion_patch("${tracktion_engine_SOURCE_DIR}" "${AYOTBI_TRACKTION_RENDER_SOURCE_END_PATCH}")
    file(SHA256 "${tracktion_engine_SOURCE_DIR}/modules/tracktion_engine/playback/graph/tracktion_EditNodeBuilder.cpp" patched_graph_hash)
    file(SHA256 "${tracktion_engine_SOURCE_DIR}/modules/tracktion_engine/playback/graph/tracktion_NodeRenderContext.cpp" patched_render_context_hash)
    file(SHA256 "${tracktion_engine_SOURCE_DIR}/modules/tracktion_engine/playback/tracktion_TransportControl.cpp" patched_transport_hash)
    file(SHA256 "${tracktion_engine_SOURCE_DIR}/modules/tracktion_engine/playback/tracktion_DeviceManager.h" patched_header_hash)
    file(SHA256 "${tracktion_engine_SOURCE_DIR}/modules/tracktion_engine/playback/tracktion_DeviceManager.cpp" patched_source_hash)
    file(SHA256 "${tracktion_engine_SOURCE_DIR}/modules/tracktion_engine/playback/tracktion_HostedAudioDevice.cpp" patched_hosted_hash)
    file(SHA256 "${tracktion_engine_SOURCE_DIR}/modules/tracktion_engine/playback/tracktion_EditPlaybackContext.cpp" patched_context_hash)
    file(SHA256 "${tracktion_engine_SOURCE_DIR}/modules/tracktion_engine/playback/tracktion_EditPlaybackContext.h" patched_context_header_hash)
    file(SHA256 "${tracktion_engine_SOURCE_DIR}/modules/tracktion_engine/playback/devices/tracktion_WaveInputDevice.cpp" patched_wave_hash)
    if(NOT patched_transport_hash STREQUAL "0d900cc7ddb289fe265f051ed6c4c39834e6c0d89371af20387ba9cf788976f8"
        OR NOT patched_header_hash STREQUAL "f3e596dabae58bc85d0cc3d65270db93b94342c8185575576b0003e2964abf89"
        OR NOT patched_source_hash STREQUAL "19d2ad636551260e7e7c40f76a54219e740dcee54e5f8ad5e9dbfc8d5c89f76b"
        OR NOT patched_hosted_hash STREQUAL "6121a951e114d2ac6b282029ab050b3fe68645f002a10c40ebd631dde67de5c9"
        OR NOT patched_context_hash STREQUAL "451fa88f3ed9b3079aa24bf7584c31f264a1c4e74d434e64c9249e2da49ca53a"
        OR NOT patched_context_header_hash STREQUAL "d25a1b0c8ca6155aece560f7e867c48c15b91ae09d2ddd1a9007318a44a2966c"
        OR NOT patched_wave_hash STREQUAL "47b8655e3a00a152a3f8b7e5c045ecba7913ed9e4b297fd26f6f0fe665140759"
        OR NOT patched_graph_hash STREQUAL "9fb8aa7f8cd9a0f8cf21ff39608b33fb8d18e81ea46952b23f7a67cc82f5e16b"
        OR NOT patched_render_context_hash STREQUAL "16b954b23fe91e2a32f7e686e942351bf31b9b65196703701560afc7f8420202")
        message(FATAL_ERROR "Tracktion patch source verification failed")
    endif()
endfunction()

function(ayotbi_load_hash_dependency)
    include(FetchContent)
    set(PICOSHA2_TEST OFF CACHE BOOL "" FORCE)
    set(PICOSHA2_EXAMPLE OFF CACHE BOOL "" FORCE)
    FetchContent_Declare(picosha2
        URL "https://codeload.github.com/okdshin/PicoSHA2/tar.gz/161cb3fc4170fa7a3eca9e582cebd27cc4d1fe29"
        URL_HASH SHA256=6cf473a00c98298d3ddee0aed853e3c799791f49dbc01c996ea46cb248e85802
        DOWNLOAD_EXTRACT_TIMESTAMP FALSE
    )
    FetchContent_MakeAvailable(picosha2)
endfunction()
