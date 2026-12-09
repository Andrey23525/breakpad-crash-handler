# Breakpad Crash Handler

A standalone Qt application (crash handler) that receives crash dumps from a
protected client over a named pipe through Breakpad's
`CrashGenerationServer`, writes a minidump, and shows a window with the crash
breakdown and three actions: save the snapshot, send it by email, and send it
to the developer.

Breakpad is found as a prebuilt library when possible; the git submodule under
`3rdparty/breakpad` is only a build fallback.

## Build

Requirements: CMake ≥ 3.21, Qt 6 (Widgets + Network + LinguistTools), MSVC
(or a compatible compiler). C++23.

```powershell
# 1. Fetch the bundled Breakpad source only when no prebuilt library is found
#    (see "Breakpad discovery"). If it is installed, skip this step.
git submodule update --init --recursive

# 2. Locate and load the MSVC environment (puts cl.exe on PATH)
$vsDevShell = & ".\scripts\find-vsdevshell.ps1"
& $vsDevShell -Arch amd64 -SkipAutomaticLocation

# 3. Configure (Qt path is taken from Qt6_ROOT in cmake/setup_qt.cmake;
#    override it with the Qt6_ROOT environment variable)
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release

# 4. Build
cmake --build build
```

The result is `build/crash_handler.exe` — a standalone process that writes the
dump itself via `MiniDumpWriteDump`. Keep it unprotected and independent of the
application it watches.

## Breakpad discovery

`cmake/FindBreakpad.cmake` looks for a prebuilt Breakpad client library in this
order:

1. `BREAKPAD_ROOT` (CMake variable or environment variable).
2. `${LIBRARIES_DIR}/breakpad`, where `LIBRARIES_DIR` is a CMake or environment
   variable. Layout: `include/` (headers directly or under `include/breakpad`),
   `lib/` (`libbreakpad_client.a` or `breakpad_client.lib`), and `bin/` with
   `breakpad_client.dll` on Windows.
3. System libraries on Linux only: `pkg-config breakpad-client` plus the normal
   CMake include/library search. System search is deliberately never used on
   Windows.

If nothing is found, `cmake/Breakpad.cmake` builds the bundled
`3rdparty/breakpad` source as before. A prebuilt library is also rejected when
the current compiler cannot link it (for example a distribution LTO archive
built by another GCC version); the bundled source is used instead. To test the
fallback explicitly, pass `-DCMAKE_DISABLE_FIND_PACKAGE_Breakpad=ON`.

```sh
# Debian/Ubuntu package providing /usr/include/breakpad and libbreakpad_client
sudo apt install libbreakpad-dev
# Arch: sudo pacman -S breakpad
```

The build automatically runs `windeployqt` next to `crash_handler.exe`
(`--no-translations --compiler-runtime`). The build directory then contains the
Qt DLLs, `platforms/qwindows.dll` and the matching MSVC runtime DLLs, so it can
be copied to a machine without Qt installed. Translations are embedded in the
exe as a resource, hence `--no-translations`.

For a staged portable directory, use the install rule instead:

```powershell
cmake --install build --prefix stage
```

On Windows the install step runs the Qt deployment script, so `stage` is also
self-contained. The `qt_runtime_deployed` CTest checks that the build contains
`Qt6Core/Gui/Widgets/Network` and the Windows platform plugin.

## Run

```powershell
crash_handler.exe --pipe=\\.\pipe\myapp_crash --dumps=C:\dumps --app-name=MyApp
```

Arguments:

| Argument    | Purpose                                  |
|-------------|------------------------------------------|
| `--pipe`    | Named pipe of the client (singleton)     |
| `--dumps`   | Directory to write minidumps into        |
| `--parent`  | PID of the protected client (info only)  |
| `--app-name`| Display name of the application          |
| `--lang`    | Force the UI language (e.g. `en`, `ru_RU`, `zh_CN`) |
| `--support-email` | Recipient of "Send by email" (default: compiled `CRASH_SUPPORT_EMAIL`) |
| `--upload-url` | Endpoint of "Send to developer" (default: compiled `CRASH_UPLOAD_URL`) |
| `--upload-field-product` / `--upload-field-report` / `--upload-field-dump` | Multipart field names (default: compiled `CRASH_UPLOAD_FIELD_*`) |

## UI

![Crash handler window](media/crash_handler.png)

- **Save snapshot…** — `QFileDialog` path selection, copies the dump.
  On failure a `QMessageBox::critical` is shown and the main window stays open.
- **Send by email** — opens the default mail client (`mailto:`).
- **Send to developer** — HTTP multipart POST to the configured endpoint.
  The button is grey (`disabled`) when there is no network; state is tracked
  via `QNetworkInformation`.

If `CRASH_SUPPORT_EMAIL` (or `--support-email`) is empty, the **Send by email**
button is hidden. If `CRASH_UPLOAD_URL` (or `--upload-url`) is empty, the
**Send to developer** button is hidden. "Empty" means an empty string.

The handler runs in parallel with the main application and **neither shows nor
creates its window** until something happens to the main application: the
window is created lazily (in `main.cpp`) only when a dump arrives or the client
exits abnormally.

## Singleton handler and pipe lifetime

On Windows the client uses one shared named pipe (`CRASH_PIPE_NAME` by default,
or `crash_handler::Configuration::pipeName`) instead of a pipe per process.
There is therefore one idle handler per pipe:

- When a new handler starts and the pipe is owned by an idle handler, the new
  one signals it through a named event; the idle handler closes itself. The new
  handler then binds the pipe. A handler that already displays a crash report
  stops watching that event, so visible report windows are never closed.
- When a report window becomes visible, the handler stops listening and frees
  the pipe. The report window stays open; the next crashed client starts a new
  handler, which binds the freed pipe.
- A report window does not block later crashes: a protected client started
  while it is open launches a new handler, which binds the freed pipe.

Linux passes an inherited `SOCK_SEQPACKET` socket to each client's handler, so
the Windows pipe-singleton rules do not apply there.

## Examples

See [examples/README.md](examples/README.md) for a minimal client that reports
crashes to the handler and a launcher script for the handler.

## Using this project in another project

This repository can be pulled into a parent project as a **git submodule** or
with **CMake FetchContent**. Both expose two build targets:

- `crash_handler` — the GUI handler executable.
- `breakpad_client` — a static library wrapping Breakpad's
  `ExceptionHandler` / `CrashGenerationServer`, for apps that report crashes
  over the pipe.

Project values (product name, support email, upload endpoint, multipart field
names) belong to the protected application: pass them through
`crash_handler::Configuration` when creating the client, and they are forwarded
to the handler process at startup. The `CRASH_*` CMake variables only define the
standalone handler's built-in defaults, so one prebuilt handler can serve any
application. Empty configuration fields keep those defaults.

```cpp
#include "crash_handler/client.h"

crash_handler::Configuration configuration;
configuration.productName = "MyApp";
configuration.supportEmail = "support@mycompany.com";
configuration.uploadUrl = "https://crash.mycompany.com/api/upload";
// Optional: share one handler between several applications.
configuration.pipeName = "myapp_crash";

// Keep alive for the whole application lifetime.
crash_handler::Client crashHandler(handlerPath, dumpDirectory, configuration);
```

### Git submodule

```powershell
git submodule add https://github.com/Andrey23525/breakpad-crash-handler.git 3rdparty/crash-handler
git submodule update --init --recursive   # also fetches 3rdparty/breakpad
```

Then in your `CMakeLists.txt`:

```cmake
# Override CRASH_* before add_subdirectory (see "Project configuration").
set(CRASH_SUPPORT_EMAIL "support@mycompany.com" CACHE STRING "" FORCE)
set(CRASH_UPLOAD_URL "https://crash.mycompany.com/api/upload" CACHE STRING "" FORCE)
set(CRASH_PIPE_NAME "myapp_crash" CACHE STRING "" FORCE)

add_subdirectory(3rdparty/crash-handler)

# Ship the handler exe alongside your app.
add_dependencies(my_app crash_handler)

# The same client API on Windows and Linux.
target_link_libraries(my_app PRIVATE crash_handler::client)
```

### CMake FetchContent

```cmake
include(FetchContent)

# Override CRASH_* before MakeAvailable (see "Project configuration").
set(CRASH_SUPPORT_EMAIL "support@mycompany.com" CACHE STRING "" FORCE)
set(CRASH_UPLOAD_URL "https://crash.mycompany.com/api/upload" CACHE STRING "" FORCE)
set(CRASH_PIPE_NAME "myapp_crash" CACHE STRING "" FORCE)

FetchContent_Declare(breakpad_crash_handler
    GIT_REPOSITORY https://github.com/Andrey23525/breakpad-crash-handler.git
    GIT_TAG main
    GIT_SUBMODULES_RECURSE ON       # CMake ≥ 3.24: fetches 3rdparty/breakpad
)
FetchContent_MakeAvailable(breakpad_crash_handler)
```

`GIT_SUBMODULES_RECURSE` needs CMake ≥ 3.24. With an older CMake, clone the
repository manually, run `git submodule update --init --recursive` inside it,
and point FetchContent at the local checkout with `SOURCE_DIR` instead of
`GIT_REPOSITORY`. The `crash_handler` / `crash_handler::client` targets are then
available exactly as in the submodule case.

Notes:

- The submodule's own `CMakeLists.txt` also builds demo/example executables
  (`crash_demo_client`, `example_client`). These are not part of the shipped
  handler; ignore them or build only the targets you need.
- The top-level `CMakeLists.txt` sets `CMAKE_CXX_STANDARD 23` globally, so the
  parent project must compile with C++23 (or override the variable on its own
  targets).
- Qt 6 (Widgets + Network + LinguistTools) must be discoverable by the parent
  build; `cmake/setup_qt.cmake` reads `Qt6_ROOT` (default
  `C:/Work/libraries/Qt/6.10.2/msvc2022_64/`, override with the `Qt6_ROOT`
  environment variable).

## Localization (Qt Linguist)

Source language is English, all user-facing strings are wrapped in `tr()`.
Translations live in `src/translations/`: `crash_handler_ru_RU.ts` (Russian)
and `crash_handler_zh_CN.ts` (Simplified Chinese). They are compiled to `.qm`
and embedded in the exe as a resource (`:/translations`) via
`qt_add_translations`. The application picks the translation by the system
locale.

To add or update a language:

```powershell
# regenerate the .ts from the sources
lupdate src -ts src/translations/crash_handler_ru_RU.ts src/translations/crash_handler_zh_CN.ts

# translate in Qt Linguist, then rebuild (lrelease is run by CMake)
cmake --build build
```

## Structure

```
src/
  main.cpp            — entry point, argument parsing, translations
  mainwindow.{h,cpp}  — the window and the three actions
  crashserver.{h,cpp} — CrashGenerationServer wrapper (signals)
  minidumpreader.*    — lightweight dump parsing (exception + module)
  senders.{h,cpp}     — email (mailto) and HTTP upload
  networkmonitor.*    — network availability tracking
  crashreport.h       — data for a single crash
  handlerconfiguration.h — project values forwarded by the client at startup
  project_config.h.in — constants template (generated by CMake into project_config.h)
  stringutils.h       — small string helpers
  pch.h               — precompiled header
cmake/setup_qt.cmake  — Qt wiring (Qt6_ROOT, qt_standard_project_setup)
cmake/Breakpad.cmake  — prebuilt-first Breakpad wiring; bundled source fallback
cmake/FindBreakpad.cmake — BREAKPAD_ROOT / LIBRARIES_DIR / Linux system search
cmake/DeployQt.cmake  — windeployqt runtime/plugin deployment
cmake/verify_qt_deploy.cmake — CTest check for deployed Qt files
tests/demo_client.cpp — demo client that crashes to exercise the handler
examples/
  client/main.cpp         — example client (crash demo and on-demand dump modes)
  handler/run_handler.ps1 — example handler launcher
scripts/
  find-vsdevshell.ps1 — locates Launch-VsDevShell.ps1
  screenshot-window.ps1 — captures a process window to a PNG
media/crash_handler.png  — screenshot used in this README
```

## Project configuration (CMake variables)

These are the handler's compiled-in defaults. A protected application normally
overrides them at runtime through `crash_handler::Configuration` (see "Using
this project in another project"); the CMake values only matter for the
standalone handler and as fallbacks when the client does not supply a value.

All project-describing constants (email, endpoint, pipe name, etc.) are set by
`CRASH_*` CMake variables in the top-level `CMakeLists.txt` and baked into
`project_config.h` at configure time (`configure_file`). Override them at
configure time:

```powershell
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release `
  -DCRASH_SUPPORT_EMAIL="support@mycompany.com" `
  -DCRASH_UPLOAD_URL="https://crash.mycompany.com/api/upload" `
  -DCRASH_PRODUCT_NAME="MyApp" `
  -DCRASH_PIPE_NAME="myapp_crash"
```

| Variable                  | Default                                | Purpose |
|---------------------------|----------------------------------------|---------|
| `CRASH_SUPPORT_EMAIL`     | `support@example.com`                  | Recipient of "Send by email" |
| `CRASH_UPLOAD_URL`        | `https://crash.example.com/api/upload` | Endpoint of "Send to developer" |
| `CRASH_PRODUCT_NAME`      | `YourApp`                              | Default application name |
| `CRASH_PIPE_NAME`         | `crash_handler`                        | Pipe name (without the `\\.\pipe\` prefix) |
| `CRASH_UPLOAD_FIELD_*`    | `product` / `report` / `dump`          | Multipart form field names |
| `CRASH_IGNORE_TERMINATION_CRASHES` | `OFF`                        | Ignore debugger/termination kills (see below) |

### Ignoring debugger and termination crashes

`-DCRASH_IGNORE_TERMINATION_CRASHES=ON` (default `OFF`) makes both the client
library and the handler ignore crashes that are not application defects:

- Windows: the filter suppresses breakpoints, single-step/debug events,
  `DBG_TERMINATE_*`, `DBG_CONTROL_*`, console control exits, invalid handles,
  and every exception while a debugger (`IsDebuggerPresent`) is attached.
  A non-zero client exit without a dump is treated as an external termination
  (MSVC debugger stop, Task Manager, `TerminateProcess`) and does not open a
  report window.
- Linux: when a debugger is attached at client construction (`TracerPid` in
  `/proc/self/status`), and for `SIGABRT`/`std::terminate` and `SIGTRAP`, no
  minidump is written. `SIGTERM`/`SIGINT`/`SIGQUIT`/`SIGHUP` already terminate
  without a Breakpad report. `SIGKILL` cannot be intercepted by any process.

Real crashes without a debugger still produce a dump with the option enabled.


## Linux

Linux uses Breakpad's inherited `SOCK_SEQPACKET` report channel instead of a
Windows named pipe. Build with a C++23 compiler supporting `std::expected`
(e.g. GCC 13+), CMake 3.21+, pthreads and the Qt components listed in
`cmake/setup_qt.cmake`. A system Breakpad (`libbreakpad-dev` or equivalent) is
used when found; otherwise initialize the submodule and its Linux syscall
support dependency as a fallback.

```sh
git submodule update --init --recursive
git clone https://chromium.googlesource.com/linux-syscall-support 3rdparty/breakpad/src/third_party/lss
cmake -S . -B build-linux -DCMAKE_BUILD_TYPE=Release
cmake --build build-linux -j
./build-linux/example_client ./build-linux/crash_handler /tmp/crash-dumps
./build-linux/example_client ./build-linux/crash_handler --dump /tmp/crash-dumps
```

The example creates the report channel, forks and execs the GUI handler with
`--server-fd`, grants that specific process ptrace permission, then raises
SIGSEGV. The `--dump` form skips the crash: it calls `Client::writeDump()` and
checks the written `MDMP` minidump. A successful run writes a `.dmp` and opens the crash report window.
A graphical Qt session is required. `crash_demo_client` uses the same Linux example.
For integration, use `crash_handler::Client` from `crash_handler/client.h`.
The library owns the report socket and ptrace setup.
Linux currently reports dump requests only. The client wrapper stops and reaps
its handler on normal destruction.
Linux compilation, client lifecycle, and real SIGSEGV minidump generation are
verified by the Docker Compose test below (Ubuntu 26.04, GCC 15.2, Qt 6.10.2).

## Cross-platform client API

Link your application to `crash_handler::client` and include
`<crash_handler/client.h>`. No platform macros or Breakpad headers are needed:

```cpp
#include <crash_handler/client.h>

int runApplication(const std::filesystem::path& handlerExecutable,
                   const std::filesystem::path& dumpDirectory)
{
    crash_handler::prepare();
    crash_handler::Client crashHandler(handlerExecutable, dumpDirectory);
    return runYourApplication();
}
```

Pass the deployed handler executable path (including its platform-specific
filename) from application configuration. Paths use native filesystem encoding.
Call `crash_handler::prepare()` before creating the first application object; it
suppresses process-wide error dialogs (a no-op on Linux), and the `Client`
constructor calls it too. Construct one client early in main, before starting
application threads, and keep it alive until normal shutdown. Construction does
not throw on dump-directory, launch or registration problems: when the dump
directory can be created, an in-process `ExceptionHandler` fallback is installed
first and the out-of-process handler is stacked on top when the helper
registers. If the dump directory cannot be created, there is no handler at all.
The object is noncopyable and nonmovable; destruction uninstalls Breakpad and
stops its child process. A crashed application leaves the handler running to
display its report. The public API has no Qt dependency.

`writeDump()` writes one minidump on demand through the in-process fallback and
returns Breakpad's real result. It never waits for the helper, because Linux
`CrashGenerationClient`'s ACK read cannot report whether the server wrote
anything. `handlingOutOfProcess()` reports whether the helper started and
registered. `degradedReason()` is empty while running out of process and
otherwise names the cause: `dump directory cannot be created`,
`crash handler executable cannot be started`, `crash handler did not register`,
`crash report channel cannot be created`, or
`crash handler permission cannot be granted`.

CMake selects the Windows or Linux implementation. Windows waits for the named
pipe; Linux verifies exec success, while server initialization occurs
asynchronously. A successful constructor on Linux does not certify GUI startup.

`example_client <handler> <dump directory>` crashes the process to exercise the
out-of-process handler. `example_client <handler> --dump <dump directory>` calls
`Client::writeDump()` without crashing and verifies exactly one `MDMP` minidump.

### Linux verification with Docker Compose

Initialize the Breakpad submodule, then run:

```sh
docker compose build linux-test
docker compose run --rm linux-test
```

The Ubuntu 26.04 test image supplies GCC, Qt, and a pinned Linux syscall support
revision. It builds all targets, runs the public API lifecycle test, and crashes
the shared example. The test validates the minidump signature, SIGSEGV exception
stream, and nonempty thread list. Qt runs offscreen; this checks dump generation
rather than the appearance of the desktop UI.

The test service grants SYS_PTRACE for Breakpad inside the container. It runs as
a non-root user and does not mount host directories or the Docker socket.
Builds and dumps stay in the disposable container.

### Headless AI and CI tests

`BUILD_TESTING=ON` (the CTest default) enables `client_lifecycle`. The test sets
`QT_QPA_PLATFORM=offscreen` on Windows and Linux, including in the child handler.
On Windows, building `crash_handler` runs `windeployqt` and building
`client_lifecycle_test` additionally copies the matching
`Qt6::QOffscreenIntegrationPlugin` into `platforms/`. The `qt_runtime_deployed`
test verifies the Qt DLLs and `platforms/qwindows.dll`; these steps apply only to
tests, while normal application startup keeps Qt's default platform.

```sh
cmake -S . -B build-test -DBUILD_TESTING=ON -DCMAKE_BUILD_TYPE=Release
cmake --build build-test --target client_lifecycle_test
ctest --test-dir build-test -C Release --output-on-failure
```

Use a configured MSVC developer shell and set `Qt6_ROOT` on Windows. To run the
Linux container regression, including a real SIGSEGV and minidump validation,
run `docker compose run --build --rm linux-test`.
