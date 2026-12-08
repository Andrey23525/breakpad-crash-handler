#include "crash_handler/client.h"
#include "project_config.h"
#include <mutex>
#include <string>
#include <system_error>
#include "client/windows/handler/exception_handler.h"

// Quote one Windows command-line argument, including trailing backslashes.
static std::wstring quote(const std::wstring& value)
{
    std::wstring result = L"\"";
    size_t slashes = 0;

    for (wchar_t c : value) {
        if (c == L'\\') { ++slashes; continue; }
        result.append(c == L'"' ? slashes * 2 + 1 : slashes, L'\\');
        slashes = 0;
        result += c;
    }

    result.append(slashes * 2, L'\\');

    return result + L"\"";
}

// The handler command line is UTF-16; project values arrive as UTF-8.
static std::wstring widen(const std::string& value)
{
    if (value.empty())
        return {};
    const int size = MultiByteToWideChar(CP_UTF8, 0, value.data(), static_cast<int>(value.size()),
                                         nullptr, 0);
    std::wstring result(static_cast<size_t>(size), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, value.data(), static_cast<int>(value.size()),
                        result.data(), size);
    return result;
}

// Empty values are left out so the handler can fall back to its built-in defaults.
static void appendOption(std::wstring& command, const wchar_t* name, const std::string& value)
{
    const std::wstring widened = widen(value);
    if (!widened.empty())
        command += L" " + std::wstring(name) + L" " + quote(widened);
}

// The public configuration may name the pipe with or without the Win32 prefix.
static std::wstring namedPipe(const std::string& configured)
{
    std::wstring name = widen(configured);
    if (name.empty())
        name = widen(std::string(constants::pipeName));
    const std::wstring prefix = L"\\\\.\\pipe\\";
    if (name.rfind(prefix, 0) != 0)
        name = prefix + name;
    return name;
}

namespace {
#ifndef DBG_TERMINATE_THREAD
#define DBG_TERMINATE_THREAD 0x40010003L
#endif
#ifndef DBG_TERMINATE_PROCESS
#define DBG_TERMINATE_PROCESS 0x40010004L
#endif
#ifndef DBG_CONTROL_C
#define DBG_CONTROL_C 0x40010005L
#endif
#ifndef DBG_PRINTEXCEPTION_C
#define DBG_PRINTEXCEPTION_C 0x40010006L
#endif
#ifndef DBG_RIPEXCEPTION
#define DBG_RIPEXCEPTION 0x40010007L
#endif
#ifndef DBG_CONTROL_BREAK
#define DBG_CONTROL_BREAK 0x40010008L
#endif
#ifndef DBG_COMMAND_EXCEPTION
#define DBG_COMMAND_EXCEPTION 0x40010009L
#endif
#ifndef DBG_PRINTEXCEPTION_WIDE_C
#define DBG_PRINTEXCEPTION_WIDE_C 0x4001000AL
#endif
#ifndef STATUS_CONTROL_C_EXIT
#define STATUS_CONTROL_C_EXIT 0xC000013AL
#endif
#ifndef EXCEPTION_GUARD_PAGE
#define EXCEPTION_GUARD_PAGE 0x80000001L
#endif
#ifndef EXCEPTION_INVALID_HANDLE
#define EXCEPTION_INVALID_HANDLE 0xC0000008L
#endif

// Exceptions raised by debuggers, console control events and process
// termination rather than by a defect in the protected application.
bool isDebuggerTermination(DWORD code)
{
    switch (code) {
    case EXCEPTION_BREAKPOINT:
    case EXCEPTION_SINGLE_STEP:
    case EXCEPTION_GUARD_PAGE:
    case EXCEPTION_INVALID_HANDLE:
    case DBG_TERMINATE_THREAD:
    case DBG_TERMINATE_PROCESS:
    case DBG_CONTROL_C:
    case DBG_CONTROL_BREAK:
    case DBG_PRINTEXCEPTION_C:
    case DBG_PRINTEXCEPTION_WIDE_C:
    case DBG_RIPEXCEPTION:
    case DBG_COMMAND_EXCEPTION:
    case STATUS_CONTROL_C_EXIT:
    case 0x406D1388L: // MS_VC_EXCEPTION: thread name, used by debuggers/tools.
        return true;
    default:
        return false;
    }
}

bool crashFilter(void* /*context*/, EXCEPTION_POINTERS* exinfo,
                 MDRawAssertionInfo* /*assertion*/)
{
    if (!constants::ignoreTerminationCrashes)
        return true;
    // A debugger is responsible for its process; let it consume its own stops.
    if (IsDebuggerPresent())
        return false;
    if (!exinfo || !exinfo->ExceptionRecord)
        return true;
    return !isDebuggerTermination(exinfo->ExceptionRecord->ExceptionCode);
}

std::unique_ptr<google_breakpad::ExceptionHandler> createOutOfProcessHandler(
    const std::wstring& dumpPath, const std::wstring& pipe)
{
    // The listening handler may still be finishing a connection; retry the
    // registration briefly instead of silently degrading to in-process dumps.
    for (int attempt = 0; attempt != 20; ++attempt) {
        auto handler = std::make_unique<google_breakpad::ExceptionHandler>(
            dumpPath, &crashFilter, nullptr, nullptr,
            google_breakpad::ExceptionHandler::HANDLER_ALL,
            MiniDumpNormal, pipe.c_str(), nullptr);
        if (handler->IsOutOfProcess())
            return handler;
        Sleep(50);
    }
    return nullptr;
}
} // namespace

namespace crash_handler {
// Suppresses Windows crash dialogs for this process.
void prepare()
{
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
}

struct Client::Impl {
    HANDLE process = nullptr;
    std::unique_ptr<google_breakpad::ExceptionHandler> fallback;
    std::unique_ptr<google_breakpad::ExceptionHandler> handler;
    std::mutex dumpMutex;
    std::string reason;

    // Stops the handlers and the helper in reverse creation order.
    ~Impl()
    {
        handler.reset();
        fallback.reset();

        if (process) {
            if (WaitForSingleObject(process, 0) == WAIT_TIMEOUT) TerminateProcess(process, 0);
            WaitForSingleObject(process, 5000);
            CloseHandle(process);
        }
    }
};

Client::Client(const std::filesystem::path& executable,
               const std::filesystem::path& dumpDirectory,
               const Configuration& configuration)
    : impl_(std::make_unique<Impl>())
{
    prepare();

    try {
        std::filesystem::create_directories(dumpDirectory);
    } catch (const std::system_error&) {
        impl_->reason = "dump directory cannot be created";
        return;
    }

    const std::wstring dumpPath = dumpDirectory.wstring();
    impl_->fallback = std::make_unique<google_breakpad::ExceptionHandler>(
        dumpPath, &crashFilter, nullptr, nullptr,
        google_breakpad::ExceptionHandler::HANDLER_ALL, MiniDumpNormal, static_cast<HANDLE>(nullptr), nullptr);

    const std::wstring pipe = namedPipe(configuration.pipeName);
    std::wstring command = quote(executable.wstring()) + L" --pipe " + quote(pipe)
        + L" --dumps " + quote(dumpPath);
    appendOption(command, L"--app-name", configuration.productName);
    appendOption(command, L"--support-email", configuration.supportEmail);
    appendOption(command, L"--upload-url", configuration.uploadUrl);
    appendOption(command, L"--upload-field-product", configuration.uploadFieldProduct);
    appendOption(command, L"--upload-field-report", configuration.uploadFieldReport);
    appendOption(command, L"--upload-field-dump", configuration.uploadFieldDump);
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(executable.c_str(), command.data(), nullptr, nullptr, FALSE,
                        CREATE_NO_WINDOW, nullptr, nullptr, &startup, &pi)) {
        impl_->reason = "crash handler executable cannot be started";
        return;
    }

    impl_->process = pi.hProcess;
    CloseHandle(pi.hThread);

    const ULONGLONG deadline = GetTickCount64() + 10000;
    bool ready = false;
    bool childExited = false;
    DWORD childExitCode = 0;
    while (GetTickCount64() < deadline) {
        if (!childExited && WaitForSingleObject(impl_->process, 0) != WAIT_TIMEOUT) {
            childExited = true;
            GetExitCodeProcess(impl_->process, &childExitCode);
            // A non-zero exit is a launch failure (for example a missing Qt
            // platform plugin). A zero exit means this process was the
            // duplicate idle handler; the singleton it found keeps the pipe.
            if (childExitCode != 0)
                break;
        }
        if (WaitNamedPipeW(pipe.c_str(), 100)) { ready = true; break; }
        Sleep(10);
    }

    if (!ready) {
        impl_->reason = "crash handler executable cannot be started";
        TerminateProcess(impl_->process, 0);
        WaitForSingleObject(impl_->process, 5000);
        CloseHandle(impl_->process);
        impl_->process = nullptr;
        return;
    }

    impl_->handler = createOutOfProcessHandler(dumpPath, pipe);
    if (!impl_->handler) {
        impl_->reason = "crash handler did not register";
        TerminateProcess(impl_->process, 0);
        WaitForSingleObject(impl_->process, 5000);
        CloseHandle(impl_->process);
        impl_->process = nullptr;
    }
}

Client::~Client() = default;

// Writes one minidump through the in-process fallback.
bool Client::writeDump()
{
    std::lock_guard<std::mutex> lock(impl_->dumpMutex);

    return impl_->fallback && impl_->fallback->WriteMinidump();
}

// Reports whether the out-of-process handler registered.
bool Client::handlingOutOfProcess() const
{
    return impl_->handler != nullptr && impl_->handler->IsOutOfProcess();
}

// Reports the recorded degradation reason.
std::string Client::degradedReason() const
{
    return impl_->reason;
}
}
