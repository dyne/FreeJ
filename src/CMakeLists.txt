add_library(freej_movie_decoder OBJECT media/movie_decoder.cpp)
set_target_properties(freej_movie_decoder PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_include_directories(freej_movie_decoder PRIVATE include "${PROJECT_BINARY_DIR}")
target_link_libraries(freej_movie_decoder PRIVATE freej_dependencies)

# Embed the same contracts installed for SDK consumers in the standalone CLI.
set(editor_schema_entries "")
foreach(name IN ITEMS project sequence patch title control analysis react boundaries words suggestions layout geometry-cue vector-cue)
    set(schema_file "${PROJECT_SOURCE_DIR}/doc/editor-${name}.schema.json")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${schema_file}")
    file(READ "${schema_file}" schema_json)
    string(APPEND editor_schema_entries "{\"${name}\", R\"fjschema(${schema_json})fjschema\"},\n")
endforeach()
file(CONFIGURE OUTPUT "${PROJECT_BINARY_DIR}/editor-schemas.inc" CONTENT "@editor_schema_entries@" @ONLY)

add_library(freej_editor OBJECT ../lib/clay/clay.c editor/layout.cpp editor/json.cpp editor/media.cpp editor/project.cpp editor/sequence.cpp editor/audition.cpp editor/render.cpp editor/frame_export.cpp editor/delivery.cpp editor/verify.cpp editor/titles.cpp editor/title_design.cpp editor/effects.cpp editor/mix.cpp editor/analysis.cpp editor/boundaries.cpp editor/suggestions.cpp editor/review_inputs.cpp)
set_target_properties(freej_editor PROPERTIES POSITION_INDEPENDENT_CODE ON C_VISIBILITY_PRESET hidden)
target_sources(freej_editor PRIVATE editor/play.cpp editor/beat_control.cpp editor/caption_glossary.cpp editor/limiter.cpp
    editor/video_index.cpp editor/preview_index.cpp
    editor/local_write.cpp editor/review_notes.cpp editor/geometry_cue.cpp vector_painter.cpp vector_effect_group.cpp isolated_effect.cpp editor/cue_bindings.cpp editor/create.cpp
    editor/project_yaml.cpp ../lib/mini-yaml/Yaml.cpp)
file(RELATIVE_PATH freej_editor_font "${CMAKE_INSTALL_FULL_BINDIR}"
    "${CMAKE_INSTALL_FULL_DOCDIR}/editor/layouts/DejaVuSans.ttf")
set_property(SOURCE editor/play.cpp APPEND PROPERTY COMPILE_DEFINITIONS FREEJ_EDITOR_FONT="${freej_editor_font}")
target_include_directories(freej_editor PRIVATE "${PROJECT_BINARY_DIR}" include)
target_link_libraries(freej_editor PRIVATE freej_dependencies)

if(FREEJ_STRICT_STATIC)
    set(engine_library_type STATIC)
else()
    set(engine_library_type SHARED)
endif()

add_library(libfreej ${engine_library_type}
    context.cpp layer.cpp screen.cpp geometry.cpp
    engine/frame_step.cpp engine/frame_tick.cpp engine/frame_storage.cpp engine/composition_tick.cpp engine/playback.cpp
    fps.cpp blitter.cpp linear_blits.cpp iterator.cpp linklist.cpp
    jsync.cpp closure.cpp callback.cpp
    filter.cpp filter_instance.cpp parameter.cpp
    plugin.cpp plugger.cpp frei0r.cpp
    jutils.cpp fastmemcpy.cpp cpu_accel.cpp logging.cpp color.cpp ringbuffer.cpp
    image_layer.cpp generator_layer.cpp geo_layer.cpp geo_path.cpp text_layer.cpp text_caption.cpp cairo_layer.cpp
    audio_layer.cpp tvfreq.c unicap_layer.cpp v4l2_layer.cpp
    xscreensaver_layer.cpp xgrab_layer.cpp opencv_cam_layer.cpp
    audio_pipewire.cpp audio_collector.cpp audio_fft.cpp beat_processor.cpp convertvid.cpp
    video_encoder.cpp ffmpeg_encoder.cpp theorautils.cpp oggtheora_encoder.cpp video_layer.cpp
    impl_video_encoders.cpp
    controller.cpp kbd_ctrl.cpp mouse_ctrl.cpp vimo_ctrl.cpp
    joy_ctrl.cpp midi_ctrl.cpp trigger_ctrl.cpp osc_ctrl.cpp wiimote_ctrl.cpp sdl_controller.cpp
    sdl_blits.cpp sdl_screen.cpp sdlgl_screen.cpp gl_screen.cpp soft_screen.cpp aa_screen.cpp
    context_js.cpp parameter_js.cpp layer_js.cpp filter_js.cpp screen_js.cpp
    jsparser.cpp script_thread.cpp callbacks_js.cpp video_encoder_js.cpp cam_layer_js.cpp image_layer_js.cpp
    text_layer_js.cpp geo_layer_js.cpp geo_path_js.cpp generator_layer_js.cpp video_layer_js.cpp
    cairo_layer_js.cpp vector_draw_js.cpp audio_collector_js.cpp beat_source_js.cpp kbd_ctrl_js.cpp)
set_target_properties(libfreej PROPERTIES OUTPUT_NAME freej
    VERSION "${FREEJ_LIBRARY_ABI}.0.0" SOVERSION "${FREEJ_LIBRARY_ABI}")
target_include_directories(libfreej PUBLIC "${PROJECT_BINARY_DIR}" include)
if(FREEJ_FREI0R_BUNDLED)
    target_include_directories(libfreej BEFORE PUBLIC "${FREEJ_FREI0R_INCLUDE}")
    target_include_directories(freej_editor BEFORE PRIVATE "${FREEJ_FREI0R_INCLUDE}")
endif()
target_include_directories(libfreej SYSTEM PUBLIC
    "$<TARGET_PROPERTY:freej_mozjs,INTERFACE_INCLUDE_DIRECTORIES>")
target_compile_definitions(libfreej PUBLIC
    "$<TARGET_PROPERTY:freej_mozjs,INTERFACE_COMPILE_DEFINITIONS>"
    PRIVATE HAVE_CONFIG_H _REENTRANT)
add_dependencies(libfreej freej_mozjs)
if(FREEJ_WITH_BLENDER)
    target_sources(libfreej PRIVATE blender_layer.cpp blender_layer_js.cpp)
    if(NOT FREEJ_STRICT_STATIC)
        target_link_libraries(libfreej PRIVATE freej_blender_backend)
        # libstdc++ marks some instantiated templates default-visible even with
        # hidden source visibility. Keep the private vendor archive out of our ABI.
        target_link_options(libfreej PRIVATE
            "LINKER:--exclude-libs,$<TARGET_FILE_NAME:freej_blender_playback>"
            "LINKER:--exclude-libs,$<TARGET_FILE_NAME:freej_blender_backend>")
    endif()
endif()
target_link_libraries(libfreej
    PUBLIC freej_dependencies
    PRIVATE freej_ccvt freej_sdl_gfx freej_movie_decoder freej_editor)
if(FREEJ_STRICT_STATIC)
    # The static profile resolves FFTW and libsamplerate from its archive group.
    target_sources(libfreej PRIVATE $<TARGET_OBJECTS:freej_btrack>)
    target_include_directories(libfreej PRIVATE "$<TARGET_PROPERTY:freej_btrack,INTERFACE_INCLUDE_DIRECTORIES>")
    target_compile_definitions(libfreej PRIVATE "$<TARGET_PROPERTY:freej_btrack,INTERFACE_COMPILE_DEFINITIONS>")
else()
    target_link_libraries(libfreej PRIVATE freej_btrack)
endif()
if(FREEJ_WITH_PDF)
    target_sources(libfreej PRIVATE pdf_layer.cpp pdf_layer_js.cpp)
    add_library(freej_pdf_backend OBJECT pdf_backend.cpp pdf_document.cpp pdf_page_controller.cpp)
    set_target_properties(freej_pdf_backend PROPERTIES
        POSITION_INDEPENDENT_CODE ON CXX_VISIBILITY_PRESET hidden
        VISIBILITY_INLINES_HIDDEN ON)
    target_include_directories(freej_pdf_backend PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
    target_link_libraries(freej_pdf_backend PRIVATE ${FREEJ_PDF_DEPENDENCY} Threads::Threads)
    target_link_libraries(libfreej PRIVATE freej_pdf_backend)
endif()
if(FREEJ_WITH_LUNASVG)
    add_library(freej_svg_document OBJECT EXCLUDE_FROM_ALL svg_document.cpp)
    set_target_properties(freej_svg_document PROPERTIES POSITION_INDEPENDENT_CODE ON)
    target_include_directories(freej_svg_document PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
    target_link_libraries(freej_svg_document PRIVATE lunasvg::lunasvg plutovg::plutovg)
    target_sources(libfreej PRIVATE lunasvg_layer.cpp lunasvg_layer_js.cpp)
    if(FREEJ_STRICT_STATIC)
        # The static profile supplies the renderer archives in its RESCAN group.
        target_sources(libfreej PRIVATE $<TARGET_OBJECTS:freej_svg_document>)
        foreach(renderer IN ITEMS lunasvg::lunasvg plutovg::plutovg)
            target_include_directories(libfreej PRIVATE "$<TARGET_PROPERTY:${renderer},INTERFACE_INCLUDE_DIRECTORIES>")
            target_compile_definitions(libfreej PRIVATE "$<TARGET_PROPERTY:${renderer},INTERFACE_COMPILE_DEFINITIONS>")
        endforeach()
    else()
        target_link_libraries(libfreej PRIVATE freej_svg_document lunasvg::lunasvg plutovg::plutovg)
    endif()
endif()

if(FREEJ_STRICT_STATIC)
    target_sources(libfreej PRIVATE static_loader.cpp)
else()
    target_link_libraries(libfreej PUBLIC freej_mozjs PRIVATE Threads::Threads "${CMAKE_DL_LIBS}" m)
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        target_link_options(libfreej PRIVATE "LINKER:-z,defs")
    endif()
endif()
if(FREEJ_WITH_GD)
    target_include_directories(libfreej PUBLIC "${GD_INCLUDE_DIR}")
    if(NOT FREEJ_STRICT_STATIC)
        target_link_libraries(libfreej PRIVATE "${GD_LIBRARY}")
    endif()
endif()
if(FREEJ_WITH_AALIB)
    target_include_directories(libfreej PUBLIC "${AALIB_INCLUDE_DIR}")
    if(NOT FREEJ_STRICT_STATIC)
        target_link_libraries(libfreej PRIVATE "${AALIB_LIBRARY}")
    endif()
endif()
if(FREEJ_WITH_OPENGL)
    find_package(OpenGL REQUIRED)
    if(NOT TARGET OpenGL::GLU)
        message(FATAL_ERROR "FREEJ_WITH_OPENGL requires GLU")
    endif()
    target_link_libraries(libfreej PRIVATE OpenGL::GL OpenGL::GLU)
endif()

add_executable(freej freej.cpp)
target_include_directories(freej PRIVATE "${PROJECT_SOURCE_DIR}/lib/sdl_gfx")
if(FREEJ_STRICT_STATIC)
    freej_link_static_profile(freej)
    target_link_options(freej PRIVATE "LINKER:-Map,${CMAKE_CURRENT_BINARY_DIR}/freej.map")
    install(FILES "${FREEJ_MOZJS_STATIC_ARCHIVE}" DESTINATION "${CMAKE_INSTALL_LIBDIR}/freej-sdk"
        RENAME "${FREEJ_MOZJS_STATIC_NAME}")
    install(FILES ${FREEJ_MOZJS_SUPPORT} DESTINATION "${CMAKE_INSTALL_LIBDIR}/freej-sdk")
    install(FILES ${FREEJ_STATIC_ARCHIVES} DESTINATION "${CMAKE_INSTALL_LIBDIR}/freej-sdk")
    if(FREEJ_WITH_BLENDER)
        install(TARGETS freej_blender_backend freej_blender_playback Ray
            ARCHIVE DESTINATION "${CMAKE_INSTALL_LIBDIR}/freej-sdk")
    endif()
else()
    install(FILES "$<TARGET_FILE:freej_mozjs>" DESTINATION "${CMAKE_INSTALL_LIBDIR}")
    set_target_properties(libfreej PROPERTIES INSTALL_RPATH "$ORIGIN")
    target_link_libraries(freej PRIVATE libfreej)
    if(APPLE)
        set(loader_dir "@loader_path")
    else()
        set(loader_dir "$ORIGIN")
    endif()
    file(RELATIVE_PATH relative_libdir "${CMAKE_INSTALL_FULL_BINDIR}" "${CMAKE_INSTALL_FULL_LIBDIR}")
    set_target_properties(freej PROPERTIES INSTALL_RPATH "${loader_dir}/${relative_libdir}")
endif()

if(FREEJ_WITH_PROFILING)
    target_compile_options(libfreej PRIVATE -pg)
    target_compile_options(freej PRIVATE -pg)
    target_link_options(libfreej PRIVATE -pg)
    target_link_options(freej PRIVATE -pg)
endif()

install(TARGETS freej libfreej
    RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}"
    LIBRARY DESTINATION "${CMAKE_INSTALL_LIBDIR}"
    ARCHIVE DESTINATION "${CMAKE_INSTALL_LIBDIR}")

file(GLOB engine_headers CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/include/*.h")
list(REMOVE_ITEM engine_headers "${CMAKE_CURRENT_SOURCE_DIR}/include/freej.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/include/freej_plugin.h")
if(FREEJ_FREI0R_BUNDLED)
    list(REMOVE_ITEM engine_headers "${CMAKE_CURRENT_SOURCE_DIR}/include/frei0r.h")
    install(FILES "${FREEJ_FREI0R_INCLUDE}/frei0r.h" DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}/freej")
    install(FILES "${FREEJ_FREI0R_INCLUDE}/frei0r/bundle.h" DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}/freej/frei0r")
    if(EXISTS "${FREEJ_FREI0R_BUNDLE}/provenance.json")
        install(FILES "${FREEJ_FREI0R_BUNDLE}/provenance.json" "${FREEJ_FREI0R_BUNDLE}/manifest.json"
            "${FREEJ_FREI0R_BUNDLE}/plugins.json" "${FREEJ_FREI0R_BUNDLE}/omissions.json"
            DESTINATION "${CMAKE_INSTALL_DOCDIR}/frei0r")
        install(DIRECTORY "${FREEJ_FREI0R_BUNDLE}/share/licenses/"
            DESTINATION "${CMAKE_INSTALL_DOCDIR}/frei0r/licenses")
    endif()
endif()
install(FILES ${engine_headers} "${PROJECT_BINARY_DIR}/config.h" DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}/freej")

# Mozilla's exported include tree contains links into its source and object
# directories. Install the file bytes at their public include paths.
file(GLOB_RECURSE mozjs_headers LIST_DIRECTORIES false RELATIVE "${FREEJ_MOZJS_INCLUDE}" "${FREEJ_MOZJS_INCLUDE}/*")
foreach(header IN LISTS mozjs_headers)
    file(REAL_PATH "${FREEJ_MOZJS_INCLUDE}/${header}" source_header)
    get_filename_component(header_dir "${header}" DIRECTORY)
    get_filename_component(header_name "${header}" NAME)
    install(FILES "${source_header}" DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}/freej/mozjs/${header_dir}" RENAME "${header_name}")
endforeach()

# Bundle the license texts alongside the same pin and patch used to produce
# the shared engine and static SDK. Mozilla's standalone build emits its
# additional build-specific license declarations in licenses.json.
set(mozjs_notices "${CMAKE_INSTALL_DOCDIR}/spidermonkey")
install(FILES "${FREEJ_MOZJS_LOCK}"
    "${PROJECT_SOURCE_DIR}/tests/mozjs-probe/native-stack-static.patch"
    DESTINATION "${mozjs_notices}")
if(FREEJ_MOZJS_STAGE)
    set(staged_notices "${FREEJ_MOZJS_STAGE}/share/licenses/mozjs")
    foreach(notice IN ITEMS LICENSE licenses.json sourcestamp.txt)
        if(NOT EXISTS "${staged_notices}/${notice}")
            message(FATAL_ERROR "Missing staged SpiderMonkey notice: ${notice}")
        endif()
    endforeach()
    install(DIRECTORY "${staged_notices}/" DESTINATION "${mozjs_notices}")
else()
    install(FILES "${FREEJ_MOZJS_SOURCE}/LICENSE" "${FREEJ_MOZJS_SOURCE}/sourcestamp.txt"
        "${FREEJ_MOZJS_OBJDIR}/licenses.json" DESTINATION "${mozjs_notices}")
    install(DIRECTORY "${FREEJ_MOZJS_SOURCE}/toolkit/content/licenses"
        DESTINATION "${mozjs_notices}")
    file(GLOB mozjs_notices_files RELATIVE "${FREEJ_MOZJS_SOURCE}"
        "${FREEJ_MOZJS_SOURCE}/third_party/rust/*/LICENSE*"
        "${FREEJ_MOZJS_SOURCE}/third_party/rust/*/COPYING*"
        "${FREEJ_MOZJS_SOURCE}/third_party/rust/*/NOTICE*"
        "${FREEJ_MOZJS_SOURCE}/js/src/*/LICENSE*"
        "${FREEJ_MOZJS_SOURCE}/js/src/zydis/*/LICENSE*"
        "${FREEJ_MOZJS_SOURCE}/mozglue/static/*/LICENSE*"
        "${FREEJ_MOZJS_SOURCE}/intl/icu*/LICENSE*")
    foreach(notice IN LISTS mozjs_notices_files)
        if(NOT IS_DIRECTORY "${FREEJ_MOZJS_SOURCE}/${notice}")
            get_filename_component(notice_dir "${notice}" DIRECTORY)
            install(FILES "${FREEJ_MOZJS_SOURCE}/${notice}"
                DESTINATION "${mozjs_notices}/${notice_dir}")
        endif()
    endforeach()
endif()
