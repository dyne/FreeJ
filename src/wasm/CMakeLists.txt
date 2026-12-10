cmake_minimum_required(VERSION 3.20)
project(FreeJWasiWeb LANGUAGES C CXX)

include(GNUInstallDirs)
include(../../cmake/LunaSVG.cmake)
# This reactor uses the single-threaded WASI SDK. Its C11 thread header is
# present even though the non-threaded libc cannot link the mutex functions.
set(HAVE_THREADS_H OFF)
set(CMAKE_DISABLE_FIND_PACKAGE_Threads TRUE)
freej_add_lunasvg()
target_compile_options(lunasvg PRIVATE -fno-exceptions)
# PlutoVG's FreeType rasterizer uses setjmp, as do the pinned WASI Cairo
# scan converters. Select the same standardized Wasm exception encoding.
target_compile_options(plutovg PRIVATE
    -fwasm-exceptions "SHELL:-mllvm -wasm-enable-sjlj" "SHELL:-mllvm -wasm-use-legacy-eh=false")

add_executable(freej-web scene.cpp scene_svg.cpp ../vector_painter.cpp ../geo_path.cpp ../svg_document.cpp)
set_target_properties(freej-web PROPERTIES SUFFIX ".wasm")
target_compile_features(freej-web PRIVATE cxx_std_20)
target_compile_definitions(freej-web PRIVATE XP_UNIX)
target_compile_options(freej-web PRIVATE -fno-exceptions)
target_include_directories(freej-web SYSTEM PRIVATE "${MOZJS_INCLUDE}")
target_include_directories(freej-web PRIVATE
    "${SMOKE_BUILD}/source/include" "${SMOKE_BUILD}"
    "${SMOKE_BUILD}/graphics/install/include/cairo" .. ../include)
set(graphics "${SMOKE_BUILD}/graphics/install/lib")
target_link_libraries(freej-web PRIVATE
    "${MOZJS_LIBRARY}" "${SMOKE_BUILD}/bundle/libfrei0r-bundle-static.a"
    "${graphics}/libcairo.a" "${graphics}/libpixman-1.a" "${graphics}/libgavl.a"
    lunasvg::lunasvg plutovg::plutovg
    wasi-emulated-process-clocks wasi-emulated-getpid wasi-emulated-signal wasi-emulated-mman setjmp)
target_link_options(freej-web PRIVATE
    -mexec-model=reactor -Wl,--strip-debug,-z,stack-size=2097152)
foreach(symbol IN ITEMS freej_init freej_source freej_load freej_frame freej_frame_input
        freej_error freej_inventory freej_close)
    target_link_options(freej-web PRIVATE "-Wl,--export=${symbol}")
endforeach()
