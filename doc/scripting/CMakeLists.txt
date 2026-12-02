file(READ "${CMAKE_CURRENT_SOURCE_DIR}/footer.html" footer)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS footer.html)
set(jsdoc_dir "${CMAKE_CURRENT_BINARY_DIR}/html")
file(GLOB_RECURSE jsdoc_inputs CONFIGURE_DEPENDS
    "*.js" "*.pm" "templates/*" "images/*" "../images/*")
set(jsdoc_manifest "${CMAKE_CURRENT_BINARY_DIR}/jsdoc-inputs.txt")
file(GENERATE OUTPUT "${jsdoc_manifest}" CONTENT "${jsdoc_inputs}\n")
add_custom_command(OUTPUT "${jsdoc_dir}/index.html"
    COMMAND "${CMAKE_COMMAND}" -E rm -rf "${jsdoc_dir}"
    COMMAND "${CMAKE_COMMAND}" -E make_directory "${jsdoc_dir}"
    COMMAND "${PERL_EXECUTABLE}" -I. jsdoc.pl -d "${jsdoc_dir}"
        --project-name "<a href=\"${PROJECT_HOMEPAGE_URL}\">FreeJ</a> scripting"
        --logo ../ipernav-small.png --page-footer "${footer}"
        "${CMAKE_CURRENT_SOURCE_DIR}"
    COMMAND "${CMAKE_COMMAND}" -E copy_directory ../images images "${jsdoc_dir}/images"
    DEPENDS jsdoc.pl .jsdoc_config stylesheet.css footer.html ../ipernav-small.png
        "${jsdoc_manifest}" ${jsdoc_inputs}
    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
    VERBATIM)
add_custom_target(freej-jsdoc ALL DEPENDS "${jsdoc_dir}/index.html")
install(DIRECTORY "${jsdoc_dir}/" DESTINATION "${CMAKE_INSTALL_DOCDIR}/jsdoc")
