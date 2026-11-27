function(ayotbi_add_brand_fonts target)
    set(font_dir "${CMAKE_CURRENT_BINARY_DIR}/brand-fonts")
    set(font_path "${font_dir}/GyunMyeongjo-Regular.otf")
    file(MAKE_DIRECTORY "${font_dir}")
    file(DOWNLOAD
        "https://github.com/ssayuz/gyun-fonts/releases/download/v0.1/GyunMyeongjo-Regular.otf"
        "${font_path}"
        EXPECTED_HASH SHA256=a5b57569dca33f554a9efb8af5d5dea79827df47b78dc1113c7202c0c8668ee9
        TLS_VERIFY ON TIMEOUT 120
    )
    juce_add_binary_data(ayotbi_brand_fonts
        NAMESPACE AyotbiBrandFonts HEADER_NAME AyotbiBrandFonts.h
        SOURCES "${font_path}")
    target_link_libraries(${target} PRIVATE ayotbi_brand_fonts)

    if(APPLE)
        set(license_dir "Ayotbi.app/Contents/Resources/ThirdPartyLicenses")
    else()
        set(license_dir "ThirdPartyLicenses")
    endif()
    install(FILES "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../licenses/Gyun-Font-License.md"
        DESTINATION "${license_dir}" COMPONENT Desktop)
endfunction()
