cmake_minimum_required(VERSION 3.25)

project(Ayotbi VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

option(AYOTBI_BUILD_DESKTOP "Build the JUCE desktop application" ON)

include(CTest)
include(cmake/Dependencies.cmake)

ayotbi_load_json_dependency()
add_library(ayotbi_project STATIC src/project/Project.cpp src/project/ProjectJson.cpp src/project/Editor.cpp src/project/ProjectDiff.cpp)
target_include_directories(ayotbi_project PUBLIC src)
target_link_libraries(ayotbi_project PRIVATE nlohmann_json::nlohmann_json)
target_compile_features(ayotbi_project PUBLIC cxx_std_20)
if(MSVC)
    target_compile_options(ayotbi_project PRIVATE /W4 /WX)
else()
    target_compile_options(ayotbi_project PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()

ayotbi_load_hash_dependency()
add_library(ayotbi_storage STATIC src/storage/FileIO.cpp src/storage/ProjectStore.cpp)
target_include_directories(ayotbi_storage PUBLIC src)
target_link_libraries(ayotbi_storage PUBLIC ayotbi_project PRIVATE nlohmann_json::nlohmann_json picosha2)
if(MSVC)
    target_compile_options(ayotbi_storage PRIVATE /W4 /WX)
else()
    target_compile_options(ayotbi_storage PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()

configure_file(cmake/BuildInfo.h.in generated/ayotbi/BuildInfo.h @ONLY)

add_executable(ayotbi-project src/tools/ProjectMain.cpp)
target_link_libraries(ayotbi-project PRIVATE ayotbi_storage nlohmann_json::nlohmann_json)

add_executable(ayotbi-build-info src/tools/BuildInfoMain.cpp)
target_include_directories(ayotbi-build-info PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/generated")
target_compile_features(ayotbi-build-info PRIVATE cxx_std_20)

if(AYOTBI_BUILD_DESKTOP)
    if(NOT APPLE AND NOT WIN32)
        message(FATAL_ERROR "Desktop builds currently target macOS and Windows. Use -DAYOTBI_BUILD_DESKTOP=OFF for headless tools.")
    endif()

    ayotbi_load_audio_dependencies()

    juce_add_gui_app(Ayotbi
        PRODUCT_NAME "Ayotbi"
        COMPANY_NAME "Ayotbi"
        BUNDLE_ID "com.ayotbi.desktop"
        VERSION "${PROJECT_VERSION}"
    )
    target_sources(Ayotbi PRIVATE src/desktop/Main.cpp)
    target_include_directories(Ayotbi PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/generated")
    target_compile_definitions(Ayotbi PRIVATE JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0)
    target_link_libraries(Ayotbi PRIVATE
        juce::juce_gui_basics
        juce::juce_recommended_config_flags
        juce::juce_recommended_warning_flags
    )
endif()

if(BUILD_TESTING)
    add_executable(ayotbi-diff-tests tests/ProjectDiffTests.cpp)
    target_link_libraries(ayotbi-diff-tests PRIVATE ayotbi_project)
    add_test(NAME project-diff COMMAND ayotbi-diff-tests)
    set_tests_properties(project-diff PROPERTIES TIMEOUT 10)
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
            -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/VerifyBuildInfo.cmake")
    set_tests_properties(build-info PROPERTIES TIMEOUT 10)
    if(TARGET Ayotbi)
        add_test(NAME desktop-startup COMMAND Ayotbi --smoke-test)
        set_tests_properties(desktop-startup PROPERTIES TIMEOUT 20)
    endif()
endif()
