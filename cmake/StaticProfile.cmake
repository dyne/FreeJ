set(FREEJ_NATIVE_SDK "" CACHE PATH "Pinned Linux static archive SDK")
set(FREEJ_FREI0R_BUNDLE "" CACHE PATH "Pinned static frei0r bundle SDK")
if(FREEJ_MOZJS_STAGE)
    include("${CMAKE_CURRENT_LIST_DIR}/MuslStaticProfile.cmake")
    return()
endif()
if(NOT IS_DIRECTORY "${FREEJ_NATIVE_SDK}/lib" OR NOT FREEJ_NATIVE_SDK)
    message(FATAL_ERROR "The static profile requires FREEJ_NATIVE_SDK")
endif()
if(NOT EXISTS "${FREEJ_FREI0R_BUNDLE}/include/frei0r/bundle.h"
        OR NOT EXISTS "${FREEJ_FREI0R_BUNDLE}/include/frei0r.h"
        OR NOT FREEJ_FREI0R_BUNDLE)
    message(FATAL_ERROR "The static profile requires FREEJ_FREI0R_BUNDLE")
endif()
foreach(feature IN ITEMS UNICAP OPENCV OPENGL)
    if(FREEJ_WITH_${feature})
        message(FATAL_ERROR "FREEJ_WITH_${feature} has no verified static archive closure")
    endif()
endforeach()

function(freej_require_archives out directory)
    if(NOT IS_DIRECTORY "${directory}")
        message(FATAL_ERROR "Cannot find static SDK library directory: ${directory}")
    endif()
    set(archives ${${out}})
    foreach(name IN LISTS ARGN)
        set(archive "${directory}/lib${name}.a")
        if(NOT EXISTS "${archive}")
            message(FATAL_ERROR "The static profile requires ${archive}")
        endif()
        execute_process(COMMAND "${CMAKE_AR}" t "${archive}"
            OUTPUT_QUIET ERROR_QUIET RESULT_VARIABLE archive_result)
        if(NOT archive_result STREQUAL "0")
            message(FATAL_ERROR "Cannot read static archive ${archive}")
        endif()
        list(APPEND archives "${archive}")
    endforeach()
    set(${out} "${archives}" PARENT_SCOPE)
endfunction()

pkg_get_variable(sdl_libdir sdl3 libdir)
pkg_get_variable(movie_libdir libavformat libdir)
pkg_get_variable(pipewire_libdir libpipewire-0.3 libdir)
set(sdk_libdir "${FREEJ_NATIVE_SDK}/lib")
freej_require_archives(FREEJ_STATIC_ARCHIVES "${sdl_libdir}" SDL3 SDL3_image SDL3_ttf)
freej_require_archives(FREEJ_STATIC_ARCHIVES "${movie_libdir}" avcodec avformat avutil swscale swresample avfilter)
freej_require_archives(FREEJ_STATIC_ARCHIVES "${pipewire_libdir}" pipewire-0.3)
execute_process(COMMAND "${CMAKE_NM}" "${pipewire_libdir}/libpipewire-0.3.a"
    OUTPUT_VARIABLE pipewire_symbols ERROR_QUIET RESULT_VARIABLE nm_result)
if(NOT nm_result STREQUAL "0" OR NOT pipewire_symbols MATCHES " T freej_protocol_native_init[\r\n]")
    message(FATAL_ERROR "The static profile requires the built-in PipeWire modules from tests/pipewire-linux-sdk.sh")
endif()

freej_require_archives(FREEJ_STATIC_ARCHIVES "${sdk_libdir}"
    X11 Xext Xrender Xcursor Xi Xfixes Xrandr Xss xcb Xau Xdmcp
    png16 jpeg tiff webp webpdemux webpmux sharpyuv jbig deflate lzma Lerc zstd z
    freetype bz2 brotlidec brotlicommon sndio asound
    ogg vorbis vorbisenc theora shout speex ssl crypto cairo pixman-1 fontconfig
    expat xcb-render xcb-shm fftw3 samplerate lo)
if(FREEJ_WITH_GD)
    freej_require_archives(FREEJ_STATIC_ARCHIVES "${sdk_libdir}" gd)
endif()
if(FREEJ_WITH_AALIB)
    freej_require_archives(FREEJ_STATIC_ARCHIVES "${sdk_libdir}" aa)
endif()
if(FREEJ_WITH_CWIID)
    freej_require_archives(FREEJ_STATIC_ARCHIVES "${sdk_libdir}" cwiid bluetooth)
endif()
freej_require_archives(FREEJ_STATIC_ARCHIVES "${FREEJ_FREI0R_BUNDLE}/lib" frei0r-bundle-static)

set(FREEJ_STATIC_PC_LIBS
    -static -Wl,--wrap=dlopen -Wl,--wrap=dlmopen
    -Wl,--whole-archive "\${libdir}/libfreej.a" -Wl,--no-whole-archive
    -Wl,--start-group "\${libdir}/freej-sdk/${FREEJ_MOZJS_STATIC_NAME}"
    "\${libdir}/freej-sdk/libjsrust.a" "\${libdir}/freej-sdk/libpure_virtual.a")
foreach(archive IN LISTS FREEJ_STATIC_ARCHIVES)
    get_filename_component(name "${archive}" NAME)
    list(APPEND FREEJ_STATIC_PC_LIBS "\${libdir}/freej-sdk/${name}")
endforeach()
list(APPEND FREEJ_STATIC_PC_LIBS ${freej_static_renderer_pc} -pthread -lm -ldl -lrt -Wl,--end-group)

function(freej_link_static_profile target)
    target_link_options(${target} PRIVATE -static -pthread
        "LINKER:--wrap=dlopen" "LINKER:--wrap=dlmopen")
    target_link_libraries(${target} PRIVATE
        "$<LINK_LIBRARY:WHOLE_ARCHIVE,libfreej>"
        "$<LINK_GROUP:RESCAN,freej_mozjs,${FREEJ_MOZJS_SUPPORT},${FREEJ_STATIC_ARCHIVES},${freej_static_link_tail}>")
endfunction()
