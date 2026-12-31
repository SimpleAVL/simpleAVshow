#include "app/MainWindow.h"
#include <QtTest>
#include <QAction>
#include <QCryptographicHash>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QMessageBox>
#include <QPushButton>
#include <QSettings>
#include <QStandardPaths>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>

using namespace sav;
namespace {
const QString setupName = "SimpleAVShow-windows-x86_64-setup.exe";
QJsonObject release(const QString& tag, const QString& installerUrl = "https://github.com/x/setup.exe", const QByteArray& content = "setup") {
    return {{"tag_name", tag}, {"draft", false}, {"prerelease", false}, {"html_url", "https://github.com/SimpleAVL/simpleAVshow/releases/tag/" + tag},
        {"body", "Adds things.\r\n\r\n## New\r\n- One\r\n\r\n## Downloads and source\r\n| table |"},
        {"assets", QJsonArray{QJsonObject{{"name", "SHA256SUMS.txt"}, {"browser_download_url", "https://github.com/x/sums"}},
            QJsonObject{{"name", setupName}, {"browser_download_url", installerUrl},
                {"digest", "sha256:" + QString::fromLatin1(QCryptographicHash::hash(content, QCryptographicHash::Sha256).toHex())}}}}};
}
QByteArray json(const QJsonObject& object) { return QJsonDocument(object).toJson(); }
// Answers /latest and /setup.exe like GitHub does.
class Site : public QTcpServer {
public:
    QByteArray latest, setup = "setup"; int status = 200, requests = 0; QByteArray lastRequest;
    Site() {
        listen(QHostAddress::LocalHost);
        connect(this, &QTcpServer::newConnection, this, [this] {
            auto* socket = nextPendingConnection();
            connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
            connect(socket, &QTcpSocket::readyRead, this, [this, socket] {
                lastRequest += socket->readAll(); if (!lastRequest.endsWith("\r\n\r\n")) return;
                ++requests;
                const QByteArray body = lastRequest.startsWith("GET /setup.exe") ? setup : latest;
                socket->write("HTTP/1.1 " + QByteArray::number(status) + " X\r\nConnection: close\r\nContent-Length: " + QByteArray::number(body.size()) + "\r\n\r\n" + body);
                socket->disconnectFromHost(); seen = lastRequest; lastRequest.clear();
            });
        });
    }
    QByteArray seen;
    QUrl url(const QString& path) const { return QUrl(QString("http://127.0.0.1:%1/%2").arg(serverPort()).arg(path)); }
};
QString checkNow(UpdateChecker& updates) {
    QSignalSpy spy(&updates, &UpdateChecker::checked); updates.check();
    return spy.wait(5000) ? spy.first().first().toString() : "no answer";
}
}
class UpdateTests : public QObject {
    Q_OBJECT
    QTemporaryDir settings_;
private slots:
    void initTestCase() {
        QCoreApplication::setOrganizationName("SimpleAVShowTests"); QCoreApplication::setApplicationName("UpdateTests");
        QCoreApplication::setApplicationVersion("1.1.0");
        QStandardPaths::setTestModeEnabled(true);
        QSettings::setDefaultFormat(QSettings::IniFormat); QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings_.path());
    }
    void init() { QSettings().clear(); }
    void parsesReleases() {
        const auto parsed = parseRelease(json(release("v1.2.0")));
        QVERIFY(parsed); QCOMPARE(parsed->version.toString(), QString("1.2")); QCOMPARE(parsed->label, QString("1.2.0"));
        QCOMPARE(parsed->notes, QString("Adds things.\n\n## New\n- One\n")); // The download table is for the web page.
        QCOMPARE(parsed->installer, QUrl("https://github.com/x/setup.exe")); QCOMPARE(parsed->installerSha.size(), 64);
        auto changed = release("v1.2.0"); changed["prerelease"] = true; QVERIFY(!parseRelease(json(changed)));
        changed = release("v1.2.0"); changed["draft"] = true; QVERIFY(!parseRelease(json(changed)));
        changed = release("v1.2.0"); changed["html_url"] = "javascript:alert(1)"; QVERIFY(!parseRelease(json(changed)));
        QVERIFY(!parseRelease(json(release("v1.2.0-rc1")))); QVERIFY(!parseRelease("<html>")); QVERIFY(!parseRelease("{}"));
        // Without a checksum there is nothing to verify the setup program against.
        changed = release("v1.2.0"); auto assets = changed["assets"].toArray(); auto setup = assets[1].toObject(); setup.remove("digest"); assets[1] = setup; changed["assets"] = assets;
        QVERIFY(parseRelease(json(changed))); QVERIFY(parseRelease(json(changed))->installer.isEmpty());
    }
    void findsOnlyNewerVersions() {
        Site site; UpdateChecker updates(nullptr, site.url("latest"));
        for (const auto& [tag, newer] : std::initializer_list<std::pair<const char*, bool>>{{"v1.1.0", false}, {"v1.0.9", false}, {"v1.1", false}, {"v1.1.1", true}, {"v1.10.0", true}, {"v2.0.0", true}}) {
            site.latest = json(release(tag)); QCOMPARE(checkNow(updates), QString()); QCOMPARE(updates.available().has_value(), newer);
        }
        QVERIFY(site.seen.toLower().contains("user-agent: simpleavshow\r\n")); // Qt 6.8 sends header names in lowercase.
        updates.skip(); QVERIFY(updates.skipped());
        site.latest = json(release("v2.0.1")); QCOMPARE(checkNow(updates), QString()); QVERIFY(!updates.skipped()); // Skipping covers one version.
        // A failed check keeps what is already known.
        site.status = 403; QVERIFY(!checkNow(updates).isEmpty()); QVERIFY(updates.available());
        site.status = 200; site.latest = "nonsense"; QVERIFY(!checkNow(updates).isEmpty()); QVERIFY(updates.available());
    }
    void downloadsAndVerifiesTheInstaller() {
        Site site; UpdateChecker updates(nullptr, site.url("latest")); site.setup = QByteArray(300000, 'x');
        site.latest = json(release("v1.2.0", site.url("setup.exe").toString(), site.setup));
        QCOMPARE(checkNow(updates), QString());
        updates.installedCopy = false; QVERIFY(!updates.canInstall()); updates.installedCopy = true; QVERIFY(updates.canInstall());
        QSignalSpy done(&updates, &UpdateChecker::downloaded);
        updates.download(); QVERIFY(done.wait(5000)); QCOMPARE(done[0][1].toString(), QString());
        QFile file(done[0][0].toString()); QVERIFY(file.fileName().endsWith(setupName)); QVERIFY(file.open(QIODevice::ReadOnly)); QCOMPARE(file.readAll(), site.setup); file.close();
        UpdateChecker::removeDownloads(); QVERIFY(!file.exists());
        // Damaged or refused downloads never leave a program behind.
        site.setup[7] = 'y'; updates.download(); QVERIFY(done.wait(5000)); QCOMPARE(done[1][0].toString(), QString()); QVERIFY(done[1][1].toString().contains("damaged")); QVERIFY(!file.exists());
        site.status = 404; updates.download(); QVERIFY(done.wait(5000)); QVERIFY(!done[2][1].toString().isEmpty()); QVERIFY(!file.exists());
        site.status = 200; updates.download(); updates.cancelDownload(); QVERIFY(!done.wait(300)); QVERIFY(!file.exists());
        UpdateChecker::removeDownloads();
    }
    void automaticChecksWaitForTheShow() {
        QVERIFY(UpdateChecker::automatic());
        Site site; site.latest = json(release("v1.2.0")); bool busy = true;
        UpdateChecker updates(nullptr, site.url("latest")); updates.startAutomatic([&] { return busy; });
        QTest::qWait(5500); QCOMPARE(site.requests, 0);
        busy = false; UpdateChecker::setAutomatic(false);
        UpdateChecker off(nullptr, site.url("latest")); off.startAutomatic([] { return false; });
        UpdateChecker::setAutomatic(true); UpdateChecker on(nullptr, site.url("latest")); on.startAutomatic([] { return false; });
        QTRY_VERIFY_WITH_TIMEOUT(on.available(), 8000); QCOMPARE(site.requests, 2);
    }
    void windowShowsUpdatesOutsideShowMode() {
        Site site; site.latest = json(release("v1.2.0", site.url("setup.exe").toString()));
        MainWindow window(nullptr, site.url("latest")); window.show();
        auto* button = window.findChild<QPushButton*>("updateButton"); QVERIFY(button); QVERIFY(!button->isVisible());
        QCOMPARE(checkNow(window.updates()), QString());
        QVERIFY(button->isVisible()); QCOMPARE(button->text(), QString("Update to 1.2.0")); QVERIFY(!QApplication::activeModalWidget());
        window.controller().setShowMode(true); QVERIFY(!button->isVisible()); QVERIFY(!window.findChild<QAction*>("checkUpdatesAction")->isEnabled());
        window.controller().setShowMode(false); QVERIFY(button->isVisible());
        // Show mode started from the phone closes the dialog.
        bool opened = false;
        QTimer::singleShot(0, &window, [&] { opened = QApplication::activeModalWidget() && QApplication::activeModalWidget()->objectName() == "updateDialog"; window.controller().setShowMode(true); });
        button->click(); QVERIFY(opened); QVERIFY(window.controller().showMode); window.controller().setShowMode(false);
        // So does playback, or Space would press a dialog button instead of pausing.
        auto& c = window.controller(); c.replace(demoProject());
        auto settle = [&] { float samples[2]{}; c.transport.render(samples, 1, 2); };
        opened = false;
        QTimer::singleShot(0, &window, [&] { opened = QApplication::activeModalWidget(); c.transport.command({Action::Play}); settle(); });
        button->click(); QVERIFY(opened); QCOMPARE(c.transport.state(), State::Playing); QTRY_VERIFY(!button->isVisible());
        c.stopAll(); settle(); QTRY_VERIFY(button->isVisible());
        QTimer::singleShot(0, &window, [&] { QApplication::activeModalWidget()->findChild<QPushButton*>("skipUpdateButton")->click(); });
        button->click(); QVERIFY(!button->isVisible());
        // Asking for updates shows a skipped version again.
        opened = false;
        connect(&window.updates(), &UpdateChecker::changed, &window, [&] { QTimer::singleShot(100, &window, [&] {
            if (auto* dialog = QApplication::activeModalWidget()) { opened = dialog->objectName() == "updateDialog"; dialog->close(); } }); });
        window.findChild<QAction*>("checkUpdatesAction")->trigger(); QTRY_VERIFY(opened);
        // The up-to-date message gives way to playback as well.
        site.latest = json(release("v1.1.0")); opened = false; QTimer poll;
        connect(&poll, &QTimer::timeout, &window, [&] {
            if (!opened && qobject_cast<QMessageBox*>(QApplication::activeModalWidget())) { opened = true; c.transport.command({Action::Play}); settle(); } });
        disconnect(&window.updates(), &UpdateChecker::changed, &window, nullptr); poll.start(20);
        window.findChild<QAction*>("checkUpdatesAction")->trigger(); QTRY_VERIFY(opened); QTRY_VERIFY(!QApplication::activeModalWidget());
        c.stopAll(); settle();
    }
    void installClosesTheAppLikeTheOperatorWould() {
        Site site; site.latest = json(release("v1.2.0", site.url("setup.exe").toString()));
        MainWindow window(nullptr, site.url("latest")); window.show(); window.updates().installedCopy = true;
        QCOMPARE(checkNow(window.updates()), QString());
        auto install = [&](QMessageBox::StandardButton answer) {
            bool asked = false; QTimer poll;
            connect(&poll, &QTimer::timeout, &window, [&] {
                if (auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget())) { asked = true; box->button(answer)->click(); } });
            poll.start(20);
            QTimer::singleShot(0, &window, [] { QApplication::activeModalWidget()->findChild<QPushButton*>("installUpdateButton")->click(); });
            window.findChild<QPushButton*>("updateButton")->click(); return asked;
        };
        QVERIFY(window.controller().edit([](Project& p) { p.title = "Changed"; }));
        QVERIFY(install(QMessageBox::Cancel)); QVERIFY(window.isVisible()); QVERIFY(window.pendingInstaller().isEmpty());
        site.setup = "other"; // A failed download keeps the dialog open with the reason.
        QTimer::singleShot(0, &window, [] { QApplication::activeModalWidget()->findChild<QPushButton*>("installUpdateButton")->click(); });
        QString reason; QTimer poll; connect(&poll, &QTimer::timeout, &window, [&] {
            auto* dialog = QApplication::activeModalWidget(); if (!dialog) return;
            const auto text = dialog->findChild<QLabel*>("updateStatus")->text(); if (text.contains("damaged")) { reason = text; dialog->close(); } });
        poll.start(20); window.findChild<QPushButton*>("updateButton")->click(); poll.stop(); QVERIFY(!reason.isEmpty()); QVERIFY(window.isVisible());
        site.setup = "setup";
        QVERIFY(install(QMessageBox::Discard)); QVERIFY(!window.isVisible()); QVERIFY(window.pendingInstaller().endsWith(setupName));
        UpdateChecker::removeDownloads();
    }
};
QTEST_MAIN(UpdateTests)
#include "update_tests.moc"
