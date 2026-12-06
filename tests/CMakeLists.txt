find_package(Python3 REQUIRED COMPONENTS Interpreter)
add_test(NAME edit-layout COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/editor/test_layout.py" "$<TARGET_FILE:freej>")
set_tests_properties(edit-layout PROPERTIES TIMEOUT 60)
add_test(NAME edit-design COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/editor/test_design.py" "$<TARGET_FILE:freej>")
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    find_program(FREEJ_TEST_XVFB Xvfb)
    find_library(FREEJ_TEST_XTST NAMES Xtst libXtst.so.6)
    if(FREEJ_TEST_XVFB AND FREEJ_TEST_XTST)
        add_test(NAME edit-play COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/editor/test_play.py" "$<TARGET_FILE:freej>")
        add_test(NAME edit-play-portrait COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/editor/test_play.py" "$<TARGET_FILE:freej>" --portrait)
        add_test(NAME edit-play-layouts COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/editor/test_play.py" "$<TARGET_FILE:freej>" --layouts)
        set_tests_properties(edit-play PROPERTIES TIMEOUT 60)
        set_tests_properties(edit-play-portrait PROPERTIES TIMEOUT 90)
        set_tests_properties(edit-play-layouts PROPERTIES TIMEOUT 90)
    endif()
endif()
add_test(NAME edit-skill COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/editor/test_skill.py" "$<TARGET_FILE:freej>")
add_test(NAME edit-effects COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/editor/test_effects.py"
    "${PROJECT_BINARY_DIR}" "${FREEJ_NATIVE_PROFILE}" "${CMAKE_C_COMPILER}")
set_tests_properties(edit-effects PROPERTIES TIMEOUT 180)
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
add_test(NAME edit-reference-export COMMAND "${Python3_EXECUTABLE}"
    "${CMAKE_CURRENT_SOURCE_DIR}/editor/test_reference_export.py" "${PROJECT_BINARY_DIR}"
    ${publication_test})
set_tests_properties(edit-reference-export PROPERTIES TIMEOUT 120)
add_executable(editor-resolve-driver editor/resolve-driver.cpp)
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
set_tests_properties(edit-clock PROPERTIES TIMEOUT 20 ENVIRONMENT "SDL_VIDEODRIVER=dummy")
freej_engine_test(lifetime-test show-replay/lifetime-test.cpp)
freej_engine_test(movie-replay-test show-replay/movie-replay-test.cpp)
freej_engine_test(freej-script-test script.cpp)
add_test(NAME freej-script-scene COMMAND freej-script-test scene)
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
freej_audio_test(audio-collector-test audio-collector-test.cpp ../src/audio_collector.cpp)
freej_audio_test(audio-capture-test audio-capture-test.cpp
    ../src/audio_pipewire.cpp ../src/audio_collector.cpp ../src/ringbuffer.cpp)

if(FREEJ_STRICT_STATIC)
    freej_engine_test(frei0r-host-test show-replay/frei0r-host-test.cpp)
    target_sources(frei0r-host-test PRIVATE show-replay/builtin-fixture.c)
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

add_test(NAME timing COMMAND "${Python3_EXECUTABLE}"
    "${CMAKE_CURRENT_SOURCE_DIR}/show-replay/test_timing.py")
add_test(NAME freej-help COMMAND freej -h)
set_tests_properties(freej-help PROPERTIES PASS_REGULAR_EXPRESSION "Screens available")
add_test(NAME edit-mix COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/editor/test_mix.py" "${PROJECT_BINARY_DIR}")
set_tests_properties(edit-mix PROPERTIES TIMEOUT 240)
add_test(NAME edit-react COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/editor/test_react.py" "${PROJECT_BINARY_DIR}")
set_tests_properties(edit-react PROPERTIES TIMEOUT 240)
add_test(NAME edit-boundaries COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/editor/test_boundaries.py" "${PROJECT_BINARY_DIR}")
set_tests_properties(edit-boundaries PROPERTIES TIMEOUT 240)
add_test(NAME edit-rank COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/editor/test_rank.py" "${PROJECT_BINARY_DIR}")
set_tests_properties(edit-rank PROPERTIES TIMEOUT 240)
add_test(NAME edit-verify COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/editor/test_verify.py"
    "${PROJECT_BINARY_DIR}" "${FREEJ_NATIVE_PROFILE}")
set_tests_properties(edit-verify PROPERTIES TIMEOUT 240)
add_test(NAME edit-demo COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/editor/test_demo.py"
    "${PROJECT_BINARY_DIR}" "${FREEJ_NATIVE_PROFILE}")
set_tests_properties(edit-demo PROPERTIES LABELS nightly TIMEOUT 900)
