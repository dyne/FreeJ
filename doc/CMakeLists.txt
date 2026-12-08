install(FILES freej.1 DESTINATION "${CMAKE_INSTALL_MANDIR}/man1")
install(FILES legacy-reference.md capabilities.md native-dependencies.md native-profiles.md
    native-ci.md scripting-contracts.md spidermonkey-port.md wasm-portability.md
    editor.md
    DESTINATION "${CMAKE_INSTALL_DOCDIR}")
install(FILES editor-project.schema.json editor-example.json editor-sequence.schema.json editor-sequence-example.json
    editor-patch.schema.json editor-title.schema.json editor-control.schema.json
    editor-analysis.schema.json editor-react.schema.json
    editor-boundaries.schema.json editor-words.schema.json
    editor-layout.schema.json editor-suggestions.schema.json editor-geometry-cue.schema.json
    DESTINATION "${CMAKE_INSTALL_DOCDIR}/editor")
set(freej_editor_demo "${CMAKE_INSTALL_DOCDIR}/editor/demo")
install(FILES "${PROJECT_SOURCE_DIR}/lib/clay/LICENSE.md" DESTINATION "${CMAKE_INSTALL_DOCDIR}/clay")
install(FILES editor-demo/layouts/layouts.js editor-demo/layouts/layout-show.js editor-demo/layouts/live-layout.js
    editor-demo/layouts/motion.js editor-demo/layouts/transition-show.js editor-demo/layouts/README.md
    images/freej-at-piksel2005.jpg images/dyne-at-wintercamp.jpg
    "${PROJECT_SOURCE_DIR}/tests/editor/fonts/DejaVuSans.ttf"
    "${PROJECT_SOURCE_DIR}/tests/editor/fonts/LICENSE-DejaVu.txt"
    DESTINATION "${CMAKE_INSTALL_DOCDIR}/editor/layouts")
install(FILES editor-demo/interview.py editor-demo/design_study.py editor-demo/interview.mov editor-demo/river-bed.wav editor-demo/README.md
    "${PROJECT_SOURCE_DIR}/tests/editor/fonts/DejaVuSans.ttf"
    "${PROJECT_SOURCE_DIR}/tests/editor/fonts/LICENSE-DejaVu.txt"
    DESTINATION "${freej_editor_demo}")
if(NOT FREEJ_FREI0R_BUNDLED AND FREEJ_FREI0R_BUNDLE)
    install(FILES "${FREEJ_FREI0R_BUNDLE}/modules/brightness.so"
        "${PROJECT_SOURCE_DIR}/tests/native-ci.lock" DESTINATION "${freej_editor_demo}")
    install(FILES "${FREEJ_FREI0R_BUNDLE}/source/COPYING"
        DESTINATION "${freej_editor_demo}" RENAME LICENSE-frei0r.txt)
endif()
configure_file(freej.dox.in freej.dox @ONLY)

find_package(Perl QUIET)
if(Perl_FOUND)
    execute_process(COMMAND "${PERL_EXECUTABLE}" -MHTML::Template -e 0
        RESULT_VARIABLE html_template_status ERROR_QUIET)
endif()
if(Perl_FOUND AND html_template_status STREQUAL "0")
    add_subdirectory(scripting)
endif()

set(freej_editor_skill "${CMAKE_INSTALL_DOCDIR}/skills/freej-edit")
install(DIRECTORY "${PROJECT_SOURCE_DIR}/.agents/skills/freej-edit"
    DESTINATION "${CMAKE_INSTALL_DOCDIR}/skills"
    FILES_MATCHING PATTERN "*.md" PATTERN "*.py" PATTERN "*.js"
    PATTERN "__pycache__" EXCLUDE PATTERN "guide" EXCLUDE)
install(FILES editor.md DESTINATION "${freej_editor_skill}/guide")
install(DIRECTORY editor-demo/keynote DESTINATION "${freej_editor_skill}/guide/editor-demo"
    FILES_MATCHING PATTERN "*.json")
