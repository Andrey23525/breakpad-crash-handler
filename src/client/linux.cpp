#include "crash_handler/client.h"
#include <cerrno>
#include <csignal>
#include <mutex>
#include <string>
#include <system_error>
#include <fcntl.h>
#include <unistd.h>
#include <sys/prctl.h>
#include <sys/wait.h>
#include "client/linux/crash_generation/crash_generation_server.h"
#include "client/linux/handler/exception_handler.h"

namespace crash_handler {
// Nothing to suppress on Linux.
void prepare() {}

struct Client::Impl {
    pid_t child = -1;
    int socket = -1;
    std::unique_ptr<google_breakpad::ExceptionHandler> fallback;
    std::unique_ptr<google_breakpad::ExceptionHandler> handler;
    std::mutex dumpMutex;
    std::string reason;

    // Kills and reaps the helper process.
    void killHelper()
    {
        if (child <= 0) return;

        kill(child, SIGKILL);
        while (waitpid(child, nullptr, 0) < 0 && errno == EINTR) {}
        child = -1;
    }

    // Stops the handlers, the socket and the helper in reverse creation order.
    ~Impl()
    {
        handler.reset();
        fallback.reset();

        if (socket >= 0) close(socket);

        killHelper();
    }
};

Client::Client(const std::filesystem::path& executable,
               const std::filesystem::path& dumpDirectory)
    : impl_(std::make_unique<Impl>())
{
    prepare();

    try {
        std::filesystem::create_directories(dumpDirectory);
    } catch (const std::system_error&) {
        impl_->reason = "dump directory cannot be created";
        return;
    }

    impl_->fallback = std::make_unique<google_breakpad::ExceptionHandler>(
        google_breakpad::MinidumpDescriptor(dumpDirectory.string()),
        nullptr, nullptr, nullptr, true, -1);

    int server = -1, client = -1;
    if (!google_breakpad::CrashGenerationServer::CreateReportChannel(&server, &client)) {
        impl_->reason = "crash report channel cannot be created";
        return;
    }

    // Breakpad marks only the server end close-on-exec; the client end must not
    // leak into every child process the application starts.
    if (fcntl(client, F_SETFD, FD_CLOEXEC) != 0) {
        close(server);
        close(client);
        impl_->reason = "crash report channel cannot be created";
        return;
    }

    impl_->socket = client;

    int status[2] = {-1, -1};
    if (pipe2(status, O_CLOEXEC) != 0) {
        close(server);
        close(client);
        impl_->socket = -1;
        impl_->reason = "crash handler executable cannot be started";
        return;
    }

    // Allocate before fork; the child only invokes async-signal-safe functions.
    const std::string fd = std::to_string(server);
    impl_->child = fork();
    if (impl_->child == 0) {
        close(client);
        close(status[0]);
        // Preserve only the report channel across exec so the handler receives it.
        if (fcntl(server, F_SETFD, 0) == 0)
            execl(executable.c_str(), executable.c_str(), "--server-fd", fd.c_str(),
                  "--dumps", dumpDirectory.c_str(), static_cast<char*>(nullptr));
        const int error = errno;
        const auto ignored = write(status[1], &error, sizeof(error));
        (void)ignored;
        _exit(1);
    }

    close(server);
    close(status[1]);

    if (impl_->child < 0) {
        close(status[0]);
        close(client);
        impl_->socket = -1;
        impl_->reason = "crash handler executable cannot be started";
        return;
    }

    int error = 0;
    ssize_t count;
    do { count = read(status[0], &error, sizeof(error)); } while (count < 0 && errno == EINTR);
    close(status[0]);

    if (count != 0) {
        impl_->killHelper();
        close(client);
        impl_->socket = -1;
        impl_->reason = "crash handler executable cannot be started";
        return;
    }

    if (prctl(PR_SET_PTRACER, impl_->child, 0, 0, 0) != 0) {
        impl_->killHelper();
        close(client);
        impl_->socket = -1;
        impl_->reason = "crash handler permission cannot be granted";
        return;
    }

    impl_->handler = std::make_unique<google_breakpad::ExceptionHandler>(
        google_breakpad::MinidumpDescriptor(dumpDirectory.string()),
        nullptr, nullptr, nullptr, true, client);
    if (!impl_->handler->IsOutOfProcess()) {
        impl_->reason = "crash handler did not register";
        impl_->killHelper();
        close(client);
        impl_->socket = -1;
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
