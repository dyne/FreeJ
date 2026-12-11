option(FREEJ_WITH_PDF "Enable the native Poppler PDF renderer" OFF)
if(NOT FREEJ_WITH_PDF)
    return()
endif()

if(NOT CMAKE_SYSTEM_NAME MATCHES "^(Linux|Darwin|FreeBSD)$")
    message(FATAL_ERROR "FREEJ_WITH_PDF is supported only by native builds")
endif()
if(FREEJ_STRICT_STATIC)
    set(FREEJ_PDF_SDK "" CACHE PATH "Qualified optional musl PDF archive overlay")
    if(NOT FREEJ_PDF_SDK OR NOT FREEJ_MOZJS_STAGE)
        message(FATAL_ERROR
            "FREEJ_WITH_PDF requires a verified static Poppler archive closure; "
            "set FREEJ_PDF_SDK to tests/pdf-musl-sdk.py's qualified musl stage")
    endif()
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    execute_process(COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_LIST_DIR}/../tests/pdf-musl-sdk.py"
        verify "${FREEJ_PDF_SDK}" "${CMAKE_C_COMPILER}" "${CMAKE_CXX_COMPILER}" "${FREEJ_NATIVE_SDK}"
        OUTPUT_VARIABLE pdf_sdk ERROR_VARIABLE pdf_error RESULT_VARIABLE pdf_status)
    if(NOT pdf_status STREQUAL "0")
        message(FATAL_ERROR "PDF target archive qualification failed: ${pdf_error}")
    endif()
    string(JSON archive_count LENGTH "${pdf_sdk}" archives)
    math(EXPR archive_last "${archive_count} - 1")
    foreach(index RANGE 0 ${archive_last})
        string(JSON archive GET "${pdf_sdk}" archives ${index})
        list(APPEND FREEJ_PDF_ARCHIVES "${archive}")
    endforeach()
    string(JSON pdf_include GET "${pdf_sdk}" include)
    add_library(freej_pdf_dependencies INTERFACE)
    target_include_directories(freej_pdf_dependencies SYSTEM INTERFACE "${pdf_include}")
    # Executables receive these archives once, inside the musl RESCAN group.
    set(FREEJ_PDF_DEPENDENCY freej_pdf_dependencies)
    set(FREEJ_PDF_TEST_LIBRARIES "$<LINK_GROUP:RESCAN,${FREEJ_PDF_ARCHIVES}>")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
        "${FREEJ_PDF_SDK}/manifest.json" "${CMAKE_CURRENT_LIST_DIR}/../tests/pdf-musl.lock"
        "${CMAKE_CURRENT_LIST_DIR}/../tests/pdf-musl-sdk.py")
    install(DIRECTORY "${FREEJ_PDF_SDK}/share/doc/freej-pdf/"
        DESTINATION "${CMAKE_INSTALL_DOCDIR}/pdf")
    install(FILES "${FREEJ_PDF_SDK}/manifest.json" DESTINATION "${CMAKE_INSTALL_DOCDIR}/pdf")
    message(STATUS "FreeJ PDF backend: qualified musl Poppler 25.03.0 / Splash")
    return()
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
set(FREEJ_PDF_DEPENDENCY PkgConfig::POPPLER_CPP)
set(FREEJ_PDF_TEST_LIBRARIES ${FREEJ_PDF_DEPENDENCY})
