cmake_minimum_required(VERSION 3.25)

option(USE_STATIC_MSVC_RUNTIME "Use static MSVC runtime (/MT)" OFF)

if(USE_STATIC_MSVC_RUNTIME AND NOT DEFINED CMAKE_MSVC_RUNTIME_LIBRARY)
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()

project(openpsf LANGUAGES C CXX VERSION 2.2.0)

option(BUILD_SHARED_LIBS "Is Dynamic" OFF)
option(OPENPSF_EMBED_OPENBIOS "Embed OpenBIOS, a free PS1 BIOS (PSF1 only), see ./openbios-he" ON)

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

option(OPENPSF_SHARED_OBJECT "Use Shared Object" OFF)

if(OPENPSF_SHARED_OBJECT)
    add_library(openpsf OBJECT)
else()
    add_library(openpsf)
endif()

add_library(openpsf::openpsf ALIAS openpsf)

target_sources(openpsf
    PRIVATE
        src/circular_buffer.cpp
        src/openpsf_c.cpp
        src/openpsf.cpp
        src/akao/akao_container.cpp
        src/akao/akao_driver.cpp
        src/akao/ff7/ff7_driver.cpp
        src/akao/ff7/ff7_tables.cpp
        src/akao/ff8/ff8_driver.cpp
        src/akao/ff8/ff8_tables.cpp
        src/akao/libspu.cpp
        src/akao/libspu_tables.cpp
        src/akao/openakao.cpp
        src/akao/spu_bus.cpp
)

# An object library cannot hold other objects: they go to its targets
set(_openpsf_objects $<TARGET_OBJECTS:psflib> $<TARGET_OBJECTS:highly_experimental>)
if(TARGET psflib_zlib)
    list(APPEND _openpsf_objects $<TARGET_OBJECTS:psflib_zlib>)
endif()
if(OPENPSF_SHARED_OBJECT)
    target_sources(openpsf INTERFACE ${_openpsf_objects})
else()
    target_sources(openpsf PRIVATE ${_openpsf_objects})
endif()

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
        src/akao
        $<TARGET_PROPERTY:psflib,INTERFACE_INCLUDE_DIRECTORIES>
        $<TARGET_PROPERTY:highly_experimental,INTERFACE_INCLUDE_DIRECTORIES>
)

if(TARGET psflib_zlib)
    set(OPENPSF_NEEDS_ZLIB OFF)
elseif(OPENPSF_SHARED_OBJECT)
    # The targets of the objects link zlib
    target_link_libraries(openpsf PRIVATE ${PSFLIB_ZLIB_TARGET} INTERFACE $<LINK_ONLY:${PSFLIB_ZLIB_TARGET}>)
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

# Embedded PS1 Open BIOS
if(OPENPSF_EMBED_OPENBIOS)
    set(_openbios_in "${CMAKE_CURRENT_SOURCE_DIR}/openbios-he/openbios-he.bin.zlib")
    set(_openbios_out "${CMAKE_CURRENT_BINARY_DIR}/generated/openbios_data.inc")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_openbios_in}")
    file(READ "${_openbios_in}" _openbios_hex HEX)
    # 32 bytes per line, then each byte as 0xNN,
    string(REPEAT "[0-9a-f]" 64 _openbios_line)
    string(REGEX REPLACE "(${_openbios_line})" "\\1\n" _openbios_hex "${_openbios_hex}")
    string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1," _openbios_hex "${_openbios_hex}")
    file(CONFIGURE OUTPUT "${_openbios_out}"
        CONTENT "// Generated from openbios-he/openbios-he.bin.zlib, do not edit\nstatic const unsigned char openbios_zlib[] = {\n${_openbios_hex}\n};\n"
        @ONLY
    )
    target_compile_definitions(openpsf PRIVATE OPENPSF_EMBED_OPENBIOS)
    target_include_directories(openpsf PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/generated")
endif()

if(TARGET psflib_zlib)
    target_include_directories(openpsf SYSTEM PRIVATE $<TARGET_PROPERTY:psflib_zlib,INTERFACE_INCLUDE_DIRECTORIES>)
    target_compile_definitions(openpsf PRIVATE $<TARGET_PROPERTY:psflib_zlib,INTERFACE_COMPILE_DEFINITIONS>)
endif()

# Objects in another library: nothing exported or imported
if(BUILD_SHARED_LIBS AND NOT OPENPSF_SHARED_OBJECT)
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
else()
    # The AKAO code computes as the game: signed integers wrap around on overflow
    file(GLOB_RECURSE _openpsf_akao_sources CONFIGURE_DEPENDS src/akao/*.cpp)
    set_source_files_properties(${_openpsf_akao_sources} PROPERTIES COMPILE_OPTIONS -fwrapv)
endif()

# Installation

if(NOT OPENPSF_SHARED_OBJECT)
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

    install(FILES LICENSE DESTINATION ${CMAKE_INSTALL_DOCDIR})
    if(OPENPSF_EMBED_OPENBIOS)
        install(FILES openbios-he/LICENSE-OpenBIOS DESTINATION ${CMAKE_INSTALL_DOCDIR})
    endif()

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
endif()
