function(ayotbi_add_brand_fonts target)
    set(font_dir "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../assets/fonts")
    juce_add_binary_data(ayotbi_brand_fonts
        NAMESPACE AyotbiBrandFonts HEADER_NAME AyotbiBrandFonts.h
        SOURCES "${font_dir}/DaeguBukseongro-Light.ttf" "${font_dir}/DaeguBukseongro-ExtraBold.ttf")
    target_link_libraries(${target} PRIVATE ayotbi_brand_fonts)

    if(APPLE)
        set(license_dir "Ayotbi.app/Contents/Resources/ThirdPartyLicenses")
    else()
        set(license_dir "ThirdPartyLicenses")
    endif()
    install(FILES "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../licenses/Daegu-Bukseongro.md"
        DESTINATION "${license_dir}" COMPONENT Desktop)
endfunction()
