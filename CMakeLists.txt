cmake_minimum_required(VERSION 3.25)

option(USE_STATIC_MSVC_RUNTIME "Use static MSVC runtime (/MT)" OFF)

if(USE_STATIC_MSVC_RUNTIME AND NOT DEFINED CMAKE_MSVC_RUNTIME_LIBRARY)
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()

project(openpsf LANGUAGES C CXX VERSION 2.1.1)

option(BUILD_SHARED_LIBS "Is Dynamic" OFF)

set(PSFLIB_SHARED_OBJECT ON CACHE BOOL "" FORCE)
set(HE_SHARED_OBJECT ON CACHE BOOL "" FORCE)

if(NOT DEFINED CMAKE_POSITION_INDEPENDENT_CODE)
    set(CMAKE_POSITION_INDEPENDENT_CODE ON)
endif()

if(NOT DEFINED CMAKE_C_VISIBILITY_PRESET)
    set(CMAKE_C_VISIBILITY_PRESET hidden)
endif()
if(NOT DEFINED CMAKE_CXX_VISIBILITY_PRESET)
    set(CMAKE_CXX_VISIBILITY_PRESET hidden)
endif()
if(NOT DEFINED CMAKE_VISIBILITY_INLINES_HIDDEN)
    set(CMAKE_VISIBILITY_INLINES_HIDDEN ON)
endif()

add_subdirectory("psflib")
if(NOT PSFLIB_ZLIB_TARGET)
    message(FATAL_ERROR "psflib does not define PSFLIB_ZLIB_TARGET: update the psflib submodule")
endif()
add_subdirectory("highly_experimental")

add_library(openpsf)
add_library(openpsf::openpsf ALIAS openpsf)

target_sources(openpsf
    PRIVATE
        src/circular_buffer.cpp
        src/openpsf_c.cpp
        src/openpsf.cpp
        $<TARGET_OBJECTS:psflib>
        $<TARGET_OBJECTS:highly_experimental>
)

target_sources(openpsf
    PUBLIC
        FILE_SET HEADERS
        BASE_DIRS include
        FILES
            include/openpsf/openpsf.h
            include/openpsf/openpsf_c.h
)

target_include_directories(openpsf
    PRIVATE
        src
        $<TARGET_PROPERTY:psflib,INTERFACE_INCLUDE_DIRECTORIES>
        $<TARGET_PROPERTY:highly_experimental,INTERFACE_INCLUDE_DIRECTORIES>
)

if(TARGET psflib_zlib)
    target_sources(openpsf PRIVATE $<TARGET_OBJECTS:psflib_zlib>)
    set(OPENPSF_NEEDS_ZLIB OFF)
else()
    target_link_libraries(openpsf PRIVATE $<BUILD_INTERFACE:${PSFLIB_ZLIB_TARGET}>)
    if(BUILD_SHARED_LIBS)
        set(OPENPSF_NEEDS_ZLIB OFF)
    else()
        set(OPENPSF_NEEDS_ZLIB ON)
        target_link_libraries(openpsf INTERFACE $<INSTALL_INTERFACE:ZLIB::ZLIB>)
    endif()
endif()

if(BUILD_SHARED_LIBS)
    target_compile_definitions(openpsf
        PRIVATE
            OPENPSF_EXPORTS
        INTERFACE
            OPENPSF_IMPORTS
    )
endif()

if(WIN32)
    target_compile_definitions(openpsf
        PRIVATE
            WIN32
            _WINDOWS
            _USRDLL
            UNICODE
            _UNICODE
    )
endif()

if(MSVC)
    target_compile_options(openpsf
        PRIVATE
            /W3
    )
endif()

# Installation

include(GNUInstallDirs)
include(CMakePackageConfigHelpers)

install(TARGETS openpsf
    EXPORT openpsfTargets
    ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
    LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
    FILE_SET HEADERS DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}
)

install(EXPORT openpsfTargets
    FILE openpsfTargets.cmake
    NAMESPACE openpsf::
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/openpsf
)

write_basic_package_version_file(
    "${CMAKE_CURRENT_BINARY_DIR}/openpsfConfigVersion.cmake"
    VERSION ${PROJECT_VERSION}
    COMPATIBILITY SameMajorVersion
)

configure_package_config_file(
    "${CMAKE_CURRENT_SOURCE_DIR}/cmake/openpsfConfig.cmake.in"
    "${CMAKE_CURRENT_BINARY_DIR}/openpsfConfig.cmake"
    INSTALL_DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/openpsf
)

install(FILES
    "${CMAKE_CURRENT_BINARY_DIR}/openpsfConfig.cmake"
    "${CMAKE_CURRENT_BINARY_DIR}/openpsfConfigVersion.cmake"
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/openpsf
)
