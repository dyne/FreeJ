find_package(Python3 REQUIRED COMPONENTS Interpreter)
if(FREEJ_WITH_BLENDER)
    set(blender_installed_expect on)
else()
    set(blender_installed_expect off)
endif()
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    add_test(NAME blender-installed-show COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/blender/installed-show.py"
        --build "${PROJECT_BINARY_DIR}" --expect "${blender_installed_expect}" --allow-unavailable-isolation)
    set_tests_properties(blender-installed-show PROPERTIES TIMEOUT 180 SKIP_RETURN_CODE 77)
endif()
add_test(NAME blender-vendor-manifest COMMAND "${Python3_EXECUTABLE}"
    "${PROJECT_SOURCE_DIR}/lib/threepp/extract.py")
if(FREEJ_BLENDER_RAY)
    add_executable(blender-ray-smoke blender/ray-smoke.cpp)
    target_include_directories(blender-ray-smoke PRIVATE "${PROJECT_SOURCE_DIR}/src"
        "$<TARGET_PROPERTY:freej_blender_playback,INTERFACE_INCLUDE_DIRECTORIES>")
    freej_link_static_profile(blender-ray-smoke)
    add_test(NAME blender-ray-smoke COMMAND blender-ray-smoke "${CMAKE_CURRENT_SOURCE_DIR}/blender/triangle.glb")
    set_tests_properties(blender-ray-smoke PROPERTIES TIMEOUT 30 ENVIRONMENT "SDL_VIDEODRIVER=dummy")
elseif(FREEJ_WITH_BLENDER)
    include(blender/BackendTests.cmake)
    add_executable(blender-layer-pixels blender/layer-pixels.cpp)
    target_include_directories(blender-layer-pixels PRIVATE "${PROJECT_SOURCE_DIR}/src")
    target_link_libraries(blender-layer-pixels PRIVATE libfreej freej_blender_backend)
    add_test(NAME blender-layer-pixels COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/blender/layer-pixels.py"
        "$<TARGET_FILE:blender-layer-pixels>" "${CMAKE_CURRENT_SOURCE_DIR}/blender")
    set_tests_properties(blender-layer-pixels PROPERTIES TIMEOUT 60
        ENVIRONMENT "SDL_VIDEODRIVER=dummy;LIBGL_ALWAYS_SOFTWARE=1;MESA_SHADER_CACHE_DISABLE=true;EGL_PLATFORM=surfaceless;DISPLAY=;WAYLAND_DISPLAY=")
    if(NOT FREEJ_FREI0R_BUNDLED AND EXISTS "${FREEJ_FREI0R_BUNDLE}/modules/invert0r.so")
        set_property(TEST blender-layer-pixels APPEND PROPERTY ENVIRONMENT
            "FREEJ_BLENDER_TEST_INVERT=${FREEJ_FREI0R_BUNDLE}/modules/invert0r.so")
    endif()
    add_executable(blender-layer-native blender/layer-native.cpp)
    target_include_directories(blender-layer-native PRIVATE "${PROJECT_SOURCE_DIR}/src")
    target_link_libraries(blender-layer-native PRIVATE libfreej)
    add_test(NAME blender-layer-native COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/blender/layer-pixels.py"
        "$<TARGET_FILE:blender-layer-native>" "${CMAKE_CURRENT_SOURCE_DIR}/blender")
    set_tests_properties(blender-layer-native PROPERTIES TIMEOUT 90
        ENVIRONMENT "SDL_VIDEODRIVER=dummy;LIBGL_ALWAYS_SOFTWARE=1;MESA_SHADER_CACHE_DISABLE=true;EGL_PLATFORM=surfaceless;DISPLAY=;WAYLAND_DISPLAY=")
    add_test(NAME blender-layer-native-no-context COMMAND blender-layer-native --expect-no-context
        "${CMAKE_CURRENT_SOURCE_DIR}/blender/fixtures/static.glb")
    set_tests_properties(blender-layer-native-no-context PROPERTIES TIMEOUT 30
        ENVIRONMENT "SDL_VIDEODRIVER=dummy;LIBGL_ALWAYS_SOFTWARE=1;MESA_SHADER_CACHE_DISABLE=true;EGL_PLATFORM=surfaceless;DISPLAY=;WAYLAND_DISPLAY=;__EGL_VENDOR_LIBRARY_FILENAMES=/freej-missing-egl-vendor.json")
endif()
add_test(NAME pdf-config COMMAND "${Python3_EXECUTABLE}"
    "${CMAKE_CURRENT_SOURCE_DIR}/pdf/test-config.py" "${PROJECT_BINARY_DIR}")
set_tests_properties(pdf-config PROPERTIES TIMEOUT 60)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    if(FREEJ_WITH_PDF)
        set(pdf_installed_expect on)
    else()
        set(pdf_installed_expect off)
    endif()
    add_test(NAME pdf-installed-show COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/pdf/installed-show.py"
        --build "${PROJECT_BINARY_DIR}" --expect "${pdf_installed_expect}" --allow-unavailable-isolation)
    set_tests_properties(pdf-installed-show PROPERTIES TIMEOUT 180 SKIP_RETURN_CODE 77
        ENVIRONMENT "SDL_VIDEODRIVER=dummy;SDL_AUDIODRIVER=dummy")
    add_test(NAME pdf-isolation-contract COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/pdf/test-isolation-probe.py")
    set_tests_properties(pdf-isolation-contract PROPERTIES TIMEOUT 10)
endif()
if(FREEJ_WITH_PDF)
    add_executable(pdf-capability pdf/capability.cpp)
    target_include_directories(pdf-capability PRIVATE "${PROJECT_BINARY_DIR}")
    target_link_libraries(pdf-capability PRIVATE freej_pdf_backend ${FREEJ_PDF_TEST_LIBRARIES})
    add_test(NAME pdf-capability COMMAND pdf-capability)
    set_tests_properties(pdf-capability PROPERTIES TIMEOUT 15)
    add_executable(pdf-renderer-link pdf/renderer-link.cpp)
    target_link_libraries(pdf-renderer-link PRIVATE freej_pdf_backend ${FREEJ_PDF_DEPENDENCY} ${FREEJ_PDF_TEST_LIBRARIES})
    add_test(NAME pdf-renderer-link COMMAND pdf-renderer-link
        "${CMAKE_CURRENT_SOURCE_DIR}/pdf/two-pages.pdf")
    set_tests_properties(pdf-renderer-link PROPERTIES TIMEOUT 15)
    add_executable(pdf-document-open pdf/document-open.cpp)
    target_link_libraries(pdf-document-open PRIVATE freej_pdf_backend ${FREEJ_PDF_DEPENDENCY} ${FREEJ_PDF_TEST_LIBRARIES})
    add_test(NAME pdf-document-open COMMAND pdf-document-open "${CMAKE_CURRENT_SOURCE_DIR}/pdf")
    set_tests_properties(pdf-document-open PROPERTIES TIMEOUT 15)
    add_executable(pdf-slide-raster pdf/slide-raster.cpp)
    target_link_libraries(pdf-slide-raster PRIVATE freej_pdf_backend ${FREEJ_PDF_DEPENDENCY} ${FREEJ_PDF_TEST_LIBRARIES})
    add_test(NAME pdf-slide-raster COMMAND pdf-slide-raster "${CMAKE_CURRENT_SOURCE_DIR}/pdf")
    set_tests_properties(pdf-slide-raster PROPERTIES TIMEOUT 15)
    add_executable(pdf-slide-content pdf/slide-content.cpp)
    target_link_libraries(pdf-slide-content PRIVATE freej_pdf_backend ${FREEJ_PDF_DEPENDENCY} ${FREEJ_PDF_TEST_LIBRARIES})
    add_test(NAME pdf-slide-content COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/pdf/isolated-content.py" "$<TARGET_FILE:pdf-slide-content>"
        "${CMAKE_CURRENT_SOURCE_DIR}/pdf/content-slides.pdf")
    set_tests_properties(pdf-slide-content PROPERTIES TIMEOUT 15)
    add_executable(pdf-frame-cache pdf/frame-cache.cpp)
    target_link_libraries(pdf-frame-cache PRIVATE freej_pdf_backend ${FREEJ_PDF_DEPENDENCY} ${FREEJ_PDF_TEST_LIBRARIES})
    add_test(NAME pdf-frame-cache COMMAND pdf-frame-cache "${CMAKE_CURRENT_SOURCE_DIR}/pdf")
    set_tests_properties(pdf-frame-cache PROPERTIES TIMEOUT 30)
    add_executable(pdf-page-worker pdf/page-worker.cpp)
    target_link_libraries(pdf-page-worker PRIVATE freej_pdf_backend ${FREEJ_PDF_DEPENDENCY} ${FREEJ_PDF_TEST_LIBRARIES} Threads::Threads)
    add_test(NAME pdf-page-worker COMMAND pdf-page-worker "${CMAKE_CURRENT_SOURCE_DIR}/pdf")
    set_tests_properties(pdf-page-worker PROPERTIES TIMEOUT 45)
endif()
add_executable(btrack-contract audio/btrack-contract.cpp)
target_link_libraries(btrack-contract PRIVATE freej_btrack)
add_test(NAME btrack-contract COMMAND btrack-contract)
set_tests_properties(btrack-contract PROPERTIES TIMEOUT 20)

add_executable(beat-processor-test audio/beat-processor-test.cpp
    ../src/beat_processor.cpp ../src/audio_fft.cpp)
target_include_directories(beat-processor-test PRIVATE "${PROJECT_SOURCE_DIR}/src/include")
target_link_libraries(beat-processor-test PRIVATE freej_btrack PkgConfig::SAMPLERATE Threads::Threads)
add_test(NAME beat-processor-test COMMAND beat-processor-test)
set_tests_properties(beat-processor-test PROPERTIES TIMEOUT 60)

add_executable(native-profile-factory native-profile-factory.cpp)
if(FREEJ_STRICT_STATIC)
    freej_link_static_profile(native-profile-factory)
else()
    target_link_libraries(native-profile-factory PRIVATE libfreej)
endif()
add_test(NAME native-profile-factory COMMAND native-profile-factory
    "${CMAKE_CURRENT_SOURCE_DIR}/svg/renderer-contract.svg"
    "${CMAKE_CURRENT_SOURCE_DIR}/svg/malformed.svg")
set_tests_properties(native-profile-factory PROPERTIES TIMEOUT 15
    ENVIRONMENT "SDL_VIDEODRIVER=dummy")

if(FREEJ_WITH_LUNASVG)
    add_executable(svg-renderer-link svg/renderer-link.cpp)
    target_link_libraries(svg-renderer-link PRIVATE lunasvg::lunasvg plutovg::plutovg)
    add_test(NAME svg-renderer-link COMMAND svg-renderer-link)
    add_executable(svg-upstream-contract svg/upstream-contract.cpp)
    target_link_libraries(svg-upstream-contract PRIVATE lunasvg::lunasvg)
    add_test(NAME svg-upstream-contract COMMAND svg-upstream-contract
        "${CMAKE_CURRENT_SOURCE_DIR}/svg" "${CMAKE_CURRENT_SOURCE_DIR}/editor/fonts/DejaVuSans.ttf")
    add_executable(svg-document-parts svg/document-parts.cpp)
    target_link_libraries(svg-document-parts PRIVATE freej_svg_document)
    add_test(NAME svg-document-parts COMMAND svg-document-parts "${CMAKE_CURRENT_SOURCE_DIR}/svg")
    add_executable(svg-document-render svg/document-render.cpp)
    target_link_libraries(svg-document-render PRIVATE freej_svg_document lunasvg::lunasvg)
    add_test(NAME svg-document-render COMMAND svg-document-render
        "${CMAKE_CURRENT_SOURCE_DIR}/svg" "${CMAKE_CURRENT_SOURCE_DIR}/editor/fonts/DejaVuSans.ttf")
endif()
add_test(NAME mozjs-inputs COMMAND bash "${CMAKE_CURRENT_SOURCE_DIR}/test-mozjs-inputs.sh")
add_test(NAME musl-inputs COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/test-musl-inputs.py")
add_test(NAME edit-layout COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/editor/test_layout.py" "$<TARGET_FILE:freej>")
set(path_reveal_example "${PROJECT_SOURCE_DIR}/.agents/skills/freej/examples/path-reveal.yaml")
add_test(NAME edit-path-reveal COMMAND "${Python3_EXECUTABLE}"
    "${CMAKE_CURRENT_SOURCE_DIR}/editor/test_path_reveal.py" "$<TARGET_FILE:freej>" "${path_reveal_example}")
set_tests_properties(edit-path-reveal PROPERTIES TIMEOUT 60)
set_tests_properties(edit-layout PROPERTIES TIMEOUT 60)
add_test(NAME edit-design COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/editor/test_design.py" "$<TARGET_FILE:freej>")
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    find_program(FREEJ_TEST_XVFB Xvfb)
    find_library(FREEJ_TEST_XTST NAMES Xtst libXtst.so.6)
    if(FREEJ_TEST_XVFB AND FREEJ_TEST_XTST)
        add_test(NAME edit-play-path-reveal COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/editor/test_path_reveal.py" "$<TARGET_FILE:freej>" "${path_reveal_example}" --play)
        set_tests_properties(edit-play-path-reveal PROPERTIES TIMEOUT 60)
        add_test(NAME edit-play-beat-drivers COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/editor/test_beat_drivers.py" "$<TARGET_FILE:freej>" --play)
        set_tests_properties(edit-play-beat-drivers PROPERTIES TIMEOUT 90)
        add_test(NAME edit-play COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/editor/test_play.py" "$<TARGET_FILE:freej>")
        add_test(NAME edit-play-portrait COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/editor/test_play.py" "$<TARGET_FILE:freej>" --portrait)
        add_test(NAME edit-play-layouts COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/editor/test_play.py" "$<TARGET_FILE:freej>" --layouts)
        add_test(NAME edit-play-notes COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/editor/test_play.py" "$<TARGET_FILE:freej>" --notes)
        add_test(NAME edit-play-note-return COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/editor/test_play.py" "$<TARGET_FILE:freej>" --note-return)
        add_test(NAME edit-play-approval COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/editor/test_play_approval.py" "$<TARGET_FILE:freej>")
        add_test(NAME edit-keynote-handoff COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/editor/test_keynote_handoff.py" "$<TARGET_FILE:freej>")
        add_test(NAME edit-play-long COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/editor/test_play_long.py" "$<TARGET_FILE:freej>")
        add_test(NAME edit-play-startup COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/editor/test_play_startup.py" "$<TARGET_FILE:freej>")
        set_tests_properties(edit-play-startup PROPERTIES TIMEOUT 90)
        add_test(NAME edit-preview-matrix COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/editor/test_preview_matrix.py" "$<TARGET_FILE:freej>")
        set_tests_properties(edit-preview-matrix PROPERTIES TIMEOUT 240)
        if(FREEJ_STRICT_STATIC)
            add_executable(editor-startup-driver editor/startup-driver.cpp editor/startup-barrier.cpp)
            target_include_directories(editor-startup-driver PRIVATE "${PROJECT_SOURCE_DIR}/src" "${PROJECT_BINARY_DIR}")
            target_compile_definitions(editor-startup-driver PRIVATE FREEJ_TEST_WRAP)
            target_link_options(editor-startup-driver PRIVATE -Wl,--wrap=avformat_find_stream_info,--wrap=avcodec_receive_frame,--wrap=av_sha_update,--wrap=SDL_CreateWindow,--wrap=SDL_InitSubSystem,--wrap=SDL_QuitSubSystem,--wrap=SDL_DestroyAudioStream,--wrap=SDL_OpenAudioDeviceStream,--wrap=SDL_UpdateTexture,--wrap=SDL_RenderPresent)
            target_link_options(editor-startup-driver PRIVATE -Wl,--wrap=SDL_GetAudioStreamQueued,--wrap=SDL_SetWindowTitle)
            if(FREEJ_HAVE_LIBRESSL)
                target_link_options(editor-startup-driver PRIVATE -Wl,--wrap=SHA256_Update)
            endif()
            freej_link_static_profile(editor-startup-driver)
            set(startup_barrier "$<TARGET_FILE:editor-startup-driver>" inprocess)
        else()
            add_library(editor-startup-barrier MODULE editor/startup-barrier.cpp)
            target_include_directories(editor-startup-barrier PRIVATE "${PROJECT_SOURCE_DIR}/src" "${PROJECT_BINARY_DIR}")
            target_link_libraries(editor-startup-barrier PRIVATE freej_dependencies ${CMAKE_DL_LIBS})
            set(startup_barrier "$<TARGET_FILE:editor-startup-barrier>" preload)
        endif()
        add_test(NAME edit-play-progress COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/editor/test_play_progress.py"
            "$<TARGET_FILE:freej>" ${startup_barrier})
        set_tests_properties(edit-play-progress PROPERTIES TIMEOUT 90)
        add_test(NAME edit-play-audio-output COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/editor/test_audio_output.py"
            "$<TARGET_FILE:freej>" ${startup_barrier})
        set_tests_properties(edit-play-audio-output PROPERTIES TIMEOUT 90)
        add_test(NAME edit-play-audio-transport COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/editor/test_audio_transport.py"
            "$<TARGET_FILE:freej>" ${startup_barrier})
        set_tests_properties(edit-play-audio-transport PROPERTIES TIMEOUT 180)
        add_executable(editor-progress-driver editor/progress-driver.cpp)
        target_include_directories(editor-progress-driver PRIVATE "${PROJECT_SOURCE_DIR}/src")
        target_link_libraries(editor-progress-driver PRIVATE freej_dependencies)
        if(FREEJ_STRICT_STATIC)
            freej_link_static_profile(editor-progress-driver)
        endif()
        add_test(NAME edit-play-progress-rendering COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/editor/test_progress_rendering.py"
            "$<TARGET_FILE:freej>" "$<TARGET_FILE:editor-progress-driver>" ${startup_barrier})
        set_tests_properties(edit-play-progress-rendering PROPERTIES TIMEOUT 90)
        add_test(NAME edit-preparation-deadline COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/editor/test_preparation_deadline.py"
            "$<TARGET_FILE:freej>" ${startup_barrier})
        set_tests_properties(edit-preparation-deadline PROPERTIES TIMEOUT 45)
        add_test(NAME edit-play-startup-continuity COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/editor/test_play_startup_continuity.py"
            "$<TARGET_FILE:freej>" ${startup_barrier})
        set_tests_properties(edit-play-startup-continuity PROPERTIES TIMEOUT 60)
        add_test(NAME edit-preview-background-index COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/editor/test_preview_background_index.py"
            "$<TARGET_FILE:freej>" ${startup_barrier} "$<TARGET_FILE:editor-video-index-load-driver>")
        set_tests_properties(edit-preview-background-index PROPERTIES TIMEOUT 90)
        add_test(NAME edit-preparation-dummy-screen COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/editor/test_preparation_dummy_screen.py"
            "$<TARGET_FILE:freej>" ${startup_barrier})
        set_tests_properties(edit-preparation-dummy-screen PROPERTIES TIMEOUT 100)
        add_test(NAME edit-composite-fade COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/editor/test_composite_fade.py" "$<TARGET_FILE:freej>")
        set_tests_properties(edit-composite-fade PROPERTIES TIMEOUT 150)
        set_tests_properties(edit-play-long PROPERTIES TIMEOUT 120)
        set_tests_properties(edit-play PROPERTIES TIMEOUT 180)
        set_tests_properties(edit-play-portrait PROPERTIES TIMEOUT 90)
        set_tests_properties(edit-play-layouts PROPERTIES TIMEOUT 90)
        set_tests_properties(edit-play-notes PROPERTIES TIMEOUT 90)
        set_tests_properties(edit-play-note-return PROPERTIES TIMEOUT 90)
        set_tests_properties(edit-play-approval PROPERTIES TIMEOUT 90)
        set_tests_properties(edit-keynote-handoff PROPERTIES TIMEOUT 120)
    endif()
endif()
add_test(NAME edit-skill COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/editor/test_skill.py"
    "$<TARGET_FILE:freej>" "$<TARGET_FILE:freej-script-test>")
set_tests_properties(edit-skill PROPERTIES TIMEOUT 180)
add_test(NAME edit-effects COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/editor/test_effects.py"
    "${PROJECT_BINARY_DIR}" "${FREEJ_NATIVE_PROFILE}" "${CMAKE_C_COMPILER}")
set_tests_properties(edit-effects PROPERTIES TIMEOUT 180)
if(FREEJ_FREI0R_BUNDLED)
    add_test(NAME edit-picture-operations COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/editor/test_picture_operations.py"
        "$<TARGET_FILE:freej>" "${PROJECT_BINARY_DIR}/tests/edit-picture-operations-evidence")
    set_tests_properties(edit-picture-operations PROPERTIES TIMEOUT 180)
endif()
add_test(NAME edit-inventory COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/editor/test_inventory.py"
    "$<TARGET_FILE:freej>" "${FREEJ_FREI0R_BUNDLE}")
set_tests_properties(edit-inventory PROPERTIES TIMEOUT 60)
add_test(NAME edit-inventory-guide COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/editor/test_inventory_guide.py"
    "${PROJECT_BINARY_DIR}" "${FREEJ_FREI0R_BUNDLE}")
set_tests_properties(edit-inventory-guide PROPERTIES TIMEOUT 180)
if(FREEJ_FREI0R_BUNDLED AND NOT EXISTS "${FREEJ_FREI0R_BUNDLE}/plugins.json")
    add_executable(editor-inventory-unknown editor/inventory-unknown.cpp)
    target_include_directories(editor-inventory-unknown PRIVATE "${PROJECT_SOURCE_DIR}/src")
    if(FREEJ_STRICT_STATIC)
        target_link_options(editor-inventory-unknown PRIVATE -Wl,--wrap=f0r_bundle_plugin_count,--wrap=f0r_bundle_plugin_by_index,--wrap=f0r_bundle_plugin_by_id)
        freej_link_static_profile(editor-inventory-unknown)
    else()
        target_compile_definitions(editor-inventory-unknown PRIVATE FREEJ_TEST_SHARED_BUNDLE)
        set_target_properties(editor-inventory-unknown PROPERTIES ENABLE_EXPORTS TRUE)
        target_link_libraries(editor-inventory-unknown PRIVATE libfreej)
    endif()
    add_test(NAME edit-inventory-unknown COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/editor/test_inventory_unknown.py"
        "${PROJECT_BINARY_DIR}" "$<TARGET_FILE:editor-inventory-unknown>")
    set_tests_properties(edit-inventory-unknown PROPERTIES TIMEOUT 180)
endif()
add_executable(editor-text-oracle editor/text-oracle.cpp)
target_link_libraries(editor-text-oracle PRIVATE freej_dependencies)
if(FREEJ_STRICT_STATIC)
    target_link_options(editor-text-oracle PRIVATE -static -pthread)
    target_link_libraries(editor-text-oracle PRIVATE "$<LINK_GROUP:RESCAN,${FREEJ_STATIC_ARCHIVES},m,dl,rt>")
endif()
if(FREEJ_STRICT_STATIC)
    add_executable(editor-font-snapshot-driver editor/publication-driver.cpp editor/font-replacement.c)
    target_include_directories(editor-font-snapshot-driver PRIVATE "${PROJECT_SOURCE_DIR}/src")
    target_compile_definitions(editor-font-snapshot-driver PRIVATE FREEJ_TEST_WRAP)
    target_link_options(editor-font-snapshot-driver PRIVATE -Wl,--wrap=TTF_OpenFont,--wrap=TTF_OpenFontIO)
    freej_link_static_profile(editor-font-snapshot-driver)
    set(font_snapshot_test "$<TARGET_FILE:editor-font-snapshot-driver>" inprocess)
else()
    add_library(editor-font-replacement MODULE editor/font-replacement.c)
    target_link_libraries(editor-font-replacement PRIVATE freej_dependencies ${CMAKE_DL_LIBS})
    set(font_snapshot_test "$<TARGET_FILE:editor-font-replacement>" preload)
endif()
add_test(NAME edit-text COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/editor/test_text.py"
    "${PROJECT_BINARY_DIR}" "$<TARGET_FILE:editor-text-oracle>" ${font_snapshot_test})
set_tests_properties(edit-text PROPERTIES TIMEOUT 240)
add_test(NAME edit-audition COMMAND "${Python3_EXECUTABLE}"
    "${CMAKE_CURRENT_SOURCE_DIR}/editor/test_audition.py" "${PROJECT_BINARY_DIR}")
set_tests_properties(edit-audition PROPERTIES TIMEOUT 120)
add_test(NAME edit-tracks COMMAND "${Python3_EXECUTABLE}"
    "${CMAKE_CURRENT_SOURCE_DIR}/editor/test_tracks.py" "${PROJECT_BINARY_DIR}")
set_tests_properties(edit-tracks PROPERTIES TIMEOUT 120)

add_test(NAME edit-probe COMMAND "${Python3_EXECUTABLE}"
    "${CMAKE_CURRENT_SOURCE_DIR}/editor/test_probe.py" "${PROJECT_BINARY_DIR}")
set_tests_properties(edit-probe PROPERTIES TIMEOUT 90)
add_executable(editor-video-index-driver editor/video-index-driver.cpp)
target_include_directories(editor-video-index-driver PRIVATE "${PROJECT_SOURCE_DIR}/src")
if(FREEJ_STRICT_STATIC)
    freej_link_static_profile(editor-video-index-driver)
else()
    target_link_libraries(editor-video-index-driver PRIVATE libfreej)
endif()
add_test(NAME edit-video-index-format COMMAND "${Python3_EXECUTABLE}"
    "${CMAKE_CURRENT_SOURCE_DIR}/editor/test_video_index.py" "${PROJECT_BINARY_DIR}"
    "$<TARGET_FILE:editor-video-index-driver>")
set_tests_properties(edit-video-index-format PROPERTIES TIMEOUT 120)
add_executable(editor-video-index-load-driver editor/video-index-load-driver.cpp)
target_include_directories(editor-video-index-load-driver PRIVATE "${PROJECT_SOURCE_DIR}/src")
if(FREEJ_STRICT_STATIC)
    target_sources(editor-video-index-load-driver PRIVATE editor/video-index-barrier.cpp)
    target_compile_definitions(editor-video-index-load-driver PRIVATE FREEJ_TEST_WRAP)
    target_link_options(editor-video-index-load-driver PRIVATE -Wl,--wrap=fsync,--wrap=rename,--wrap=avcodec_receive_frame)
    freej_link_static_profile(editor-video-index-load-driver)
    set(video_index_barrier "$<TARGET_FILE:editor-video-index-load-driver>" inprocess)
else()
    target_link_libraries(editor-video-index-load-driver PRIVATE libfreej)
    add_library(editor-video-index-barrier MODULE editor/video-index-barrier.cpp)
    target_include_directories(editor-video-index-barrier PRIVATE "${PROJECT_SOURCE_DIR}/src")
    target_link_libraries(editor-video-index-barrier PRIVATE freej_dependencies ${CMAKE_DL_LIBS})
    set(video_index_barrier "$<TARGET_FILE:editor-video-index-barrier>" preload)
endif()
add_test(NAME edit-video-index-publication COMMAND "${Python3_EXECUTABLE}"
    "${CMAKE_CURRENT_SOURCE_DIR}/editor/test_video_index_publication.py" "${PROJECT_BINARY_DIR}"
    "$<TARGET_FILE:editor-video-index-load-driver>" ${video_index_barrier} "$<TARGET_FILE:freej>")
set_tests_properties(edit-video-index-publication PROPERTIES TIMEOUT 120)
add_test(NAME edit-video-index-reload COMMAND "${Python3_EXECUTABLE}"
    "${CMAKE_CURRENT_SOURCE_DIR}/editor/test_video_index_reload.py" "${PROJECT_BINARY_DIR}"
    "$<TARGET_FILE:editor-video-index-load-driver>" "$<TARGET_FILE:freej>")
set_tests_properties(edit-video-index-reload PROPERTIES TIMEOUT 120)
add_test(NAME edit-resolve COMMAND "${Python3_EXECUTABLE}"
    "${CMAKE_CURRENT_SOURCE_DIR}/editor/test_resolve.py" "${PROJECT_BINARY_DIR}"
    "$<TARGET_FILE:editor-resolve-driver>")
set_tests_properties(edit-resolve PROPERTIES TIMEOUT 120)
if(FREEJ_STRICT_STATIC)
    add_executable(editor-publication-driver editor/publication-driver.cpp editor/publication-barrier.c)
    target_include_directories(editor-publication-driver PRIVATE "${PROJECT_SOURCE_DIR}/src")
    target_compile_definitions(editor-publication-driver PRIVATE FREEJ_TEST_WRAP)
    target_link_options(editor-publication-driver PRIVATE -Wl,--wrap=fsync,--wrap=close)
    freej_link_static_profile(editor-publication-driver)
    set(publication_test "$<TARGET_FILE:editor-publication-driver>" inprocess)
else()
    add_library(editor-publication-barrier MODULE editor/publication-barrier.c)
    target_link_libraries(editor-publication-barrier PRIVATE ${CMAKE_DL_LIBS})
    set(publication_test "$<TARGET_FILE:editor-publication-barrier>" preload)
endif()
add_test(NAME edit-media-free-sequence COMMAND "${Python3_EXECUTABLE}"
    "${CMAKE_CURRENT_SOURCE_DIR}/editor/test_media_free_sequence.py" "$<TARGET_FILE:freej>")
set_tests_properties(edit-media-free-sequence PROPERTIES TIMEOUT 60)
if(FREEJ_WITH_CAIRO)
    add_test(NAME edit-media-free-vector COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/editor/test_media_free_sequence.py"
        "$<TARGET_FILE:freej>" "$<TARGET_FILE:freej-script-test>" vector)
    set_tests_properties(edit-media-free-vector PROPERTIES TIMEOUT 60)
endif()
if(FREEJ_FREI0R_BUNDLED)
    add_test(NAME edit-media-free-generator COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/editor/test_media_free_sequence.py"
        "$<TARGET_FILE:freej>" "$<TARGET_FILE:freej-script-test>" frei0r)
    set_tests_properties(edit-media-free-generator PROPERTIES TIMEOUT 60)
endif()
add_test(NAME edit-live-interrupt COMMAND "${Python3_EXECUTABLE}"
    "${CMAKE_CURRENT_SOURCE_DIR}/editor/test_live_interrupt.py" "$<TARGET_FILE:freej>")
set_tests_properties(edit-live-interrupt PROPERTIES TIMEOUT 40)
add_test(NAME edit-reference-export COMMAND "${Python3_EXECUTABLE}"
    "${CMAKE_CURRENT_SOURCE_DIR}/editor/test_reference_export.py" "${PROJECT_BINARY_DIR}"
    ${publication_test} "$<TARGET_FILE:editor-cue-driver>" "$<TARGET_FILE:freej-script-test>")
set_tests_properties(edit-reference-export PROPERTIES TIMEOUT 120)
if(FREEJ_WITH_CAIRO)
    add_test(NAME edit-vector-cues COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/editor/test_vector_cues.py" "$<TARGET_FILE:freej>"
        "$<TARGET_FILE:freej-script-test>" "$<TARGET_FILE:editor-cue-driver>"
        "${PROJECT_SOURCE_DIR}/.agents/skills/freej/scripts/vector-overlay.js")
    set_tests_properties(edit-vector-cues PROPERTIES TIMEOUT 90)
    add_test(NAME edit-vector-motion COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/editor/test_vector_motion.py" "$<TARGET_FILE:freej-script-test>"
        "${PROJECT_SOURCE_DIR}/scripts/javascript/lib/vector-motion.js")
    set_tests_properties(edit-vector-motion PROPERTIES TIMEOUT 40)
    add_test(NAME edit-rgba-frame COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/editor/test_rgba_frame.py" "$<TARGET_FILE:freej>"
        "$<TARGET_FILE:freej-script-test>" "${PROJECT_SOURCE_DIR}/scripts/javascript/lib/vector-glow.js")
    set_tests_properties(edit-rgba-frame PROPERTIES TIMEOUT 60)
    add_test(NAME edit-vector-effect-groups COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/editor/test_vector_effect_groups.py"
        "$<TARGET_FILE:freej-script-test>" "$<IF:$<BOOL:${FREEJ_FREI0R_BUNDLED}>,ON,OFF>")
    set_tests_properties(edit-vector-effect-groups PROPERTIES TIMEOUT 40)
endif()
if(FREEJ_WITH_TEXT)
    add_test(NAME edit-text-caption COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/editor/test_text_caption.py"
        "$<TARGET_FILE:freej-script-test>" "${CMAKE_CURRENT_SOURCE_DIR}/editor/fonts/DejaVuSans.ttf"
        "$<IF:$<BOOL:${FREEJ_FREI0R_BUNDLED}>,ON,OFF>")
    set_tests_properties(edit-text-caption PROPERTIES TIMEOUT 40)
endif()
add_executable(editor-resolve-driver editor/resolve-driver.cpp)
add_executable(editor-review-driver editor/review-driver.cpp)
add_executable(editor-delivery-snapshot-driver editor/delivery-snapshot-driver.cpp)
target_include_directories(editor-delivery-snapshot-driver PRIVATE "${PROJECT_SOURCE_DIR}/src")
if(FREEJ_STRICT_STATIC)
    freej_link_static_profile(editor-delivery-snapshot-driver)
else()
    target_link_libraries(editor-delivery-snapshot-driver PRIVATE libfreej)
endif()
add_executable(editor-cue-driver editor/cue-driver.cpp)
target_include_directories(editor-cue-driver PRIVATE "${PROJECT_SOURCE_DIR}/src")
if(FREEJ_STRICT_STATIC)
    freej_link_static_profile(editor-cue-driver)
else()
    target_link_libraries(editor-cue-driver PRIVATE libfreej)
endif()
target_include_directories(editor-review-driver PRIVATE "${PROJECT_SOURCE_DIR}/src")
if(FREEJ_STRICT_STATIC)
    freej_link_static_profile(editor-review-driver)
else()
    target_link_libraries(editor-review-driver PRIVATE libfreej)
endif()
add_test(NAME edit-review-identity COMMAND "${Python3_EXECUTABLE}"
    "${CMAKE_CURRENT_SOURCE_DIR}/editor/test_review_identity.py" "$<TARGET_FILE:editor-review-driver>")
set_tests_properties(edit-review-identity PROPERTIES TIMEOUT 120)
add_executable(editor-barrier-driver editor/barrier-test.cpp)
target_include_directories(editor-barrier-driver PRIVATE "${PROJECT_SOURCE_DIR}/src/engine")
if(FREEJ_STRICT_STATIC)
    freej_link_static_profile(editor-barrier-driver)
else()
    target_link_libraries(editor-barrier-driver PRIVATE libfreej)
endif()
add_test(NAME edit-barrier COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/editor/test_barrier.py"
    "${PROJECT_BINARY_DIR}" "$<TARGET_FILE:editor-barrier-driver>")
set_tests_properties(edit-barrier PROPERTIES TIMEOUT 40)
add_executable(editor-preparation-progress-driver editor/preparation-progress-driver.cpp)
target_include_directories(editor-preparation-progress-driver PRIVATE "${PROJECT_SOURCE_DIR}/src")
if(FREEJ_STRICT_STATIC)
    freej_link_static_profile(editor-preparation-progress-driver)
else()
    target_link_libraries(editor-preparation-progress-driver PRIVATE libfreej)
endif()
add_test(NAME edit-preparation-progress COMMAND "${Python3_EXECUTABLE}"
    "${CMAKE_CURRENT_SOURCE_DIR}/editor/test_preparation_progress.py" "$<TARGET_FILE:editor-preparation-progress-driver>")
set_tests_properties(edit-preparation-progress PROPERTIES TIMEOUT 40)
add_executable(editor-scheduler-driver editor/scheduler-test.cpp)
target_include_directories(editor-scheduler-driver PRIVATE "${PROJECT_SOURCE_DIR}/src/engine")
if(FREEJ_STRICT_STATIC)
    freej_link_static_profile(editor-scheduler-driver)
else()
    target_link_libraries(editor-scheduler-driver PRIVATE libfreej)
endif()
add_test(NAME edit-scheduler-mode COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/editor/test_scheduler_mode.py"
    "${PROJECT_BINARY_DIR}" "$<TARGET_FILE:editor-scheduler-driver>")
set_tests_properties(edit-scheduler-mode PROPERTIES TIMEOUT 120 ENVIRONMENT "SDL_VIDEODRIVER=dummy")
target_include_directories(editor-resolve-driver PRIVATE "${PROJECT_SOURCE_DIR}/src")
if(FREEJ_STRICT_STATIC)
    freej_link_static_profile(editor-resolve-driver)
else()
    target_link_libraries(editor-resolve-driver PRIVATE libfreej)
endif()

function(freej_engine_test target source)
    add_executable(${target} "${source}")
    target_include_directories(${target} PRIVATE "${PROJECT_SOURCE_DIR}/src/engine"
        "${PROJECT_SOURCE_DIR}/lib/sdl_gfx")
    if(FREEJ_STRICT_STATIC)
        freej_link_static_profile(${target})
    else()
        target_link_libraries(${target} PRIVATE libfreej)
    endif()
    add_test(NAME ${target} COMMAND ${target})
endfunction()

freej_engine_test(frame-step-test show-replay/frame-step-test.cpp)
freej_engine_test(edit-clock editor/clock-test.cpp)
freej_engine_test(frei0r-policy-test editor/frei0r-policy-test.cpp)
target_include_directories(frei0r-policy-test PRIVATE "${PROJECT_SOURCE_DIR}/src")
set_tests_properties(edit-clock PROPERTIES TIMEOUT 20 ENVIRONMENT "SDL_VIDEODRIVER=dummy")
freej_engine_test(lifetime-test show-replay/lifetime-test.cpp)
if(FREEJ_WITH_PDF)
    add_executable(pdf-layer-native pdf/layer-native.cpp)
    target_include_directories(pdf-layer-native PRIVATE "${PROJECT_SOURCE_DIR}/src/engine")
    target_link_libraries(pdf-layer-native PRIVATE libfreej)
    add_test(NAME pdf-layer-native COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/pdf/native-contract.py"
        "$<TARGET_FILE:pdf-layer-native>" "$<TARGET_FILE:libfreej>"
        "${PROJECT_SOURCE_DIR}/src/include")
    set_tests_properties(pdf-layer-native PROPERTIES TIMEOUT 30
        ENVIRONMENT "SDL_VIDEODRIVER=dummy")
    set_tests_properties(pdf-layer-native PROPERTIES
        WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/pdf")
endif()
if(FREEJ_WITH_LUNASVG)
    freej_engine_test(svg-show-replay show-replay/svg-show-replay.cpp)
    target_include_directories(svg-show-replay PRIVATE "${PROJECT_SOURCE_DIR}/src")
    set_tests_properties(svg-show-replay PROPERTIES TIMEOUT 20
        ENVIRONMENT "SDL_VIDEODRIVER=dummy")
endif()
freej_engine_test(movie-replay-test show-replay/movie-replay-test.cpp)
freej_engine_test(freej-script-test script.cpp)
target_sources(freej-script-test PRIVATE pdf/js-show.cpp)
target_sources(freej-script-test PRIVATE blender/js-show.cpp)
if(FREEJ_WITH_BLENDER)
    add_test(NAME blender-js-show COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/blender/layer-pixels.py"
        "$<TARGET_FILE:freej-script-test>" "${CMAKE_CURRENT_SOURCE_DIR}/blender" blender-js-show)
    set_tests_properties(blender-js-show PROPERTIES TIMEOUT 60
        ENVIRONMENT "SDL_VIDEODRIVER=dummy;LIBGL_ALWAYS_SOFTWARE=1;MESA_SHADER_CACHE_DISABLE=true;EGL_PLATFORM=surfaceless;DISPLAY=;WAYLAND_DISPLAY=")
    if(NOT FREEJ_BLENDER_RAY)
        add_test(NAME blender-js-no-context COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/blender/layer-pixels.py"
            "$<TARGET_FILE:freej-script-test>" "${CMAKE_CURRENT_SOURCE_DIR}/blender" blender-js-show)
        set_tests_properties(blender-js-no-context PROPERTIES TIMEOUT 30
            ENVIRONMENT "FREEJ_BLENDER_JS_NO_CONTEXT=1;SDL_VIDEODRIVER=dummy;LIBGL_ALWAYS_SOFTWARE=1;EGL_PLATFORM=surfaceless;DISPLAY=;WAYLAND_DISPLAY=;__EGL_VENDOR_LIBRARY_FILENAMES=/freej-missing-egl-vendor.json")
    endif()
else()
    add_test(NAME blender-js-absent COMMAND freej-script-test blender-js-show . .)
endif()
if(FREEJ_WITH_PDF)
    add_test(NAME pdf-js-show COMMAND freej-script-test pdf-js-show)
    set_tests_properties(pdf-js-show PROPERTIES TIMEOUT 45
        WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/pdf"
        ENVIRONMENT "SDL_VIDEODRIVER=dummy")
else()
    add_test(NAME pdf-js-absent COMMAND freej-script-test pdf-js-show)
endif()
if(FREEJ_WITH_LUNASVG)
    add_test(NAME svg-js-lifetime COMMAND freej-script-test svg-js-lifetime)
    add_test(NAME svg-js-animation COMMAND freej-script-test svg-js-animation)
    set_tests_properties(svg-js-lifetime svg-js-animation PROPERTIES TIMEOUT 20
        WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/svg"
        ENVIRONMENT "SDL_VIDEODRIVER=dummy")
endif()
add_executable(picture-driver show-replay/picture-driver.cpp)
target_include_directories(picture-driver PRIVATE "${PROJECT_SOURCE_DIR}/src/include")
if(FREEJ_STRICT_STATIC)
    freej_link_static_profile(picture-driver)
else()
    target_link_libraries(picture-driver PRIVATE libfreej)
endif()
add_test(NAME freej-script-picture COMMAND "${Python3_EXECUTABLE}"
    "${CMAKE_CURRENT_SOURCE_DIR}/show-replay/test-picture.py" "$<TARGET_FILE:freej>"
    "${PROJECT_SOURCE_DIR}/scripts/javascript/lib/picture.js" --driver "$<TARGET_FILE:picture-driver>"
    --output "${PROJECT_BINARY_DIR}/tests/picture-evidence")
set_tests_properties(freej-script-picture PROPERTIES TIMEOUT 180 SKIP_RETURN_CODE 77)
add_test(NAME freej-script-recipes COMMAND "${Python3_EXECUTABLE}"
    "${CMAKE_CURRENT_SOURCE_DIR}/show-replay/test-recipes.py" "$<TARGET_FILE:freej>"
    "${PROJECT_SOURCE_DIR}/scripts/javascript" --driver "$<TARGET_FILE:picture-driver>"
    --output "${PROJECT_BINARY_DIR}/tests/recipe-evidence")
set_tests_properties(freej-script-recipes PROPERTIES TIMEOUT 300 SKIP_RETURN_CODE 77)
add_test(NAME freej-script-scene COMMAND freej-script-test scene)
if(FREEJ_WITH_CAIRO)
    add_test(NAME freej-script-vector-path COMMAND freej-script-test vector-path)
    add_test(NAME freej-script-vector-atomic COMMAND freej-script-test vector-atomic)
    set_tests_properties(freej-script-vector-path freej-script-vector-atomic
        PROPERTIES TIMEOUT 20 ENVIRONMENT "SDL_VIDEODRIVER=dummy")
    if(FREEJ_STRICT_STATIC)
        add_test(NAME freej-script-liquid-emblem COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/show-replay/test-liquid-emblem.py"
            "$<TARGET_FILE:freej-script-test>")
        set_tests_properties(freej-script-liquid-emblem PROPERTIES TIMEOUT 35)
    endif()
endif()
add_test(NAME freej-layer-formats COMMAND freej-script-test layer-formats
    "${CMAKE_CURRENT_SOURCE_DIR}/editor/fixtures/legacy-layout/source.mkv")
set_tests_properties(freej-layer-formats PROPERTIES TIMEOUT 30 ENVIRONMENT "SDL_VIDEODRIVER=dummy")
add_test(NAME freej-script-entrypoints COMMAND freej-script-test entrypoints)
add_test(NAME freej-script-show-unload COMMAND freej-script-test show-unload)
add_test(NAME freej-script-show-reload COMMAND freej-script-test show-reload)
add_test(NAME freej-script-show-recovery COMMAND freej-script-test show-recovery)
add_test(NAME freej-script-dispatch-removal COMMAND freej-script-test dispatch-removal)
add_test(NAME freej-script-ownership COMMAND freej-script-test ownership)
add_test(NAME freej-script-dispatch-ownership COMMAND freej-script-test dispatch-ownership)
add_test(NAME freej-script-osc-ownership COMMAND freej-script-test osc-ownership)
add_test(NAME freej-script-callbacks COMMAND freej-script-test callbacks)
add_test(NAME freej-script-show-collection COMMAND freej-script-test show-collection)
add_test(NAME freej-script-scheduling COMMAND freej-script-test scheduling)
add_test(NAME freej-script-beat-events COMMAND freej-script-test beat-events
    "${CMAKE_CURRENT_SOURCE_DIR}/show-replay/movie-av.mov")
set_tests_properties(freej-script-beat-events PROPERTIES TIMEOUT 30
    ENVIRONMENT "SDL_VIDEODRIVER=dummy;PIPEWIRE_REMOTE=freej-test-absent")
add_test(NAME freej-script-beat-lifecycle COMMAND freej-script-test beat-lifecycle)
set_tests_properties(freej-script-beat-lifecycle PROPERTIES TIMEOUT 30
    ENVIRONMENT "SDL_VIDEODRIVER=dummy;PIPEWIRE_REMOTE=freej-test-absent")
add_test(NAME freej-script-beat-transport COMMAND "${Python3_EXECUTABLE}"
    "${CMAKE_CURRENT_SOURCE_DIR}/editor/test_beat_transport.py" "$<TARGET_FILE:freej>"
    --driver "$<TARGET_FILE:freej-script-test>")
set_tests_properties(freej-script-beat-transport PROPERTIES TIMEOUT 90)
add_test(NAME freej-script-threaded-frames COMMAND freej-script-test threaded-frames)
add_test(NAME freej-script-running-stop COMMAND freej-script-test running-stop)
add_test(NAME freej-script-cli COMMAND "${Python3_EXECUTABLE}"
    "${CMAKE_CURRENT_SOURCE_DIR}/show-replay/test-script-entrypoints.py" "$<TARGET_FILE:freej>")
set_tests_properties(freej-script-cli PROPERTIES TIMEOUT 35)
add_test(NAME freej-script-scroller COMMAND freej-script-test scroller
    "${PROJECT_SOURCE_DIR}/scripts/javascript/examples/text_scroller.js")
set_tests_properties(freej-script-scene freej-script-scroller
    freej-script-entrypoints freej-script-show-unload freej-script-show-reload
    freej-script-show-recovery freej-script-dispatch-removal
    freej-script-ownership freej-script-callbacks freej-script-show-collection freej-script-running-stop freej-script-threaded-frames freej-script-scheduling
    freej-script-dispatch-ownership freej-script-osc-ownership PROPERTIES TIMEOUT 20
    ENVIRONMENT "SDL_VIDEODRIVER=dummy")
set_tests_properties(freej-script-scroller PROPERTIES SKIP_RETURN_CODE 77)
set_tests_properties(movie-replay-test PROPERTIES
    ENVIRONMENT "MOVIE_TEST_CLIP=${CMAKE_CURRENT_SOURCE_DIR}/show-replay/movie-av.mov")

function(freej_audio_test target source)
    add_executable(${target} "show-replay/${source}" ${ARGN})
    target_include_directories(${target} PRIVATE "${PROJECT_SOURCE_DIR}/src/include"
        "${PROJECT_BINARY_DIR}" show-replay
        ${PIPEWIRE_INCLUDE_DIRS} ${FFTW_INCLUDE_DIRS})
    target_compile_options(${target} PRIVATE ${PIPEWIRE_CFLAGS_OTHER} ${FFTW_CFLAGS_OTHER})
    target_compile_definitions(${target} PRIVATE FREEJ_TEST_AUDIO_GRAPH)
    target_link_libraries(${target} PRIVATE Threads::Threads m)
    if(FREEJ_STRICT_STATIC)
        target_link_libraries(${target} PRIVATE "${FREEJ_NATIVE_SDK}/lib/libfftw3.a")
    else()
        target_link_libraries(${target} PRIVATE PkgConfig::FFTW)
    endif()
    add_test(NAME ${target} COMMAND ${target})
endfunction()

freej_audio_test(audio-output-contention-test audio-output-contention-test.cpp
    ../src/audio_pipewire.cpp ../src/ringbuffer.cpp)
freej_audio_test(audio-collector-test audio-collector-test.cpp ../src/audio_collector.cpp ../src/audio_fft.cpp)
freej_audio_test(audio-capture-test audio-capture-test.cpp
    ../src/audio_pipewire.cpp ../src/audio_collector.cpp ../src/audio_fft.cpp ../src/ringbuffer.cpp)
freej_audio_test(beat-capture-test beat-capture-test.cpp
    ../src/audio_pipewire.cpp ../src/audio_collector.cpp ../src/audio_fft.cpp ../src/ringbuffer.cpp)
foreach(target IN ITEMS audio-collector-test audio-capture-test beat-capture-test)
    target_sources(${target} PRIVATE ../src/beat_processor.cpp)
    target_link_libraries(${target} PRIVATE freej_btrack PkgConfig::SAMPLERATE)
endforeach()
set_tests_properties(beat-capture-test PROPERTIES TIMEOUT 45)

if(NOT FREEJ_STRICT_STATIC)
    add_executable(beat-live-driver audio/beat-live-driver.cpp)
    target_link_libraries(beat-live-driver PRIVATE libfreej)
    add_executable(beat-click-source show-replay/pulse.cpp)
    target_link_libraries(beat-click-source PRIVATE PkgConfig::PIPEWIRE Threads::Threads)
    add_test(NAME beat-live-pipewire COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/audio/beat-live.py" "${PIPEWIRE_PREFIX}/bin/pipewire"
        "${PIPEWIRE_LIBDIR}" "$<TARGET_FILE:beat-click-source>" "$<TARGET_FILE:beat-live-driver>")
    set_tests_properties(beat-live-pipewire PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 35)
    add_library(beat-timing-observer MODULE show-replay/timing-observer.cpp)
    target_link_libraries(beat-timing-observer PRIVATE libfreej ${CMAKE_DL_LIBS})
    add_test(NAME freej-script-beat-live COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/audio/beat-dispatch.py" "${PIPEWIRE_PREFIX}/bin/pipewire"
        "${PIPEWIRE_LIBDIR}" "$<TARGET_FILE:beat-click-source>" "$<TARGET_FILE:freej>"
        "$<TARGET_FILE:beat-timing-observer>")
    set_tests_properties(freej-script-beat-live PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 45)
    add_test(NAME freej-example-beat-sync COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/audio/beat-sync.py" "${PIPEWIRE_PREFIX}/bin/pipewire"
        "${PIPEWIRE_LIBDIR}" "$<TARGET_FILE:beat-click-source>" "$<TARGET_FILE:freej>"
        "$<TARGET_FILE:beat-timing-observer>"
        "${PROJECT_SOURCE_DIR}/scripts/javascript/examples/beat-sync.js")
    set_tests_properties(freej-example-beat-sync PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 25)
endif()

if(FREEJ_FREI0R_BUNDLED)
    freej_engine_test(frei0r-host-test show-replay/frei0r-host-test.cpp)
    target_sources(frei0r-host-test PRIVATE show-replay/builtin-fixture.c)
    if(EXISTS "${FREEJ_FREI0R_BUNDLE}/plugins.json")
        add_test(NAME frei0r-mixers COMMAND frei0r-host-test --bundled-mixers)
        set_tests_properties(frei0r-mixers PROPERTIES ENVIRONMENT "SDL_VIDEODRIVER=dummy" TIMEOUT 30)
        add_test(NAME frei0r-controls COMMAND frei0r-host-test --bundled-controls)
        set_tests_properties(frei0r-controls PROPERTIES ENVIRONMENT "SDL_VIDEODRIVER=dummy" TIMEOUT 30)
    endif()
    add_test(NAME freej-script-effect-lifecycle COMMAND freej-script-test effect-lifecycle)
    set_tests_properties(freej-script-effect-lifecycle PROPERTIES
        ENVIRONMENT "SDL_VIDEODRIVER=dummy")
else()
    add_executable(frei0r-host-test show-replay/frei0r-host-test.cpp)
    target_include_directories(frei0r-host-test PRIVATE
        "${PROJECT_SOURCE_DIR}/src/engine" "${PROJECT_SOURCE_DIR}/lib/sdl_gfx")
    target_link_libraries(frei0r-host-test PRIVATE libfreej)
    add_test(NAME effect-replay COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/show-replay/test-effects.py")
    set_tests_properties(effect-replay PROPERTIES
        ENVIRONMENT "FREEJ_EFFECT_CLI=$<TARGET_FILE:freej>;CC=${CMAKE_C_COMPILER}")
    add_test(NAME freej-script-effect-lifecycle COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/show-replay/test-effects.py"
        --lifecycle-driver "$<TARGET_FILE:freej-script-test>")
    set_tests_properties(freej-script-effect-lifecycle PROPERTIES
        ENVIRONMENT "CC=${CMAKE_C_COMPILER}")
endif()
set_tests_properties(freej-script-effect-lifecycle PROPERTIES TIMEOUT 35)
add_test(NAME frei0r-backend COMMAND "${Python3_EXECUTABLE}"
    "${CMAKE_CURRENT_SOURCE_DIR}/test-frei0r-backend.py" "${PROJECT_BINARY_DIR}")
set_tests_properties(frei0r-backend PROPERTIES TIMEOUT 60)
if(FREEJ_FREI0R_BUNDLED)
    add_test(NAME frei0r-backend-configure COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/test-frei0r-backend-configure.py" "${FREEJ_FREI0R_BUNDLE}")
endif()

add_test(NAME timing COMMAND "${Python3_EXECUTABLE}"
    "${CMAKE_CURRENT_SOURCE_DIR}/show-replay/test_timing.py")
add_test(NAME freej-help COMMAND freej -h)
set_tests_properties(freej-help PROPERTIES PASS_REGULAR_EXPRESSION "Screens available")
add_executable(editor-mix-window-test editor/mix-window-test.cpp)
target_include_directories(editor-mix-window-test PRIVATE "${PROJECT_SOURCE_DIR}/src")
if(FREEJ_STRICT_STATIC)
    freej_link_static_profile(editor-mix-window-test)
else()
    target_link_libraries(editor-mix-window-test PRIVATE libfreej)
endif()
add_test(NAME edit-mix COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/editor/test_mix.py" "${PROJECT_BINARY_DIR}"
    "$<TARGET_FILE:editor-mix-window-test>")
set_tests_properties(edit-mix PROPERTIES TIMEOUT 240)
add_test(NAME edit-dialogue COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/editor/test_dialogue.py"
    "${PROJECT_BINARY_DIR}" "$<TARGET_FILE:editor-mix-window-test>")
set_tests_properties(edit-dialogue PROPERTIES TIMEOUT 180)
add_executable(editor-beat-index-driver editor/beat-index-driver.cpp)
target_include_directories(editor-beat-index-driver PRIVATE "${PROJECT_SOURCE_DIR}/src")
if(FREEJ_STRICT_STATIC)
    freej_link_static_profile(editor-beat-index-driver)
else()
    target_link_libraries(editor-beat-index-driver PRIVATE libfreej)
endif()
add_test(NAME edit-beat-index COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/editor/test_beat_index.py"
    "$<TARGET_FILE:freej>" "$<TARGET_FILE:editor-beat-index-driver>")
set_tests_properties(edit-beat-index PROPERTIES TIMEOUT 150)
add_test(NAME edit-beat-drivers COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/editor/test_beat_drivers.py"
    "$<TARGET_FILE:freej>")
set_tests_properties(edit-beat-drivers PROPERTIES TIMEOUT 120)
add_test(NAME edit-react COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/editor/test_react.py" "${PROJECT_BINARY_DIR}")
set_tests_properties(edit-react PROPERTIES TIMEOUT 240)
add_test(NAME edit-boundaries COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/editor/test_boundaries.py" "${PROJECT_BINARY_DIR}")
set_tests_properties(edit-boundaries PROPERTIES TIMEOUT 240)
add_test(NAME edit-rank COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/editor/test_rank.py" "${PROJECT_BINARY_DIR}")
set_tests_properties(edit-rank PROPERTIES TIMEOUT 240)
add_test(NAME edit-verify COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/editor/test_verify.py"
    "${PROJECT_BINARY_DIR}" "${FREEJ_NATIVE_PROFILE}")
set_tests_properties(edit-verify PROPERTIES TIMEOUT 240)
add_test(NAME edit-verify-long COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/editor/test_verify_long.py"
    "${PROJECT_BINARY_DIR}" "${FREEJ_NATIVE_PROFILE}")
set_tests_properties(edit-verify-long PROPERTIES LABELS nightly TIMEOUT 900)
add_test(NAME edit-demo COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/editor/test_demo.py"
    "${PROJECT_BINARY_DIR}" "${FREEJ_NATIVE_PROFILE}")
set_tests_properties(edit-demo PROPERTIES LABELS nightly TIMEOUT 900)
