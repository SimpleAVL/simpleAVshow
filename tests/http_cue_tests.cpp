#include "app/MainWindow.h"
#include "app/HttpCueEditor.h"
#include "app/SimpleAUHostSettings.h"
#include <QDialog>
#include <QScrollArea>
#include <QComboBox>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QCheckBox>
#include <QAction>
#include "ReportUncaught.h"
#include <QtTest>
#include <QJsonArray>
#include <QJsonDocument>
#include <QStandardPaths>
#include <QTcpServer>
#include <QTcpSocket>
#include <QUdpSocket>
#include <QNetworkDatagram>

using namespace sav;
namespace {
// Receive real requests on an ephemeral loopback port. Replies are explicitly
// released by the test so order and cancellation don't depend on server speed.
class Receiver : public QTcpServer {
public:
    struct Call { QByteArray line, headers, body, authorization; QPointer<QTcpSocket> socket; };
    QList<Call> calls;
    bool autoReply = false;
    Receiver() {
        connect(this, &QTcpServer::newConnection, this, [this] {
            auto* socket = nextPendingConnection();
            connect(socket, &QTcpSocket::readyRead, this, [this, socket, data = QByteArray{}]() mutable {
                data += socket->readAll();
                const auto end = data.indexOf("\r\n\r\n");
                if (end < 0) return;
                const auto headers = data.left(end).toLower();
                int length = 0;
                QByteArray authorization;
                for (auto line : data.left(end).split('\n')) {
                    if (line.toLower().startsWith("content-length:")) length = line.mid(15).trimmed().toInt();
                    if (line.toLower().startsWith("authorization:")) authorization = line.mid(14).trimmed();
                }
                if (data.size() < end + 4 + length) return;
                calls.append({data.left(data.indexOf("\r\n")), headers, data.mid(end + 4, length), authorization, socket});
                data.clear();
                if (autoReply) reply(static_cast<int>(calls.size()) - 1);
            });
        });
    }
    std::string url(QString path) const { return QString("http://127.0.0.1:%1%2").arg(serverPort()).arg(path).toStdString(); }
    void reply(int index, int status = 200, QByteArray extra = {}, QByteArray body = "{}") {
        auto socket = calls[index].socket;
        QVERIFY(socket && socket->state() == QAbstractSocket::ConnectedState);
        socket->write("HTTP/1.1 " + QByteArray::number(status) + " Reply\r\n" + extra +
                      "Connection: close\r\nContent-Type: application/json\r\nContent-Length: " + QByteArray::number(body.size()) + "\r\n\r\n" + body);
        socket->disconnectFromHost();
    }
};
void choose(QComboBox* box, int row) {
    QVERIFY(box && row >= 0 && row < box->count());
    box->setCurrentIndex(row);
    box->activated(row);
}
void playOneFrame(Controller& c) {
    QVERIFY(c.transport.command({Action::Play}));
    c.transport.render(nullptr, 1, 0);
}
}

class HttpCueTests : public QObject {
    Q_OBJECT
private slots:
    void initTestCase() {
        QCoreApplication::setOrganizationName("SimpleAVShowTests");
        QCoreApplication::setApplicationName("HttpCueTests-" + QUuid::createUuid().toString(QUuid::WithoutBraces));
        QStandardPaths::setTestModeEnabled(true);
    }
    void init() { QSettings().clear(); }
    void cleanup() { QSettings().clear(); }
    void simpleAUHostValidatesOriginsAndCredentials() {
        QCOMPARE(tune::normalizedUrl(" 192.0.2.34 "), "http://192.0.2.34:52719");
        QCOMPARE(tune::normalizedUrl("host.local:5555"), "http://host.local:5555");
        QCOMPARE(tune::normalizedUrl("HTTP://Example.test:52719/"), "http://example.test:52719");
        QCOMPARE(tune::normalizedUrl("https://example.test/"), "https://example.test");
        for (auto local : {"localhost", "127.0.0.1", "[::1]"}) {
            const auto url = tune::normalizedUrl(local);
            QVERIFY(!url.isEmpty()); QVERIFY(!tune::needsToken(url));
        }
        QVERIFY(tune::needsToken(tune::normalizedUrl("localhost.example")));
        QVERIFY(tune::needsToken(tune::normalizedUrl("[2001:db8::1]")));
        for (auto bad : {"", "/", "https://", "ftp://host", "http://user:token@host", "http://host:0", "http://host:70000",
                         "http://host#fragment", "http://host?key=value", "http://host/api/v1/actions/tune/apply", "http://a\r\nb"})
            QVERIFY2(tune::normalizedUrl(bad).isEmpty(), bad);
        Controller c;
        QCOMPARE(c.simpleAUHost().url, tune::localUrl);
        QVERIFY(c.simpleAUHost().error().isEmpty());
        const QString url = "http://192.0.2.34:52719";
        for (auto bad : {"", "Bearer value", "value\r\nX-Header: test", "bad token"}) {
            QVERIFY(!c.configureSimpleAUHost({url, bad}));
            QCOMPARE(c.simpleAUHost().url, tune::localUrl);
        }
        c.setShowMode(true);
        QVERIFY(!c.configureSimpleAUHost({url, "token"})); c.setShowMode(false);
        playOneFrame(c); QVERIFY(!c.configureSimpleAUHost({url, "token"})); c.stopAll();
        const auto revision = c.projectRevision();
        QVERIFY(c.configureSimpleAUHost({url, "TestSecret_123"}));
        QCOMPARE(c.projectRevision(), revision); QVERIFY(!c.dirty);
        QCOMPARE(c.simpleAUHost().url, url);
        QVERIFY(!c.status.contains("TestSecret"));
        QSettings settings;
        for (const auto& k : settings.allKeys()) QVERIFY(!settings.value(k).toString().contains("TestSecret"));
        Controller reopened;
        QCOMPARE(reopened.simpleAUHost().url, url);
        QVERIFY(reopened.simpleAUHost().token.isEmpty());
        QVERIFY(!reopened.preflight(false).join(" ").contains("SimpleAUHost"));
        auto p = newProject();
        p.show.markers = {{"cue", "Tune", 0, false, CueTiming::Arrival, {}, {tune::tuneRequest(tune::TuneOn)}}};
        reopened.replace(p); QVERIFY(reopened.preflight(false).join(" ").contains("access token"));
        QVERIFY(!reopened.testHttp(p.show.markers[0].http));
        reopened.status.clear();
        playOneFrame(reopened); QTRY_VERIFY(reopened.status.contains("access token"));
        QCOMPARE(reopened.transport.state(), State::Playing); reopened.stopAll();
    }
    void rememberedTokensStayScopedAndCanBeRotatedOrForgotten() {
        QMap<QString, QByteArray> tokens;
        bool locked = false;
        const tune::CredentialStore store{
            [&](const QString& url) { return locked ? QByteArray{} : tokens.value(url); },
            [&](const QString& url, const QByteArray& value) {
                if (locked) return false;
                if (value.isEmpty()) tokens.remove(url);
                else tokens.insert(url, value);
                return true;
            }};
        const tune::Connection local;
        const tune::Connection first{"http://192.0.2.34:52719", "SecretOne", true};
        const tune::Connection second{"http://192.0.2.53:52719", "SecretTwo", true};
        QVERIFY(tune::saveConnection(local, first, store).applied);
        QVERIFY(tune::loadConnection(store) == first);
        QSettings prefs;
        for (const auto& k : prefs.allKeys()) QVERIFY(!prefs.value(k).toString().contains("Secret"));
        // A changed URL preference must never redirect a stored token.
        prefs.setValue("simpleAUHost/url", second.url);
        QVERIFY(tune::loadConnection(store).token.isEmpty());
        prefs.setValue("simpleAUHost/url", first.url);
        auto rotated = first; rotated.token = "SecretRotated";
        QVERIFY(tune::saveConnection(first, rotated, store).applied);
        QVERIFY(tune::loadConnection(store) == rotated);
        QVERIFY(tune::saveConnection(rotated, second, store).applied);
        QCOMPARE(tokens.size(), 1); QVERIFY(!tokens.contains(first.url));
        auto session = second; session.remember = false;
        QVERIFY(tune::saveConnection(second, session, store).applied);
        QVERIFY(tokens.empty()); QVERIFY(tune::loadConnection(store).token.isEmpty());
        locked = true;
        QVERIFY(!tune::saveConnection(session, first, store).applied);
        QCOMPARE(tune::loadConnection(store).url, session.url);
        locked = false;
        QVERIFY(tune::saveConnection(session, first, store).applied);
        locked = true;
        const auto unavailable = tune::loadConnection(store);
        QVERIFY(unavailable.token.isEmpty() && !unavailable.error().isEmpty());
        const auto reset = tune::saveConnection(unavailable, local, store);
        QVERIFY(reset.applied && reset.message.contains("could not be deleted"));
        locked = false;
        QVERIFY(tune::loadConnection(store) == local);
    }
    void presetsTravelWithoutConnectionSecretsAndOldShowsStillWork() {
        auto p = newProject();
        auto preset = tune::tuneRequest(tune::TuneOn);
        auto custom = preset; custom.simpleAUHost = false;
        p.show.markers = {{"cue", "Both", 1, true, CueTiming::Resume, {192, 4}, {preset, custom}}};
        Controller c;
        c.replace(p);
        const auto before = projectJson(c.project);
        QVERIFY(c.configureSimpleAUHost({"http://192.0.2.1:52719", "TestSecret_123"}));
        const auto bytes = QJsonDocument(projectJson(c.project)).toJson();
        QVERIFY(!bytes.contains("TestSecret") && !bytes.contains("192.0.2.1"));
        QCOMPARE(projectJson(c.project), before);
        QTemporaryDir tmp; QVERIFY(tmp.isValid());
        const auto pack = tmp.filePath("both.savpack");
        writeProjectPackage(c.project, pack);
        QVERIFY(readProject(pack).show.markers == p.show.markers);
        auto legacy = before;
        auto marker = before["markers"].toArray().at(0).toObject();
        auto request = marker["http"].toArray().at(0).toObject();
        request.remove("simpleAUHost");
        marker["http"] = QJsonArray{request}; legacy["markers"] = QJsonArray{marker};
        const auto loaded = parseProject(QJsonDocument(legacy).toJson(), tmp.path());
        QVERIFY(loaded.show.markers.at(0).http.at(0).simpleAUHost);
        request["simpleAUHost"] = true;
        request["url"] = "https://other.example/api/v1/actions/tune/enabled";
        marker["http"] = QJsonArray{request}; legacy["markers"] = QJsonArray{marker};
        QVERIFY_THROWS_EXCEPTION(std::runtime_error, parseProject(QJsonDocument(legacy).toJson(), tmp.path()));
        auto invalid = preset; invalid.body = R"({"enabled":true,"other":42})";
        QVERIFY(!c.testHttp({invalid}));
        invalid = preset; invalid.url = "https://other.example/api/v1/actions/tune/enabled";
        QVERIFY(!c.testHttp({invalid}));
    }
    void bearerOnlyReachesPresetsAndFollowsBothKeyPosts() {
        Receiver receiver; QVERIFY(receiver.listen(QHostAddress::LocalHost));
        Receiver other; QVERIFY(other.listen(QHostAddress::LocalHost));
        const auto url = QString::fromStdString(receiver.url(""));
        const auto stage = tune::tuneRequest(tune::StageKey, "f#", "minor");
        const auto apply = tune::tuneRequest(tune::ApplyKey);
        Controller c; auto p = newProject();
        p.show.markers = {{"tune", "Wait", 0, true, CueTiming::Resume, {}, {stage, apply,
            {"POST", receiver.url("/api/v1/actions/tune/apply"), "{}"}, {"PATCH", other.url("/light"), "{}"}}}};
        c.replace(p);
        QVERIFY(c.configureSimpleAUHost({url, "DemoToken_Z"}));
        playOneFrame(c); QCOMPARE(c.transport.state(), State::Held);
        QTest::qWait(20); QVERIFY(receiver.calls.empty());
        playOneFrame(c); QTRY_COMPARE(receiver.calls.size(), 1);
        QCOMPARE(receiver.calls[0].line, "POST /api/v1/actions/tune/staged-key HTTP/1.1");
        QCOMPARE(receiver.calls[0].body, QByteArray::fromStdString(stage.body));
        QCOMPARE(receiver.calls[0].authorization, "Bearer DemoToken_Z"); receiver.reply(0);
        QTRY_COMPARE(receiver.calls.size(), 2);
        QCOMPARE(receiver.calls[1].line, "POST /api/v1/actions/tune/apply HTTP/1.1");
        QCOMPARE(receiver.calls[1].authorization, "Bearer DemoToken_Z"); receiver.reply(1);
        QTRY_COMPARE(receiver.calls.size(), 3); QVERIFY(receiver.calls[2].authorization.isEmpty()); receiver.reply(2);
        QTRY_COMPARE(other.calls.size(), 1); QVERIFY(other.calls[0].authorization.isEmpty()); other.reply(0);
        c.stopAll();
        QVERIFY(c.testHttp({stage, apply})); QTRY_COMPARE(receiver.calls.size(), 4);
        QCOMPARE(receiver.calls[3].authorization, "Bearer DemoToken_Z");
        receiver.reply(3, 401, "WWW-Authenticate: Bearer\r\n");
        QTRY_VERIFY(c.status.contains("401")); QVERIFY(c.status.contains("access token")); QVERIFY(!c.status.contains("DemoToken"));
        QCOMPARE(receiver.calls.size(), 4);
        QVERIFY(c.configureSimpleAUHost({url, "Replacement"}));
        QVERIFY(c.testHttp({stage, apply})); QTRY_COMPARE(receiver.calls.size(), 5);
        QCOMPARE(receiver.calls[4].authorization, "Bearer Replacement");
        receiver.reply(4, 307, "Location: " + QByteArray::fromStdString(other.url("/redirect")) + "\r\n");
        QTRY_VERIFY(c.status.contains("redirect")); QCOMPARE(other.calls.size(), 1); QCOMPARE(receiver.calls.size(), 5);
        QVERIFY(c.configureSimpleAUHost({url, {}})); QVERIFY(c.testHttp({apply}));
        QTRY_COMPARE(receiver.calls.size(), 6); QVERIFY(receiver.calls[5].authorization.isEmpty()); receiver.reply(5);
    }
    void changingHostCancelsPendingActionsAndNeverForwardsTheOldToken() {
        Receiver first, second;
        QVERIFY(first.listen(QHostAddress::LocalHost)); QVERIFY(second.listen(QHostAddress::LocalHost));
        Transport transport; HttpOutput output(transport);
        const auto stage = tune::tuneRequest(tune::StageKey, "d", "major");
        const auto apply = tune::tuneRequest(tune::ApplyKey);
        output.setConnection({QString::fromStdString(first.url("")), "FirstToken"}, {});
        QVERIFY(output.test({stage, apply})); QTRY_COMPARE(first.calls.size(), 1);
        QCOMPARE(first.calls[0].authorization, "Bearer FirstToken");
        output.setConnection({QString::fromStdString(second.url("")), "SecondToken"}, {});
        QTRY_VERIFY(!first.calls[0].socket || first.calls[0].socket->state() == QAbstractSocket::UnconnectedState);
        QSignalSpy messages(&output, &HttpOutput::message);
        auto forged = apply; forged.url = first.url("/api/v1/actions/tune/apply");
        QVERIFY(output.test({forged})); QTRY_COMPARE(messages.size(), 1);
        QVERIFY(messages.takeFirst()[0].toString().contains("Invalid SimpleAUHost"));
        QVERIFY(second.calls.empty()); QCOMPARE(first.calls.size(), 1);
        QVERIFY(output.test({stage, apply})); QTRY_COMPARE(second.calls.size(), 1);
        QCOMPARE(second.calls[0].line, "POST /api/v1/actions/tune/staged-key HTTP/1.1");
        QCOMPARE(second.calls[0].authorization, "Bearer SecondToken"); second.reply(0);
        QTRY_COMPARE(second.calls.size(), 2);
        QCOMPARE(second.calls[1].line, "POST /api/v1/actions/tune/apply HTTP/1.1");
        QCOMPARE(second.calls[1].authorization, "Bearer SecondToken"); second.reply(1);
        QTRY_COMPARE(messages.size(), 1); QVERIFY(messages.takeFirst()[0].toString().contains("HTTP 200"));
        QCOMPARE(first.calls.size(), 1);
    }
    void armingReplacesATestOnlyWorker() {
        Receiver receiver; QVERIFY(receiver.listen(QHostAddress::LocalHost));
        Transport transport; HttpOutput output(transport);
        auto show = std::make_shared<Show>();
        show->markers = {{"cue", "Live", 0, false, CueTiming::Arrival, {}, {{"POST", receiver.url("/live"), "{}"}}}};
        transport.configure(show);
        QVERIFY(output.test({{"POST", receiver.url("/test"), "{}"}}));
        QTRY_COMPARE(receiver.calls.size(), 1);
        output.arm(show);
        QTRY_VERIFY(!receiver.calls[0].socket || receiver.calls[0].socket->state() == QAbstractSocket::UnconnectedState);
        QVERIFY(transport.command({Action::Play})); transport.render(nullptr, 1, 0);
        QTRY_COMPARE(receiver.calls.size(), 2);
        QCOMPARE(receiver.calls[1].line, "POST /live HTTP/1.1"); receiver.reply(1);
    }
    void hostSettingsTestTheDraftWithoutChangingTheShow() {
        Receiver receiver; QVERIFY(receiver.listen(QHostAddress::LocalHost));
        const auto origin = QString::fromStdString(receiver.url(""));
        Controller c;
        SimpleAUHostSettings settings(c); settings.show();
        auto* url = settings.findChild<QLineEdit*>("simpleAUHostUrl");
        auto* token = settings.findChild<QLineEdit*>("simpleAUHostToken");
        auto* remember = settings.findChild<QCheckBox*>("rememberSimpleAUHostToken");
        auto* test = settings.findChild<QPushButton*>("testSimpleAUHost");
        auto* apply = settings.findChild<QPushButton*>("applySimpleAUHost");
        auto* local = settings.findChild<QPushButton*>("simpleAUHostLocal");
        auto* feedback = settings.findChild<QLabel*>("simpleAUHostFeedback");
        QVERIFY(url && token && test && apply && local && remember && feedback);
        QCOMPARE(token->echoMode(), QLineEdit::Password); QVERIFY(!remember->isChecked());
        QCOMPARE(url->text(), tune::localUrl); QVERIFY(test->isEnabled()); QVERIFY(!apply->isEnabled());
        url->setText("192.0.2.34"); QVERIFY(!test->isEnabled()); QVERIFY(!apply->isEnabled());
        token->setText("SecretFromAnotherMac"); QVERIFY(test->isEnabled()); QVERIFY(apply->isEnabled());
        if (remember->isEnabled()) remember->click();
        url->setText(origin + "/"); QVERIFY(token->text().isEmpty()); QVERIFY(!remember->isChecked());
        token->setText("DemoToken_Z"); test->click();
        QTRY_COMPARE(receiver.calls.size(), 1);
        QCOMPARE(receiver.calls[0].line, "GET /api/v1/health HTTP/1.1");
        QCOMPARE(receiver.calls[0].authorization, "Bearer DemoToken_Z");
        QVERIFY(receiver.calls[0].body.isEmpty());
        receiver.reply(0, 401, "WWW-Authenticate: Bearer\r\n");
        QTRY_VERIFY(feedback->text().contains("401")); QVERIFY(!feedback->text().contains("DemoToken"));
        token->setText("NewToken"); test->click(); QTRY_COMPARE(receiver.calls.size(), 2);
        QCOMPARE(receiver.calls[1].authorization, "Bearer NewToken");
        receiver.reply(1, 200, {}, R"({"ok":true})");
        QTRY_VERIFY(feedback->text().contains("health response"));
        test->click(); QTRY_COMPARE(receiver.calls.size(), 3);
        receiver.reply(2, 200, {}, R"({"ok":true,"apiVersion":2,"appMode":"multiTrack"})");
        QTRY_VERIFY(feedback->text().contains("Connected to SimpleAUHost"));
        QCOMPARE(c.simpleAUHost().url, tune::localUrl); QVERIFY(c.simpleAUHost().token.isEmpty());
        QCOMPARE(tune::loadConnection().url, tune::localUrl);
        QSignalSpy changed(&c, &Controller::simpleAUHostChanged);
        apply->click();
        QCOMPARE(changed.count(), 1); QCOMPARE(url->text(), origin);
        QCOMPARE(c.simpleAUHost().url, origin); QCOMPARE(c.simpleAUHost().token, "NewToken");
        QVERIFY(!apply->isEnabled()); QVERIFY(!c.dirty);
        QCOMPARE(tune::loadConnection().url, origin); QVERIFY(tune::loadConnection().token.isEmpty());
        test->click(); QTRY_COMPARE(receiver.calls.size(), 4);
        local->click();
        QTRY_VERIFY(!receiver.calls[3].socket || receiver.calls[3].socket->state() == QAbstractSocket::UnconnectedState);
        QVERIFY(token->text().isEmpty()); QVERIFY(test->isEnabled()); QVERIFY(apply->isEnabled());
        QCOMPARE(c.simpleAUHost().url, origin);
        apply->click(); QCOMPARE(changed.count(), 2); QCOMPARE(c.simpleAUHost().url, tune::localUrl);
        QVERIFY(c.simpleAUHost().token.isEmpty()); QVERIFY(!c.dirty);
    }
    void pendingHealthChecksStopOnFailedApplyLockAndClose() {
        Receiver receiver; QVERIFY(receiver.listen(QHostAddress::LocalHost));
        Controller c;
        auto settings = std::make_unique<SimpleAUHostSettings>(c);
        settings->show();
        auto* url = settings->findChild<QLineEdit*>("simpleAUHostUrl");
        auto* test = settings->findChild<QPushButton*>("testSimpleAUHost");
        auto* apply = settings->findChild<QPushButton*>("applySimpleAUHost");
        auto* feedback = settings->findChild<QLabel*>("simpleAUHostFeedback");
        QVERIFY(url && test && apply && feedback);
        url->setText(QString::fromStdString(receiver.url("")));
        test->click(); QTRY_COMPARE(receiver.calls.size(), 1);
        c.setShowMode(true); apply->click();
        QTRY_VERIFY(!receiver.calls[0].socket || receiver.calls[0].socket->state() == QAbstractSocket::UnconnectedState);
        QVERIFY(feedback->text().contains("Leave show mode")); QVERIFY(test->isEnabled());
        QCOMPARE(c.simpleAUHost().url, tune::localUrl);
        c.setShowMode(false);
        test->click(); QTRY_COMPARE(receiver.calls.size(), 2);
        settings->setEnabled(false);
        QTRY_VERIFY(!receiver.calls[1].socket || receiver.calls[1].socket->state() == QAbstractSocket::UnconnectedState);
        settings->setEnabled(true); QVERIFY(test->isEnabled());
        test->click(); QTRY_COMPARE(receiver.calls.size(), 3);
        settings.reset();
        QTRY_VERIFY(!receiver.calls[2].socket || receiver.calls[2].socket->state() == QAbstractSocket::UnconnectedState);
        QCOMPARE(c.simpleAUHost().url, tune::localUrl);
    }
    void hostShortcutAndInspectorUseTheActiveConnection() {
        MainWindow window; auto& c = window.controller(); auto p = newProject();
        const auto preset = tune::tuneRequest(tune::TuneOn);
        p.show.markers = {{"cue", "Tune", 24, true, CueTiming::Arrival, {}, {preset}}};
        c.replace(p); window.show();
        window.findChild<Timeline*>()->selectMarker("cue");
        auto* editor = window.findChild<HttpCueEditor*>();
        auto* host = window.findChild<QPushButton*>("httpHostSettings");
        auto* hint = window.findChild<QLabel*>("httpPreview");
        auto* type = window.findChild<QComboBox*>("httpRequestType");
        auto* url = window.findChild<QLineEdit*>("httpUrl");
        auto* body = window.findChild<QPlainTextEdit*>("httpJsonBody");
        QVERIFY(editor && host && hint && type && url && body);
        QVERIFY(host->isVisible()); QVERIFY(hint->text().contains("127.0.0.1"));
        bool revealed = false;
        QTimer probe;
        connect(&probe, &QTimer::timeout, &window, [&] {
            auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
            if (!dialog || !dialog->isVisible()) return;
            probe.stop();
            auto* scroll = dialog->findChild<QScrollArea*>();
            auto* address = dialog->findChild<QLineEdit*>("simpleAUHostUrl");
            auto* token = dialog->findChild<QLineEdit*>("simpleAUHostToken");
            auto* apply = dialog->findChild<QPushButton*>("applySimpleAUHost");
            if (scroll && address && token && apply) {
                auto* view = scroll->viewport();
                // Device discovery can outlast a fixed timer. Wait for the queued scroll after the dialog opens.
                revealed = QTest::qWaitFor([&] {
                    return address->isVisible() && view->rect().contains(address->mapTo(view, address->rect().center()));
                }, 2000);
                address->setText("192.0.2.34"); token->setText("DemoToken_Z"); apply->click();
            }
            dialog->reject();
        });
        probe.start(10); host->click(); QVERIFY(revealed);
        const QString target = "http://192.0.2.34:52719/api/v1/actions/tune/enabled";
        QVERIFY(hint->text().contains("192.0.2.34:52719")); QVERIFY(hint->toolTip().contains(target));
        QVERIFY(!hint->toolTip().contains("DemoToken"));
        choose(type, type->findText("Custom JSON"));
        QCOMPARE(url->text(), target); QVERIFY(editor->requests().front() == preset); QVERIFY(!c.dirty);
        QVERIFY(c.configureSimpleAUHost({"http://192.0.2.45:52719", "NewToken"}));
        QVERIFY(url->text().contains("192.0.2.45")); QVERIFY(editor->requests().front() == preset);
        body->setPlainText(R"({"enabled":false})");
        QVERIFY(!editor->requests().front().simpleAUHost); QVERIFY(host->isHidden());
        const auto literal = url->text();
        QVERIFY(c.configureSimpleAUHost({})); QCOMPARE(url->text(), literal);
        QVERIFY(!hint->toolTip().contains("NewToken"));
        c.dirty = false;
    }
    void filesAndPackagesKeepRequestsAndLegacyMidi() {
        QTemporaryDir dir; QVERIFY(dir.isValid());
        auto project = newProject();
        project.show.markers = {{"cue", "Tune", 12, true, CueTiming::Resume, {0xc0, 7}}};
        const auto legacy = projectJson(project);
        QVERIFY(!legacy["markers"].toArray().at(0).toObject().contains("http"));
        const auto old = parseProject(QJsonDocument(legacy).toJson(), dir.path());
        QVERIFY(old.show.markers == project.show.markers);
        project.show.markers.front().http = {{"PUT", "https://example.test/tune?input=1", R"({"key":"F♯", "gain":0.301})"},
                                             {"POST", "http://127.0.0.1:52719/api/v1/actions/tune/apply", "{}"}};
        const auto path = dir.filePath("http.savshow"), pack = dir.filePath("http.savpack");
        writeProject(project, path);
        writeProjectPackage(project, pack);
        QVERIFY(readProject(path).show.markers == project.show.markers);
        QVERIFY(readProject(pack).show.markers == project.show.markers);
        auto manifest = projectJson(project);
        auto marker = manifest["markers"].toArray().at(0).toObject();
        for (auto bad : QJsonArray{false, "request", QJsonArray{1}, QJsonArray{QJsonObject{{"method", "POST"}, {"url", 1}, {"body", "{}"}}},
                QJsonArray{QJsonObject{{"method", "POST"}, {"url", "http://example.test"}, {"body", QJsonObject{}}}},
                QJsonArray{QJsonObject{{"method", "POST"}, {"url", "http://example.test"}, {"body", "not-json"}}}}) {
            marker.insert("http", bad); manifest.insert("markers", QJsonArray{marker});
            QVERIFY_THROWS_EXCEPTION(std::runtime_error, parseProject(QJsonDocument(manifest).toJson(), dir.path()));
        }
    }
    void validatesBeforeArmingOrTesting() {
        const std::string url = "https://example.test/control";
        for (const auto* body : {"{}", "[1,2]", "true", "3.141592653589793", "null", R"("test")", "{\"key\":\"\\\"\\\\\\n\\t\\u001b...\"}"})
            QVERIFY(httpRequestError({"PATCH", url, body}).isEmpty());
        for (const auto* bad : {R"({"key":"\q"})", "\"newline\n\"", "[.1]", "1.", "1.e2", "3 4"})
            QVERIFY(!httpRequestError({"POST", url, bad}).isEmpty());
        for (const auto* bad : {"", "a", "file:///tmp/x", "ftp://example.test", "https://", "http://a:0/", "http://user:pass@host", "http://host/#part"})
            QVERIFY(!httpRequestError({"POST", bad, "{}"}).isEmpty());
        Controller c; auto p = newProject(); p.show.markers.push_back({"cue", "Bad"});
        c.replace(p);
        for (const HttpRequest& r : std::vector<HttpRequest>{{"OTHER", url, "{}"}, {"PUT", url, ""}, {"POST", url, "{} , []"}, {"POST", url, "{"}}) {
            QVERIFY(!c.edit([&](Project& next) { next.show.markers.front().http = {r}; }));
            QVERIFY(!c.testHttp({r}));
            QVERIFY(c.project.show.markers.front().http.empty());
        }
        QCOMPARE(c.undoCount(), std::size_t{0});
    }
    void openingAndPreflightOnlyDescribeHttpCues() {
        Receiver receiver; QVERIFY(receiver.listen(QHostAddress::LocalHost));
        QTemporaryDir dir; QVERIFY(dir.isValid());
        auto p = newProject();
        p.show.markers = {{"cue", "Lights", 0, false, CueTiming::Arrival, {}, {{"POST", receiver.url("/test"), "{}"}}}};
        const auto pack = dir.filePath("http.savpack"), recovery = dir.filePath("http.savshow.autosave");
        writeProjectPackage(p, pack); writeProject(p, recovery);
        MainWindow window; auto& c = window.controller();
        for (const auto& path : {pack, recovery}) {
            window.openPath(path);
            QTRY_VERIFY_WITH_TIMEOUT(!c.busy, 15000);
            QVERIFY(c.status.contains("HTTP"));
            QVERIFY(c.status.contains(path == pack ? "Opened package" : "Recovered autosave"));
            QCOMPARE(c.project.show.httpCueCount(), size_t{1});
            QVERIFY(!c.needsMidi()); c.preflight(false);
            QTest::qWait(30); QVERIFY(receiver.calls.empty());
            c.dirty = false;
        }
    }
    void arrivalAndContinueSendExactJsonInOrder() {
        Receiver receiver; QVERIFY(receiver.listen(QHostAddress::LocalHost));
        Controller c; auto p = newProject();
        const std::string body = R"({ "scene": "Bühne 🎭", "id": 941000000000000001 })";
        p.show.markers = {{"a", "Scene", 2, false, CueTiming::Arrival, {}, {{"PATCH", receiver.url("/scene?fade=1"), body}}},
                          {"b", "Tune", 2, true, CueTiming::Resume, {}, {{"POST", receiver.url("/stage"), R"({"root":"db"})"},
                                                                          {"POST", receiver.url("/apply"), "{}"}}}};
        c.replace(p); QVERIFY(!c.needsMidi());
        QVERIFY(c.seek(2)); QTest::qWait(25); QCOMPARE(receiver.calls.size(), 0);
        c.setShowMode(true);
        playOneFrame(c); QCOMPARE(c.transport.state(), State::Held);
        QTRY_COMPARE(receiver.calls.size(), 1);
        QCOMPARE(receiver.calls[0].line, "PATCH /scene?fade=1 HTTP/1.1");
        QVERIFY(receiver.calls[0].headers.contains("content-type: application/json"));
        QCOMPARE(receiver.calls[0].body, QByteArray::fromStdString(body));
        // A slow unrelated request cannot stall Continue or another cue.
        playOneFrame(c); QCOMPARE(c.transport.state(), State::Playing);
        QTRY_COMPARE(receiver.calls.size(), 2);
        QCOMPARE(receiver.calls[1].line, "POST /stage HTTP/1.1");
        QCOMPARE(receiver.calls[1].body, R"({"root":"db"})");
        c.transport.render(nullptr, 20, 0); QTest::qWait(30); QCOMPARE(receiver.calls.size(), 2);
        receiver.reply(1, 200, "Set-Cookie: token=private\r\n");
        QTRY_COMPARE(receiver.calls.size(), 3);
        QCOMPARE(receiver.calls[2].line, "POST /apply HTTP/1.1");
        QCOMPARE(receiver.calls[2].body, "{}");
        QVERIFY(!receiver.calls[2].headers.contains("cookie:"));
        receiver.reply(2); receiver.reply(0);
        QTest::qWait(25); QCOMPARE(receiver.calls.size(), 3);
        c.stopAll();
    }
    void errorsAndRedirectsNeverApplyOrStopPlayback() {
        Receiver receiver; QVERIFY(receiver.listen(QHostAddress::LocalHost));
        Controller c; auto p = newProject();
        p.show.markers = {{"a", "Stage", 0, false, CueTiming::Arrival, {}, {{"POST", receiver.url("/stage"), "{}"}, {"POST", receiver.url("/apply"), "{}"}}}};
        c.replace(p);
        for (const int code : {400, 503, 307}) {
            const auto before = receiver.calls.size();
            QVERIFY(c.seek(0)); playOneFrame(c);
            QTRY_COMPARE(receiver.calls.size(), before + 1);
            receiver.reply(before, code, code == 307 ? "Location: /wrong\r\n" : "");
            QTRY_VERIFY(c.status.contains(QString("HTTP %1").arg(code)));
            QVERIFY(c.status.contains("Stage")); QCOMPARE(c.transport.state(), State::Playing);
            QCOMPARE(receiver.calls.size(), before + 1);
            c.stopAll();
        }
    }
    void simultaneousTuneCuesKeepTheirOrderWhileOtherDevicesRun() {
        Receiver receiver; QVERIFY(receiver.listen(QHostAddress::LocalHost));
        Controller c; auto p = newProject();
        const auto base = receiver.url("/api/v1/actions/tune/");
        p.show.markers = {{"a", "Key", 0, false, CueTiming::Arrival, {}, {
                              {"POST", base + "staged-key", R"({"root":"b","scaleMode":"minor"})"}, {"POST", base + "apply", "{}"},
                              {"PATCH", receiver.url("/slow"), "{}"}}},
                          {"b", "Panic", 0, false, CueTiming::Arrival, {}, {{"POST", base + "panic", "{}"}}},
                          {"c", "Lights", 0, false, CueTiming::Arrival, {}, {{"PATCH", receiver.url("/lights"), "{}"}}}};
        c.replace(p); playOneFrame(c);
        QTRY_COMPARE(receiver.calls.size(), 2);
        const int stage = receiver.calls[0].line.contains("/staged-key ") ? 0 : 1;
        QVERIFY(receiver.calls[stage].line.contains("/staged-key "));
        QVERIFY(receiver.calls[1 - stage].line.contains("/lights "));
        receiver.reply(stage);
        QTRY_COMPARE(receiver.calls.size(), 3); QVERIFY(receiver.calls[2].line.contains("/apply "));
        receiver.reply(2);
        // A slow trailing request on the first cue must no longer hold up Panic.
        QTRY_COMPARE_WITH_TIMEOUT(receiver.calls.size(), 5, 1200);
        const auto lastTwo = receiver.calls[3].line + receiver.calls[4].line;
        QVERIFY(lastTwo.contains("/panic ")); QVERIFY(lastTwo.contains("/slow "));
        receiver.reply(3); receiver.reply(4); receiver.reply(1 - stage);
        c.stopAll();
    }
    void queuedTuneCueExpiresWithoutSendingALateKeyChange() {
        Receiver receiver; QVERIFY(receiver.listen(QHostAddress::LocalHost));
        Controller c; auto p = newProject();
        const auto base = receiver.url("/api/v1/actions/tune/");
        p.show.markers = {{"a", "Busy", 0, false, CueTiming::Arrival, {}, {
                              {"POST", base + "staged-key", "{}"}, {"POST", base + "apply", "{}"}}},
                          {"b", "Late", 0, false, CueTiming::Arrival, {}, {{"POST", base + "panic", "{}"}}}};
        c.replace(p); playOneFrame(c);
        QTRY_COMPARE(receiver.calls.size(), 1);
        // The second step gets its own deadline while the next cue keeps its original one.
        QTest::qWait(250); receiver.reply(0);
        QTRY_COMPARE(receiver.calls.size(), 2);
        QVERIFY(receiver.calls[1].line.contains("/apply "));
        QSignalSpy messages(&c, &Controller::message);
        QTRY_VERIFY_WITH_TIMEOUT(std::any_of(messages.cbegin(), messages.cend(), [](const auto& args) {
            const auto text = args[0].toString();
            return text.contains("Late") && text.contains("timed out waiting to send");
        }), 5000);
        QCOMPARE(receiver.calls.size(), 2); QCOMPARE(c.transport.state(), State::Playing);
        QVERIFY(c.stopAll());
    }
    void burstsQueueWhileNetworkSlotsAreBusy() {
        Receiver receiver; QVERIFY(receiver.listen(QHostAddress::LocalHost)); receiver.autoReply = true;
        Controller c; auto p = newProject();
        for (int i = 0; i < 48; ++i)
            p.show.markers.push_back({std::to_string(i), "Scene", 0, false, CueTiming::Arrival, {},
                                      {{"POST", receiver.url("/scene"), std::to_string(i)}}});
        c.replace(p); playOneFrame(c);
        QTRY_COMPARE(receiver.calls.size(), 48);
        QSet<QByteArray> seen;
        for (const auto& call : receiver.calls) seen.insert(call.body);
        QCOMPARE(seen.size(), 48);
        c.stopAll();
    }
    void stopSeekAndReplaceDiscardPendingRequests() {
        Receiver receiver; QVERIFY(receiver.listen(QHostAddress::LocalHost));
        Controller c; auto p = newProject();
        p.show.markers = {{"a", "Stage", 0, false, CueTiming::Arrival, {}, {{"POST", receiver.url("/stage"), "{}"}, {"POST", receiver.url("/apply"), "{}"}}}};
        for (int i = 0; i < 3; ++i) {
            c.replace(p); playOneFrame(c);
            QTRY_COMPARE(receiver.calls.size(), i + 1);
            if (i == 0) QVERIFY(c.stopAll());
            if (i == 1) QVERIFY(c.seek(24));
            if (i == 2) c.replace(newProject());
            QTRY_COMPARE(receiver.calls[i].socket->state(), QAbstractSocket::UnconnectedState);
            QCOMPARE(receiver.calls.size(), i + 1);
        }
    }
    void guidedTuneActionsMatchSimpleAuHost() {
        MainWindow window; auto& c = window.controller(); auto p = newProject();
        p.show.markers = {{"cue", "Wait for band", 12, true, CueTiming::Arrival, {0xc0, 4}}, {"other", "Other"}};
        c.replace(p); window.show();
        auto* timeline = window.findChild<Timeline*>(); timeline->selectMarker("cue");
        auto* type = window.findChild<QComboBox*>("httpRequestType");
        auto* preset = window.findChild<QComboBox*>("httpTunePreset");
        auto* root = window.findChild<QComboBox*>("httpTuneRoot");
        auto* scale = window.findChild<QComboBox*>("httpTuneScale");
        auto* timing = window.findChild<QComboBox*>("midiCueTiming");
        auto* midi = window.findChild<QComboBox*>("midiMessageType");
        auto* editor = window.findChild<HttpCueEditor*>();
        QVERIFY(type && preset && root && scale && timing && midi && editor);
        QCOMPARE(type->currentText(), "No request");
        choose(type, type->findText("SimpleAUHost"));
        choose(root, root->findData("db")); choose(scale, scale->findData("minor"));
        choose(timing, 1);
        const std::string base = "http://127.0.0.1:52719/api/v1/actions/tune/";
        const HttpRequest stage{"POST", base + "staged-key", R"({"root":"db","scaleMode":"minor"})", true};
        const HttpRequest apply{"POST", base + "apply", "{}", true};
        const auto cue = [&]() -> const Marker& { return c.project.show.markers[0]; };
        const std::vector<HttpRequest> change{stage, apply};
        QCOMPARE(cue().timing, CueTiming::Resume);
        QVERIFY(cue().http == change); QVERIFY(cue().message == p.show.markers[0].message);
        QVERIFY(httpSummary(change).contains("D♭ minor"));
        timeline->selectMarker("other"); QCOMPARE(type->currentText(), "No request");
        timeline->selectMarker("cue"); QCOMPARE(type->currentText(), "SimpleAUHost"); QCOMPARE(preset->currentText(), "Set key now");
        QCOMPARE(root->currentData().toString(), "db"); QCOMPARE(scale->currentData().toString(), "minor");
        const auto edits = c.undoCount();
        choose(type, type->findText("Custom JSON"));
        auto* step = window.findChild<QComboBox*>("httpStep");
        auto* url = window.findChild<QLineEdit*>("httpUrl");
        QVERIFY(step && url); QCOMPARE(step->count(), 2);
        QVERIFY(step->itemText(0).contains("D♭ minor")); QVERIFY(step->itemText(1).contains("Apply staged key"));
        QCOMPARE(url->text().toStdString(), stage.url);
        choose(step, 1); QCOMPARE(url->text().toStdString(), apply.url);
        QVERIFY(cue().http == change); QVERIFY(editor->requests() == change); QCOMPARE(c.undoCount(), edits);
        timeline->selectMarker("other"); timeline->selectMarker("cue");
        choose(midi, 0); QVERIFY(!c.needsMidi()); QVERIFY(cue().http == change);
        c.undo(); QVERIFY(c.needsMidi()); QVERIFY(cue().http == change);
        const auto check = [&](QString name, std::string path, std::string body) {
            choose(preset, preset->findText(name));
            const HttpRequest wanted{"POST", base + path, body, true};
            QCOMPARE(cue().http.size(), size_t{1});
            QVERIFY(cue().http.front() == wanted);
            timeline->selectMarker("other"); timeline->selectMarker("cue");
            QCOMPARE(preset->currentText(), name);
            QVERIFY(editor->requests() == cue().http);
        };
        check("Stage key only", "staged-key", stage.body);
        check("Apply staged key", "apply", "{}");
        check("Tune on", "enabled", R"({"enabled":true})");
        check("Tune off", "enabled", R"({"enabled":false})");
        check("Toggle tune", "toggle-enabled", "{}");
        check("Panic · Chromatic", "panic", "{}");
        check("Next song", "step-song", R"({"direction":1})");
        check("Previous song", "step-song", R"({"direction":-1})");
        check("Stage scale", "scale-mode", R"({"scaleMode":"major"})");
        check("Stage note", "note-letter", R"({"noteLetter":"c"})");
        check("Stage accidental", "accidental", R"({"accidental":"natural"})");
        choose(type, 0); QVERIFY(cue().http.empty()); QVERIFY(cue().message == p.show.markers[0].message);
        c.undo(); QCOMPARE(cue().http.size(), size_t{1});
        c.redo(); QVERIFY(cue().http.empty()); c.dirty = false;
    }
    void customEditorSavesValidDraftsAndTestsOnlyHttp() {
        Receiver receiver; QVERIFY(receiver.listen(QHostAddress::LocalHost));
        QTemporaryDir dir; MainWindow window; auto& c = window.controller(); auto p = newProject();
        p.show.markers = {{"cue", "Wait", 24, true, CueTiming::Resume, {0xc0, 4}}};
        c.replace(p, dir.filePath("http.savshow")); window.show(); window.activateWindow();
        window.findChild<Timeline*>()->selectMarker("cue");
        auto* type = window.findChild<QComboBox*>("httpRequestType");
        auto* url = window.findChild<QLineEdit*>("httpUrl");
        auto* method = window.findChild<QComboBox*>("httpMethod");
        auto* body = window.findChild<QPlainTextEdit*>("httpJsonBody");
        auto* test = window.findChild<QPushButton*>("testHttpRequest");
        auto* preview = window.findChild<QLabel*>("httpPreview");
        auto* add = window.findChild<QPushButton*>("addHttpRequest");
        auto* step = window.findChild<QComboBox*>("httpStep");
        auto* preset = window.findChild<QComboBox*>("httpTunePreset");
        QVERIFY(type && url && method && body && test && preview && add && step && preset);
        const auto cue = [&]() -> const Marker& { return c.project.show.markers[0]; };
        choose(type, type->findText("Custom JSON")); QVERIFY(!test->isEnabled());
        url->setFocus(); QTest::keyClicks(url, QString::fromStdString(receiver.url("/trigger"))); QTest::keyClick(url, Qt::Key_Return);
        QCOMPARE(cue().http.size(), size_t{1});
        choose(method, method->findText("PATCH"));
        body->setFocus(); body->setPlainText("{broken"); QTest::keyClick(body, Qt::Key_Space);
        QVERIFY(preview->text().contains("JSON")); QVERIFY(!test->isEnabled());
        QCOMPARE(cue().http.front().body, std::string("{}")); QCOMPARE(c.transport.state(), State::Stopped);
        body->setPlainText(R"({"level": 1.5})");
        QVERIFY(test->isEnabled()); test->click();
        QTRY_COMPARE(receiver.calls.size(), 1);
        QCOMPARE(receiver.calls[0].body, R"({"level": 1.5})");
        QCOMPARE(receiver.calls[0].line, "PATCH /trigger HTTP/1.1"); receiver.reply(0);
        QTRY_VERIFY(c.status.contains("HTTP 200"));
        QVERIFY(!c.midi.connected()); QVERIFY(cue().message == p.show.markers[0].message);
        QCOMPARE(c.position(), Frame{0});
        const auto first = cue().http.front(); QCOMPARE(first.body, std::string(R"({"level": 1.5})"));
        add->click(); QCOMPARE(step->count(), 2);
        choose(type, type->findText("SimpleAUHost")); choose(preset, preset->findText("Tune on"));
        QVERIFY(step->itemText(0).contains("PATCH")); QVERIFY(step->itemText(1).contains("Tune on"));
        QCOMPARE(cue().http.size(), size_t{2}); QVERIFY(cue().http.front() == first);
        choose(step, 0); QCOMPARE(body->toPlainText(), QString::fromStdString(first.body));
        choose(step, 1); choose(type, 0); QCOMPARE(cue().http.size(), size_t{1}); QVERIFY(cue().http.front() == first);
        body->setFocus(); body->setPlainText("{"); url->setFocus(); QCoreApplication::processEvents();
        QVERIFY(cue().http.front() == first); QVERIFY(!test->isEnabled());
        choose(window.findChild<QComboBox*>("midiCueTiming"), 0);
        QCOMPARE(cue().timing, CueTiming::Arrival);
        QCOMPARE(body->toPlainText(), "{"); QVERIFY(preview->text().contains("last saved"));
        QVERIFY(cue().http.front() == first); QVERIFY(!test->isEnabled());
        body->setFocus(); body->setPlainText("[1, 2, \"A\u00a0B\"]");
        QAction* save = nullptr;
        for (auto* a : window.findChildren<QAction*>()) if (a->text() == "Save") save = a;
        QVERIFY(save); save->trigger();
        QCOMPARE(readProject(c.path).show.markers[0].http.at(0).body, std::string("[1, 2, \"A\u00a0B\"]"));
        c.setShowMode(true); QVERIFY(!test->isEnabled()); c.setShowMode(false);
        body->setFocus(); body->setPlainText("[3]");
        // Play commits the draft even when there is no MIDI device and startup is refused.
        QVERIFY(!c.play()); QCOMPARE(cue().http.front().body, std::string("[3]"));
        QCOMPARE(receiver.calls.size(), 1); c.dirty = false;
    }
#ifdef Q_OS_MACOS
    void combinedCueReachesVirtualMidiHttpAndOsc() {
        Receiver receiver; QVERIFY(receiver.listen(QHostAddress::LocalHost));
        QUdpSocket osc; QVERIFY(osc.bind(QHostAddress::LocalHost, 0));
        const auto port = "SimpleAVShow test " + QUuid::createUuid().toString(QUuid::WithoutBraces);
        std::unique_ptr<RtMidiIn> input;
        try {
            input = std::make_unique<RtMidiIn>(RtMidi::MACOSX_CORE, "SimpleAVShow cue test");
            input->openVirtualPort(port.toStdString());
        } catch (const RtMidiError&) { QSKIP("CoreMIDI is unavailable on this machine"); }
        Controller c; auto p = newProject();
        p.show.markers = {{"cue", "Launch", 0, true, CueTiming::Resume, {0xc0, 4}, {{"POST", receiver.url("/trigger"), "{}"}},
                           OscMessage{"127.0.0.1", osc.localPort(), "/go", "7"}}};
        c.replace(p);
        QTRY_VERIFY(c.midi.hasPortByName(port));
        QVERIFY2(c.configureMidiByName(port), qPrintable(c.status));
        playOneFrame(c); QCOMPARE(c.transport.state(), State::Held);
        std::vector<unsigned char> bytes;
        QTest::qWait(30); input->getMessage(&bytes); QVERIFY(bytes.empty()); QVERIFY(receiver.calls.empty()); QVERIFY(!osc.hasPendingDatagrams());
        playOneFrame(c);
        QTRY_COMPARE(receiver.calls.size(), 1);
        // No HTTP response yet. MIDI and OSC must already be deliverable.
        QTRY_VERIFY(osc.hasPendingDatagrams());
        QCOMPARE(osc.receiveDatagram().data(), QByteArray::fromHex("2f676f00 2c690000 00000007"));
        QTRY_VERIFY(([&] { if (bytes.empty()) input->getMessage(&bytes); return !bytes.empty(); })());
        QVERIFY(bytes == p.show.markers[0].message); QCOMPARE(receiver.calls[0].line, "POST /trigger HTTP/1.1");
        receiver.reply(0); c.transport.render(nullptr, 20, 0);
        QTest::qWait(30); input->getMessage(&bytes); QVERIFY(bytes.empty()); QCOMPARE(receiver.calls.size(), 1); QVERIFY(!osc.hasPendingDatagrams());
        c.stopAll(); QVERIFY(c.configureMidi(-1));
    }
#endif
    void testSendsRespectLocksAndTimeout() {
        Receiver receiver; QVERIFY(receiver.listen(QHostAddress::LocalHost));
        Controller c;
        const HttpRequest put{"PUT", receiver.url("/test"), "[1,2]"};
        c.setShowMode(true); QVERIFY(!c.testHttp({put}));
        c.setShowMode(false); playOneFrame(c); QVERIFY(!c.testHttp({put}));
        c.stopAll(); QVERIFY(!c.testHttp({})); QVERIFY(c.testHttp({put}));
        QTRY_COMPARE(receiver.calls.size(), 1);
        QCOMPARE(receiver.calls[0].line, "PUT /test HTTP/1.1");
        receiver.reply(0, 201);
        QTRY_VERIFY(c.status.contains("HTTP 201"));
        QVERIFY(c.testHttp({put, put}));
        QTRY_COMPARE(receiver.calls.size(), 2);
        c.setShowMode(true);
        QTRY_COMPARE(receiver.calls[1].socket->state(), QAbstractSocket::UnconnectedState);
        c.setShowMode(false); QVERIFY(c.testHttp({put, put}));
        QTRY_COMPARE(receiver.calls.size(), 3);
        QTRY_VERIFY_WITH_TIMEOUT(c.status.contains("timed out"), 5000);
        QCOMPARE(receiver.calls.size(), 3);
        QVERIFY(!c.dirty);
    }
};
QTEST_MAIN(HttpCueTests)
#include "http_cue_tests.moc"
