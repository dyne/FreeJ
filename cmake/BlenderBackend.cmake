if(NOT CMAKE_SYSTEM_NAME STREQUAL "Linux" OR FREEJ_STRICT_STATIC)
    message(FATAL_ERROR "FREEJ_WITH_BLENDER supports the native Linux compatibility profile only")
endif()
pkg_check_modules(FREEJ_BLENDER_EGL QUIET IMPORTED_TARGET egl>=1.4)
if(NOT FREEJ_BLENDER_EGL_FOUND)
    message(FATAL_ERROR
        "FREEJ_WITH_BLENDER requires Linux EGL development libraries (pkg-config egl >= 1.4; install libegl-dev)")
endif()
include("${CMAKE_CURRENT_LIST_DIR}/BlenderPlayback.cmake")
freej_add_blender_playback()
get_filename_component(blender_source "${CMAKE_CURRENT_LIST_DIR}/../src/media" ABSOLUTE)
add_library(freej_blender_backend STATIC "${blender_source}/blender_backend.cpp"
    "${blender_source}/blender_scene.cpp" "${blender_source}/blender_transport.cpp"
    "${blender_source}/blender_controls.cpp" "${blender_source}/blender_raster.cpp")
set_target_properties(freej_blender_backend PROPERTIES POSITION_INDEPENDENT_CODE ON
    CXX_VISIBILITY_PRESET hidden VISIBILITY_INLINES_HIDDEN ON)
target_include_directories(freej_blender_backend PUBLIC "${blender_source}")
target_include_directories(freej_blender_backend PRIVATE
    "$<TARGET_PROPERTY:freej_blender_playback,FREEJ_BLENDER_SOURCE>/src/external/nlohmann")
target_compile_definitions(freej_blender_backend PUBLIC FREEJ_WITH_BLENDER=1)
target_link_libraries(freej_blender_backend PUBLIC freej_blender_playback PRIVATE PkgConfig::FREEJ_BLENDER_EGL)
message(STATUS "FreeJ Blender backend: Linux EGL, independent of the OpenGL output")
