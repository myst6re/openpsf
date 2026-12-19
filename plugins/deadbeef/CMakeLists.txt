cmake_minimum_required(VERSION 3.16)
project(ddb_openpsf C CXX)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)

# See plugins/vlc: zlib only for a static openpsf built with an external zlib
if(WIN32)
    set(ZLIB_USE_STATIC_LIBS ON)
endif()

find_package(openpsf REQUIRED)

# deadbeef/deadbeef.h, installed with DeaDBeeF (-DDEADBEEF_INCLUDE_DIR=... to give its folder)
find_path(DEADBEEF_INCLUDE_DIR deadbeef/deadbeef.h)
if(NOT DEADBEEF_INCLUDE_DIR)
    message(FATAL_ERROR "deadbeef/deadbeef.h not found. Give its folder with -DDEADBEEF_INCLUDE_DIR=...")
endif()

# The plugin: ddb_openpsf.so (.dll, .dylib), entry point ddb_openpsf_load
add_library(ddb_openpsf MODULE src/ddb_openpsf.c)
set_target_properties(ddb_openpsf PROPERTIES
    PREFIX ""
    C_VISIBILITY_PRESET hidden
    # openpsf is C++
    LINKER_LANGUAGE CXX
)
if(APPLE)
    set_target_properties(ddb_openpsf PROPERTIES SUFFIX ".dylib")
endif()
target_include_directories(ddb_openpsf PRIVATE "${DEADBEEF_INCLUDE_DIR}")
target_link_libraries(ddb_openpsf PRIVATE openpsf::openpsf)

# Only the entry point is exported
if(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(ddb_openpsf PRIVATE -Wall -Wextra)
    target_compile_definitions(ddb_openpsf PRIVATE "DDB_EXPORT=__attribute__((visibility(\"default\")))")
elseif(MSVC)
    target_compile_definitions(ddb_openpsf PRIVATE "DDB_EXPORT=__declspec(dllexport)")
endif()

if(MINGW)
    target_link_options(ddb_openpsf PRIVATE -static -static-libgcc -static-libstdc++)
endif()

install(TARGETS ddb_openpsf LIBRARY DESTINATION lib/deadbeef)

# The widget choosing the tracks (GTK 3 interface, deadbeef/gtkui_api.h), when GTK 3 is found:
# with pkg-config, else in GTK3_ROOT (headers in include/, libraries in GTK3_LIB_DIR)
option(OPENPSF_DEADBEEF_WIDGET "Build the tracks widget (GTK 3)" ON)
set(GTK3_ROOT "" CACHE PATH "Folder of GTK 3 (include/gtk-3.0...), when pkg-config does not find it")
set(GTK3_LIB_DIR "" CACHE PATH
    "Folder of the GTK 3 libraries (default GTK3_ROOT/lib), or of their DLLs (those of DeaDBeeF)")
find_package(PkgConfig QUIET)
if(OPENPSF_DEADBEEF_WIDGET AND PkgConfig_FOUND AND NOT GTK3_ROOT)
    pkg_check_modules(GTK3 QUIET IMPORTED_TARGET gtk+-3.0>=3.12)
endif()
if(OPENPSF_DEADBEEF_WIDGET AND NOT TARGET PkgConfig::GTK3 AND GTK3_ROOT)
    if(NOT GTK3_LIB_DIR)
        set(GTK3_LIB_DIR "${GTK3_ROOT}/lib")
    endif()
    # glibconfig.h depends on the platform: next to the libraries
    find_path(GTK3_GLIBCONFIG_DIR glibconfig.h
        PATHS "${GTK3_LIB_DIR}" "${GTK3_ROOT}/lib"
        PATH_SUFFIXES glib-2.0/include
        NO_DEFAULT_PATH
    )
    set(gtk3_libraries "")
    foreach(lib gtk-3 gdk-3 gobject-2.0 glib-2.0)
        # Import libraries (libgtk-3.dll.a, gtk-3.lib, libgtk-3.so), or the DLLs (MinGW links them)
        find_library(GTK3_LIB_${lib}
            NAMES ${lib} lib${lib} lib${lib}-0.dll
            PATHS "${GTK3_LIB_DIR}" "${GTK3_ROOT}/lib" "${GTK3_ROOT}/bin"
            NO_DEFAULT_PATH
        )
        list(APPEND gtk3_libraries "${GTK3_LIB_${lib}}")
    endforeach()
    if(EXISTS "${GTK3_ROOT}/include/gtk-3.0/gtk/gtk.h" AND GTK3_GLIBCONFIG_DIR
       AND GTK3_LIB_gtk-3 AND GTK3_LIB_gdk-3 AND GTK3_LIB_gobject-2.0 AND GTK3_LIB_glib-2.0)
        add_library(PkgConfig::GTK3 INTERFACE IMPORTED)
        set_target_properties(PkgConfig::GTK3 PROPERTIES
            INTERFACE_INCLUDE_DIRECTORIES "${GTK3_ROOT}/include/gtk-3.0;${GTK3_ROOT}/include/glib-2.0;${GTK3_GLIBCONFIG_DIR};${GTK3_ROOT}/include/pango-1.0;${GTK3_ROOT}/include/harfbuzz;${GTK3_ROOT}/include/cairo;${GTK3_ROOT}/include/gdk-pixbuf-2.0;${GTK3_ROOT}/include/atk-1.0;${GTK3_ROOT}/include"
            INTERFACE_LINK_LIBRARIES "${gtk3_libraries}"
        )
        message(STATUS "GTK 3 found in ${GTK3_ROOT}")
    else()
        message(STATUS "GTK 3 not complete in ${GTK3_ROOT}: needs include/gtk-3.0, glibconfig.h "
                       "and the libraries gtk-3, gdk-3, gobject-2.0, glib-2.0")
    endif()
endif()
if(TARGET PkgConfig::GTK3 AND EXISTS "${DEADBEEF_INCLUDE_DIR}/deadbeef/gtkui_api.h")
    add_library(ddb_openpsf_gtk3 MODULE src/ddb_openpsf_gtk3.c)
    set_target_properties(ddb_openpsf_gtk3 PROPERTIES
        PREFIX ""
        C_VISIBILITY_PRESET hidden
    )
    if(APPLE)
        set_target_properties(ddb_openpsf_gtk3 PROPERTIES SUFFIX ".dylib")
    endif()
    target_include_directories(ddb_openpsf_gtk3 PRIVATE "${DEADBEEF_INCLUDE_DIR}")
    target_link_libraries(ddb_openpsf_gtk3 PRIVATE PkgConfig::GTK3)
    if(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
        target_compile_options(ddb_openpsf_gtk3 PRIVATE -Wall -Wextra)
        target_compile_definitions(ddb_openpsf_gtk3 PRIVATE
            "DDB_EXPORT=__attribute__((visibility(\"default\")))")
    elseif(MSVC)
        target_compile_definitions(ddb_openpsf_gtk3 PRIVATE "DDB_EXPORT=__declspec(dllexport)")
    endif()
    install(TARGETS ddb_openpsf_gtk3 LIBRARY DESTINATION lib/deadbeef)
    # gtkui frees the widget with its free(): the C runtime of DeaDBeeF (UCRT for its 1.10 builds)
    if(MINGW)
        include(CheckCSourceCompiles)
        check_c_source_compiles("#include <stdlib.h>
#ifndef _UCRT
#error msvcrt
#endif
int main(void) { return 0; }" OPENPSF_MINGW_UCRT)
        if(NOT OPENPSF_MINGW_UCRT)
            message(WARNING "This MinGW uses msvcrt, DeaDBeeF the UCRT: DeaDBeeF would crash when "
                            "the widget is removed. Use a UCRT MinGW (MSYS2 UCRT64...).")
        endif()
    endif()
elseif(OPENPSF_DEADBEEF_WIDGET)
    message(STATUS "GTK 3 or deadbeef/gtkui_api.h not found: no tracks widget")
endif()
