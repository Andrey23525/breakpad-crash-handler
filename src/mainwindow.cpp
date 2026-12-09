// mainwindow.cpp

#include "mainwindow.h"

#include <QCloseEvent>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QMessageBox>
#include <QPainterPath>
#include <QPushButton>
#include <QStyleOptionButton>
#include <QStylePainter>
#include <QVBoxLayout>

#include "minidumpreader.h"
#include "networkmonitor.h"
#include "senders.h"

namespace {
constexpr int closeLockDurationMs = 5000;

class CloseButton : public QPushButton
{
public:
    using QPushButton::QPushButton;

    void setProgress(qreal progress)
    {
        m_progress = progress;
        update();
    }

protected:
    void paintEvent(QPaintEvent* event) override
    {
        if (m_progress <= 0) {
            QPushButton::paintEvent(event);
            return;
        }

        QStyleOptionButton option;
        initStyleOption(&option);
        QStylePainter painter(this);
        painter.drawControl(QStyle::CE_PushButtonBevel, option);

        const QRectF interior = QRectF(rect()).adjusted(1, 1, -1, -1);
        QPainterPath outline;
        outline.addRoundedRect(interior, 3, 3);
        painter.save();
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setClipPath(outline);
        QRectF fill = interior;
        fill.setWidth(interior.width() * m_progress);
        painter.fillRect(fill, QColor(QStringLiteral("#f4aaaa")));
        painter.restore();

        option.palette.setColor(QPalette::Disabled, QPalette::ButtonText, QColor(55, 55, 55));
        painter.drawControl(QStyle::CE_PushButtonLabel, option);
    }

private:
    qreal m_progress = 0;
};
}

MainWindow::MainWindow(const HandlerConfiguration& configuration,
                       NetworkMonitor* monitor,
                       QWidget* parent)
    : QMainWindow(parent)
    , m_configuration(configuration)
    , m_monitor(monitor)
    , m_uploader(new Uploader(configuration, this))
{
    setWindowFlag(Qt::WindowStaysOnTopHint);
    setWindowFlag(Qt::MSWindowsFixedSizeDialogHint);
    setWindowFlag(Qt::WindowMaximizeButtonHint, false);
    buildUi();
    applyStyle();

    m_closeLock.setSingleShot(true);
    m_closeLock.setTimerType(Qt::PreciseTimer);
    auto* closeButton = static_cast<CloseButton*>(m_closeButton);
    m_closeProgressTimer.setInterval(16);
    connect(&m_closeProgressTimer, &QTimer::timeout, this, [this, closeButton] {
        const int remaining = m_closeLock.remainingTime();
        if (remaining >= 0) {
            closeButton->setProgress(1.0 - qreal(remaining) / closeLockDurationMs);
        }
    });
    connect(&m_closeLock, &QTimer::timeout, this, [this, closeButton] {
        m_closeProgressTimer.stop();
        closeButton->setProgress(1);
        m_closeButton->setEnabled(true);
    });

    if (m_monitor) {
        m_online = m_monitor->isOnline();
        connect(m_monitor, &NetworkMonitor::onlineChanged, this, [this](bool online) {
            m_online = online;
            updateActions();
            statusBar()->showMessage(online ? tr("Network available")
                                            : tr("Network unavailable"));
        });
    }

    connect(m_saveButton, &QPushButton::clicked, this, &MainWindow::saveSnapshot);
    connect(m_emailButton, &QPushButton::clicked, this, &MainWindow::sendEmail);
    connect(m_devButton, &QPushButton::clicked, this, &MainWindow::sendToDeveloper);
    connect(m_closeButton, &QPushButton::clicked, this, &MainWindow::close);

    connect(m_uploader, &Uploader::finished, this,
            [this](bool ok, const QString& detail) {
                m_devButton->setEnabled(true);
                if (ok) {
                    statusBar()->showMessage(tr("Snapshot sent to the developer."));
                }
                else {
                    QMessageBox::critical(this, tr("Send error"),
                                          tr("Failed to send the snapshot: %1").arg(detail));
                }
            });

    retranslateUi();
    updateActions();
}

void MainWindow::buildUi()
{
    auto* central = new QWidget(this);
    auto* mainLayout = new QVBoxLayout(central);
    mainLayout->setContentsMargins(24, 20, 24, 20);
    mainLayout->setSpacing(14);

    m_headerLabel = new QLabel(central);
    m_headerLabel->setObjectName(QStringLiteral("headerLabel"));
    m_headerLabel->setTextFormat(Qt::PlainText);
    mainLayout->addWidget(m_headerLabel);

    m_hintLabel = new QLabel(central);
    m_hintLabel->setObjectName(QStringLiteral("hintLabel"));
    m_hintLabel->setTextFormat(Qt::PlainText);
    m_hintLabel->setVisible(false);
    m_hintLabel->setWordWrap(true);
    mainLayout->addWidget(m_hintLabel);

    auto* grid = new QGridLayout;
    grid->setVerticalSpacing(8);
    grid->setHorizontalSpacing(16);
    grid->setColumnStretch(1, 1);

    auto addRow = [grid](int row, QLabel*& caption, QLabel*& value) {
        caption = new QLabel;
        caption->setObjectName(QStringLiteral("captionLabel"));
        value = new QLabel;
        value->setTextInteractionFlags(Qt::TextSelectableByMouse);
        grid->addWidget(caption, row, 0, Qt::AlignTop);
        grid->addWidget(value, row, 1, Qt::AlignTop);
    };

    addRow(0, m_appCaption, m_appValue);
    addRow(1, m_pidCaption, m_pidValue);
    addRow(2, m_exceptionCaption, m_exceptionValue);
    addRow(3, m_moduleCaption, m_moduleValue);
    addRow(4, m_dumpCaption, m_dumpValue);
    addRow(5, m_sizeCaption, m_sizeValue);
    addRow(6, m_timeCaption, m_timeValue);
    addRow(7, m_exitCodeCaption, m_exitCodeValue);

    mainLayout->addLayout(grid);

    auto* buttonRow = new QHBoxLayout;
    buttonRow->setSpacing(8);

    m_saveButton  = new QPushButton(central);
    m_saveButton->setObjectName(QStringLiteral("primaryButton"));
    m_saveButton->setDefault(true);
    m_emailButton = new QPushButton(central);
    m_devButton   = new QPushButton(central);
    m_closeButton = new CloseButton(central);

    // Hide actions that have no target configured. An empty string means the
    // corresponding recipient/endpoint was not provided at build or run time.
    m_emailButton->setVisible(!m_configuration.supportEmail.isEmpty());
    m_devButton->setVisible(!m_configuration.uploadUrl.isEmpty());

    buttonRow->addWidget(m_saveButton);
    buttonRow->addWidget(m_emailButton);
    buttonRow->addWidget(m_devButton);
    buttonRow->addStretch();
    buttonRow->addWidget(m_closeButton);

    mainLayout->addLayout(buttonRow);

    setCentralWidget(central);
    statusBar();
}

void MainWindow::retranslateUi()
{
    setWindowTitle(tr("Crash Handler"));

    m_appCaption->setText(tr("Application:"));
    m_pidCaption->setText(tr("Process (PID):"));
    m_exceptionCaption->setText(tr("Exception:"));
    m_moduleCaption->setText(tr("Module:"));
    m_dumpCaption->setText(tr("Dump:"));
    m_sizeCaption->setText(tr("Size:"));
    m_timeCaption->setText(tr("Time:"));
    m_exitCodeCaption->setText(tr("Exit code:"));

    m_saveButton->setText(tr("Save snapshot…"));
    m_emailButton->setText(tr("Send by email"));
    m_devButton->setText(tr("Send to developer"));
    m_closeButton->setText(tr("Close"));

    // Header reflects the current state (idle unless a crash already arrived).
    if (!m_hasCrash) {
        m_headerLabel->setText(tr("Waiting for a crash…"));
    }
}

void MainWindow::applyStyle()
{
    // Light Fluent-style look (Windows 11): bold header, muted captions, and
    // rounded flat buttons with an accent primary action.
    setStyleSheet(QStringLiteral(
        "QLabel#headerLabel { font-size: 15pt; font-weight: 600; }"
        "QLabel#captionLabel { color: #5f6368; }"
        "QLabel#hintLabel { color: #5f6368; }"
        "QPushButton {"
        "    border: 1px solid #d1d1d1;"
        "    border-radius: 4px;"
        "    padding: 6px 18px;"
        "}"
        "QPushButton:hover { background: #f3f3f3; }"
        "QPushButton:pressed { background: #e5e5e5; }"
        "QPushButton#primaryButton {"
        "    background: #0067c0;"
        "    border-color: #0067c0;"
        "    color: #ffffff;"
        "}"
        "QPushButton#primaryButton:hover { background: #1975c5; }"
        "QPushButton#primaryButton:pressed { background: #005ba6; }"
        "QPushButton:disabled {"
        "    color: #a0a0a0;"
        "    border-color: #e0e0e0;"
        "    background: #fafafa;"
        "}"
        "QPushButton#primaryButton:disabled {"
        "    background: #c7c7c7;"
        "    border-color: #c7c7c7;"
        "    color: #ffffff;"
        "}"));
}

void MainWindow::onDumpRequested(quint32 pid, const QString& dumpPath)
{
    if (m_hasCrash) {
        return;
    }

    CrashReport report;
    report.pid       = pid;
    report.appName   = m_configuration.productName;
    report.dumpPath  = dumpPath;
    report.hasDump   = true;
    report.crashTime = QDateTime::currentDateTime();

    auto parsed = MinidumpUtils::read(dumpPath);
    if (parsed) {
        parsed->pid       = pid;
        parsed->appName   = m_configuration.productName;
        parsed->crashTime = report.crashTime;
        report = std::move(*parsed);
    }

    showCrash(report);
}

void MainWindow::onClientExited(quint32 pid, int exitCode)
{
    if (m_hasCrash) {
        return;
    }

    showNoDump(pid, exitCode);
}

void MainWindow::showCrash(const CrashReport& report)
{
    m_report   = report;
    m_hasCrash = true;

    m_headerLabel->setText(tr("The application crashed"));
    m_hintLabel->setVisible(false);

    m_appValue->setText(report.appName);
    m_pidValue->setText(QString::number(report.pid));
    m_exceptionValue->setText(report.exceptionCode.isEmpty()
                                  ? tr("unknown")
                                  : QStringLiteral("%1 (%2)")
                                        .arg(report.exceptionCode, report.exceptionName));
    m_moduleValue->setText(report.moduleName.isEmpty()
                               ? tr("unknown")
                               : QStringLiteral("%1 + %2")
                                     .arg(report.moduleName, report.moduleOffset));
    m_dumpValue->setText(report.dumpPath);
    m_sizeValue->setText(formatBytes(report.dumpSize));
    m_timeValue->setText(report.crashTime.toString(QStringLiteral("dd.MM.yyyy hh:mm:ss")));
    m_exitCodeValue->setText(QStringLiteral("—"));

    updateActions();
    showReport();
}

void MainWindow::showNoDump(quint32 pid, int exitCode)
{
    m_report.pid      = pid;
    m_report.appName  = m_configuration.productName;
    m_report.hasDump  = false;
    m_report.exitCode = exitCode;
    m_report.crashTime = QDateTime::currentDateTime();
    m_hasCrash = true;

    m_headerLabel->setText(tr("The application terminated without a dump"));
    m_hintLabel->setText(tr("The application may have been terminated by the protection or externally. No dump was created."));
    m_hintLabel->setVisible(true);

    m_appValue->setText(m_configuration.productName);
    m_pidValue->setText(QString::number(pid));
    m_exceptionValue->setText(QStringLiteral("—"));
    m_moduleValue->setText(QStringLiteral("—"));
    m_dumpValue->setText(QStringLiteral("—"));
    m_sizeValue->setText(QStringLiteral("—"));
    m_timeValue->setText(m_report.crashTime.toString(QStringLiteral("dd.MM.yyyy hh:mm:ss")));
    m_exitCodeValue->setText(formatExitCode(exitCode));

    updateActions();
    showReport();
}

void MainWindow::showReport()
{
    setFixedSize(sizeHint().expandedTo(QSize(560, 0)));
    const bool firstShow = !isVisible();
    if (firstShow) {
        static_cast<CloseButton*>(m_closeButton)->setProgress(0);
        m_closeButton->setEnabled(false);
        m_closeLock.start(closeLockDurationMs);
        m_closeProgressTimer.start();
    }
    if (!isVisible() || isMinimized()) {
        showNormal();
    }
    raise();
    activateWindow();
    if (firstShow) {
        emit reportShown();
    }
}

void MainWindow::closeEvent(QCloseEvent* event)
{
    if (m_closeLock.isActive()) {
        event->ignore();
        return;
    }
    QMainWindow::closeEvent(event);
}

void MainWindow::updateActions()
{
    const bool hasDump = m_hasCrash && m_report.hasDump;

    m_saveButton->setEnabled(hasDump);
    m_emailButton->setEnabled(m_hasCrash);
    m_devButton->setEnabled(m_hasCrash && m_online);
}

void MainWindow::saveSnapshot()
{
    if (!m_report.hasDump) {
        return;
    }

    const QString target = QFileDialog::getSaveFileName(
        this,
        tr("Save snapshot"),
        QDir::home().filePath(QStringLiteral("crash.dmp")),
        tr("Dump file (*.dmp);;All files (*)"));

    if (target.isEmpty()) {
        return;
    }

    if (QFile::exists(target)) {
        QFile::remove(target);
    }

    QFile source(m_report.dumpPath);
    if (!source.copy(target)) {
        QMessageBox::critical(this, tr("Save error"),
                              tr("Failed to save the snapshot to \"%1\".\n%2")
                                  .arg(target, source.errorString()));
        return; // keep the main window open so the user can retry
    }

    statusBar()->showMessage(tr("Snapshot saved: %1").arg(target));
}

void MainWindow::sendEmail()
{
    QString body = tr("Crash snapshot of application %1.\n\n").arg(m_configuration.productName);
    body += QStringLiteral("pid: %1\n").arg(m_report.pid);

    if (m_report.hasDump) {
        body += QStringLiteral("exception: %1 (%2)\n")
                    .arg(m_report.exceptionCode, m_report.exceptionName);
        body += QStringLiteral("module: %1 + %2\n")
                    .arg(m_report.moduleName, m_report.moduleOffset);
        body += QStringLiteral("dump: %1\n").arg(m_report.dumpPath);
    }
    else {
        body += QStringLiteral("exit code: %1\n").arg(m_report.exitCode);
    }

    const auto result = EmailUtils::openInMailClient(
        m_configuration.supportEmail,
        tr("Crash snapshot (%1)").arg(m_configuration.productName),
        body);

    if (!result) {
        QMessageBox::warning(this, tr("Send error"),
                             tr("Failed to open the mail client."));
    }
}

void MainWindow::sendToDeveloper()
{
    if (!m_hasCrash || !m_online) {
        return;
    }

    m_devButton->setEnabled(false);
    statusBar()->showMessage(tr("Sending the snapshot to the developer…"));
    m_uploader->send(m_report);
}

QString MainWindow::formatBytes(qint64 bytes)
{
    if (bytes < 0) {
        return QStringLiteral("—");
    }

    constexpr double kb = 1024.0;
    constexpr double mb = kb * 1024.0;
    constexpr double gb = mb * 1024.0;

    const double value = static_cast<double>(bytes);
    if (value >= gb) {
        return QStringLiteral("%1 GB").arg(value / gb, 0, 'f', 2);
    }
    if (value >= mb) {
        return QStringLiteral("%1 MB").arg(value / mb, 0, 'f', 2);
    }
    if (value >= kb) {
        return QStringLiteral("%1 KB").arg(value / kb, 0, 'f', 1);
    }
    return QStringLiteral("%1 B").arg(bytes);
}

QString MainWindow::formatExitCode(int code)
{
    if (code < 0) {
        // NTSTATUS-style code (e.g. 0xC0000005) that did not fit an int.
        return QStringLiteral("0x%1")
            .arg(static_cast<quint32>(code), 8, 16, QLatin1Char('0'))
            .toUpper();
    }
    return QString::number(code);
}
