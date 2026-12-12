add_executable(blender-vendor-link "${CMAKE_CURRENT_LIST_DIR}/vendor-link.cpp")
target_link_libraries(blender-vendor-link PRIVATE freej_blender_playback)
target_link_options(blender-vendor-link PRIVATE "LINKER:-Map=${CMAKE_CURRENT_BINARY_DIR}/blender-vendor-link.map")
add_test(NAME blender-vendor-link COMMAND blender-vendor-link "${CMAKE_CURRENT_LIST_DIR}")
set_tests_properties(blender-vendor-link PROPERTIES ENVIRONMENT "SDL_VIDEODRIVER=dummy")
add_executable(blender-backend-smoke "${CMAKE_CURRENT_LIST_DIR}/backend-smoke.cpp")
target_include_directories(blender-backend-smoke PRIVATE "${CMAKE_CURRENT_LIST_DIR}/../../src")
target_link_libraries(blender-backend-smoke PRIVATE freej_blender_backend)
add_test(NAME blender-backend-smoke COMMAND blender-backend-smoke "${CMAKE_CURRENT_LIST_DIR}/triangle.glb")
set_tests_properties(blender-backend-smoke PROPERTIES TIMEOUT 30
    ENVIRONMENT "LIBGL_ALWAYS_SOFTWARE=1;MESA_SHADER_CACHE_DISABLE=true;EGL_PLATFORM=surfaceless;DISPLAY=;WAYLAND_DISPLAY=")
add_test(NAME blender-backend-no-context COMMAND blender-backend-smoke --expect-no-context)
set_tests_properties(blender-backend-no-context PROPERTIES TIMEOUT 30
    ENVIRONMENT "LIBGL_ALWAYS_SOFTWARE=1;MESA_SHADER_CACHE_DISABLE=true;EGL_PLATFORM=surfaceless;DISPLAY=;WAYLAND_DISPLAY=;__EGL_VENDOR_LIBRARY_FILENAMES=/freej-missing-egl-vendor.json")
