// crashserver.h
//
// Thin QObject wrapper around google_breakpad::CrashGenerationServer (the
// out-of-process server side). Breakpad callbacks fire on its internal worker
// thread; we forward them as Qt signals, which are queued to the GUI thread.

#pragma once

#include <QObject>
#include <QString>
#include <string>
#include <expected>
#include <memory>

namespace google_breakpad {
class CrashGenerationServer;
class ClientInfo;
} // namespace google_breakpad

class CrashServer final : public QObject {
    Q_OBJECT

public:
    enum class StartError {
        AlreadyListening,      // Another idle handler owns the pipe.
        InvalidArguments,      // Missing pipe or dump directory.
        DumpDirectoryUnavailable,
        ServerStartFailed,
    };

    explicit CrashServer(QObject* parent = nullptr);
    ~CrashServer() override;

    CrashServer(const CrashServer&)            = delete;
    CrashServer& operator=(const CrashServer&) = delete;

    // Starts listening on |pipeName| and writes dumps into |dumpDir|.
    // AlreadyListening means a singleton handler is already waiting on the
    // pipe; the caller should exit quietly without showing a window.
    std::expected<void, StartError> start(const QString& pipeName, const QString& dumpDir);

    // Text suitable for a message box.
    static QString errorText(StartError error);

    // Stops listening and frees the pipe. Called once the report window is
    // shown so another handler can serve the next crash.
    void stop();

signals:
    // A client requested a dump; Breakpad wrote it to |dumpPath|.
    void dumpRequested(quint32 pid, const QString& dumpPath);
    // A client process exited; |exitCode| is 0 for a clean shutdown.
    void clientExited(quint32 pid, int exitCode);

private:
    #ifdef _WIN32
    using DumpPath = std::wstring;
    #else
    using DumpPath = std::string;
    int m_fd = -1;
    #endif
    static void onDumpRequest(void* ctx,
                              const google_breakpad::ClientInfo* info,
                              const DumpPath* path);
    static void onClientExit(void* ctx,
                             const google_breakpad::ClientInfo* info);

    std::unique_ptr<google_breakpad::CrashGenerationServer> m_server;
};
