add_library(freej_ccvt OBJECT ccvt/ccvt_c2.c ccvt/ccvt_misc.c)
set_target_properties(freej_ccvt PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_include_directories(freej_ccvt PUBLIC ccvt PRIVATE "${PROJECT_BINARY_DIR}")

add_library(freej_slw OBJECT
    slw/slw_console.cpp slw/slw.cpp slw/slw_popup.cpp slw/abs_text_console.cpp
    slw/slw_text.cpp slw/slw_log.cpp slw/slw_prompt.cpp)
set_target_properties(freej_slw PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_include_directories(freej_slw PUBLIC slw PRIVATE "${PROJECT_SOURCE_DIR}/src/include")
target_link_libraries(freej_slw PRIVATE freej_dependencies)

add_library(freej_sdl_gfx OBJECT sdl_gfx/SDL_gfxPrimitives.c
    sdl_gfx/SDL_rotozoom.c sdl_gfx/SDL_framerate.c sdl_gfx/SDL_imageFilter.c)
set_target_properties(freej_sdl_gfx PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_include_directories(freej_sdl_gfx PUBLIC sdl_gfx)
target_link_libraries(freej_sdl_gfx PRIVATE freej_dependencies)

if(FREEJ_WITH_FLASH)
    add_library(freej_flash OBJECT
        flash/adpcm.cc flash/bitmap.cc flash/button.cc flash/character.cc
        flash/cxform.cc flash/displaylist.cc flash/flash.cc flash/font.cc
        flash/graphic.cc flash/graphic16.cc flash/graphic24.cc flash/graphic32.cc
        flash/matrix.cc flash/movie.cc flash/program.cc flash/script.cc
        flash/shape.cc flash/sprite.cc flash/sqrt.cc flash/text.cc)
    set_target_properties(freej_flash PROPERTIES POSITION_INDEPENDENT_CODE ON)
    target_include_directories(freej_flash PUBLIC flash)
    find_package(JPEG REQUIRED)
    find_package(ZLIB REQUIRED)
    if(FREEJ_STRICT_STATIC)
        target_include_directories(freej_flash PRIVATE ${JPEG_INCLUDE_DIRS} ${ZLIB_INCLUDE_DIRS})
    else()
        target_link_libraries(freej_flash PUBLIC JPEG::JPEG ZLIB::ZLIB)
    endif()
endif()
