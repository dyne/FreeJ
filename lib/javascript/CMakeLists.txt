include(CheckCXXSourceCompiles)
include(CheckCXXSymbolExists)
include(CheckStructHasMember)

check_cxx_symbol_exists(localtime_r "time.h" HAVE_LOCALTIME_R)
check_struct_has_member("struct tm" tm_gmtoff "time.h" HAVE_TM_ZONE_TM_GMTOFF LANGUAGE CXX)
check_cxx_source_compiles([=[
    #include <stdarg.h>
    int main() {
        va_list first, second;
        first = second;
        return 0;
    }
]=] FREEJ_VA_LIST_ASSIGNABLE)

# The bundled interpreter is built in its original non-JIT, non-NSPR mode.
file(CONFIGURE OUTPUT js-config.h CONTENT [=[
#ifndef js_config_h___
#define js_config_h___
#define JS_HAVE_STDINT_H 1
#endif
]=])

if(CMAKE_CROSSCOMPILING AND NOT CMAKE_CROSSCOMPILING_EMULATOR)
    message(FATAL_ERROR
        "Building bundled SpiderMonkey requires CMAKE_CROSSCOMPILING_EMULATOR "
        "to run its header generators when cross-compiling")
endif()

add_executable(freej-js-cpucfg jscpucfg.cpp)
add_executable(freej-js-keywords jskwgen.cpp)
add_executable(freej-js-opcodes jsoplengen.cpp)

set(cpu_header "${CMAKE_CURRENT_BINARY_DIR}/jsautocfg.h")
set(keyword_header "${CMAKE_CURRENT_BINARY_DIR}/jsautokw.h")
set(opcode_header "${CMAKE_CURRENT_BINARY_DIR}/jsautooplen.h")

add_custom_command(OUTPUT "${cpu_header}"
    COMMAND "${CMAKE_COMMAND}"
        "-DGENERATOR=$<TARGET_FILE:freej-js-cpucfg>"
        "-DEMULATOR=${CMAKE_CROSSCOMPILING_EMULATOR}"
        "-DOUTPUT=${cpu_header}"
        -P "${PROJECT_SOURCE_DIR}/cmake/GenerateHeader.cmake"
    DEPENDS freej-js-cpucfg "${PROJECT_SOURCE_DIR}/cmake/GenerateHeader.cmake"
    VERBATIM)
add_custom_command(OUTPUT "${keyword_header}"
    COMMAND freej-js-keywords "${keyword_header}"
    DEPENDS freej-js-keywords
    VERBATIM)
add_custom_command(OUTPUT "${opcode_header}"
    COMMAND freej-js-opcodes "${opcode_header}"
    DEPENDS freej-js-opcodes
    VERBATIM)

add_library(freej_mozjs STATIC
    jsapi.cpp jsarena.cpp jsarray.cpp jsatom.cpp jsbool.cpp jscntxt.cpp
    jsdate.cpp jsdbgapi.cpp jsdhash.cpp jsdtoa.cpp jsemit.cpp jsexn.cpp
    jsfun.cpp jsgc.cpp jshash.cpp jsinterp.cpp jsinvoke.cpp jsiter.cpp
    jslock.cpp jslog2.cpp jsmath.cpp jsnum.cpp jsobj.cpp json.cpp
    jsopcode.cpp jsparse.cpp jsprf.cpp jsregexp.cpp jsscan.cpp jsscope.cpp
    jsscript.cpp jsstr.cpp jsutil.cpp jsxdrapi.cpp jsxml.cpp prmjtime.cpp
    "${cpu_header}" "${keyword_header}" "${opcode_header}")
set_target_properties(freej_mozjs PROPERTIES
    POSITION_INDEPENDENT_CODE ON CXX_STANDARD 98 OUTPUT_NAME freej-mozjs)
target_include_directories(freej_mozjs SYSTEM PUBLIC
    "${CMAKE_CURRENT_BINARY_DIR}" "${CMAKE_CURRENT_SOURCE_DIR}")
target_compile_definitions(freej_mozjs
    PUBLIC XP_UNIX STATIC_JS_API
    PRIVATE HAVE_VA_COPY VA_COPY=va_copy
        $<$<BOOL:${HAVE_LOCALTIME_R}>:HAVE_LOCALTIME_R>
        $<$<BOOL:${HAVE_TM_ZONE_TM_GMTOFF}>:HAVE_TM_ZONE_TM_GMTOFF>
        $<$<NOT:$<BOOL:${FREEJ_VA_LIST_ASSIGNABLE}>>:HAVE_VA_LIST_AS_ARRAY>)
target_compile_options(freej_mozjs PRIVATE
    $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-fno-strict-aliasing>)
