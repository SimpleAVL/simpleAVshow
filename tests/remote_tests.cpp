#include "app/MainWindow.h"
#include <QtTest>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QJsonArray>
#include <QJsonDocument>
#include <QDialog>
#include <QPushButton>
#include <QStandardPaths>

using namespace sav;
namespace {
struct Response { int status = 0; QByteArray type, body; QJsonObject json() const { return QJsonDocument::fromJson(body).object(); } };
Response http(RemoteServer& server, QString path, QByteArray method = "GET", QByteArray body = {}, QMap<QByteArray, QByteArray> headers = {}) {
    QNetworkAccessManager manager;
    QNetworkRequest request{QUrl(QString("http://127.0.0.1:%1%2").arg(server.port()).arg(path))};
    if (method == "POST") request.setRawHeader("Content-Type", "application/json");
    for (auto it = headers.begin(); it != headers.end(); ++it) request.setRawHeader(it.key(), it.value());
    auto* reply = manager.sendCustomRequest(request, method, body);
    QEventLoop loop; QTimer timer; timer.setSingleShot(true);
    QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
    QObject::connect(&timer, &QTimer::timeout, &loop, &QEventLoop::quit); timer.start(5000); loop.exec();
    return {reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt(), reply->header(QNetworkRequest::ContentTypeHeader).toByteArray(), reply->readAll()};
}
Response send(RemoteServer& server, QByteArray action, QMap<QByteArray, QByteArray> headers = {}) {
    return http(server, "/" + server.key() + "/command", "POST", "{\"action\":\"" + action + "\"}", headers);
}
void settle(Controller& c) { float samples[2]{}; c.transport.render(samples, 1, 2); }
}
class RemoteTests : public QObject {
    Q_OBJECT
private slots:
    void initTestCase() {
        QCoreApplication::setOrganizationName("SimpleAVShowTests");
        QCoreApplication::setApplicationName("RemoteTests");
        QStandardPaths::setTestModeEnabled(true);
    }
    void pageStateAndAccess() {
        Controller c; RemoteServer server(c);
        QVERIFY(!server.running()); QVERIFY(server.links().isEmpty());
        QVERIFY(QRegularExpression("^[a-z2-9]{4}-[a-z2-9]{4}-[a-z2-9]{4}$").match(server.key()).hasMatch());
        QVERIFY(server.start(0));
        const QString base = "/" + server.key();
        const auto page = http(server, base + "/");
        QCOMPARE(page.status, 200); QVERIFY(page.type.startsWith("text/html")); QVERIFY(page.body.contains("SimpleAVShow remote"));
        QCOMPARE(http(server, base).status, 200);
        const auto state = http(server, base + "/state");
        QCOMPARE(state.status, 200); QCOMPARE(state.json()["state"].toString(), "stopped");
        QCOMPARE(state.json()["clock"].toString(), "00:00:00:00"); QCOMPARE(state.json()["title"].toString(), c.showName());
        QCOMPARE(server.clients(), 1);
        // Unknown keys, paths and methods.
        QCOMPARE(http(server, "/").status, 404);
        QCOMPARE(http(server, "/abcd-efgh-jkmn/state").status, 404);
        QCOMPARE(http(server, base + "x/state").status, 404);
        QCOMPARE(http(server, base + "/other").status, 404);
        QCOMPARE(http(server, base + "/command").status, 405);
        QCOMPARE(http(server, base + "/state", "POST", "{}").status, 405);
        // Commands must be same-origin JSON naming a known action.
        QCOMPARE(send(server, "stop", {{"Origin", "http://example.com"}}).status, 403);
        QCOMPARE(send(server, "stop", {{"Content-Type", "text/plain"}}).status, 415);
        QCOMPARE(send(server, "rewind").status, 400);
        QCOMPARE(http(server, base + "/command", "POST", QByteArray(2048, ' ')).status, 413);
        const auto stop = send(server, "stop", {{"Origin", QString("http://127.0.0.1:%1").arg(server.port()).toUtf8()}});
        QCOMPARE(stop.status, 200); QVERIFY(stop.json()["accepted"].toBool()); QVERIFY(c.status.contains("Stop All"));
        // The key survives restarts until the operator changes it.
        const auto key = server.key(); server.stop(); QVERIFY(!server.running()); QCOMPARE(server.clients(), 0);
        RemoteServer again(c); QCOMPARE(again.key(), key);
        QVERIFY(server.start(0)); QCOMPARE(server.key(), key);
        server.changeKey(); QVERIFY(server.key() != key);
        QCOMPARE(http(server, "/" + key + "/state").status, 404);
        QCOMPARE(http(server, "/" + server.key() + "/state").status, 200);
    }
    void commandsFollowIntent() {
        Controller c; RemoteServer server(c); QVERIFY(server.start(0));
        c.replace(demoProject());
        c.transport.command({Action::Play}); settle(c);
        QCOMPARE(c.transport.state(), State::Playing);
        // A repeated Play tap cannot pause a running show.
        QCOMPARE(send(server, "go").json()["accepted"].toBool(), false); settle(c);
        QCOMPARE(c.transport.state(), State::Playing);
        QVERIFY(send(server, "pause").json()["accepted"].toBool()); settle(c);
        QCOMPARE(c.transport.state(), State::Paused);
        QCOMPARE(send(server, "pause").json()["accepted"].toBool(), false);
        // A Pause sent before a hold arrived must not continue past it.
        c.stopAll(); settle(c); c.seek(frames(12)); settle(c);
        c.transport.command({Action::Play}); settle(c);
        QCOMPARE(c.transport.state(), State::Held);
        const auto state = server.state();
        QCOMPARE(state["state"].toString(), "held"); QVERIFY(!state["hold"].toString().isEmpty());
        QVERIFY(state["next"].toObject()["name"].toString() != state["hold"].toString());
        QCOMPARE(send(server, "pause").json()["accepted"].toBool(), false); settle(c);
        QCOMPARE(c.transport.state(), State::Held);
        // Stop All works in Show mode, like the button.
        c.setShowMode(true);
        QVERIFY(send(server, "stop").json()["state"].toObject()["show_mode"].toBool()); settle(c);
        QVERIFY(c.transport.state() != State::Held && c.transport.state() != State::Playing);
        c.busy = true; QCOMPARE(server.command("stop"), false); c.busy = false;
    }
    void cueListShowsOutputsWithoutSendingRequestDetails() {
        Controller c; RemoteServer server(c);
        auto p = newProject();
        p.show.markers = {{"cue", "Ready", 0, true, CueTiming::Resume, {0xc0, 4}}};
        c.replace(p);
        const auto before = server.cues();
        QCOMPARE(before["cues"].toArray().at(0).toObject()["http"].toBool(true), false);
        QCOMPARE(before["cues"].toArray().at(0).toObject()["osc"].toBool(true), false);
        QVERIFY(c.edit([](Project& next) {
            next.show.markers[0].http = {{"POST", "https://receiver.example/cue", R"({"scene":"PrivateScene"})"}};
        }));
        const auto withHttp = server.cues();
        QVERIFY(c.edit([](Project& next) {
            next.show.markers[0].osc = OscMessage{"192.0.2.35", 8000, "/private/osc", "5"};
        }));
        const auto after = server.cues();
        QVERIFY(withHttp["revision"] != after["revision"]);
        QVERIFY(before["revision"] != after["revision"]);
        const auto cue = after["cues"].toArray().at(0).toObject();
        QVERIFY(cue["midi"].toBool() && cue["http"].toBool() && cue["osc"].toBool());
        const auto json = QJsonDocument(after).toJson();
        QVERIFY(!json.contains("receiver.example") && !json.contains("PrivateScene"));
        QVERIFY(!json.contains("192.0.2.35") && !json.contains("/private/osc"));
        QVERIFY(c.edit([](Project& next) { next.show.markers[0].message.clear(); next.show.markers[0].osc = {}; }));
        const auto httpOnly = server.cues()["cues"].toArray().at(0).toObject();
        QCOMPARE(server.state()["next"].toObject()["sends"].toBool(), true);
        QVERIFY(c.edit([](Project& next) { next.show.markers[0].http.clear(); }));
        QCOMPARE(server.state()["next"].toObject()["sends"].toBool(true), false);
        QVERIFY(!httpOnly["midi"].toBool(true) && httpOnly["http"].toBool() && !httpOnly["osc"].toBool(true));
    }
    void cueNavigation() {
        Controller c; RemoteServer server(c); QVERIFY(server.start(0));
        const QString base = "/" + server.key();
        const auto jump = [&](QByteArray id, bool confirmed = false) {
            return http(server, base + "/command", "POST", "{\"action\":\"cue\",\"cue\":\"" + id + "\",\"confirmed\":" + (confirmed ? "true" : "false") + "}");
        };
        const auto empty = http(server, base + "/cues");
        QCOMPARE(empty.status, 200); QVERIFY(empty.json()["cues"].toArray().isEmpty());
        QCOMPARE(http(server, base + "/cues", "POST", "{}").status, 405);
        auto project = demoProject();
        // Stored out of order; listed in show order.
        project.show.markers = {{"c", "Third", frames(30), true, MidiTiming::Arrival, {}},
            {"a", "First", frames(10), false, MidiTiming::Arrival, {0xC0, 4}}, {"b", "Second", frames(20), true, MidiTiming::Arrival, {}}};
        c.replace(project);
        const auto list = http(server, base + "/cues").json(); const auto cues = list["cues"].toArray();
        QCOMPARE(cues.size(), 3);
        QCOMPARE(cues[0].toObject()["id"].toString(), "a"); QCOMPARE(cues[1].toObject()["id"].toString(), "b"); QCOMPARE(cues[2].toObject()["id"].toString(), "c");
        QCOMPARE(cues[0].toObject()["hold"].toBool(), false); QCOMPARE(cues[0].toObject()["midi"].toBool(), true);
        QCOMPARE(cues[1].toObject()["clock"].toString(), "00:00:20:00"); QCOMPARE(cues[1].toObject()["seconds"].toDouble(), 20.);
        // State carries the list's revision, which changes only with the list.
        QVERIFY(list["revision"].toString() != empty.json()["revision"].toString());
        QCOMPARE(server.state()["cues"].toString(), list["revision"].toString());
        QVERIFY(!server.state().contains("jump_previous")); QCOMPARE(server.state()["jump_next"].toObject()["id"].toString(), "a");
        // Jumps have absolute targets: repeating one stays there.
        for (int i = 0; i < 2; ++i) {
            QVERIFY(jump("b").json()["accepted"].toBool()); settle(c);
            QCOMPARE(c.position(), frames(20)); QCOMPARE(c.transport.state(), State::Paused);
        }
        QVERIFY(c.status.contains("Jump to Second"));
        QCOMPARE(server.state()["cues"].toString(), list["revision"].toString());
        // Next still names the cue at the playhead, which Play will reach; the jumps go past it.
        QCOMPARE(server.state()["next"].toObject()["id"].toString(), "b");
        QCOMPARE(server.state()["jump_previous"].toObject()["id"].toString(), "a"); QCOMPARE(server.state()["jump_next"].toObject()["id"].toString(), "c");
        // Jumping away from a hold and while playing.
        c.transport.command({Action::Play}); settle(c);
        QCOMPARE(c.transport.state(), State::Held); QCOMPARE(server.state()["hold_id"].toString(), "b");
        QCOMPARE(jump("a").json()["accepted"].toBool(), false); settle(c); QCOMPARE(c.transport.state(), State::Held);
        QVERIFY(jump("a", true).json()["accepted"].toBool()); settle(c);
        QCOMPARE(c.position(), frames(10)); QCOMPARE(c.transport.state(), State::Paused);
        // A phone that has not yet seen the show start sends an unconfirmed jump; it must not move the show.
        c.transport.command({Action::Play}); settle(c); const Frame playing = c.position();
        QCOMPARE(send(server, "start").json()["accepted"].toBool(), false); QCOMPARE(jump("c").json()["accepted"].toBool(), false);
        QVERIFY(server.state()["notice"].toString().contains("Tap twice")); settle(c);
        QCOMPARE(c.position(), playing + 1); QCOMPARE(c.transport.state(), State::Playing);
        QVERIFY(server.command("start", {}, {}, true)); settle(c);
        QCOMPARE(c.transport.state(), State::Playing); QVERIFY(c.position() < frames(1));
        // Unknown cues are refused, and a cue must accompany exactly the action that uses it.
        QCOMPARE(jump("gone").json()["accepted"].toBool(), false); QVERIFY(c.status.contains("no longer exists"));
        QCOMPARE(send(server, "cue").status, 400);
        QCOMPARE(http(server, base + "/command", "POST", R"({"action":"go","cue":"a"})").status, 400);
        // Show mode locks jumps like every other seek, but still lists the cues.
        c.stopAll(); settle(c); const Frame parked = c.position(); c.setShowMode(true);
        QCOMPARE(jump("b").json()["accepted"].toBool(), false); QCOMPARE(send(server, "start").json()["accepted"].toBool(), false); settle(c);
        QCOMPARE(c.position(), parked); QVERIFY(c.status.contains("show mode", Qt::CaseInsensitive));
        QCOMPARE(http(server, base + "/cues").json()["cues"].toArray().size(), 3);
    }
    void timelineContents() {
        Controller c; RemoteServer server(c); QVERIFY(server.start(0)); const QString base = "/" + server.key();
        auto project = demoProject(); project.assets["demo-click"].path = "/private/media/click.wav";
        project.show.clips.back().duration = frames(52);
        c.replace(project);
        QCOMPARE(http(server, base + "/timeline", "POST", "{}").status, 405);
        const auto reply = http(server, base + "/timeline"); QCOMPARE(reply.status, 200); const auto timeline = reply.json();
        QCOMPARE(timeline["revision"].toString(), server.state()["timeline"].toString());
        QCOMPARE(timeline["duration"].toDouble(), 70.); QCOMPARE(timeline["fps"].toDouble(), 24.);
        const auto tracks = timeline["tracks"].toArray(), clips = timeline["clips"].toArray();
        QCOMPARE(tracks.size(), static_cast<qsizetype>(project.show.tracks.size())); QCOMPARE(clips.size(), 4);
        QCOMPARE(tracks[0].toObject()["kind"].toString(), "picture"); QCOMPARE(tracks[3].toObject()["name"].toString(), QString::fromStdString(project.show.tracks[3].name));
        // Text clips go by their first line, media by its name; the file's location stays on the computer.
        QCOMPARE(clips[1].toObject()["name"].toString(), "THE OPENING SCENE"); QCOMPARE(clips[1].toObject()["start"].toDouble(), 2.);
        QVERIFY(!clips[1].toObject().contains("levels")); QVERIFY(!reply.body.contains("/private/media"));
        const auto click = clips[3].toObject(); QCOMPARE(click["name"].toString(), "Click · 120 BPM (generated)");
        QCOMPARE(click["length"].toDouble(), 52.); QCOMPARE(timeline["rate"].toDouble(), 10.);
        // A click every half second, silent in between and after the 20 s source ends.
        const auto levels = click["levels"].toString(); QCOMPARE(levels.size(), 520);
        QVERIFY(levels[0] != '0'); QCOMPARE(levels[2], QChar('0')); QVERIFY(levels[5] != '0'); QCOMPARE(levels[300], QChar('0'));
        // The revision follows what is drawn, including undo, and ignores other edits.
        const auto revision = [&] { return server.state()["timeline"].toString(); }; const auto before = revision();
        QVERIFY(c.edit([](Project& p) { p.show.markers[0].hold = false; })); QCOMPARE(revision(), before);
        QVERIFY(c.edit([](Project& p) { p.show.clips[1].start += frames(1); })); QVERIFY(revision() != before);
        c.undo(); QCOMPARE(revision(), before);
        // Long shows get coarser waveforms instead of a larger reply.
        QVERIFY(c.edit([](Project& p) { p.show.duration = frames(4 * 3600); p.show.clips[2].duration = frames(4 * 3600); }));
        const auto coarse = server.timeline(); QVERIFY(coarse["rate"].toDouble() < 2);
        QVERIFY(QJsonDocument(coarse).toJson(QJsonDocument::Compact).size() < 30000);
    }
    void scrubbing() {
        Controller c; RemoteServer server(c); QVERIFY(server.start(0)); c.replace(demoProject());
        const auto seek = [&](QByteArray seconds, bool confirmed = false) {
            return http(server, "/" + server.key() + "/command", "POST", "{\"action\":\"seek\",\"seconds\":" + seconds + ",\"confirmed\":" + (confirmed ? "true" : "false") + "}");
        };
        QVERIFY(seek("20.5").json()["accepted"].toBool()); settle(c);
        QCOMPARE(c.position(), frames(20.5)); QCOMPARE(c.transport.state(), State::Paused); QVERIFY(c.status.contains("Jump to 00:00:20:12"));
        // Limited to the show.
        QVERIFY(seek("1e300").json()["accepted"].toBool()); settle(c); QCOMPARE(c.position(), c.project.show.duration);
        QVERIFY(seek("-5").json()["accepted"].toBool()); settle(c); QCOMPARE(c.position(), Frame{0});
        // The time must be a number, and accompany only this action.
        QCOMPARE(seek("\"20\"").status, 400); QCOMPARE(send(server, "seek").status, 400);
        QCOMPARE(http(server, "/" + server.key() + "/command", "POST", R"({"action":"go","seconds":3})").status, 400);
        // A scrub that has not yet seen the show start must not move it.
        c.transport.command({Action::Play}); settle(c); const Frame playing = c.position();
        QCOMPARE(seek("30").json()["accepted"].toBool(), false); settle(c); QCOMPARE(c.position(), playing + 1);
        QVERIFY(seek("30", true).json()["accepted"].toBool()); settle(c);
        QCOMPARE(c.transport.state(), State::Playing); QVERIFY(c.position() >= frames(30));
        c.setShowMode(true); const Frame locked = c.position();
        QCOMPARE(seek("5", true).json()["accepted"].toBool(), false); settle(c); QCOMPARE(c.position(), locked + 1);
    }
    void showModeToggle() {
        Controller c; RemoteServer server(c); QVERIFY(server.start(0)); c.replace(demoProject());
        QStringList problems; server.showModeProblems = [&] { return problems; };
        const auto lock = [&](QString reviewed = {}) {
            return http(server, "/" + server.key() + "/command", "POST", QJsonDocument(QJsonObject{{"action", "lock"}, {"reviewed", reviewed}}).toJson()).json();
        };
        // Neither direction touches a running show, and repeats keep the requested mode.
        c.transport.command({Action::Play}); settle(c);
        const auto epoch = c.transport.epoch(); const Frame before = c.position();
        for (int i = 0; i < 2; ++i) { const auto reply = lock(); QVERIFY(reply["accepted"].toBool()); QVERIFY(reply["state"].toObject()["show_mode"].toBool()); QVERIFY(c.showMode); }
        settle(c); QCOMPARE(c.transport.state(), State::Playing); QCOMPARE(c.position(), before + 1);
        for (int i = 0; i < 2; ++i) { QVERIFY(send(server, "unlock").json()["accepted"].toBool()); QVERIFY(!c.showMode); }
        settle(c); QCOMPARE(c.transport.state(), State::Playing); QCOMPARE(c.position(), before + 2); QCOMPARE(c.transport.epoch(), epoch);
        // Problems are reviewed on the phone, and only the reviewed ones can be overridden.
        problems = {"The show has unsaved changes."};
        const auto first = lock(); QCOMPARE(first["accepted"].toBool(), false); QVERIFY(!c.showMode);
        QCOMPARE(first["problems"].toArray(), QJsonArray::fromStringList(problems));
        problems << "Media is missing: a.wav";
        const auto second = lock(first["review"].toString()); QCOMPARE(second["accepted"].toBool(), false); QVERIFY(!c.showMode);
        QCOMPARE(second["problems"].toArray().size(), 2);
        QVERIFY(lock(second["review"].toString())["accepted"].toBool()); QVERIFY(c.showMode);
        QVERIFY(send(server, "unlock").json()["accepted"].toBool());
        c.busy = true; const auto busy = lock(second["review"].toString()); c.busy = false;
        QCOMPARE(busy["accepted"].toBool(), false); QVERIFY(!busy.contains("review")); QVERIFY(!c.showMode);
    }
    void showModeInEditor() {
        MainWindow window; window.show(); auto& server = window.remoteServer(); auto& c = window.controller();
        c.replace(demoProject());
        auto* button = window.findChild<QPushButton*>("showModeButton"); QVERIFY(button);
        // The editor's own check for the program output applies, without opening a dialog on the computer.
        const auto reply = server.setShowMode(true); QCOMPARE(reply["accepted"].toBool(), false);
        QVERIFY(QJsonDocument(reply["problems"].toArray()).toJson().contains("program output is not open")); QVERIFY(!QApplication::activeModalWidget());
        // An open dialog keeps the show unlocked.
        QDialog dialog(&window); dialog.open(); QTRY_VERIFY(QApplication::activeModalWidget());
        const auto refused = server.setShowMode(true, {}, reply["review"].toString());
        QCOMPARE(refused["accepted"].toBool(), false); QVERIFY(!refused.contains("review")); QVERIFY(!c.showMode);
        dialog.close(); QTRY_VERIFY(!QApplication::activeModalWidget());
        QVERIFY(server.setShowMode(true, {}, reply["review"].toString())["accepted"].toBool());
        QVERIFY(c.showMode); QVERIFY(button->isChecked());
        QVERIFY(server.setShowMode(false)["accepted"].toBool()); QVERIFY(!c.showMode); QVERIFY(!button->isChecked());
        c.dirty = false;
    }
    void noticesConfirmTaps() {
        Controller c; RemoteServer server(c); c.replace(demoProject());
        // The editor's own messages stay on the computer.
        c.report("Some device · 2 channels"); QVERIFY(!server.state().contains("notice"));
        QVERIFY(server.command("start", "10.0.0.2")); settle(c);
        QCOMPARE(server.state()["notice"].toString(), "Jump to the start"); QVERIFY(c.status.contains("10.0.0.2: Jump to the start"));
        c.report("Some device · 2 channels"); QCOMPARE(server.state()["notice"].toString(), "Jump to the start");
        // Refusals say why; a tap with nothing to do says nothing new.
        QVERIFY(!server.command("cue", {}, "gone")); QCOMPARE(server.state()["notice"].toString(), "That cue no longer exists");
        QVERIFY(!server.command("pause")); QCOMPARE(server.state()["notice"].toString(), "That cue no longer exists");
        QVERIFY(server.setShowMode(true, {}, server.setShowMode(true)["review"].toString())["accepted"].toBool());
        QCOMPARE(server.state()["notice"].toString(), "Show mode on");
        QVERIFY(!server.command("start")); QVERIFY(server.state()["notice"].toString().contains("Leave show mode"));
        c.busy = true; QVERIFY(!server.command("stop")); c.busy = false; QVERIFY(server.state()["notice"].toString().contains("busy"));
        QTRY_VERIFY_WITH_TIMEOUT(!server.state().contains("notice"), 7000);
    }
    void topBarButton() {
        MainWindow window; window.show();
        auto* button = window.findChild<QPushButton*>("remoteControlButton"); QVERIFY(button);
        QCOMPARE(button->accessibleName(), "Remote · off");
        QVERIFY(window.remoteServer().start(0));
        QTRY_COMPARE(button->accessibleName(), "Remote · on");
        QCOMPARE(http(window.remoteServer(), "/" + window.remoteServer().key() + "/state").status, 200);
        QTRY_COMPARE(button->accessibleName(), "Remote · 1 connected");
        window.remoteServer().stop();
        QTRY_COMPARE(button->accessibleName(), "Remote · off");
    }
};
QTEST_MAIN(RemoteTests)
#include "remote_tests.moc"
