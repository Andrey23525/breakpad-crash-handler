# verify_qt_deploy.cmake
#
# CTest helper: fails when the build tree is missing a Qt runtime file or the
# platform plugin that crash_handler.exe needs to start on a clean machine.

if(NOT DEFINED EXE_DIR)
    message(FATAL_ERROR "EXE_DIR is not set")
endif()

set(required_files
    Qt6Core.dll
    Qt6Gui.dll
    Qt6Widgets.dll
    Qt6Network.dll
    platforms/qwindows.dll
)

foreach(file IN LISTS required_files)
    if(NOT EXISTS "${EXE_DIR}/${file}")
        message(FATAL_ERROR "Missing deployed Qt file: ${EXE_DIR}/${file}")
    endif()
endforeach()

file(GLOB compiler_runtime
    "${EXE_DIR}/vcruntime140*.dll"
    "${EXE_DIR}/msvcp140*.dll"
)
if(NOT compiler_runtime)
    message(WARNING
        "No app-local MSVC runtime found next to crash_handler.exe; "
        "the target machine needs the Visual C++ Redistributable")
endif()

message(STATUS "Qt runtime deployment verified in ${EXE_DIR}")
