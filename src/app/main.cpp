#include "app/MainWindow.h"
#include "app/McpProxy.h"
#include "app/Theme.h"
#include "media/AudioSources.h"
#include <QApplication>
#include <QCommandLineParser>
#include <QTimer>
#include <QFileInfo>
#include <QDir>
#include <QIcon>
#include <QMessageBox>
#include <QProcess>
#include <QStandardPaths>
#include <QThreadPool>
#ifdef Q_OS_WIN
#include <windows.h>
#include <timeapi.h>
#endif

namespace {
// Everything the window owns (audio, MIDI, media files) is gone when this returns.
int run(QApplication& app, const QCommandLineParser& parser, QString& installer) {
#ifdef Q_OS_WIN
    // Setup and the uninstaller look for this name and ask to close SimpleAVShow first (AppMutex in simpleavshow.iss).
    struct RunningMark { HANDLE handle = CreateMutexW(nullptr, FALSE, L"SimpleAVShowRunning"); ~RunningMark() { if (handle) CloseHandle(handle); } } running;
#endif
#ifdef Q_OS_WIN
    // Started from its shortcut, the app's folder is current and file dialogs would suggest saving shows there,
    // where an update or removal of the app could take them along.
    const QString appRoot = QDir(QCoreApplication::applicationDirPath() + "/..").absolutePath();
    if (parser.positionalArguments().isEmpty() && !parser.isSet("screenshot") && (QDir::currentPath() + "/").startsWith(appRoot + "/", Qt::CaseInsensitive))
        QDir::setCurrent(QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation));
#endif
    sav::MainWindow window;
    if (parser.isSet("demo")) window.controller().replace(sav::demoProject(), {}, true, {}, sav::demoName);
    if (!parser.positionalArguments().isEmpty()) window.openPath(parser.positionalArguments().front());
    if (parser.isSet("preview-time")) {
        bool ok; double time = parser.value("preview-time").toDouble(&ok);
        if (!ok || !std::isfinite(time) || time < 0 || time > sav::maxSeconds) return 2;
        window.controller().seek(sav::frames(time));
    }
    window.show();
    if (!parser.isSet("demo") && !parser.isSet("screenshot") && parser.positionalArguments().isEmpty())
        QTimer::singleShot(0, &window, [&window] { window.offerUntitledRecovery(); });
    if (!parser.isSet("screenshot")) window.updates().startAutomatic([&window] { return window.isLive(); });
    if (parser.isSet("screenshot")) QTimer::singleShot(1000, &app, [&] {
        const QString path = parser.value("screenshot"); QDir().mkpath(QFileInfo(path).absolutePath());
        if (!window.grab().save(path)) app.exit(2); else app.exit(0);
    });
    const int result = app.exec();
    installer = window.pendingInstaller();
    return result;
}
}

int main(int argc, char** argv) {
    // Headless stdio-to-HTTP MCP proxy mode (no GUI or audio initialization).
    for (int i = 1; i < argc; ++i) {
        const QString arg = QString::fromLocal8Bit(argv[i]);
        if (arg == "--mcp-proxy" && i + 1 < argc) return sav::runMcpProxy(argc, argv, QString::fromLocal8Bit(argv[i + 1]));
        if (arg.startsWith("--mcp-proxy=")) return sav::runMcpProxy(argc, argv, arg.mid(QString("--mcp-proxy=").size()));
    }
#ifdef Q_OS_WIN
    // The MIDI, OSC and disk workers sleep 1 ms between polls; the default 15.6 ms tick would delay cues and read-ahead.
    timeBeginPeriod(1);
    struct TimerPeriod { ~TimerPeriod() { timeEndPeriod(1); } } timerPeriod;
    // A card reader with no card (or a drive gone mid-show) must fail its file checks, not stop the show
    // with a system "insert a disk" dialog.
    SetErrorMode(GetErrorMode() | SEM_FAILCRITICALERRORS);
#endif
    QApplication app(argc, argv);
    sav::theme::apply(app);
    app.setOrganizationName("SimpleAVShow"); app.setApplicationName("SimpleAVShow"); app.setApplicationVersion(SAV_VERSION);
    app.setWindowIcon(QIcon(":/app/icon.png"));
    QCommandLineParser parser; parser.addHelpOption(); parser.addVersionOption();
    parser.addOption({"demo", "Open the built-in demonstration"});
    parser.addOption({"screenshot", "Save an editor screenshot and exit (for visual QA)", "path"});
    parser.addOption({"preview-time", "Seek before capturing a screenshot (seconds)", "seconds"});
    parser.addOption({"mcp-proxy", "Bridge stdio JSON-RPC to a local SimpleAVShow MCP endpoint URL", "url"});
    parser.addPositionalArgument("project", "Project or package to open (.savshow, .savpack)"); parser.process(app);
    // Deleting a crashed instance's extraction can take a while for large media.
    QThreadPool::globalInstance()->start([] { sav::UpdateChecker::removeDownloads(); sav::removeStalePackageDirectories(); sav::detail::trimAudioCache(); });
    QString installer;
    const int result = run(app, parser, installer);
    if (!installer.isEmpty()) {
        // Files still in use would block the update; the installer opens the new version when it is done.
        QThreadPool::globalInstance()->waitForDone();
        if (!QProcess::startDetached(installer, {"/SILENT", "/NORESTART", "/RELAUNCH=1"}))
            QMessageBox::warning(nullptr, "Update SimpleAVShow", "Windows could not start the update. SimpleAVShow was not changed.");
    }
    return result;
}
