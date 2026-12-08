#include "crash_handler/client.h"
#include "project_config.h"
#include <cerrno>
#include <csignal>
#include <fstream>
#include <mutex>
#include <string>
#include <system_error>
#include <vector>
#include <fcntl.h>
#include <unistd.h>
#include <sys/prctl.h>
#include <sys/wait.h>
#include "client/linux/crash_generation/crash_generation_server.h"
#include "client/linux/handler/exception_handler.h"

// Empty values are left out so the handler can fall back to its built-in defaults.
static void appendOption(std::vector<std::string>& arguments, const char* name,
                         const std::string& value)
{
    if (value.empty())
        return;
    arguments.emplace_back(name);
    arguments.emplace_back(value);
}

namespace {
// Breakpad invokes the crash callback in a compromised context, so the
// debugger state is sampled while constructing the client instead.
bool debuggerAttached()
{
    std::ifstream status("/proc/self/status");
    std::string line;
    while (std::getline(status, line)) {
        if (line.rfind("TracerPid:", 0) != 0)
            continue;
        try {
            return std::stoi(line.substr(10)) != 0;
        } catch (...) {
            return false;
        }
    }
    return false;
}

bool g_debuggerAttached = false;

// SIGABRT is how std::terminate and abort() report, and SIGTRAP is the
// debugger stop. SIGTERM/SIGINT/SIGQUIT/SIGHUP are external termination
// requests; Breakpad does not install handlers for them, but list them here
// for completeness in case its signal set grows.
bool isTerminationSignal(int signal)
{
    switch (signal) {
    case SIGABRT:
    case SIGTRAP:
    case SIGTERM:
    case SIGINT:
    case SIGQUIT:
    case SIGHUP:
        return true;
    default:
        return false;
    }
}

// Returning true suppresses Breakpad's dump for this crash entirely.
bool ignoreCrash(const void* crashContext, size_t, void*)
{
    if (!constants::ignoreTerminationCrashes)
        return false;
    if (g_debuggerAttached)
        return true;
    if (!crashContext)
        return false;
    const auto* context =
        static_cast<const google_breakpad::ExceptionHandler::CrashContext*>(crashContext);
    return isTerminationSignal(context->siginfo.si_signo);
}
} // namespace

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
               const std::filesystem::path& dumpDirectory,
               const Configuration& configuration)
    : impl_(std::make_unique<Impl>())
{
    prepare();
    g_debuggerAttached = debuggerAttached();

    try {
        std::filesystem::create_directories(dumpDirectory);
    } catch (const std::system_error&) {
        impl_->reason = "dump directory cannot be created";
        return;
    }

    impl_->fallback = std::make_unique<google_breakpad::ExceptionHandler>(
        google_breakpad::MinidumpDescriptor(dumpDirectory.string()),
        nullptr, nullptr, nullptr, true, -1);
    impl_->fallback->set_crash_handler(&ignoreCrash);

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
    // The child only invokes async-signal-safe functions, so the complete
    // argument vector is built before fork.
    std::vector<std::string> arguments;
    arguments.emplace_back(executable.string());
    arguments.emplace_back("--server-fd");
    arguments.emplace_back(std::to_string(server));
    arguments.emplace_back("--dumps");
    arguments.emplace_back(dumpDirectory.string());
    appendOption(arguments, "--app-name", configuration.productName);
    appendOption(arguments, "--support-email", configuration.supportEmail);
    appendOption(arguments, "--upload-url", configuration.uploadUrl);
    appendOption(arguments, "--upload-field-product", configuration.uploadFieldProduct);
    appendOption(arguments, "--upload-field-report", configuration.uploadFieldReport);
    appendOption(arguments, "--upload-field-dump", configuration.uploadFieldDump);
    std::vector<char*> argv;
    argv.reserve(arguments.size() + 1);
    for (std::string& argument : arguments)
        argv.push_back(argument.data());
    argv.push_back(nullptr);
    impl_->child = fork();
    if (impl_->child == 0) {
        close(client);
        close(status[0]);
        // Preserve only the report channel across exec so the handler receives it.
        if (fcntl(server, F_SETFD, 0) == 0)
            execv(executable.c_str(), argv.data());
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
    impl_->handler->set_crash_handler(&ignoreCrash);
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
