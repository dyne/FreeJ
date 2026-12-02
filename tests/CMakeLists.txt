find_package(Perl REQUIRED)
find_package(Python3 REQUIRED COMPONENTS Interpreter)

set(cxxtest_source "${CMAKE_CURRENT_BINARY_DIR}/cxxtests.cpp")
set(cxxtest_generator "${CMAKE_CURRENT_SOURCE_DIR}/cxxtest/cxxtestgen.pl")
set(cxxtest_suite "${CMAKE_CURRENT_SOURCE_DIR}/testClosure.h")
add_custom_command(OUTPUT "${cxxtest_source}"
    COMMAND "${PERL_EXECUTABLE}" "${cxxtest_generator}" --have-eh --error-printer
        -o "${cxxtest_source}" "${cxxtest_suite}"
    DEPENDS "${cxxtest_generator}" "${cxxtest_suite}"
    VERBATIM)
add_executable(cxxtests "${cxxtest_source}")
target_include_directories(cxxtests PRIVATE cxxtest)
add_test(NAME cxxtests COMMAND cxxtests)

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
freej_engine_test(lifetime-test show-replay/lifetime-test.cpp)
freej_engine_test(movie-replay-test show-replay/movie-replay-test.cpp)
freej_engine_test(freej-script-test script.cpp)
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
else()
    add_executable(frei0r-host-test show-replay/frei0r-host-test.cpp)
    target_include_directories(frei0r-host-test PRIVATE
        "${PROJECT_SOURCE_DIR}/src/engine" "${PROJECT_SOURCE_DIR}/lib/sdl_gfx")
    target_link_libraries(frei0r-host-test PRIVATE libfreej)
    add_test(NAME effect-replay COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/show-replay/test-effects.py")
    set_tests_properties(effect-replay PROPERTIES
        ENVIRONMENT "FREEJ_EFFECT_CLI=$<TARGET_FILE:freej>;CC=${CMAKE_C_COMPILER}")
endif()

add_test(NAME timing COMMAND "${Python3_EXECUTABLE}"
    "${CMAKE_CURRENT_SOURCE_DIR}/show-replay/test_timing.py")
add_test(NAME freej-help COMMAND freej -h)
set_tests_properties(freej-help PROPERTIES PASS_REGULAR_EXPRESSION "Screens available")
