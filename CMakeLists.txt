cmake_minimum_required(VERSION 3.21)

if(POLICY CMP0144)
    cmake_policy(SET CMP0144 NEW)
endif()

project(breakpad_crash_handler
    VERSION 1.0.0
    DESCRIPTION "Out-of-process Breakpad crash handler with a Qt GUI"
    LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# ---------------------------------------------------------------------------
# Project configuration. These cache variables describe the project and are
# baked into src/project_config.h at configure time; override with -D...=...
# ---------------------------------------------------------------------------
set(CRASH_SUPPORT_EMAIL        "support@example.com"                 CACHE STRING "Support email for the 'send by email' action")
set(CRASH_UPLOAD_URL           "https://crash.example.com/api/upload" CACHE STRING "Developer upload endpoint")
set(CRASH_PRODUCT_NAME         "YourApp"                             CACHE STRING "Default display name of the protected app")
set(CRASH_PIPE_NAME            "crash_handler"                       CACHE STRING "Default named-pipe name (without \\\\.\\pipe\\ prefix)")
set(CRASH_UPLOAD_FIELD_PRODUCT "product"                             CACHE STRING "Multipart field name for the product")
set(CRASH_UPLOAD_FIELD_REPORT  "report"                              CACHE STRING "Multipart field name for the report")
set(CRASH_UPLOAD_FIELD_DUMP    "dump"                                CACHE STRING "Multipart field name for the dump")
option(CRASH_IGNORE_TERMINATION_CRASHES
    "Ignore crashes caused by debugger stops, termination signals and process kills"
    OFF)
if(CRASH_IGNORE_TERMINATION_CRASHES)
    set(CRASH_IGNORE_TERMINATION_CRASHES_VALUE 1)
else()
    set(CRASH_IGNORE_TERMINATION_CRASHES_VALUE 0)
endif()

configure_file(
    src/project_config.h.in
    ${CMAKE_BINARY_DIR}/project_config.h
    @ONLY
)

# Local find modules (FindBreakpad.cmake).
list(PREPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")

# Qt discovery and setup (AUTOMOC/AUTOUIC/AUTORCC + Qt policies).
include(cmake/setup_qt.cmake)
include(cmake/DeployQt.cmake)

# Prefer a prebuilt Breakpad; build the bundled submodule only as a fallback.
include(cmake/Breakpad.cmake)
breakpad_add_client(breakpad_client)

# Demo client (test/screenshot tool): registers with the handler over a named
# pipe and crashes on purpose. Not part of the shipped handler.
if(WIN32)
add_executable(crash_demo_client
    tests/demo_client.cpp
)
target_link_libraries(crash_demo_client PRIVATE breakpad_client)
target_compile_definitions(crash_demo_client PRIVATE
    NOMINMAX
    WIN32_LEAN_AND_MEAN
    UNICODE
    _UNICODE
)

else()
    add_executable(crash_demo_client examples/client/main.cpp)
    target_link_libraries(crash_demo_client PRIVATE crash_handler_client)
endif()

add_library(crash_handler_client STATIC)
add_library(crash_handler::client ALIAS crash_handler_client)
if(WIN32)
    target_sources(crash_handler_client PRIVATE src/client/windows.cpp)
    target_compile_definitions(crash_handler_client PRIVATE
        NOMINMAX WIN32_LEAN_AND_MEAN UNICODE _UNICODE)
elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    target_sources(crash_handler_client PRIVATE src/client/linux.cpp)
else()
    message(FATAL_ERROR "Crash handler client supports Windows and Linux")
endif()
target_include_directories(crash_handler_client PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
# The generated project_config.h supplies the default pipe name and the
# ignore-termination option to the client library too.
target_include_directories(crash_handler_client PRIVATE ${CMAKE_BINARY_DIR})
target_compile_features(crash_handler_client PUBLIC cxx_std_23)
target_link_libraries(crash_handler_client PRIVATE breakpad_client)

add_executable(example_client examples/client/main.cpp)
target_link_libraries(example_client PRIVATE crash_handler::client)

qt_add_executable(crash_handler WIN32
    src/main.cpp
    src/crashserver.h
    $<$<PLATFORM_ID:Windows>:src/crashserver.cpp>
    $<$<PLATFORM_ID:Linux>:src/crashserver_linux.cpp>
    src/crashreport.h
    src/minidumpreader.h
    src/minidumpreader.cpp
    src/networkmonitor.h
    src/networkmonitor.cpp
    src/senders.h
    src/senders.cpp
    src/stringutils.h
    src/mainwindow.h
    src/mainwindow.cpp
)

# Precompiled header with third-party includes (project codestyle).
target_precompile_headers(crash_handler PRIVATE src/pch.h)

# ${CMAKE_BINARY_DIR} exposes the generated project_config.h.
target_include_directories(crash_handler PRIVATE
    src
    ${CMAKE_BINARY_DIR}
)

target_link_libraries(crash_handler PRIVATE
    ${QT_TARGETS}
    breakpad_client
)

# crashserver.cpp pulls in <windows.h> via the Breakpad server header.
target_compile_definitions(crash_handler PRIVATE
    NOMINMAX
    WIN32_LEAN_AND_MEAN
    UNICODE
    _UNICODE
)

# Qt Linguist translations. The .ts files are compiled to .qm and embedded
# as a resource under ":/translations", so the single crash_handler.exe is
# fully self-contained. Add more .ts files here to ship more languages.
qt_add_translations(crash_handler
    TS_FILES
        src/translations/crash_handler_ru_RU.ts
        src/translations/crash_handler_zh_CN.ts
    RESOURCE_PREFIX "/translations"
    SOURCE_TARGETS crash_handler
)

# Copy the Qt DLLs, platform plugin and compiler runtime next to the executable
# in the build tree, so the build directory itself is portable.
crash_handler_deploy_qt(crash_handler)

install(TARGETS crash_handler
    BUNDLE DESTINATION .
    RUNTIME DESTINATION .
)
crash_handler_install_qt_deployment(crash_handler)

if(MSVC)
    # /utf-8 is required: sources and string literals are UTF-8.
    target_compile_options(crash_handler PRIVATE /W4 /utf-8)
else()
    target_compile_options(crash_handler PRIVATE -Wall -Wextra)
endif()

include(CTest)
if(BUILD_TESTING)
    add_executable(client_lifecycle_test tests/client_lifecycle.cpp)
    target_link_libraries(client_lifecycle_test PRIVATE crash_handler::client)
    add_dependencies(client_lifecycle_test crash_handler)
    if(WIN32)
        # windeployqt defaults to qwindows; AI/CI tests explicitly use offscreen.
        if(NOT TARGET Qt6::QOffscreenIntegrationPlugin)
            message(FATAL_ERROR "BUILD_TESTING requires the Qt offscreen platform plugin")
        endif()
        add_custom_command(TARGET client_lifecycle_test POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                $<TARGET_RUNTIME_DLLS:crash_handler> $<TARGET_FILE_DIR:crash_handler>
            COMMAND ${CMAKE_COMMAND} -E make_directory
                "$<TARGET_FILE_DIR:crash_handler>/platforms"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                $<TARGET_FILE:Qt6::QOffscreenIntegrationPlugin>
                "$<TARGET_FILE_DIR:crash_handler>/platforms"
            COMMAND_EXPAND_LISTS VERBATIM)
    endif()
    add_test(NAME client_lifecycle COMMAND client_lifecycle_test
        $<TARGET_FILE:crash_handler> "${CMAKE_CURRENT_BINARY_DIR}/lifecycle dumps")
    set_tests_properties(client_lifecycle PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 30)

    if(WIN32)
        add_test(NAME qt_runtime_deployed
            COMMAND ${CMAKE_COMMAND}
                "-DEXE_DIR=$<TARGET_FILE_DIR:crash_handler>"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/verify_qt_deploy.cmake")
    endif()
endif()
