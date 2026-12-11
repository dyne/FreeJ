option(FREEJ_WITH_PDF "Enable the native Poppler PDF renderer" OFF)
if(NOT FREEJ_WITH_PDF)
    return()
endif()

if(NOT CMAKE_SYSTEM_NAME MATCHES "^(Linux|Darwin|FreeBSD)$")
    message(FATAL_ERROR "FREEJ_WITH_PDF is supported only by native builds")
endif()
if(FREEJ_STRICT_STATIC)
    message(FATAL_ERROR
        "FREEJ_WITH_PDF requires a verified static Poppler archive closure; "
        "use the compatibility profile until the target SDK is qualified")
endif()

# Only the public C++ wrapper is a dependency of the internal backend.
# No Poppler include paths or types belong to the installed FreeJ API.
find_package(PkgConfig REQUIRED)
pkg_check_modules(POPPLER_CPP QUIET IMPORTED_TARGET poppler-cpp)
if(NOT POPPLER_CPP_FOUND)
    message(FATAL_ERROR
        "FREEJ_WITH_PDF=ON requires poppler-cpp: install libpoppler-cpp-dev "
        "or the equivalent development package for the target toolchain")
endif()
message(STATUS "FreeJ PDF backend: poppler-cpp ${POPPLER_CPP_VERSION}")
