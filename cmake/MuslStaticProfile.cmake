# Resolve the SDK's own static dependency closure, constrained to target roots.
if(NOT IS_DIRECTORY "${FREEJ_NATIVE_SDK}/lib"
        OR NOT EXISTS "${FREEJ_FREI0R_BUNDLE}/include/frei0r/bundle.h")
    message(FATAL_ERROR "The musl static profile requires target SDK and frei0r bundle")
endif()
execute_process(COMMAND "${CMAKE_C_COMPILER}" -print-sysroot
    OUTPUT_VARIABLE musl_compiler_sysroot OUTPUT_STRIP_TRAILING_WHITESPACE)
file(REAL_PATH "${FREEJ_FREI0R_BUNDLE}" frei0r_prefix)
if(NOT EXISTS "${frei0r_prefix}/lib/pkgconfig/frei0r-bundle.pc")
    message(FATAL_ERROR "The musl profile requires the staged frei0r-bundle.pc")
endif()
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
    "${frei0r_prefix}/lib/pkgconfig/frei0r-bundle.pc")
# The selected prefix owns this package. SDK dependencies may satisfy its
# private closure, but neither a host .pc nor the SDK bundle may replace it.
foreach(variable IN ITEMS PKG_CONFIG_PATH PKG_CONFIG_LIBDIR PKG_CONFIG_SYSROOT_DIR)
    set(saved_${variable} "$ENV{${variable}}")
    if(DEFINED ENV{${variable}})
        set(had_${variable} TRUE)
    else()
        set(had_${variable} FALSE)
    endif()
endforeach()
set(ENV{PKG_CONFIG_PATH} "")
set(ENV{PKG_CONFIG_SYSROOT_DIR} "")
set(ENV{PKG_CONFIG_LIBDIR} "${frei0r_prefix}/lib/pkgconfig:${FREEJ_NATIVE_SDK}/lib/pkgconfig:${FREEJ_NATIVE_SDK}/share/pkgconfig")
unset(__pkg_config_checked_FREI0R_BUNDLE CACHE)
pkg_check_modules(FREI0R_BUNDLE REQUIRED IMPORTED_TARGET NO_CMAKE_PATH NO_CMAKE_ENVIRONMENT_PATH frei0r-bundle)
pkg_get_variable(frei0r_pc_prefix frei0r-bundle prefix)
foreach(variable IN ITEMS PKG_CONFIG_PATH PKG_CONFIG_LIBDIR PKG_CONFIG_SYSROOT_DIR)
    if(had_${variable})
        set(ENV{${variable}} "${saved_${variable}}")
    else()
        unset(ENV{${variable}})
    endif()
endforeach()
file(REAL_PATH "${frei0r_pc_prefix}" frei0r_pc_prefix)
if(NOT frei0r_pc_prefix STREQUAL frei0r_prefix)
    message(FATAL_ERROR "frei0r-bundle.pc did not resolve from the selected stage")
endif()
list(APPEND freej_packages FREI0R_BUNDLE)
foreach(pkg IN LISTS freej_packages)
    foreach(name IN LISTS ${pkg}_STATIC_LIBRARIES)
        # FFmpeg's SVG decoder uses LunaSVG. When the retained renderer is
        # enabled, its pinned targets satisfy both callers.
        if(FREEJ_WITH_LUNASVG AND name MATCHES "^(lunasvg|plutovg)$")
            continue()
        endif()
        unset(musl_archive)
        unset(musl_archive CACHE)
        if(name STREQUAL "frei0r-bundle-static")
            set(musl_archive "${frei0r_prefix}/lib/libfrei0r-bundle-static.a")
        elseif(name STREQUAL "stdc++")
            execute_process(COMMAND "${CMAKE_CXX_COMPILER}" -print-file-name=libstdc++.a
                OUTPUT_VARIABLE musl_archive OUTPUT_STRIP_TRAILING_WHITESPACE
                COMMAND_ERROR_IS_FATAL ANY)
        else()
            find_library(musl_archive NAMES "lib${name}.a"
                PATHS "${FREEJ_NATIVE_SDK}/lib" "${musl_compiler_sysroot}/lib"
                NO_DEFAULT_PATH NO_CMAKE_FIND_ROOT_PATH)
        endif()
        if(NOT musl_archive OR NOT IS_ABSOLUTE "${musl_archive}" OR NOT EXISTS "${musl_archive}")
            message(FATAL_ERROR "Missing target archive for ${pkg}: ${name}")
        endif()
        list(APPEND FREEJ_STATIC_ARCHIVES "${musl_archive}")
    endforeach()
endforeach()
list(APPEND FREEJ_STATIC_ARCHIVES ${FREEJ_LIBRESSL_ARCHIVE} ${FREEJ_PDF_ARCHIVES})
list(REMOVE_DUPLICATES FREEJ_STATIC_ARCHIVES)
set(FREEJ_STATIC_PC_LIBS -static -Wl,--wrap=dlopen
    -Wl,--whole-archive "\${libdir}/libfreej.a" -Wl,--no-whole-archive
    -Wl,--start-group "\${libdir}/freej-sdk/${FREEJ_MOZJS_STATIC_NAME}")
foreach(archive IN LISTS FREEJ_STATIC_ARCHIVES)
    get_filename_component(name "${archive}" NAME)
    list(APPEND FREEJ_STATIC_PC_LIBS "\${libdir}/freej-sdk/${name}")
endforeach()
list(APPEND FREEJ_STATIC_PC_LIBS ${freej_static_renderer_pc}
    ${FREI0R_BUNDLE_STATIC_LDFLAGS_OTHER} -pthread -lm -ldl -lrt -Wl,--end-group)
function(freej_link_static_profile target)
    target_link_options(${target} PRIVATE -static -pthread "LINKER:--wrap=dlopen")
    target_link_options(${target} PRIVATE ${FREI0R_BUNDLE_STATIC_LDFLAGS_OTHER})
    target_link_libraries(${target} PRIVATE
        "$<LINK_LIBRARY:WHOLE_ARCHIVE,libfreej>"
        "$<LINK_GROUP:RESCAN,freej_mozjs,${FREEJ_STATIC_ARCHIVES},${freej_static_link_tail}>")
endfunction()
