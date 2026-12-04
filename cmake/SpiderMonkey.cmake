set(FREEJ_MOZJS_LOCK "${PROJECT_SOURCE_DIR}/tests/mozjs-probe/engine.lock")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${FREEJ_MOZJS_LOCK}")
file(STRINGS "${FREEJ_MOZJS_LOCK}" engine_pin REGEX "^[0-9a-f]+ https://ftp\\.mozilla\\.org/.*/source/firefox-")
if(NOT engine_pin MATCHES "/firefox-(([0-9]+)\\.[0-9]+\\.[0-9]+)\\.source\\.tar\\.xz$")
    message(FATAL_ERROR "Cannot read the SpiderMonkey release from ${FREEJ_MOZJS_LOCK}")
endif()
set(FREEJ_MOZJS_VERSION "${CMAKE_MATCH_1}")
set(FREEJ_MOZJS_LIBRARY "mozjs-${CMAKE_MATCH_2}")
file(STRINGS "${FREEJ_MOZJS_LOCK}" engine_stamp REGEX "^# Release archive sourcestamp: [a-f0-9]+")
if(NOT engine_stamp MATCHES "^# Release archive sourcestamp: ([a-f0-9]+)")
    message(FATAL_ERROR "Cannot read the SpiderMonkey source revision from ${FREEJ_MOZJS_LOCK}")
endif()
set(engine_stamp "${CMAKE_MATCH_1}")

set(FREEJ_MOZJS_OBJDIR "$ENV{FREEJ_MOZJS_OBJDIR}" CACHE PATH "Pinned SpiderMonkey standalone object directory")
set(FREEJ_MOZJS_INCLUDE "${FREEJ_MOZJS_OBJDIR}/dist/include")
if(NOT FREEJ_MOZJS_OBJDIR OR NOT EXISTS "${FREEJ_MOZJS_OBJDIR}/config.status.json"
        OR NOT EXISTS "${FREEJ_MOZJS_INCLUDE}/js/friend/MicroTask.h")
    message(FATAL_ERROR "Set FREEJ_MOZJS_OBJDIR to the object directory from tests/mozjs-linux-sdk.sh")
endif()
file(READ "${FREEJ_MOZJS_OBJDIR}/config.status.json" mozjs_config)
string(JSON mozjs_version GET "${mozjs_config}" substs MOZILLA_VERSION)
string(JSON mozjs_standalone GET "${mozjs_config}" substs JS_STANDALONE)
string(JSON FREEJ_MOZJS_SOURCE GET "${mozjs_config}" topsrcdir)
file(READ "${FREEJ_MOZJS_SOURCE}/sourcestamp.txt" mozjs_source_stamp)
if(NOT mozjs_version STREQUAL FREEJ_MOZJS_VERSION OR NOT mozjs_standalone
        OR NOT mozjs_source_stamp MATCHES "/rev/${engine_stamp}[ \t\r\n]*$")
    message(FATAL_ERROR "Expected the Firefox ${FREEJ_MOZJS_VERSION} standalone SpiderMonkey build from the engine lock")
endif()

set(FREEJ_MOZJS_STATIC_NAME "lib${FREEJ_MOZJS_LIBRARY}-static.a")

if(FREEJ_STRICT_STATIC)
    set(engine_archive "${FREEJ_MOZJS_OBJDIR}/js/src/build/libjs_static.a")
    string(JSON mozjs_rust_target GET "${mozjs_config}" substs RUST_TARGET)
    set(FREEJ_MOZJS_SUPPORT
        "${FREEJ_MOZJS_OBJDIR}/${mozjs_rust_target}/release/libjsrust.a"
        "${FREEJ_MOZJS_OBJDIR}/build/pure_virtual/libpure_virtual.a")
    foreach(archive IN ITEMS "${engine_archive}" ${FREEJ_MOZJS_SUPPORT})
        if(NOT EXISTS "${archive}")
            message(FATAL_ERROR "Missing pinned SpiderMonkey static archive: ${archive}")
        endif()
    endforeach()
    # mozglue's environment interposers forward through dlsym(RTLD_NEXT).
    # In a fully static executable the host libc must provide these functions.
    set(FREEJ_MOZJS_STATIC_ARCHIVE "${PROJECT_BINARY_DIR}/lib${FREEJ_MOZJS_LIBRARY}-freej.a")
    add_custom_command(OUTPUT "${FREEJ_MOZJS_STATIC_ARCHIVE}"
        COMMAND "${CMAKE_OBJCOPY}" --weaken-symbol=abort
            --localize-symbol=getenv --localize-symbol=secure_getenv --localize-symbol=__secure_getenv
            --localize-symbol=putenv --localize-symbol=setenv --localize-symbol=unsetenv --localize-symbol=clearenv
            "${engine_archive}" "${FREEJ_MOZJS_STATIC_ARCHIVE}"
        DEPENDS "${engine_archive}" "${CMAKE_CURRENT_LIST_FILE}" VERBATIM)
    add_custom_target(freej_mozjs_archive DEPENDS "${FREEJ_MOZJS_STATIC_ARCHIVE}")
    add_library(freej_mozjs STATIC IMPORTED GLOBAL)
    set_target_properties(freej_mozjs PROPERTIES IMPORTED_LOCATION "${FREEJ_MOZJS_STATIC_ARCHIVE}")
    add_dependencies(freej_mozjs freej_mozjs_archive)
else()
    set(mozjs_shared "${FREEJ_MOZJS_OBJDIR}/dist/bin/lib${FREEJ_MOZJS_LIBRARY}.so")
    if(NOT EXISTS "${mozjs_shared}")
        message(FATAL_ERROR "Missing pinned SpiderMonkey shared library: ${mozjs_shared}")
    endif()
    add_library(freej_mozjs SHARED IMPORTED GLOBAL)
    set_target_properties(freej_mozjs PROPERTIES IMPORTED_LOCATION "${mozjs_shared}")
endif()
target_include_directories(freej_mozjs SYSTEM INTERFACE "${FREEJ_MOZJS_INCLUDE}")
target_compile_definitions(freej_mozjs INTERFACE XP_UNIX)
