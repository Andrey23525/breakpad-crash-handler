# FindBreakpad.cmake
#
# Finds a prebuilt Google Breakpad client library. Search order:
#   1. BREAKPAD_ROOT
#   2. LIBRARIES_DIR/breakpad (or $ENV{LIBRARIES_DIR}/breakpad)
#   3. system libraries, Linux only
#
# The LIBRARIES_DIR layout is the usual developer/MSVC one:
#   breakpad/include/...        (headers, either directly or below include/breakpad)
#   breakpad/lib/libbreakpad_client.a / breakpad_client.lib
#   breakpad/bin/breakpad_client.dll (Windows, optional)
#
# Defines the imported target Breakpad::Client and the variables
# BREAKPAD_INCLUDE_DIR, BREAKPAD_CLIENT_LIBRARY and, on Windows,
# BREAKPAD_RUNTIME_LIBRARY. When nothing is found, Breakpad.cmake fails with an
# error explaining how to provide a prebuilt library.

if(TARGET Breakpad::Client)
    set(Breakpad_FOUND TRUE)
    return()
endif()

include(FindPackageHandleStandardArgs)

if(NOT LIBRARIES_DIR AND DEFINED ENV{LIBRARIES_DIR})
    set(LIBRARIES_DIR "$ENV{LIBRARIES_DIR}")
endif()
if(NOT BREAKPAD_ROOT AND DEFINED ENV{BREAKPAD_ROOT})
    set(BREAKPAD_ROOT "$ENV{BREAKPAD_ROOT}")
endif()

set(_breakpad_roots)
if(BREAKPAD_ROOT)
    list(APPEND _breakpad_roots "${BREAKPAD_ROOT}")
endif()
if(LIBRARIES_DIR)
    list(APPEND _breakpad_roots "${LIBRARIES_DIR}/breakpad")
endif()

set(_breakpad_include "")
set(_breakpad_client_library "")
set(_breakpad_runtime_library "")
set(_breakpad_origin "")

# Step 1 and 2: explicit BREAKPAD_ROOT, then the repository LIBRARIES_DIR
# convention. The two layouts are the same: include/, lib/, bin/.
foreach(_root IN LISTS _breakpad_roots)
    if(NOT EXISTS "${_root}")
        continue()
    endif()

    unset(_candidate_include)
    unset(_candidate_client)
    unset(_candidate_runtime)

    find_path(_candidate_include
        NAMES client/linux/handler/exception_handler.h
              client/windows/handler/exception_handler.h
        PATHS "${_root}"
        PATH_SUFFIXES include include/breakpad src
        NO_DEFAULT_PATH
        NO_CACHE
    )
    find_library(_candidate_client
        NAMES breakpad_client
        PATHS "${_root}/lib" "${_root}/lib64" "${_root}/bin" "${_root}"
        NO_DEFAULT_PATH
        NO_CACHE
    )
    if(WIN32)
        find_file(_candidate_runtime
            NAMES breakpad_client.dll
            PATHS "${_root}/bin" "${_root}/lib"
            NO_DEFAULT_PATH
            NO_CACHE
        )
    endif()

    if(_candidate_include AND _candidate_client)
        set(_breakpad_include "${_candidate_include}")
        set(_breakpad_client_library "${_candidate_client}")
        set(_breakpad_runtime_library "${_candidate_runtime}")
        set(_breakpad_origin "${_root}")
        break()
    endif()
endforeach()

# Step 3: system libraries, but never on Windows. pkg-config is a hint; the
# regular CMake search also covers distributions without a .pc file.
if((NOT _breakpad_include OR NOT _breakpad_client_library)
        AND CMAKE_SYSTEM_NAME STREQUAL "Linux")
    unset(_breakpad_include)
    unset(_breakpad_client_library)

    set(_breakpad_include_hints)
    set(_breakpad_library_hints)
    find_package(PkgConfig QUIET)
    if(PkgConfig_FOUND)
        pkg_check_modules(BREAKPAD_PC QUIET breakpad-client)
        if(BREAKPAD_PC_FOUND)
            list(APPEND _breakpad_include_hints ${BREAKPAD_PC_INCLUDE_DIRS})
            list(APPEND _breakpad_library_hints ${BREAKPAD_PC_LIBRARY_DIRS})
        endif()
    endif()

    find_path(_breakpad_include
        NAMES client/linux/handler/exception_handler.h
        HINTS ${_breakpad_include_hints}
        PATH_SUFFIXES breakpad
        NO_CACHE
    )
    find_library(_breakpad_client_library
        NAMES breakpad_client
        HINTS ${_breakpad_library_hints}
        NO_CACHE
    )
    if(_breakpad_include AND _breakpad_client_library)
        set(_breakpad_origin "system")
    endif()
endif()

# Reject a prebuilt library that the current toolchain cannot link. This is
# common for distribution static libraries built with LTO by another GCC
# version; the bundled source remains a working fallback.
if(_breakpad_include AND _breakpad_client_library)
    include(CheckCXXSourceCompiles)
    set(_saved_required_includes "${CMAKE_REQUIRED_INCLUDES}")
    set(_saved_required_libraries "${CMAKE_REQUIRED_LIBRARIES}")
    set(CMAKE_REQUIRED_INCLUDES "${_breakpad_include}")
    set(CMAKE_REQUIRED_LIBRARIES "${_breakpad_client_library}")
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        find_package(Threads QUIET)
        if(CMAKE_THREAD_LIBS_INIT)
            list(APPEND CMAKE_REQUIRED_LIBRARIES ${CMAKE_THREAD_LIBS_INIT})
        endif()
    endif()
    if(WIN32)
        set(_breakpad_link_source
            "#include <client/windows/crash_generation/crash_generation_server.h>\n"
            "int main() {\n"
            "    auto start = &google_breakpad::CrashGenerationServer::Start;\n"
            "    (void)start;\n"
            "    return 0;\n"
            "}\n")
    else()
        set(_breakpad_link_source
            "#include <client/linux/crash_generation/crash_generation_server.h>\n"
            "int main() {\n"
            "    auto start = &google_breakpad::CrashGenerationServer::Start;\n"
            "    (void)start;\n"
            "    return 0;\n"
            "}\n")
    endif()
    unset(BREAKPAD_LINK_CHECK CACHE)
    check_cxx_source_compiles("${_breakpad_link_source}" BREAKPAD_LINK_CHECK)
    set(CMAKE_REQUIRED_INCLUDES "${_saved_required_includes}")
    set(CMAKE_REQUIRED_LIBRARIES "${_saved_required_libraries}")
    if(NOT BREAKPAD_LINK_CHECK)
        message(WARNING
            "Breakpad: prebuilt client at ${_breakpad_client_library} cannot be "
            "linked by ${CMAKE_CXX_COMPILER}; using the bundled source")
        unset(_breakpad_include)
        unset(_breakpad_client_library)
        set(_breakpad_origin "")
    endif()
endif()

set(BREAKPAD_INCLUDE_DIR "${_breakpad_include}"
    CACHE PATH "Breakpad include directory" FORCE)
set(BREAKPAD_CLIENT_LIBRARY "${_breakpad_client_library}"
    CACHE FILEPATH "Breakpad client library" FORCE)

find_package_handle_standard_args(Breakpad
    REQUIRED_VARS BREAKPAD_INCLUDE_DIR BREAKPAD_CLIENT_LIBRARY
    REASON_FAILURE_MESSAGE
        "set BREAKPAD_ROOT or LIBRARIES_DIR/breakpad, or install the Breakpad development package on Linux"
)

if(NOT Breakpad_FOUND)
    return()
endif()

if(_breakpad_origin STREQUAL "system")
    message(STATUS "Breakpad: system ${BREAKPAD_CLIENT_LIBRARY}")
elseif(_breakpad_origin)
    message(STATUS "Breakpad: ${_breakpad_origin}")
endif()

if(_breakpad_runtime_library)
    set(BREAKPAD_RUNTIME_LIBRARY "${_breakpad_runtime_library}"
        CACHE FILEPATH "Breakpad client runtime library" FORCE)
else()
    unset(BREAKPAD_RUNTIME_LIBRARY CACHE)
endif()

add_library(Breakpad::Client UNKNOWN IMPORTED GLOBAL)
set_target_properties(Breakpad::Client PROPERTIES
    INTERFACE_INCLUDE_DIRECTORIES "${BREAKPAD_INCLUDE_DIR}"
    INTERFACE_SYSTEM_INCLUDE_DIRECTORIES "${BREAKPAD_INCLUDE_DIR}"
)

# A Windows import library needs both the .lib and the DLL. A static .lib is
# used directly as IMPORTED_LOCATION.
if(WIN32 AND BREAKPAD_RUNTIME_LIBRARY
        AND BREAKPAD_CLIENT_LIBRARY MATCHES "\\.lib$")
    set_target_properties(Breakpad::Client PROPERTIES
        IMPORTED_IMPLIB "${BREAKPAD_CLIENT_LIBRARY}"
        IMPORTED_LOCATION "${BREAKPAD_RUNTIME_LIBRARY}"
    )
else()
    set_target_properties(Breakpad::Client PROPERTIES
        IMPORTED_LOCATION "${BREAKPAD_CLIENT_LIBRARY}"
    )
endif()

if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    find_package(Threads REQUIRED)
    set_property(TARGET Breakpad::Client APPEND PROPERTY
        INTERFACE_LINK_LIBRARIES Threads::Threads)
endif()
