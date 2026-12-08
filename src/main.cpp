// main.cpp

#include <QApplication>
#include <QCommandLineParser>
#include <QFont>
#include <QLocale>
#include <QMessageBox>
#include <QPointer>
#include <QStyleFactory>
#include <QThread>
#include <QTimer>
#include <QTranslator>
#ifdef Q_OS_WIN
#include <windows.h>
#endif

#include "crashserver.h"
#include "handlerconfiguration.h"
#include "mainwindow.h"
#include "networkmonitor.h"
#include "stringutils.h"

// Installs the translation matching the requested language (or the system
// locale when none is forced) from the embedded resource. Source language is
// English; Russian and Simplified Chinese ship via crash_handler_ru_RU.qm and
// crash_handler_zh_CN.qm.
static void installTranslators(QApplication& app, const QString& forcedLanguage)
{
    static QTranslator translator;

    const QStringList languages = forcedLanguage.isEmpty()
        ? QLocale().uiLanguages()
        : QStringList{forcedLanguage};

    for (const QString& lang : languages) {
        const QString full = QLocale(lang).name();
        if (translator.load(QStringLiteral("crash_handler_") + full,
                            QStringLiteral(":/translations"))) {
            app.installTranslator(&translator);
            return;
        }
        const QString shortName = lang.left(2);
        if (translator.load(QStringLiteral("crash_handler_") + shortName,
                            QStringLiteral(":/translations"))) {
            app.installTranslator(&translator);
            return;
        }
    }
}

// Values supplied by the protected application win over the compiled defaults.
static QString valueOrDefault(const QString& value, std::string_view fallback)
{
    return value.isEmpty() ? StringUtils::fromUtf8(fallback) : value;
}

#ifdef Q_OS_WIN
// Named event used to tell an idle handler that a newer one wants the pipe.
// A handler that has already shown a report stops watching this event.
static QString newerHandlerEventName(const QString& pipeName)
{
    quint64 hash = 14695981039346656037ULL;
    for (const char byte : pipeName.toUtf8()) {
        hash ^= static_cast<unsigned char>(byte);
        hash *= 1099511628211ULL;
    }
    return QStringLiteral("Local\\BreakpadCrashHandlerNewer_%1")
        .arg(hash, 16, 16, QLatin1Char('0'));
}
#endif

int main(int argc, char* argv[])
{
    QApplication app(argc, argv);
    QApplication::setApplicationName(QStringLiteral("Breakpad Crash Handler"));
    QApplication::setApplicationVersion(QStringLiteral("1.0.0"));
    QApplication::setQuitOnLastWindowClosed(true);

    // Windows 11 look: use the modern style when available and the Segoe UI
    // font that Fluent uses.
    if (QStyleFactory::keys().contains(QStringLiteral("windows11"))) {
        QApplication::setStyle(QStringLiteral("windows11"));
    }
#ifdef Q_OS_WIN
    QApplication::setFont(QFont(QStringLiteral("Segoe UI"), 9));
#endif

    QCommandLineParser parser;
    parser.setApplicationDescription(
        QStringLiteral("Out-of-process Breakpad crash handler"));
    parser.addHelpOption();
    parser.addVersionOption();

    QCommandLineOption pipeOption(QStringLiteral("pipe"),
                                  QStringLiteral("Named pipe of the protected client"),
                                  QStringLiteral("name"));
    QCommandLineOption dumpsOption(QStringLiteral("dumps"),
                                   QStringLiteral("Directory to write minidumps into"),
                                   QStringLiteral("dir"));
    QCommandLineOption parentOption(QStringLiteral("parent"),
                                    QStringLiteral("PID of the protected client"),
                                    QStringLiteral("pid"));
    QCommandLineOption appNameOption(QStringLiteral("app-name"),
                                     QStringLiteral("Display name of the protected client"),
                                     QStringLiteral("name"));
    QCommandLineOption supportEmailOption(QStringLiteral("support-email"),
                                          QStringLiteral("Support email for the email action"),
                                          QStringLiteral("address"));
    QCommandLineOption uploadUrlOption(QStringLiteral("upload-url"),
                                       QStringLiteral("Endpoint for the developer upload"),
                                       QStringLiteral("url"));
    QCommandLineOption uploadFieldProductOption(QStringLiteral("upload-field-product"),
                                                QStringLiteral("Multipart field for the product"),
                                                QStringLiteral("name"));
    QCommandLineOption uploadFieldReportOption(QStringLiteral("upload-field-report"),
                                               QStringLiteral("Multipart field for the report"),
                                               QStringLiteral("name"));
    QCommandLineOption uploadFieldDumpOption(QStringLiteral("upload-field-dump"),
                                             QStringLiteral("Multipart field for the dump"),
                                             QStringLiteral("name"));
    QCommandLineOption langOption(QStringLiteral("lang"),
                                  QStringLiteral("Force the UI language (e.g. en, ru_RU)"),
                                  QStringLiteral("locale"));
    parser.addOptions({pipeOption, dumpsOption, parentOption, appNameOption,
                       supportEmailOption, uploadUrlOption, uploadFieldProductOption,
                       uploadFieldReportOption, uploadFieldDumpOption, langOption});
#ifdef Q_OS_LINUX
    QCommandLineOption serverFdOption(QStringLiteral("server-fd"),
        QStringLiteral("Inherited Breakpad server socket descriptor"), QStringLiteral("fd"));
    parser.addOption(serverFdOption);
#endif
    parser.process(app);

    installTranslators(app, parser.value(langOption));

    QString pipeName = parser.value(pipeOption);
    if (pipeName.isEmpty()) {
        pipeName = QStringLiteral("\\\\.\\pipe\\")
            + StringUtils::fromUtf8(constants::pipeName);
    }

#ifdef Q_OS_LINUX
    pipeName = parser.value(serverFdOption);
#endif

    const QString dumpDir = parser.value(dumpsOption);

    if (dumpDir.isEmpty()) {
        QMessageBox::critical(nullptr, QStringLiteral("Breakpad Crash Handler"),
                              QStringLiteral("Missing --dumps argument."));
        return 1;
    }

    HandlerConfiguration configuration;
    configuration.productName = valueOrDefault(parser.value(appNameOption),
                                               constants::productName);
    configuration.supportEmail = valueOrDefault(parser.value(supportEmailOption),
                                                constants::supportEmail);
    configuration.uploadUrl = valueOrDefault(parser.value(uploadUrlOption),
                                             constants::uploadUrl);
    configuration.uploadFieldProduct = valueOrDefault(parser.value(uploadFieldProductOption),
                                                     constants::uploadFieldProduct);
    configuration.uploadFieldReport = valueOrDefault(parser.value(uploadFieldReportOption),
                                                    constants::uploadFieldReport);
    configuration.uploadFieldDump = valueOrDefault(parser.value(uploadFieldDumpOption),
                                                   constants::uploadFieldDump);

    auto* server = new CrashServer(&app);
    auto* monitor = new NetworkMonitor(&app);

#ifdef Q_OS_WIN
    QTimer newerHandlerTimer;
#endif

    // The window is created lazily — only when the client crashes or exits
    // abnormally — so the handler stays invisible while the app is healthy.
    QPointer<MainWindow> window;
    auto ensureWindow = [&]() -> MainWindow* {
        if (!window) {
            window = new MainWindow(configuration, monitor);
            window->setAttribute(Qt::WA_DeleteOnClose);
            // Free the pipe as soon as the report is visible. A handler that
            // arrives later starts a fresh singleton and leaves this window.
            QObject::connect(window, &MainWindow::reportShown,
                             server, &CrashServer::stop);
#ifdef Q_OS_WIN
            // A shown report must survive later handler instances.
            QObject::connect(window, &MainWindow::reportShown,
                             &newerHandlerTimer, &QTimer::stop);
#endif
        }
        return window.data();
    };

    QObject::connect(server, &CrashServer::dumpRequested, &app,
                     [&](quint32 pid, const QString& path) {
                         ensureWindow()->onDumpRequested(pid, path);
                     });

    QObject::connect(server, &CrashServer::clientExited, &app,
                     [&](quint32 pid, int code) {
                         if (code == 0) {
                             // Clean shutdown: nothing to report, exit quietly.
                             QApplication::quit();
                             return;
                         }
                         if (constants::ignoreTerminationCrashes) {
                             // A real crash is reported by dumpRequested. A
                             // non-zero exit without a dump is an external
                             // termination (debugger stop, Task Manager, kill).
                             QApplication::quit();
                             return;
                         }
                         ensureWindow()->onClientExited(pid, code);
                     });

#ifdef Q_OS_WIN
    // Every handler watches this event, so a later instance can ask an idle
    // one to close. A handler with a visible report stops watching it.
    HANDLE newerHandlerEvent = CreateEventW(
        nullptr, TRUE, FALSE,
        reinterpret_cast<LPCWSTR>(newerHandlerEventName(pipeName).utf16()));
#endif

    std::expected<void, CrashServer::StartError> started =
        server->start(pipeName, dumpDir);

#ifdef Q_OS_WIN
    // If the pipe is owned by an idle handler, ask it to close before showing
    // a window. A shown handler has already freed the pipe and is not watching.
    if (!started && started.error() == CrashServer::StartError::AlreadyListening &&
        newerHandlerEvent) {
        SetEvent(newerHandlerEvent);
    }
    // The previous idle handler needs a moment to observe the event and exit.
    // Also covers a report window that is still closing the pipe.
    for (int attempt = 0; !started &&
                          started.error() == CrashServer::StartError::AlreadyListening &&
                          attempt != 50;
         ++attempt) {
        QThread::msleep(100);
        started = server->start(pipeName, dumpDir);
    }
#else
    // A Linux handler owns an inherited socket, so there is no shared pipe to
    // race for.
#endif

    if (!started) {
#ifdef Q_OS_WIN
        if (newerHandlerEvent) {
            ResetEvent(newerHandlerEvent);
            CloseHandle(newerHandlerEvent);
            newerHandlerEvent = nullptr;
        }
#endif
        if (started.error() == CrashServer::StartError::AlreadyListening) {
            // The other idle handler did not react; do not show a second window.
            return 0;
        }
        QMessageBox::critical(nullptr, QStringLiteral("Breakpad Crash Handler"),
                              CrashServer::errorText(started.error()));
        return 1;
    }

#ifdef Q_OS_WIN
    if (newerHandlerEvent) {
        ResetEvent(newerHandlerEvent);
        QObject::connect(&newerHandlerTimer, &QTimer::timeout, &app, [&] {
            // Once a report is visible this handler is no longer a candidate
            // for replacement.
            if (window && window->isVisible()) {
                newerHandlerTimer.stop();
                return;
            }
            if (WaitForSingleObject(newerHandlerEvent, 0) == WAIT_OBJECT_0) {
                newerHandlerTimer.stop();
                QApplication::quit();
            }
        });
        newerHandlerTimer.start(100);
    }
#endif

    const int result = app.exec();

#ifdef Q_OS_WIN
    if (newerHandlerEvent)
        CloseHandle(newerHandlerEvent);
#endif
    return result;
}
