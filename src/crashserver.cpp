// crashserver.cpp

#include "crashserver.h"

#include <windows.h>

#include "client/windows/crash_generation/crash_generation_server.h"
#include "client/windows/crash_generation/client_info.h"

CrashServer::CrashServer(QObject* parent)
    : QObject(parent)
{}

CrashServer::~CrashServer()
{
    stop();
}

std::expected<void, CrashServer::StartError> CrashServer::start(const QString& pipeName,
                                                                const QString& dumpDir)
{
    if (pipeName.isEmpty() || dumpDir.isEmpty()) {
        return std::unexpected(StartError::InvalidArguments);
    }

    const std::wstring pipe = pipeName.toStdWString();
    const std::wstring dumps = dumpDir.toStdWString();

    m_server = std::make_unique<google_breakpad::CrashGenerationServer>(
        pipe,
        nullptr,                    // no custom pipe security attributes
        nullptr, nullptr,           // OnClientConnected
        &CrashServer::onDumpRequest, this,
        &CrashServer::onClientExit, this,
        nullptr, nullptr,           // OnClientUploadRequest
        true,                       // generate_dumps
        &dumps);

    if (!m_server->Start()) {
        const DWORD error = GetLastError();
        m_server.reset();
        // FILE_FLAG_FIRST_PIPE_INSTANCE makes an already served pipe fail with
        // ERROR_ACCESS_DENIED; a handler that already showed its window has
        // stopped listening, so this only happens for an idle singleton.
        if (error == ERROR_ACCESS_DENIED || error == ERROR_PIPE_BUSY ||
            error == ERROR_ALREADY_EXISTS) {
            return std::unexpected(StartError::AlreadyListening);
        }
        return std::unexpected(StartError::ServerStartFailed);
    }

    return {};
}

QString CrashServer::errorText(StartError error)
{
    switch (error) {
    case StartError::AlreadyListening:
        return QStringLiteral("A crash handler is already listening on this pipe.");
    case StartError::InvalidArguments:
        return QStringLiteral("Empty pipe name or dump directory.");
    case StartError::DumpDirectoryUnavailable:
        return QStringLiteral("Cannot create the dump directory.");
    case StartError::ServerStartFailed:
        return QStringLiteral("CrashGenerationServer::Start() failed.");
    }
    return QStringLiteral("Unknown crash server error.");
}

void CrashServer::stop()
{
    m_server.reset();
}

void CrashServer::onDumpRequest(void* ctx,
                                const google_breakpad::ClientInfo* info,
                                const std::wstring* path)
{
    auto* self = static_cast<CrashServer*>(ctx);
    if (!self || !info) {
        return;
    }

    const QString dumpPath = path ? QString::fromStdWString(*path) : QString();
    emit self->dumpRequested(info->pid(), dumpPath);
}

void CrashServer::onClientExit(void* ctx,
                               const google_breakpad::ClientInfo* info)
{
    auto* self = static_cast<CrashServer*>(ctx);
    if (!self || !info) {
        return;
    }

    int exitCode = -1;
    if (info->process_handle()) {
        DWORD code = 0;
        if (GetExitCodeProcess(info->process_handle(), &code)) {
            exitCode = static_cast<int>(code);
        }
    }

    emit self->clientExited(info->pid(), exitCode);
}
