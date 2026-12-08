# DeployQt.cmake
#
# Makes the build tree runnable on a machine without Qt or the MSVC
# redistributable installed. windeployqt copies the Qt DLLs, the platform
# plugin and the compiler runtime next to crash_handler.exe.

function(crash_handler_deploy_qt target)
    if(NOT WIN32)
        return()
    endif()

    set(_qt_bin_dir "")
    if(TARGET Qt6::qmake)
        get_target_property(_qmake Qt6::qmake IMPORTED_LOCATION)
        if(_qmake)
            get_filename_component(_qt_bin_dir "${_qmake}" DIRECTORY)
        endif()
    endif()

    # Prefer the windeployqt that belongs to the Qt package we compiled
    # against; a different Qt on PATH would copy mismatched DLLs/plugins.
    set(_windeployqt_from_qt "")
    if(TARGET Qt6::windeployqt)
        get_target_property(_windeployqt_from_qt Qt6::windeployqt IMPORTED_LOCATION)
    endif()
    if(_windeployqt_from_qt)
        set(CRASH_WINDEPLOYQT_EXECUTABLE "${_windeployqt_from_qt}"
            CACHE FILEPATH "windeployqt matching the configured Qt" FORCE)
    else()
        set(_windeployqt_hints)
        if(_qt_bin_dir)
            set(_windeployqt_hints HINTS "${_qt_bin_dir}")
        endif()
        find_program(CRASH_WINDEPLOYQT_EXECUTABLE NAMES windeployqt
                     ${_windeployqt_hints})
    endif()
    if(NOT CRASH_WINDEPLOYQT_EXECUTABLE)
        message(WARNING
            "windeployqt was not found next to Qt (${_qt_bin_dir}); "
            "crash_handler.exe will not be runnable outside the build machine")
        return()
    endif()

    # --compiler-runtime copies the matching vcruntime*/msvcp* DLLs.
    # Translations are embedded in the executable resource.
    add_custom_command(TARGET ${target} POST_BUILD
        COMMAND "${CRASH_WINDEPLOYQT_EXECUTABLE}"
            --no-translations
            --compiler-runtime
            --dir "$<TARGET_FILE_DIR:${target}>"
            "$<TARGET_FILE:${target}>"
        COMMENT "Deploying Qt runtime and plugins next to ${target}"
        VERBATIM
    )
endfunction()

function(crash_handler_install_qt_deployment target)
    if(NOT WIN32)
        return()
    endif()
    qt_generate_deploy_app_script(
        TARGET ${target}
        OUTPUT_SCRIPT deploy_script
        NO_TRANSLATIONS
        NO_UNSUPPORTED_PLATFORM_ERROR
    )
    install(SCRIPT ${deploy_script})
endfunction()
