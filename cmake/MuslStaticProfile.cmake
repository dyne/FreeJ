# Resolve the SDK's own static dependency closure, constrained to target roots.
if(NOT IS_DIRECTORY "${FREEJ_NATIVE_SDK}/lib"
        OR NOT EXISTS "${FREEJ_FREI0R_BUNDLE}/include/frei0r/bundle.h")
    message(FATAL_ERROR "The musl static profile requires target SDK and frei0r bundle")
endif()
execute_process(COMMAND "${CMAKE_C_COMPILER}" -print-sysroot
    OUTPUT_VARIABLE musl_compiler_sysroot OUTPUT_STRIP_TRAILING_WHITESPACE)
foreach(pkg IN LISTS freej_packages)
    foreach(name IN LISTS ${pkg}_STATIC_LIBRARIES)
        unset(musl_archive CACHE)
        find_library(musl_archive NAMES "lib${name}.a"
            PATHS "${FREEJ_NATIVE_SDK}/lib" "${musl_compiler_sysroot}/lib"
            NO_DEFAULT_PATH NO_CMAKE_FIND_ROOT_PATH)
        if(NOT musl_archive)
            message(FATAL_ERROR "Missing target archive for ${pkg}: ${name}")
        endif()
        list(APPEND FREEJ_STATIC_ARCHIVES "${musl_archive}")
    endforeach()
endforeach()
list(APPEND FREEJ_STATIC_ARCHIVES "${FREEJ_FREI0R_BUNDLE}/lib/libfrei0r-bundle-static.a")
list(REMOVE_DUPLICATES FREEJ_STATIC_ARCHIVES)
set(FREEJ_STATIC_PC_LIBS -static -Wl,--wrap=dlopen
    -Wl,--whole-archive "\${libdir}/libfreej.a" -Wl,--no-whole-archive
    -Wl,--start-group "\${libdir}/freej-sdk/${FREEJ_MOZJS_STATIC_NAME}")
foreach(archive IN LISTS FREEJ_STATIC_ARCHIVES)
    get_filename_component(name "${archive}" NAME)
    list(APPEND FREEJ_STATIC_PC_LIBS "\${libdir}/freej-sdk/${name}")
endforeach()
list(APPEND FREEJ_STATIC_PC_LIBS -pthread -lm -ldl -lrt -Wl,--end-group)
function(freej_link_static_profile target)
    target_link_options(${target} PRIVATE -static -pthread "LINKER:--wrap=dlopen")
    target_link_libraries(${target} PRIVATE
        "$<LINK_LIBRARY:WHOLE_ARCHIVE,libfreej>"
        "$<LINK_GROUP:RESCAN,freej_mozjs,${FREEJ_STATIC_ARCHIVES},m,dl,rt>")
endfunction()
