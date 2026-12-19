cmake_minimum_required(VERSION 3.25)

option(USE_STATIC_MSVC_RUNTIME "Use static MSVC runtime (/MT)" OFF)

if(USE_STATIC_MSVC_RUNTIME AND NOT DEFINED CMAKE_MSVC_RUNTIME_LIBRARY)
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()

project(psflib LANGUAGES C)

option(PSFLIB_SHARED_OBJECT "Use Shared Object" OFF)
option(PSFLIB_EXTERNAL_ZLIB "Use the zlib found by find_package (OFF: download zlib and build it into psflib)" ON)

if(PSFLIB_EXTERNAL_ZLIB)
    find_package(ZLIB REQUIRED GLOBAL)
    set(_psflib_zlib_target ZLIB::ZLIB)
else()
    include(FetchContent)

    FetchContent_Declare(
        zlib
        GIT_REPOSITORY https://github.com/madler/zlib
        GIT_TAG        v1.3.2
        SOURCE_SUBDIR  do-not-add-zlib-project
    )
    FetchContent_MakeAvailable(zlib)

    # psflib only calls crc32() and uncompress()
    add_library(psflib_zlib OBJECT
        "${zlib_SOURCE_DIR}/adler32.c"
        "${zlib_SOURCE_DIR}/crc32.c"
        "${zlib_SOURCE_DIR}/inffast.c"
        "${zlib_SOURCE_DIR}/inflate.c"
        "${zlib_SOURCE_DIR}/inftrees.c"
        "${zlib_SOURCE_DIR}/uncompr.c"
        "${zlib_SOURCE_DIR}/zutil.c"
    )
    target_include_directories(psflib_zlib SYSTEM BEFORE PUBLIC "${zlib_SOURCE_DIR}")
    target_compile_definitions(psflib_zlib PUBLIC Z_PREFIX)
    if(MSVC)
        target_compile_definitions(psflib_zlib PRIVATE _CRT_SECURE_NO_DEPRECATE _CRT_NONSTDC_NO_DEPRECATE)
    endif()
    set(_psflib_zlib_target psflib_zlib)
endif()

set(PSFLIB_ZLIB_TARGET ${_psflib_zlib_target} CACHE INTERNAL "zlib target used by psflib")

if(PSFLIB_SHARED_OBJECT)
    add_library(psflib OBJECT)
else()
    add_library(psflib)
endif()

target_sources(psflib
    PRIVATE
        src/psf2fs.c
        src/psflib.c
)

target_link_libraries(psflib PRIVATE ${PSFLIB_ZLIB_TARGET})

target_include_directories(psflib
    PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}/include"
)

target_compile_definitions(psflib
    PRIVATE
        NDEBUG
        _LIB
)

if(WIN32)
    target_compile_definitions(psflib
        PRIVATE
            _WIN32_WINNT=0x501
            WIN32
            UNICODE
            _UNICODE
    )
endif()

if(MSVC)
    target_compile_options(psflib
        PRIVATE
            /W3
    )
endif()

