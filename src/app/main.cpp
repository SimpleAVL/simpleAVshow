#include "app/MainWindow.h"
#include "app/McpProxy.h"
#include "media/AudioSources.h"
#include <QApplication>
#include <QCommandLineParser>
#include <QTimer>
#include <QFileInfo>
#include <QDir>
#include <QPalette>
#include <QFont>
#include <QIcon>
#include <QThreadPool>
#ifdef Q_OS_WIN
#include <windows.h>
#include <timeapi.h>
#endif

int main(int argc, char** argv) {
    // Headless stdio-to-HTTP MCP proxy mode (no GUI or audio initialization).
    for (int i = 1; i < argc; ++i) {
        const QString arg = QString::fromLocal8Bit(argv[i]);
        if (arg == "--mcp-proxy" && i + 1 < argc) return sav::runMcpProxy(argc, argv, QString::fromLocal8Bit(argv[i + 1]));
        if (arg.startsWith("--mcp-proxy=")) return sav::runMcpProxy(argc, argv, arg.mid(QString("--mcp-proxy=").size()));
    }
#ifdef Q_OS_WIN
    // The MIDI and disk workers sleep 1 ms between polls; the default 15.6 ms tick would delay cues and read-ahead.
    timeBeginPeriod(1);
    struct TimerPeriod { ~TimerPeriod() { timeEndPeriod(1); } } timerPeriod;
    // A card reader with no card (or a drive gone mid-show) must fail its file checks, not stop the show
    // with a system "insert a disk" dialog.
    SetErrorMode(GetErrorMode() | SEM_FAILCRITICALERRORS);
#endif
    QApplication app(argc, argv);
    app.setStyle("Fusion"); app.setFont(QFont("Arial", 10));
    QPalette palette;
    palette.setColor(QPalette::Window, QColor("#192331")); palette.setColor(QPalette::WindowText, QColor("#dee7f3"));
    palette.setColor(QPalette::Base, QColor("#141d28")); palette.setColor(QPalette::AlternateBase, QColor("#202d3d"));
    palette.setColor(QPalette::Text, QColor("#dee7f3")); palette.setColor(QPalette::Button, QColor("#263448"));
    palette.setColor(QPalette::ButtonText, QColor("#dee7f3")); palette.setColor(QPalette::Highlight, QColor("#486ca5"));
    palette.setColor(QPalette::HighlightedText, Qt::white); palette.setColor(QPalette::Disabled, QPalette::Text, QColor("#607188"));
    app.setPalette(palette);
    app.setOrganizationName("SimpleAVShow"); app.setApplicationName("SimpleAVShow"); app.setApplicationVersion(SAV_VERSION);
    app.setWindowIcon(QIcon(":/app/icon.png"));
    QCommandLineParser parser; parser.addHelpOption(); parser.addVersionOption();
    parser.addOption({"demo", "Open the built-in demonstration"});
    parser.addOption({"screenshot", "Save an editor screenshot and exit (for visual QA)", "path"});
    parser.addOption({"preview-time", "Seek before capturing a screenshot (seconds)", "seconds"});
    parser.addOption({"mcp-proxy", "Bridge stdio JSON-RPC to a local SimpleAVShow MCP endpoint URL", "url"});
    parser.addPositionalArgument("project", "Project or package to open (.savshow, .savpack)"); parser.process(app);
    // Deleting a crashed instance's extraction can take a while for large media.
    QThreadPool::globalInstance()->start([] { sav::removeStalePackageDirectories(); sav::detail::trimAudioCache(); });
    sav::MainWindow window;
    if (parser.isSet("demo")) window.controller().replace(sav::demoProject(), {}, true);
    if (!parser.positionalArguments().isEmpty()) window.openPath(parser.positionalArguments().front());
    if (parser.isSet("preview-time")) {
        bool ok; double time = parser.value("preview-time").toDouble(&ok);
        if (!ok || !std::isfinite(time) || time < 0 || time > sav::maxSeconds) return 2;
        window.controller().seek(sav::frames(time));
    }
    window.show();
    if (!parser.isSet("demo") && !parser.isSet("screenshot") && parser.positionalArguments().isEmpty())
        QTimer::singleShot(0, &window, [&window] { window.offerUntitledRecovery(); });
    if (parser.isSet("screenshot")) QTimer::singleShot(1000, &app, [&] {
        const QString path = parser.value("screenshot"); QDir().mkpath(QFileInfo(path).absolutePath());
        if (!window.grab().save(path)) app.exit(2); else app.exit(0);
    });
    return app.exec();
}
