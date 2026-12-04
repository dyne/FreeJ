set(FREEJ_MOZJS_OBJDIR "$ENV{FREEJ_MOZJS_OBJDIR}" CACHE PATH "Configured Firefox 161.0.1 standalone JS build")
set(FREEJ_MOZJS_INCLUDE "${FREEJ_MOZJS_OBJDIR}/dist/include")
if(NOT EXISTS "${FREEJ_MOZJS_INCLUDE}/js/friend/MicroTask.h")
    message(FATAL_ERROR "Set FREEJ_MOZJS_OBJDIR to the pinned SpiderMonkey object directory (doc/spidermonkey-port.md)")
endif()

if(FREEJ_STRICT_STATIC)
    set(FREEJ_MOZJS_PACKAGED_ARCHIVE "" CACHE FILEPATH "Optional pinned static archive from the standalone probe")
    set(engine_archive "${FREEJ_MOZJS_OBJDIR}/js/src/build/libjs_static.a")
    if(FREEJ_MOZJS_PACKAGED_ARCHIVE)
        set(engine_archive "${FREEJ_MOZJS_PACKAGED_ARCHIVE}")
    endif()
    # mozglue's environment interposers forward through dlsym(RTLD_NEXT).
    # In a fully static executable the host libc must provide these functions.
    set(FREEJ_MOZJS_STATIC_ARCHIVE "${PROJECT_BINARY_DIR}/libmozjs-161-freej.a")
    add_custom_command(OUTPUT "${FREEJ_MOZJS_STATIC_ARCHIVE}"
        COMMAND "${CMAKE_OBJCOPY}" --weaken-symbol=abort
            --localize-symbol=getenv --localize-symbol=secure_getenv --localize-symbol=__secure_getenv
            --localize-symbol=putenv --localize-symbol=setenv --localize-symbol=unsetenv --localize-symbol=clearenv
            "${engine_archive}" "${FREEJ_MOZJS_STATIC_ARCHIVE}"
        DEPENDS "${engine_archive}" "${CMAKE_CURRENT_LIST_FILE}" VERBATIM)
    add_custom_target(freej_mozjs_archive DEPENDS "${FREEJ_MOZJS_STATIC_ARCHIVE}")
    set(FREEJ_MOZJS_SUPPORT
        "${FREEJ_MOZJS_OBJDIR}/x86_64-unknown-linux-gnu/release/libjsrust.a"
        "${FREEJ_MOZJS_OBJDIR}/build/pure_virtual/libpure_virtual.a")
    add_library(freej_mozjs STATIC IMPORTED GLOBAL)
    set_target_properties(freej_mozjs PROPERTIES IMPORTED_LOCATION "${FREEJ_MOZJS_STATIC_ARCHIVE}")
    add_dependencies(freej_mozjs freej_mozjs_archive)
else()
    add_library(freej_mozjs SHARED IMPORTED GLOBAL)
    set_target_properties(freej_mozjs PROPERTIES IMPORTED_LOCATION "${FREEJ_MOZJS_OBJDIR}/dist/bin/libmozjs-161.so")
endif()
target_include_directories(freej_mozjs SYSTEM INTERFACE "${FREEJ_MOZJS_INCLUDE}")
target_compile_definitions(freej_mozjs INTERFACE XP_UNIX)
