add_library(freej_ccvt OBJECT ccvt/ccvt_c2.c ccvt/ccvt_misc.c)
set_target_properties(freej_ccvt PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_include_directories(freej_ccvt PUBLIC ccvt PRIVATE "${PROJECT_BINARY_DIR}")

add_library(freej_sdl_gfx OBJECT sdl_gfx/SDL_gfxPrimitives.c
    sdl_gfx/SDL_rotozoom.c sdl_gfx/SDL_framerate.c sdl_gfx/SDL_imageFilter.c)
set_target_properties(freej_sdl_gfx PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_include_directories(freej_sdl_gfx PUBLIC sdl_gfx)
target_link_libraries(freej_sdl_gfx PRIVATE freej_dependencies)

add_subdirectory(btrack)
