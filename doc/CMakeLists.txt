install(FILES freej.1 DESTINATION "${CMAKE_INSTALL_MANDIR}/man1")
install(FILES legacy-reference.md capabilities.md native-dependencies.md native-profiles.md
    native-ci.md scripting-contracts.md scripting-picture.md scripting-recipes.md spidermonkey-port.md wasm-portability.md
    editor.md editing-guide.md pdf-builds.md blender-javascript.md blender-export.md
    DESTINATION "${CMAKE_INSTALL_DOCDIR}")
install(FILES editor-project.schema.json editor-example.json editor-sequence.schema.json editor-sequence-example.json
    editor-patch.schema.json editor-title.schema.json editor-control.schema.json
    editor-analysis.schema.json editor-react.schema.json
    editor-boundaries.schema.json editor-words.schema.json
    editor-layout.schema.json editor-suggestions.schema.json editor-geometry-cue.schema.json
    editor-vector-cue.schema.json
    DESTINATION "${CMAKE_INSTALL_DOCDIR}/editor")
set(freej_editor_demo "${CMAKE_INSTALL_DOCDIR}/editor/demo")
set(freej_pdf_example "${CMAKE_INSTALL_DOCDIR}/scripts/javascript/examples/pdf-slides")
set(freej_blender_example "${CMAKE_INSTALL_DOCDIR}/scripts/javascript/examples/blender-playback")
install(FILES "${PROJECT_SOURCE_DIR}/tests/blender/fixtures/baked-linear.glb"
    DESTINATION "${freej_blender_example}" RENAME scene.glb)
install(FILES "${PROJECT_SOURCE_DIR}/.agents/skills/freej/examples/beat-sync/clicks.wav"
    blender-javascript.md blender-export.md DESTINATION "${freej_blender_example}")
install(FILES "${PROJECT_SOURCE_DIR}/tests/pdf/content-slides.pdf"
    "${PROJECT_SOURCE_DIR}/tests/pdf/LICENSE-fixtures.txt"
    "${PROJECT_SOURCE_DIR}/tests/pdf/assets/LICENSE-DejaVu.txt"
    pdf-builds.md DESTINATION "${freej_pdf_example}")
install(FILES "${PROJECT_SOURCE_DIR}/lib/clay/LICENSE.md" DESTINATION "${CMAKE_INSTALL_DOCDIR}/clay")
install(FILES "${PROJECT_SOURCE_DIR}/lib/mini-yaml/LICENSE" DESTINATION "${CMAKE_INSTALL_DOCDIR}/mini-yaml")
if(FREEJ_MOZJS_STAGE)
    install(FILES "${FREEJ_MOZJS_STAGE}/share/${FREEJ_MOZJS_LIBRARY}/provenance.json"
        "${FREEJ_MOZJS_STAGE}/share/${FREEJ_MOZJS_LIBRARY}/config.status.json"
        DESTINATION "${CMAKE_INSTALL_DOCDIR}/spidermonkey/provenance")
endif()
install(FILES editor-demo/layouts/layouts.js editor-demo/layouts/layout-show.js editor-demo/layouts/live-layout.js
    editor-demo/layouts/motion.js editor-demo/layouts/transition-show.js editor-demo/layouts/README.md
    images/freej-at-piksel2005.jpg images/dyne-at-wintercamp.jpg
    "${PROJECT_SOURCE_DIR}/tests/editor/fonts/DejaVuSans.ttf"
    "${PROJECT_SOURCE_DIR}/tests/editor/fonts/LICENSE-DejaVu.txt"
    DESTINATION "${CMAKE_INSTALL_DOCDIR}/editor/layouts")
install(FILES editor-demo/svg/bolt-washer.js
    "${PROJECT_SOURCE_DIR}/website/live/examples/bolt-washer.svg"
    DESTINATION "${CMAKE_INSTALL_DOCDIR}/examples/svg")
install(FILES editor-demo/interview.py editor-demo/design_study.py editor-demo/interview.mov editor-demo/river-bed.wav editor-demo/README.md
    "${PROJECT_SOURCE_DIR}/tests/editor/fonts/DejaVuSans.ttf"
    "${PROJECT_SOURCE_DIR}/tests/editor/fonts/LICENSE-DejaVu.txt"
    DESTINATION "${freej_editor_demo}")
install(DIRECTORY editor-demo/transitions DESTINATION "${CMAKE_INSTALL_DOCDIR}/editor"
    PATTERN "generate-assets.py" EXCLUDE)
install(FILES
    "${PROJECT_SOURCE_DIR}/scripts/javascript/lib/picture.js"
    "${PROJECT_SOURCE_DIR}/scripts/javascript/lib/recipes.js"
    "${PROJECT_SOURCE_DIR}/scripts/javascript/lib/recipe-show.js"
    DESTINATION "${CMAKE_INSTALL_DOCDIR}/editor/lib")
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

set(freej_skill "${CMAKE_INSTALL_DOCDIR}/skills/freej")
install(DIRECTORY "${PROJECT_SOURCE_DIR}/.agents/skills/freej"
    DESTINATION "${CMAKE_INSTALL_DOCDIR}/skills"
    FILES_MATCHING PATTERN "*.md" PATTERN "*.py" PATTERN "*.js"
    PATTERN "*.json" PATTERN "*.yaml"
    PATTERN "clicks.wav" PATTERN "colors.mkv"
    PATTERN "__pycache__" EXCLUDE PATTERN "guide" EXCLUDE)
install(FILES editor.md editing-guide.md scripting-picture.md scripting-recipes.md
    blender-export.md blender-javascript.md DESTINATION "${freej_skill}/guide")
install(DIRECTORY editor-demo/keynote DESTINATION "${freej_skill}/guide/editor-demo"
    FILES_MATCHING PATTERN "*.json")

# Generate from the exact executable, including rejected embedded descriptors.
# Running during install also supports production builds of only target freej.
if(FREEJ_FREI0R_BUNDLED)
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    set(FREEJ_CATALOG_GENERATOR "${PROJECT_SOURCE_DIR}/.agents/skills/freej/scripts/generate_frei0r_catalog.py")
    set(FREEJ_CATALOG_TAGS "${PROJECT_SOURCE_DIR}/.agents/skills/freej/scripts/frei0r-use-tags.json")
    set(FREEJ_CATALOG_OUTPUT "${PROJECT_BINARY_DIR}/doc/frei0r-catalog")
    set(FREEJ_CATALOG_PRODUCER "")
    if(EXISTS "${FREEJ_FREI0R_BUNDLE}/plugins.json")
        set(FREEJ_CATALOG_PRODUCER "${FREEJ_FREI0R_BUNDLE}/plugins.json")
    endif()
    configure_file(generate-frei0r-catalog.cmake.in
        "${PROJECT_BINARY_DIR}/doc/generate-frei0r-catalog.configured.cmake" @ONLY)
    file(GENERATE OUTPUT "${PROJECT_BINARY_DIR}/doc/generate-frei0r-catalog-$<CONFIG>.cmake"
        INPUT "${PROJECT_BINARY_DIR}/doc/generate-frei0r-catalog.configured.cmake")
    add_custom_target(freej-frei0r-catalog
        COMMAND "${CMAKE_COMMAND}" -P "${PROJECT_BINARY_DIR}/doc/generate-frei0r-catalog-$<CONFIG>.cmake"
        DEPENDS freej "${FREEJ_CATALOG_GENERATOR}" "${FREEJ_CATALOG_TAGS}"
        BYPRODUCTS "${FREEJ_CATALOG_OUTPUT}/frei0r-index.md" "${FREEJ_CATALOG_OUTPUT}/frei0r-reference.md"
            "${FREEJ_CATALOG_OUTPUT}/frei0r-inventory.json" VERBATIM)
    install(CODE "set(FREEJ_CATALOG_INSTALL_BINARY TRUE)")
    install(SCRIPT "${PROJECT_BINARY_DIR}/doc/generate-frei0r-catalog-$<CONFIG>.cmake")
endif()
