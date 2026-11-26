set(AYOTBI_MAC_APPCAST_URL "" CACHE STRING "HTTPS URL of the macOS update feed")
set(AYOTBI_MAC_UPDATE_PUBLIC_KEY "" CACHE STRING "Base64 Sparkle EdDSA public key")

set(ayotbi_mac_update_plist "")
if(NOT AYOTBI_MAC_APPCAST_URL STREQUAL "" OR NOT AYOTBI_MAC_UPDATE_PUBLIC_KEY STREQUAL "")
    if(NOT AYOTBI_MAC_APPCAST_URL MATCHES "^https://[^/?#@<> \t\r\n]+/[^<># \t\r\n]+$")
        message(FATAL_ERROR "AYOTBI_MAC_APPCAST_URL must be an HTTPS feed URL")
    endif()
    string(LENGTH "${AYOTBI_MAC_UPDATE_PUBLIC_KEY}" public_key_length)
    if(NOT public_key_length EQUAL 44 OR NOT AYOTBI_MAC_UPDATE_PUBLIC_KEY MATCHES "^[A-Za-z0-9+/]+=$")
        message(FATAL_ERROR "AYOTBI_MAC_UPDATE_PUBLIC_KEY must be a base64-encoded 32-byte EdDSA public key")
    endif()

    string(REPLACE "&" "&amp;" appcast_url_xml "${AYOTBI_MAC_APPCAST_URL}")
    set(minimum_system_version_xml "")
    if(CMAKE_OSX_DEPLOYMENT_TARGET)
        set(minimum_system_version_xml "<key>LSMinimumSystemVersion</key><string>${CMAKE_OSX_DEPLOYMENT_TARGET}</string>")
    endif()

    string(CONCAT ayotbi_mac_update_plist "<plist><dict>" "${minimum_system_version_xml}"
        "<key>SUFeedURL</key><string>${appcast_url_xml}</string>"
        "<key>SUPublicEDKey</key><string>${AYOTBI_MAC_UPDATE_PUBLIC_KEY}</string>"
        "<key>SUEnableAutomaticChecks</key><true/>"
        "<key>SUAutomaticallyUpdate</key><true/>"
        "<key>SUVerifyUpdateBeforeExtraction</key><true/>"
        "</dict></plist>")
endif()

function(ayotbi_add_mac_updates target)
    set(contents "$<TARGET_BUNDLE_CONTENT_DIR:${target}>")
    set(embedded_framework "${contents}/Frameworks/Sparkle.framework")
    set(embedded_license "${contents}/Resources/Sparkle-LICENSE.txt")
    add_custom_command(TARGET ${target} POST_BUILD
        COMMAND "${CMAKE_COMMAND}" -E rm -rf "${embedded_framework}"
        COMMAND "${CMAKE_COMMAND}" -E rm -f "${embedded_license}"
        VERBATIM
    )
    if(ayotbi_mac_update_plist STREQUAL "")
        return()
    endif()

    include(FetchContent)
    FetchContent_Declare(sparkle
        URL "https://github.com/sparkle-project/Sparkle/releases/download/2.10.1/Sparkle-2.10.1.tar.xz"
        URL_HASH SHA256=1a856d2a9edb8e628de88121d7be04cf0e2167f8641650b78fca00b14244cf27
        DOWNLOAD_EXTRACT_TIMESTAMP FALSE
    )
    FetchContent_MakeAvailable(sparkle)

    set(sparkle_framework "${sparkle_SOURCE_DIR}/Sparkle.framework")
    target_sources(${target} PRIVATE src/desktop/MacUpdateChecks.mm)
    set_property(SOURCE src/desktop/MacUpdateChecks.mm APPEND PROPERTY COMPILE_OPTIONS -fobjc-arc)
    target_compile_definitions(${target} PRIVATE AYOTBI_MAC_UPDATES=1)
    target_link_libraries(${target} PRIVATE "${sparkle_framework}")
    set_property(TARGET ${target} APPEND PROPERTY BUILD_RPATH "@executable_path/../Frameworks")

    add_custom_command(TARGET ${target} POST_BUILD
        COMMAND "${CMAKE_COMMAND}" -E make_directory "${contents}/Frameworks" "${contents}/Resources"
        COMMAND /usr/bin/ditto "${sparkle_framework}" "${embedded_framework}"
        COMMAND "${CMAKE_COMMAND}" -E copy "${sparkle_SOURCE_DIR}/LICENSE" "${embedded_license}"
        VERBATIM
    )
endfunction()
