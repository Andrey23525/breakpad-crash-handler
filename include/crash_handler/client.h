#pragma once
#include <filesystem>
#include <memory>
#include <string>

namespace crash_handler {
// Project-specific values forwarded to the handler process at startup, so the
// protected application owns them instead of them being compiled into the
// prebuilt handler. Fields left empty keep the handler's built-in defaults;
// all strings are UTF-8.
struct Configuration final {
    std::string productName;
    std::string supportEmail;
    std::string uploadUrl;
    std::string uploadFieldProduct;
    std::string uploadFieldReport;
    std::string uploadFieldDump;
    // Windows named-pipe name shared by all clients of one handler instance.
    // Leave empty to use CRASH_PIPE_NAME; the "\\.\pipe\" prefix is optional.
    // Ignored on Linux, which uses an inherited report socket.
    std::string pipeName;
};

// Suppresses platform error dialogs for this process. Idempotent; a no-op
// where the platform needs nothing. Call it before creating the first
// application object; Client's constructor calls it too.
void prepare();

// Create once, early in main, and keep alive while the application runs.
// Construction does not fail on launch/registration problems: an in-process
// fallback is installed unless the dump directory cannot be created.
// Destruction stops the child process.
class Client final {
public:
    Client(const std::filesystem::path& executable,
           const std::filesystem::path& dumpDirectory,
           const Configuration& configuration = Configuration());
    ~Client();
    Client(const Client&) = delete;
    Client& operator=(const Client&) = delete;

    // Writes one minidump on demand through the in-process fallback, into
    // dumpDirectory. True when Breakpad reported a written dump.
    // Never waits for the helper: Linux CrashGenerationClient's ACK read
    // cannot report whether the server wrote anything.
    bool writeDump();
    // True when the helper was started and registered.
    [[nodiscard]] bool handlingOutOfProcess() const;
    // Empty when out-of-process; the exact failure reason otherwise.
    [[nodiscard]] std::string degradedReason() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
}
