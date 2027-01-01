#include "app/MainWindow.h"
#include "app/OscCueEditor.h"
#include "ReportUncaught.h"
#include <QAction>
#include <QComboBox>
#include <QDialog>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QNetworkDatagram>
#include <QPushButton>
#include <QScrollArea>
#include <QSpinBox>
#include <QStandardPaths>
#include <QUdpSocket>
#include <QtTest>

using namespace sav;
namespace {
const auto go4 = QByteArrayLiteral("/cmd\0\0\0\0,s\0\0Goto Cue 4 Sequence 6\0\0\0");
const auto prefixed = QByteArrayLiteral("/gma3/cmd\0\0\0,s\0\0Goto Cue 4.5 Sequence 6\0");
void playOneFrame(Transport& t) {
    QVERIFY(t.command({Action::Play}));
    t.render(nullptr, 1, 0);
}
void choose(QComboBox* box, int row) {
    QVERIFY(box && row >= 0 && row < box->count());
    box->setCurrentIndex(row);
    box->activated(row);
}
}
class OscCueTests : public QObject {
    Q_OBJECT
private slots:
    void initTestCase() {
        QCoreApplication::setOrganizationName("SimpleAVShowTests");
        QCoreApplication::setApplicationName("OscCueTests-" + QUuid::createUuid().toString(QUuid::WithoutBraces));
        QStandardPaths::setTestModeEnabled(true);
    }
    void init() { QSettings().clear(); }
    void cleanup() { QSettings().clear(); }

    void packetsUseNetworkOrderAndFourBytePadding() {
        const auto packet = osc::prepare(GrandMA3Goto{"4", 6});
        QVERIFY2(packet.error.isEmpty(), qPrintable(packet.error));
        QCOMPARE(packet.host, QHostAddress(QHostAddress::LocalHost));
        QCOMPARE(packet.port, 8000);
        QCOMPARE(packet.bytes, go4);
        QCOMPARE(osc::prepare(GrandMA3Goto{"4.5", 6}, {"192.0.2.34", 9000, "gma3"}).bytes, prefixed);
        for (const auto* cue : {"0.001", "0.5", "1", "5.11", "999999.999"})
            QVERIFY(osc::prepare(GrandMA3Goto{cue, 1}).error.isEmpty());

        OscMessage m{"127.0.0.1", 9000, "/go", ""};
        QCOMPARE(osc::prepare(m).bytes, QByteArrayLiteral("/go\0,\0\0\0"));
        m.arguments = "-2 1.0 \"ABCD\" true false 0.5 \"\"";
        const auto mixed = osc::prepare(m);
        QVERIFY2(mixed.error.isEmpty(), qPrintable(mixed.error));
        QCOMPARE(mixed.bytes, QByteArray::fromHex(
            "2f676f00 2c696673 54466673 00000000 fffffffe 3f800000 41424344 00000000 3f000000 00000000"));
        m.arguments = "\"a \\\"b\\\"\" \"é\" 2147483647 -2147483648";
        QCOMPARE(osc::prepare(m).bytes, QByteArray::fromHex(
            "2f676f00 2c737369 69000000 61202262 22000000 c3a90000 7fffffff 80000000"));
        m.host = "::1"; m.port = 65535;
        QVERIFY(osc::prepare(m).error.isEmpty());
    }
    void invalidDestinationsCommandsAndArgumentsNeverSend() {
        QUdpSocket receiver; QVERIFY(receiver.bind(QHostAddress::LocalHost, 0));
        Controller c;
        QVERIFY(c.configureGrandMA3({"127.0.0.1", receiver.localPort(), {}}));
        auto p = newProject(); p.show.markers = {{"cue", "Lights", 0}}; c.replace(p);
        const auto reject = [&](const OscAction& action) {
            QVERIFY(!osc::prepare(action).error.isEmpty());
            QVERIFY(!c.edit([&](Project& next) { next.show.markers[0].osc = action; }));
            QVERIFY(!c.testOsc(action));
        };
        QVERIFY(!c.testOsc({}));
        for (const auto* cue : {"", "0", "0.000", "-1", "1.0001", "1e2", "1000000", "4; Off Sequence 3", "2\n", "0,1"})
            reject(GrandMA3Goto{cue, 1});
        reject(GrandMA3Goto{"4", 0});
        for (const auto* host : {"", "0.0.0.0", "::", "127.1", "127.0.0.1000", "udp://127.0.0.1", "localhost:8000"}) {
            QVERIFY(!c.configureGrandMA3({host, 8000, {}}));
            reject(OscMessage{host, 8000, "/go", ""});
        }
        for (int port : {-1, 0, 65536}) {
            QVERIFY(!c.configureGrandMA3({"127.0.0.1", port, {}}));
            reject(OscMessage{"127.0.0.1", port, "/go", ""});
        }
        for (const auto* prefix : {"bad prefix", "a/b", "foo/", "*", "/a"}) QVERIFY(!c.configureGrandMA3({"127.0.0.1", 8000, prefix}));
        for (const auto* address : {"", "go", "/", "/foo/", "/go two", "//path", "/a,b", "/#", "/*", "/[ab]", "/é"})
            reject(OscMessage{"127.0.0.1", receiver.localPort(), address, ""});
        for (const auto* args : {"2147483648", "-2147483649", "1e100", "NaN", "inf", "abc", "1, 2", "\"oops", "\"a\"1", "\"\\q\"", "\"\\u0000\""})
            reject(OscMessage{"127.0.0.1", receiver.localPort(), "/go", args});
        reject(OscMessage{"127.0.0.1", receiver.localPort(), "/go", "\"" + std::string(65500, 'a') + "\""});
        QCOMPARE(c.undoCount(), size_t{0}); QVERIFY(!c.dirty);
        QCOMPARE(c.grandMA3().port, receiver.localPort());
        QVERIFY(!receiver.hasPendingDatagrams());
    }
    void filesAndPackagesKeepTheTemplateButNotTheConsole() {
        QTemporaryDir dir; QVERIFY(dir.isValid());
        Controller c;
        QVERIFY(c.configureGrandMA3({"192.0.2.34", 9000, "privatePrefix"}));
        auto p = newProject();
        p.show.markers = {{"a", "Ready", 12, true, CueTiming::Resume, {0xc0, 4}, {{"POST", "http://127.0.0.1/ready", "{}"}}}};
        auto legacy = projectJson(p);
        QVERIFY(!legacy["markers"].toArray().at(0).toObject().contains("osc"));
        QVERIFY(parseProject(QJsonDocument(legacy).toJson(), dir.path()).show.markers == p.show.markers);
        p.show.markers[0].osc = GrandMA3Goto{"4.5", 6};
        p.show.markers.push_back({"b", "Other", 24, false, CueTiming::Arrival, {}, {}, OscMessage{"127.0.0.1", 8000, "/go", "1 1.0 \"Front wash\""}});
        auto manifest = projectJson(p);
        const auto bytes = QJsonDocument(manifest).toJson();
        QVERIFY(!bytes.contains("192.0.2.34") && !bytes.contains("privatePrefix"));
        const auto path = dir.filePath("lights.savshow"), pack = dir.filePath("lights.savpack");
        writeProject(p, path); writeProjectPackage(p, pack);
        QVERIFY(readProject(path).show.markers == p.show.markers);
        QVERIFY(readProject(pack).show.markers == p.show.markers);
        auto m = manifest["markers"].toArray().at(0).toObject();
        auto custom = manifest["markers"].toArray().at(1).toObject()["osc"].toObject();
        custom.insert("port", 9000.5);
        for (const auto bad : QJsonArray{false, "osc", QJsonArray{}, QJsonObject{}, custom,
                QJsonObject{{"type", "grandMA3"}, {"cue", "4"}, {"sequence", 0}},
                QJsonObject{{"type", "grandMA3"}, {"cue", 4}, {"sequence", 6}},
                QJsonObject{{"type", "grandMA3"}, {"cue", "4"}, {"sequence", 6}, {"address", "/other"}},
                QJsonObject{{"type", "grandMA3"}, {"cue", "4; Go+"}, {"sequence", 6}}}) {
            m["osc"] = bad; manifest["markers"] = QJsonArray{m};
            QVERIFY_THROWS_EXCEPTION(std::runtime_error, parseProject(QJsonDocument(manifest).toJson(), dir.path()));
        }
        Controller reopened;
        QVERIFY(reopened.grandMA3() == c.grandMA3());
    }
    void playbackSendsOnceAndFollowsTheLocalConsole() {
        QUdpSocket custom, console;
        QVERIFY(custom.bind(QHostAddress::LocalHost, 0)); QVERIFY(console.bind(QHostAddress::LocalHost, 0));
        Controller c;
        auto p = newProject();
        p.show.markers = {
            {"a", "Start", 2, false, CueTiming::Arrival, {}, {}, OscMessage{"127.0.0.1", custom.localPort(), "/go", "7"}},
            {"b", "Lights", 2, true, CueTiming::Resume, {}, {}, GrandMA3Goto{"4.5", 6}}};
        c.replace(p);
        QVERIFY(!c.needsMidi()); QVERIFY(c.status.contains("OSC"));
        QVERIFY(c.configureGrandMA3({"127.0.0.1", console.localPort(), "gma3"}));
        QVERIFY(!c.dirty); c.preflight(false);
        QVERIFY(c.seek(2)); c.setShowMode(true);
        QVERIFY(!c.testOsc(p.show.markers[0].osc)); QVERIFY(!c.configureGrandMA3({}));
        QTest::qWait(25); QVERIFY(!custom.hasPendingDatagrams() && !console.hasPendingDatagrams());
        playOneFrame(c.transport); QCOMPARE(c.transport.state(), State::Held);
        QTRY_VERIFY(custom.hasPendingDatagrams());
        QCOMPARE(custom.receiveDatagram().data(), QByteArray::fromHex("2f676f00 2c690000 00000007"));
        c.transport.render(nullptr, 16, 0);
        QVERIFY(!custom.hasPendingDatagrams() && !console.hasPendingDatagrams());
        c.setShowMode(false);
        QVERIFY(!c.testOsc(p.show.markers[1].osc)); QVERIFY(!c.configureGrandMA3({}));
        playOneFrame(c.transport); QCOMPARE(c.transport.state(), State::Playing);
        QTRY_VERIFY(console.hasPendingDatagrams()); QCOMPARE(console.receiveDatagram().data(), prefixed);
        QVERIFY(!c.testOsc(p.show.markers[0].osc)); QVERIFY(!c.configureGrandMA3({}));
        c.transport.render(nullptr, 16, 0); c.stopAll();
        QTest::qWait(25); QVERIFY(!custom.hasPendingDatagrams() && !console.hasPendingDatagrams());
        QVERIFY(c.configureGrandMA3({"127.0.0.1", custom.localPort(), {}}));
        QVERIFY(c.testOsc(GrandMA3Goto{"4", 6}));
        QTRY_VERIFY(custom.hasPendingDatagrams()); QCOMPARE(custom.receiveDatagram().data(), go4);
        QVERIFY(!console.hasPendingDatagrams());
    }
    void ipv6LoopbackSupportsTestsAndPlayback() {
        QUdpSocket receiver;
        if (!receiver.bind(QHostAddress::LocalHostIPv6, 0)) QSKIP("IPv6 loopback is unavailable");
        Controller c;
        QVERIFY(c.configureGrandMA3({"::1", receiver.localPort(), {}}));
        QVERIFY(c.testOsc(GrandMA3Goto{"4", 6}));
        QTRY_VERIFY(receiver.hasPendingDatagrams()); QCOMPARE(receiver.receiveDatagram().data(), go4);
        auto p = newProject();
        p.show.markers = {{"cue", "Lights", 0, false, CueTiming::Arrival, {}, {}, OscMessage{"::1", receiver.localPort(), "/go", "7"}}};
        c.replace(p); playOneFrame(c.transport);
        QTRY_VERIFY(receiver.hasPendingDatagrams());
        QCOMPARE(receiver.receiveDatagram().data(), QByteArray::fromHex("2f676f00 2c690000 00000007"));
        c.stopAll();
    }
    void seekAndStopDiscardQueuedDatagrams() {
        QUdpSocket receiver; QVERIFY(receiver.bind(QHostAddress::LocalHost, 0));
        Transport t; OscOutput output(t);
        auto show = std::make_shared<Show>();
        show->markers = {{"a", "Old", 0, false, CueTiming::Arrival, {}, {}, GrandMA3Goto{"1", 2}},
                         {"b", "New", 1, false, CueTiming::Arrival, {}, {}, GrandMA3Goto{"4", 6}}};
        t.configure(show);
        playOneFrame(t);
        QVERIFY(t.command({Action::Seek, 0})); t.render(nullptr, 1, 0);
        QVERIFY(t.command({Action::StopAll})); t.render(nullptr, 0, 0);
        // Only start the consumer once the old events have been invalidated.
        output.arm(*show, {"127.0.0.1", receiver.localPort(), {}});
        playOneFrame(t);
        QTRY_VERIFY(receiver.hasPendingDatagrams()); QCOMPARE(receiver.receiveDatagram().data(), go4);
        output.stop(); QVERIFY(!receiver.hasPendingDatagrams());
    }
    void badStoredConsoleDoesNotRedirectOrBlockOtherCues() {
        QSettings().setValue("grandMA3/host", "bad ip");
        QUdpSocket receiver; QVERIFY(receiver.bind(QHostAddress::LocalHost, 0));
        Controller c;
        QVERIFY(!c.preflight(false).join(" ").contains("grandMA3"));
        auto p = newProject();
        p.show.markers = {{"a", "Console", 0, false, CueTiming::Arrival, {}, {}, GrandMA3Goto{"4", 6}},
                          {"b", "Other", 0, false, CueTiming::Arrival, {}, {}, OscMessage{"127.0.0.1", receiver.localPort(), "/go", ""}}};
        c.replace(p); QVERIFY(c.preflight(false).join(" ").contains("grandMA3"));
        QVERIFY(!c.testOsc(p.show.markers[0].osc));
        playOneFrame(c.transport);
        QTRY_VERIFY(receiver.hasPendingDatagrams());
        QCOMPARE(receiver.receiveDatagram().data(), QByteArrayLiteral("/go\0,\0\0\0"));
        QTRY_VERIFY(c.status.contains("Console") && c.status.contains("grandMA3"));
        QCOMPARE(c.transport.state(), State::Playing); c.stopAll();
    }
    void typedConsolePortAppliesWithoutLeavingTheField() {
        Controller c;
        std::unique_ptr<QGroupBox> box(grandMA3Settings(c));
        box->show();
        auto* port = box->findChild<QSpinBox*>("grandMA3Port");
        auto* host = box->findChild<QLineEdit*>("grandMA3Host");
        auto* apply = box->findChild<QPushButton*>("applyGrandMA3");
        QVERIFY(port && host && apply && !apply->isEnabled());
        port->setFocus(); port->selectAll(); QTest::keyClicks(port, "9000");
        QVERIFY(apply->isEnabled()); QCOMPARE(c.grandMA3().port, 8000);
        QTest::mouseClick(apply, Qt::LeftButton);
        QCOMPARE(c.grandMA3().port, 9000); QVERIFY(!apply->isEnabled());
        host->setText("192.0.2.34");
        port->setFocus(); port->selectAll(); QTest::keyClicks(port, "9001");
        apply->click(); // Keep focus on the port even on platforms where a click would move it.
        QCOMPARE(c.grandMA3().port, 9001); QCOMPARE(c.grandMA3().host, "192.0.2.34");
        QVERIFY(osc::loadConsole() == c.grandMA3()); QVERIFY(!c.dirty);
    }
    void newCuesContinueGrandMA3OnlyWhenChosen() {
        QUdpSocket receiver; QVERIFY(receiver.bind(QHostAddress::LocalHost, 0));
        MainWindow window; auto& c = window.controller(); window.show(); window.activateWindow();
        QVERIFY(c.configureGrandMA3({"127.0.0.1", receiver.localPort(), {}}));
        auto* add = window.findChild<QPushButton*>("addCueButton");
        auto* test = window.findChild<QPushButton*>("testOscMessage");
        auto* type = window.findChild<QComboBox*>("oscMessageType");
        auto* cue = window.findChild<QLineEdit*>("grandMA3Cue");
        auto* sequence = window.findChild<QSpinBox*>("grandMA3Sequence");
        auto* preview = window.findChild<QLabel*>("oscPreview");
        QVERIFY(add && test && type && cue && sequence && preview);
        const int go = type->findText("grandMA3 · Goto cue");
        const auto last = [&]() -> const Marker& { return c.project.show.markers.back(); };

        add->click(); QVERIFY(!last().hasOsc());
        choose(type, go);
        QCOMPARE(cue->text(), "1"); QCOMPARE(sequence->value(), 1);
        sequence->setValue(6);
        cue->setFocus(); cue->selectAll(); QTest::keyClicks(cue, "4.5");
        // Adding a cue must pick up the number just typed, even without Enter.
        QVERIFY(c.seek(frames(1))); add->click();
        const OscAction first = GrandMA3Goto{"4.5", 6};
        QVERIFY(c.project.show.markers.front().osc == first);
        QVERIFY(!last().hasOsc()); QCOMPARE(type->currentIndex(), 0);
        const auto count = c.undoCount();
        choose(type, go);
        const OscAction second = GrandMA3Goto{"5.5", 6};
        QVERIFY(last().osc == second);
        QCOMPARE(cue->text(), "5.5"); QCOMPARE(sequence->value(), 6);
        QVERIFY(preview->text().contains("Goto Cue 5.5 Sequence 6"));
        QCOMPARE(c.undoCount(), count + 1);
        choose(type, go); QVERIFY(last().osc == second); QCOMPARE(c.undoCount(), count + 1);
        QVERIFY(!receiver.hasPendingDatagrams()); test->click();
        QTRY_VERIFY(receiver.hasPendingDatagrams());
        QCOMPARE(receiver.receiveDatagram().data(), QByteArrayLiteral("/cmd\0\0\0\0,s\0\0Goto Cue 5.5 Sequence 6\0"));
        c.undo(); QVERIFY(!last().hasOsc()); QCOMPARE(type->currentIndex(), 0);
        c.redo(); QVERIFY(last().osc == second);

        cue->setText("32"); cue->editingFinished(); sequence->setValue(12);
        choose(type, type->findText("Custom OSC")); // Returning to a draft keeps the manual override.
        choose(type, go); QCOMPARE(cue->text(), "32");
        QVERIFY(c.seek(frames(2))); add->click(); choose(type, go);
        QCOMPARE(cue->text(), "33"); QCOMPARE(sequence->value(), 12);
        QTemporaryDir dir; QVERIFY(dir.isValid());
        const auto path = dir.filePath("lighting.savshow");
        writeProject(c.project, path); c.replace(readProject(path));
        QVERIFY(c.seek(frames(2)));
        add->click(); choose(type, go); // Same time, later in the Cues list.
        QCOMPARE(cue->text(), "34"); QCOMPARE(sequence->value(), 12);
        QVERIFY(c.project.show.markers.front().osc == first);
        c.dirty = false;
    }
    void grandMA3DefaultsFollowCueOrderAndSkipOtherActions() {
        MainWindow window; auto& c = window.controller(); auto p = newProject();
        p.show.markers = {
            {"later", "Later", 50, true, CueTiming::Arrival, {}, {}, GrandMA3Goto{"99", 10}},
            {"target", "New", 30, true, CueTiming::Resume, {0xc0, 4}, {{"POST", "http://127.0.0.1/ready", "{}"}}},
            {"tied", "Same time but after", 30, true, CueTiming::Arrival, {}, {}, GrandMA3Goto{"18", 9}},
            {"prev", "Previous", 20, false, CueTiming::Arrival, {}, {}, GrandMA3Goto{"8.001", 7}},
            {"other", "Custom", 25, false, CueTiming::Arrival, {}, {}, OscMessage{"127.0.0.1", 8000, "/go", "7"}},
            {"early", "Earlier", 10, true, CueTiming::Arrival, {}, {}, GrandMA3Goto{"98", 2}}};
        c.replace(p); window.show();
        auto* timeline = window.findChild<Timeline*>();
        auto* type = window.findChild<QComboBox*>("oscMessageType");
        QVERIFY(timeline && type);
        const int go = type->findText("grandMA3 · Goto cue");
        timeline->selectMarker("target"); choose(type, go);
        auto expected = p.show.markers;
        expected[1].osc = GrandMA3Goto{"9.001", 7};
        QVERIFY(c.project.show.markers == expected);
        c.undo(); QVERIFY(c.project.show.markers == p.show.markers);
        // A move before choosing the preset changes which cue supplies the defaults.
        QVERIFY(c.edit([](Project& next) { next.show.markers[1].time = 15; }));
        choose(type, go);
        expected[1].time = 15; expected[1].osc = GrandMA3Goto{"99", 2};
        QVERIFY(c.project.show.markers == expected);
        timeline->selectMarker("later"); timeline->selectMarker("target");
        QVERIFY(c.project.show.markers == expected);
        c.dirty = false;
    }
    void grandMA3AtTheLimitRequiresAnExplicitCueNumber() {
        MainWindow window; auto& c = window.controller(); auto p = newProject();
        p.show.markers = {{"limit", "Limit", 0, true, CueTiming::Arrival, {}, {}, GrandMA3Goto{"999999.999", 6}},
                          {"next", "Next", 1}};
        c.replace(p); window.show(); window.findChild<Timeline*>()->selectMarker("next");
        auto* type = window.findChild<QComboBox*>("oscMessageType");
        auto* cue = window.findChild<QLineEdit*>("grandMA3Cue");
        auto* sequence = window.findChild<QSpinBox*>("grandMA3Sequence");
        auto* test = window.findChild<QPushButton*>("testOscMessage");
        QVERIFY(type && cue && sequence && test);
        choose(type, type->findText("grandMA3 · Goto cue"));
        QVERIFY(cue->text().isEmpty()); QCOMPARE(sequence->value(), 6);
        QVERIFY(!test->isEnabled()); QVERIFY(!c.project.show.markers.back().hasOsc()); QVERIFY(!c.dirty);
        cue->setText("7"); cue->editingFinished();
        const OscAction expected = GrandMA3Goto{"7", 6};
        QVERIFY(c.project.show.markers.back().osc == expected); QVERIFY(test->isEnabled());
        c.dirty = false;
    }
    void closingWithAnUncommittedGrandMA3Sequence() {
        auto window = std::make_unique<MainWindow>();
        auto p = newProject();
        p.show.markers = {{"cue", "Lights", 0, true, CueTiming::Arrival, {}, {}, GrandMA3Goto{"1", 6}}};
        window->controller().replace(p); window->show(); window->activateWindow();
        window->findChild<Timeline*>()->selectMarker("cue");
        auto* sequence = window->findChild<QSpinBox*>("grandMA3Sequence");
        QVERIFY(sequence); sequence->setFocus(); QTRY_VERIFY(sequence->hasFocus());
        sequence->selectAll(); QTest::keyClicks(sequence, "25"); QCOMPARE(sequence->value(), 6);
        // A focus change during shutdown must not send an edit to a destroyed controller.
        QPointer<Controller> controller = &window->controller();
        bool lateEdit = false;
        connect(sequence, &QSpinBox::valueChanged, this, [&] { lateEdit = controller.isNull(); });
        window.reset();
        QVERIFY(!lateEdit);
    }
    void inspectorPreservesOtherOutputsAndTestsOnlyOsc() {
        QUdpSocket receiver; QVERIFY(receiver.bind(QHostAddress::LocalHost, 0));
        QTemporaryDir dir; QVERIFY(dir.isValid());
        MainWindow window; auto& c = window.controller(); auto p = newProject();
        p.show.markers = {{"cue", "Lights", 24, true, CueTiming::Resume, {0xc0, 4}, {{"POST", "http://127.0.0.1/ready", "{}"}}},
                          {"empty", "Other", 48}};
        c.replace(p, dir.filePath("osc.savshow")); window.show(); window.activateWindow();
        auto* timeline = window.findChild<Timeline*>(); timeline->selectMarker("cue");
        auto* type = window.findChild<QComboBox*>("oscMessageType");
        auto* cue = window.findChild<QLineEdit*>("grandMA3Cue");
        auto* sequence = window.findChild<QSpinBox*>("grandMA3Sequence");
        auto* settings = window.findChild<QPushButton*>("oscConsoleSettings");
        auto* test = window.findChild<QPushButton*>("testOscMessage");
        auto* preview = window.findChild<QLabel*>("oscPreview");
        QVERIFY(type && cue && sequence && settings && test && preview);
        const auto marker = [&]() -> const Marker& { return c.project.show.markers[0]; };
        QVERIFY(test->isHidden()); QVERIFY(!marker().hasOsc());
        choose(type, type->findText("grandMA3 · Goto cue"));
        QVERIFY(cue->isVisible() && sequence->isVisible() && settings->isVisible());
        cue->setFocus(); cue->selectAll(); QTest::keyClicks(cue, "4.5"); QTest::keyClick(cue, Qt::Key_Return);
        sequence->setValue(6);
        const OscAction expected = GrandMA3Goto{"4.5", 6};
        QVERIFY(marker().osc == expected);
        QVERIFY(preview->text().contains("Goto Cue 4.5 Sequence 6"));
        QVERIFY(marker().message == p.show.markers[0].message && marker().http == p.show.markers[0].http);
        QCOMPARE(marker().timing, CueTiming::Resume);
        const auto edits = c.undoCount();
        bool revealed = false;
        QTimer probe;
        connect(&probe, &QTimer::timeout, &window, [&] {
            auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
            if (!dialog || !dialog->isVisible()) return;
            probe.stop();
            auto* scroll = dialog->findChild<QScrollArea*>();
            auto* host = dialog->findChild<QLineEdit*>("grandMA3Host");
            auto* port = dialog->findChild<QSpinBox*>("grandMA3Port");
            auto* prefix = dialog->findChild<QLineEdit*>("grandMA3Prefix");
            auto* apply = dialog->findChild<QPushButton*>("applyGrandMA3");
            if (scroll && host && port && prefix && apply) {
                auto* view = scroll->viewport();
                revealed = QTest::qWaitFor([&] { return host->isVisible() && view->rect().contains(host->mapTo(view, host->rect().center())); }, 2000);
                host->setText("bad"); revealed &= !apply->isEnabled();
                host->setText("127.0.0.1"); port->setValue(receiver.localPort()); prefix->setText("gma3");
                apply->click();
            }
            dialog->reject();
        });
        probe.start(10); settings->click(); QVERIFY(revealed);
        QCOMPARE(c.undoCount(), edits); QVERIFY(marker().osc == expected);
        QVERIFY(preview->text().contains("/gma3/cmd") && preview->text().contains(QString::number(receiver.localPort())));
        QVERIFY(!receiver.hasPendingDatagrams()); test->click();
        QTRY_VERIFY(receiver.hasPendingDatagrams()); QCOMPARE(receiver.receiveDatagram().data(), prefixed);
        QCOMPARE(c.position(), Frame{0}); QVERIFY(!c.midi.connected()); QVERIFY(c.status.contains("OSC test sent"));
        cue->setText("4.0001"); cue->editingFinished();
        QVERIFY(!test->isEnabled()); QVERIFY(preview->text().contains("last saved"));
        choose(window.findChild<QComboBox*>("midiCueTiming"), 0);
        QCOMPARE(marker().timing, CueTiming::Arrival); QCOMPARE(cue->text(), "4.0001"); QVERIFY(marker().osc == expected);
        timeline->selectMarker("empty"); QCOMPARE(type->currentIndex(), 0);
        timeline->selectMarker("cue"); QCOMPARE(cue->text(), "4.5"); QCOMPARE(sequence->value(), 6);
        choose(type, 0); QVERIFY(!marker().hasOsc() && c.needsMidi() && marker().http.size() == 1);
        c.undo(); QVERIFY(marker().osc == expected); QCOMPARE(cue->text(), "4.5");
        c.redo(); QVERIFY(!marker().hasOsc());
        choose(type, type->findText("Custom OSC")); QVERIFY(!test->isEnabled()); QVERIFY(settings->isHidden());
        auto* address = window.findChild<QLineEdit*>("oscAddress");
        auto* args = window.findChild<QLineEdit*>("oscArguments");
        auto* port = window.findChild<QSpinBox*>("oscPort");
        QVERIFY(address && args && port);
        port->setValue(receiver.localPort()); address->setText("/go"); address->editingFinished();
        args->setFocus(); QTest::keyClicks(args, "1 0.5"); QTest::keyClick(args, Qt::Key_Space);
        QCOMPARE(c.transport.state(), State::Stopped);
        QVERIFY(test->isEnabled()); test->click();
        QTRY_VERIFY(receiver.hasPendingDatagrams());
        QCOMPARE(receiver.receiveDatagram().data(), QByteArray::fromHex("2f676f00 2c696600 00000001 3f000000"));
        args->setText("\"front wash\"");
        QAction* save = nullptr;
        for (auto* a : window.findChildren<QAction*>()) if (a->text() == "Save") save = a;
        QVERIFY(save); save->trigger();
        const OscAction custom = OscMessage{"127.0.0.1", receiver.localPort(), "/go", "\"front wash\""};
        QVERIFY(readProject(c.path).show.markers.at(0).osc == custom);
        c.setShowMode(true); QVERIFY(!test->isEnabled()); c.setShowMode(false);
        args->setText("7"); QVERIFY(!c.play()); // No MIDI destination. Play still commits the edit.
        QCOMPARE(std::get<OscMessage>(marker().osc).arguments, std::string("7"));
        QVERIFY(!receiver.hasPendingDatagrams()); c.dirty = false;
    }
};
QTEST_MAIN(OscCueTests)
#include "osc_cue_tests.moc"
