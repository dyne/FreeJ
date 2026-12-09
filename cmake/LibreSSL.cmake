include(CheckCXXSourceCompiles)
include(CMakePushCheckState)

if(FREEJ_STRICT_STATIC)
    # Probe the same target archive the static SDK will ship.
    set(crypto_archive "${FREEJ_NATIVE_SDK}/lib/libcrypto.a")
    if(EXISTS "${crypto_archive}" AND EXISTS "${FREEJ_NATIVE_SDK}/include/openssl/opensslv.h")
        set(crypto_candidate "${crypto_archive}")
    endif()
else()
    pkg_check_modules(FREEJ_LIBCRYPTO QUIET IMPORTED_TARGET libcrypto)
    if(TARGET PkgConfig::FREEJ_LIBCRYPTO)
        set(crypto_candidate PkgConfig::FREEJ_LIBCRYPTO)
    endif()
endif()

function(freej_probe_libressl)
    cmake_push_check_state(RESET)
    set(CMAKE_TRY_COMPILE_TARGET_TYPE EXECUTABLE)
    set(CMAKE_REQUIRED_LIBRARIES "${crypto_candidate}")
    if(FREEJ_STRICT_STATIC)
        set(CMAKE_REQUIRED_INCLUDES "${FREEJ_NATIVE_SDK}/include")
        set(CMAKE_REQUIRED_LINK_OPTIONS -static)
    endif()
    check_cxx_source_compiles([=[
        #include <openssl/opensslv.h>
        #include <openssl/sha.h>
        #ifndef LIBRESSL_VERSION_NUMBER
        #error LibreSSL is required
        #endif
        int main() {
            SHA256_CTX ctx;
            unsigned char digest[SHA256_DIGEST_LENGTH];
            return !(SHA256_Init(&ctx) && SHA256_Update(&ctx, "freej", 5) && SHA256_Final(digest, &ctx));
        }
    ]=] FREEJ_HAVE_LIBRESSL)
    cmake_pop_check_state()
endfunction()

unset(FREEJ_HAVE_LIBRESSL CACHE)
if(crypto_candidate)
    freej_probe_libressl()
endif()

if(FREEJ_HAVE_LIBRESSL)
    if(FREEJ_STRICT_STATIC)
        set(FREEJ_LIBRESSL_ARCHIVE "${crypto_archive}")
    else()
        list(APPEND freej_packages FREEJ_LIBCRYPTO)
    endif()
    message(STATUS "FreeJ SHA-256: LibreSSL")
else()
    message(STATUS "FreeJ SHA-256: FFmpeg")
endif()
