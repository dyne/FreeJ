install(FILES freej.1 DESTINATION "${CMAKE_INSTALL_MANDIR}/man1")
install(FILES legacy-reference.md capabilities.md native-dependencies.md native-profiles.md
    native-ci.md scripting-contracts.md spidermonkey-port.md wasm-portability.md
    editor.md
    DESTINATION "${CMAKE_INSTALL_DOCDIR}")
install(FILES editor-project.schema.json editor-example.json editor-sequence.schema.json editor-sequence-example.json
    editor-patch.schema.json editor-title.schema.json editor-control.schema.json
    editor-analysis.schema.json editor-react.schema.json
    editor-boundaries.schema.json editor-words.schema.json
    editor-suggestions.schema.json
    DESTINATION "${CMAKE_INSTALL_DOCDIR}/editor")
configure_file(freej.dox.in freej.dox @ONLY)

find_package(Perl QUIET)
if(Perl_FOUND)
    execute_process(COMMAND "${PERL_EXECUTABLE}" -MHTML::Template -e 0
        RESULT_VARIABLE html_template_status ERROR_QUIET)
endif()
if(Perl_FOUND AND html_template_status STREQUAL "0")
    add_subdirectory(scripting)
endif()
