#include "crash_handler/client.h"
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
        dumpPath, nullptr, nullptr, nullptr,
        google_breakpad::ExceptionHandler::HANDLER_ALL, MiniDumpNormal, static_cast<HANDLE>(nullptr), nullptr);

    const std::wstring pipe = L"\\\\.\\pipe\\crash_client_" +
        std::to_wstring(GetCurrentProcessId());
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
    while (GetTickCount64() < deadline) {
        if (WaitForSingleObject(impl_->process, 0) != WAIT_TIMEOUT) break;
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

    impl_->handler = std::make_unique<google_breakpad::ExceptionHandler>(
        dumpPath, nullptr, nullptr, nullptr,
        google_breakpad::ExceptionHandler::HANDLER_ALL,
        MiniDumpNormal, pipe.c_str(), nullptr);
    if (!impl_->handler->IsOutOfProcess()) {
        impl_->reason = "crash handler did not register";
        TerminateProcess(impl_->process, 0);
        WaitForSingleObject(impl_->process, 5000);
        CloseHandle(impl_->process);
        impl_->process = nullptr;
        impl_->handler.reset();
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
