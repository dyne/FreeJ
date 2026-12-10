add_library(freej_btrack OBJECT BTrack.cpp OnsetDetectionFunction.cpp)
set_target_properties(freej_btrack PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_include_directories(freej_btrack PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
# USE_FFTW selects member types in the upstream headers.
target_compile_definitions(freej_btrack PUBLIC USE_FFTW)
target_link_libraries(freej_btrack PUBLIC PkgConfig::FFTW PRIVATE PkgConfig::SAMPLERATE)

install(FILES LICENSE.txt NOTICE DESTINATION "${CMAKE_INSTALL_DOCDIR}/btrack"
    COMPONENT btrack-notices)
