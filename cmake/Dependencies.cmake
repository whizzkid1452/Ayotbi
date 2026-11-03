include_guard(GLOBAL)

# Tracktion v3.2.0 and the exact JUCE submodule recorded by that release.
set(AYOTBI_TRACKTION_REVISION "0a5f4e6a5f53d09c89b414a44386a12df7fa1ec6")
set(AYOTBI_JUCE_REVISION "19edd538429c93d277bf95b55aaa7e3eb545f951")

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
endfunction()

