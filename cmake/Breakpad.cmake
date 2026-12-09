# Breakpad.cmake
#
# Provides the Google Breakpad *client* library used by this crash handler.
# Only a prebuilt library is supported: FindBreakpad.cmake checks BREAKPAD_ROOT
# and LIBRARIES_DIR/breakpad, then the system libraries on Linux. Breakpad is
# not vendored in this repository and is never built from source here.
#
# The crash handler itself is the *server* side of Breakpad's out-of-process
# crash reporting: it needs CrashGenerationServer + MinidumpGenerator, which
# write the minidump themselves via MiniDumpWriteDump (loaded dynamically from
# dbghelp.dll). The library also provides the client-side pieces
# (CrashGenerationClient + ExceptionHandler) so the demo/example clients can
# link it. The symbol-processing library is not needed — minidump inspection is
# done with a lightweight reader in src/minidumpreader.cpp.

function(breakpad_add_client target)
    find_package(Breakpad QUIET)
    if(TARGET Breakpad::Client)
        add_library(${target} ALIAS Breakpad::Client)
        return()
    endif()

    message(FATAL_ERROR
        "Google Breakpad client library not found.\n"
        "This project no longer vendors Breakpad, so a prebuilt library is required.\n"
        "Provide one in either of these ways:\n"
        "  * set BREAKPAD_ROOT (CMake variable or environment variable) to a prefix with\n"
        "    include/ (Breakpad headers) and lib/ (breakpad_client.lib or\n"
        "    libbreakpad_client.a), and bin/breakpad_client.dll on Windows;\n"
        "  * set LIBRARIES_DIR (CMake or environment variable) with the same layout under\n"
        "    \${LIBRARIES_DIR}/breakpad.\n"
        "On Debian/Ubuntu install a distribution package instead:\n"
        "  sudo apt install libbreakpad-dev\n")
endfunction()
