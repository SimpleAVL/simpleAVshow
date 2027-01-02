#include "app/MainWindow.h"
#include "app/MidiMessageEditor.h"
#include "app/Project.h"
#include "app/Theme.h"
#include "media/AudioSources.h"
#include "media/MidiOutput.h"
#include "media_fixtures.h"
#include <QAction>
#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDoubleSpinBox>
#include <QElapsedTimer>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QLocale>
#include <QMenu>
#include <QMessageBox>
#include <QPushButton>
#include <QScreen>
#include <QScrollBar>
#include <QSpinBox>
#include <QTextEdit>
#include <QTimer>
#include <QToolButton>
#include <QWindow>
#ifndef Q_OS_WIN
#include <unistd.h>
#endif

using namespace sav;
using namespace sav::test;
class WindowTests : public QObject {
    Q_OBJECT
    Home home_;
private slots:
    void initTestCase() { home_.setUp("WindowTests"); }
    void cleanupTestCase() { home_.removeCaches(); }
    void init() { resetSettings(); }
    void midiEditorPreservesExistingMessages() {
        MidiMessageEditor editor; std::vector<unsigned char> result; QString error;
        const std::vector<std::vector<unsigned char>> messages = {
            {}, {0x90, 60, 100}, {0x9f, 127, 0}, {0x80, 0, 64}, {0xbf, 64, 127},
            {0xc0, 0}, {0xcf, 127}, {0xa2, 60, 90}, {0xd4, 127},
            {0xe0, 0, 0}, {0xe1, 0, 64}, {0xef, 127, 127}, {0xf0, 0x7d, 1, 0xf7}, {0xfa}, {0xf2, 0, 2}
        };
        for (const auto& bytes : messages) {
            editor.setMessage(bytes); QVERIFY2(editor.message(result, error), qPrintable(error)); QVERIFY(result == bytes);
        }
        editor.setMessage({0xcf, 127});
        QCOMPARE(editor.findChild<QSpinBox*>("midiValue")->value(), 128);
        QVERIFY(editor.findChild<QLabel*>("midiMessagePreview")->text().contains("Program 128"));
        editor.setMessage({0xe1, 0, 64}); QCOMPARE(editor.findChild<QSpinBox*>("midiValue")->value(), 0);
    }
    void midiEditorUsesMusicalFieldsAndValidatesRawInput() {
        MidiMessageEditor editor; editor.show();
        auto* type = editor.findChild<QComboBox*>("midiMessageType");
        auto* note = editor.findChild<QComboBox*>("midiNote");
        auto* control = editor.findChild<QComboBox*>("midiController");
        auto* value = editor.findChild<QSpinBox*>("midiValue");
        auto* amount = editor.findChild<QSpinBox*>("midiAmount");
        auto* raw = editor.findChild<QLineEdit*>("midiRawBytes");
        std::vector<unsigned char> bytes; QString error;
        QVERIFY(type && note && control && value && amount && raw);
        type->setCurrentIndex(1); QVERIFY(note->isVisible()); QVERIFY(control->isHidden()); QVERIFY(raw->isHidden());
        QVERIFY(editor.message(bytes, error)); QVERIFY(bytes == std::vector<unsigned char>({0x90, 60, 100}));
        type->setCurrentIndex(3); QVERIFY(note->isHidden()); QVERIFY(control->isVisible());
        QVERIFY(editor.message(bytes, error)); QVERIFY(bytes == std::vector<unsigned char>({0xb0, 7, 127}));
        type->setCurrentIndex(4); value->setValue(128); QVERIFY(amount->isHidden());
        QVERIFY(editor.message(bytes, error)); QVERIFY(bytes == std::vector<unsigned char>({0xc0, 127}));
        type->setCurrentIndex(7); value->setValue(-8192); QVERIFY(editor.message(bytes, error));
        QVERIFY(bytes == std::vector<unsigned char>({0xe0, 0, 0}));
        value->setValue(8191); QVERIFY(editor.message(bytes, error)); QVERIFY(bytes == std::vector<unsigned char>({0xe0, 127, 127}));
        type->setCurrentIndex(8); QVERIFY(raw->isVisible()); QVERIFY(value->isHidden());
        raw->setText("F0 7D 01"); QVERIFY(!editor.message(bytes, error)); QVERIFY(error.contains("F7"));
        raw->setText("GG 01"); QVERIFY(!editor.message(bytes, error));
        raw->setText("f0 7d 01 f7"); QVERIFY(editor.message(bytes, error)); QVERIFY(bytes == std::vector<unsigned char>({0xf0, 0x7d, 1, 0xf7}));
        raw->clear(); QVERIFY(!editor.message(bytes, error));
        type->setCurrentIndex(0); QVERIFY(editor.message(bytes, error)); QVERIFY(bytes.empty());
    }
    void readoutShowsNextCueAndTimeLeft() {
        MainWindow window; auto project = newProject(); project.show.duration = frames(90);
        project.show.markers = {{"late", "Finale", frames(75), true}, {"early", "Act one", frames(12), true}};
        window.controller().replace(project); window.show();
        auto* next = window.findChild<QLabel*>("nextCue"); QVERIFY(next);
        QTRY_VERIFY(next->text().contains("Act one · in 0:12")); QVERIFY(next->text().contains("1:30 left"));
        window.controller().seek(frames(20)); QTRY_VERIFY(next->text().contains("Finale · in 0:55"));
        window.controller().setShowMode(false); window.controller().dirty = false;
    }
    void closingAppliesPendingTextBeforeAskingToSave() {
        MainWindow window; window.show(); auto& c = window.controller();
        QVERIFY(c.edit([](Project& p) { Clip clip; clip.id = "t"; clip.text = "Hello"; clip.track = 0; clip.duration = frames(5); p.show.clips.push_back(clip); }));
        c.dirty = false; window.findChild<Timeline*>()->selectClip("t");
        auto* text = window.findChild<QTextEdit*>("clipText"); QVERIFY(text); text->setPlainText("Changed");
        // The typed text makes the show unsaved, so closing asks first instead of quietly losing it.
        bool asked = false;
        QTimer::singleShot(0, &window, [&] { if (auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget())) { asked = true; box->button(QMessageBox::Cancel)->click(); } });
        QVERIFY(!window.close()); QVERIFY(asked);
        QCOMPARE(c.project.show.clips.back().text, std::string("Changed"));
        c.dirty = false;
    }
    void inspectorAppliesTouchedFieldsAutomatically() {
        MainWindow window; window.show(); auto& c = window.controller();
        QVERIFY(c.edit([](Project& p) { Clip clip; clip.id = "t"; clip.text = "Hello"; clip.track = 0; clip.duration = frames(5); clip.opacity = 1. / 3; p.show.clips.push_back(clip); }));
        window.findChild<Timeline*>()->selectClip("t");
        auto* scale = window.findChild<QDoubleSpinBox*>("clipScale"); QVERIFY(scale);
        const auto clip = [&] { return c.project.show.clips.back(); };
        scale->setValue(2); QVERIFY(QMetaObject::invokeMethod(scale, "editingFinished"));
        QCOMPARE(clip().scale, 2.); QCOMPARE(clip().opacity, 1. / 3); // Untouched fields keep exact values.
        c.undo(); QCOMPARE(clip().scale, 1.); c.redo();
        // Multiline text applies when the text box loses focus, like the other fields.
        auto* text = window.findChild<QTextEdit*>("clipText"); QVERIFY(text);
        text->setPlainText("Hello\nWorld"); QCOMPARE(clip().text, std::string("Hello"));
        QFocusEvent focusOut(QEvent::FocusOut); QApplication::sendEvent(text, &focusOut);
        QCOMPARE(clip().text, std::string("Hello\nWorld")); QCOMPARE(clip().scale, 2.);
        // A pending field edit is flushed without overwriting a change made elsewhere (e.g. a timeline drag).
        scale->setValue(3);
        QVERIFY(c.edit([](Project& p) { p.show.clips.back().start = frames(2); }));
        QCOMPARE(clip().start, frames(2)); QCOMPARE(clip().scale, 3.);
        // Lengthening a one-shot video clip stops at the end of its source.
        MediaAsset video; video.id = "video"; video.name = "Clip.mov"; video.video = true; video.duration = 4; video.path = "/nonexistent/clip.mov";
        QVERIFY(c.edit([&](Project& p) { p.assets.insert(video.id, video); Clip v; v.id = "v"; v.assetId = "video"; v.track = 0; v.start = frames(10); v.duration = frames(2); v.offset = frames(1); p.show.clips.push_back(v); }));
        window.findChild<Timeline*>()->selectClip("v");
        auto* length = window.findChildren<QDoubleSpinBox*>().at(0); for (auto* spin : window.findChildren<QDoubleSpinBox*>()) if (spin->isVisible() && spin->value() == 2.) length = spin;
        length->setValue(10); QVERIFY(QMetaObject::invokeMethod(length, "editingFinished"));
        QCOMPARE(clip().duration, frames(3)); QVERIFY(c.status.contains("end of the source"));
        c.dirty = false;
    }
    void noteOffAsZeroVelocityKeepsItsBytesAndCueNamesStayUnique() {
        MidiMessageEditor editor; std::vector<unsigned char> bytes; QString error;
        editor.setMessage({0x91, 60, 0}); QVERIFY(editor.message(bytes, error));
        QVERIFY(bytes == std::vector<unsigned char>({0x91, 60, 0})); QVERIFY(midiSummary(bytes).startsWith("Stop"));
        MainWindow window; window.show(); auto& c = window.controller();
        auto* hold = window.findChild<QPushButton*>("addCueButton");
        QVERIFY(hold); QTest::mouseClick(hold, Qt::LeftButton); c.seek(frames(1)); QTest::mouseClick(hold, Qt::LeftButton);
        QVERIFY(c.edit([](Project& p) { p.show.markers.erase(p.show.markers.begin()); }));
        c.seek(frames(2)); QTest::mouseClick(hold, Qt::LeftButton);
        QCOMPARE(c.project.show.markers[0].name, std::string("Hold 2")); QCOMPARE(c.project.show.markers[1].name, std::string("Hold 3"));
        c.dirty = false;
    }
    void editingActionsSplitDuplicateNudgePasteAndJump() {
        MainWindow window; window.show(); auto& c = window.controller();
        const auto act = [&](const QString& text) { for (auto* a : window.findChildren<QAction*>()) if (a->text() == text) { a->trigger(); return true; } return false; };
        QVERIFY(c.edit([](Project& p) {
            Clip clip; clip.id = "t"; clip.text = "Hello"; clip.track = 0; clip.start = frames(2); clip.duration = frames(4);
            clip.alpha.points = {{0, 0}, {frames(4), 1}}; p.show.clips.push_back(clip);
            p.show.markers = {{"a", "A", frames(1), true}, {"b", "B", frames(9), true}};
        }));
        auto* timeline = window.findChild<Timeline*>(); timeline->selectClip("t");
        c.seek(frames(3)); QVERIFY(act("Split clip at playhead"));
        QCOMPARE(c.project.show.clips.size(), std::size_t{2});
        const auto& head = c.project.show.clips[0]; const auto& tail = c.project.show.clips[1];
        QCOMPARE(head.duration, frames(1)); QCOMPARE(tail.start, frames(3)); QCOMPARE(tail.duration, frames(3)); QCOMPARE(tail.offset, frames(1));
        QCOMPARE(head.alpha.points.back().value, .25); QCOMPARE(tail.alpha.points.front().value, .25); QCOMPARE(tail.alpha.points.back().time, frames(3));
        QVERIFY(act("Duplicate clip")); QCOMPARE(c.project.show.clips.back().start, frames(6));
        QVERIFY(act("Nudge right one frame")); QCOMPARE(c.project.show.clips.back().start, frames(6) + frames(1. / 24));
        QVERIFY(act("Copy clip")); timeline->selectedTrack = 0; c.seek(frames(12)); QVERIFY(act("Paste clip at playhead"));
        QCOMPARE(c.project.show.clips.size(), std::size_t{4}); QCOMPARE(c.project.show.clips.back().start, frames(12));
        c.seek(frames(5)); QVERIFY(act("Next cue")); QCOMPARE(c.position(), frames(9)); QCOMPARE(timeline->selectedMarker, QString("b"));
        QVERIFY(act("Previous cue")); QCOMPARE(c.position(), frames(1));
        QVERIFY(act("Nudge right one second")); QCOMPARE(c.project.show.markers[0].time, frames(2));
        // Markers drag along the ruler.
        timeline->resize(1200, 400); timeline->setZoom(22); timeline->horizontalScrollBar()->setValue(0);
        auto* viewport = timeline->viewport(); const int x = 190 + 2 * 22;
        QTest::mousePress(viewport, Qt::LeftButton, {}, QPoint(x, 40));
        QMouseEvent move(QEvent::MouseMove, QPointF(x + 44, 40), viewport->mapToGlobal(QPointF(x + 44, 40)), Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(viewport, &move);
        QTest::mouseRelease(viewport, Qt::LeftButton, {}, QPoint(x + 44, 40));
        QCOMPARE(c.project.show.markers[0].time, frames(4));
        c.dirty = false;
    }
    void cueSymbolsShowHoldAndAction() {
        MainWindow window; window.show(); auto& c = window.controller();
        auto p = newProject(); p.show.duration = frames(20);
        for (int i = 0; i < 4; ++i) {
            Marker m; m.id = m.name = std::to_string(i); m.time = frames(2 + 4 * i); m.hold = i < 2;
            if (i % 2 == 0) m.message = {0xC0, 4};
            p.show.markers.push_back(m);
        }
        c.replace(p); auto* timeline = window.findChild<Timeline*>(); timeline->setZoom(22);
        const QStringList words{"holds, sends MIDI", "holds, sends nothing", "does not hold, sends MIDI", "does not hold, sends nothing"};
        for (int i = 0; i < 4; ++i) {
            timeline->selectMarker(QString::number(i));
            QVERIFY2(timeline->describe().endsWith(", " + words[i]), qPrintable(timeline->describe()));
        }
        timeline->selectMarker({});
        const QImage image = timeline->viewport()->grab().toImage(); const double ratio = image.devicePixelRatio();
        const auto close = [](QColor a, QColor b) { return std::abs(a.red() - b.red()) + std::abs(a.green() - b.green()) + std::abs(a.blue() - b.blue()) < 30; };
        for (int i = 0; i < 4; ++i) {
            // Just inside the lower edge, clear of the pause or play symbol: filled only when the cue sends.
            const QPoint inside(int((190 + (2 + 4 * i) * 22 + 8.5) * ratio), int(43.5 * ratio));
            QCOMPARE(close(image.pixelColor(inside), theme::cueColor(i < 2)), i % 2 == 0);
        }
        QTRY_VERIFY(window.findChild<QLabel*>("nextCue")->accessibleName().startsWith("Next: 0, holds, sends MIDI, in "));
        QVERIFY(window.findChild<QLabel*>("nextCue")->accessibleName().endsWith(" left"));
        // The spoken selection follows edits to the cue.
        timeline->selectMarker("1"); QVERIFY(timeline->accessibleDescription().endsWith("holds, sends nothing"));
        QVERIFY(c.edit([](Project& next) { next.show.markers[1].message = {0xC0, 4}; }));
        QVERIFY(timeline->accessibleDescription().endsWith("holds, sends MIDI"));
        // Stacked cues show the group: a hold that sends nothing on top of a timed cue that sends is solid amber with its bars intact.
        QVERIFY(c.edit([](Project& next) { auto& m = next.show.markers; m.resize(2); m[0].hold = false; m[1].time = m[0].time; m[1].message.clear(); }));
        timeline->selectMarker({});
        const QImage stacked = timeline->viewport()->grab().toImage(); const double left = 190 + 2 * 22;
        QVERIFY(close(stacked.pixelColor(int((left + 8.5) * ratio), int(43.5 * ratio)), theme::cueColor(true)));
        QVERIFY(close(stacked.pixelColor(int((left + 4.25) * ratio), int(40 * ratio)), theme::background));
        // A neighbour's label stays behind the symbol, whatever the stored order.
        const auto flag = [&] { return timeline->viewport()->grab().toImage().copy(int((left + 22) * ratio), int(34 * ratio), int(12 * ratio), int(12 * ratio)); };
        QVERIFY(c.edit([](Project& next) { auto& m = next.show.markers; m[0].time = frames(3); m[0].name = "Later"; m[1].name.clear(); }));
        const QImage clear = flag();
        QVERIFY(c.edit([](Project& next) { next.show.markers[1].name = "WWWWWWWWWWWW"; })); QCOMPARE(flag(), clear);
        QVERIFY(c.edit([](Project& next) { next.show.markers[0].time = next.show.markers[1].time; }));
        // Dragging one out of the stack previews each on its own.
        auto* view = timeline->viewport(); const QPoint grab(int(left) + 6, 40), to = grab + QPoint(110, 0);
        QTest::mousePress(view, Qt::LeftButton, {}, grab);
        QMouseEvent move(QEvent::MouseMove, QPointF(to), view->mapToGlobal(QPointF(to)), Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(view, &move);
        const QImage dragged = view->grab().toImage();
        QVERIFY(!close(dragged.pixelColor(int((left + 8.5) * ratio), int(43.5 * ratio)), theme::cueColor(true)));
        QTest::mouseRelease(view, Qt::LeftButton, {}, to);
        c.dirty = false;
    }
    void showModeEscapeNeedsTwoPresses() {
        MainWindow window; window.show(); auto& c = window.controller();
        const auto play = [&] { QVERIFY(c.transport.command({Action::Play})); c.transport.render(nullptr, 1, 0); QCOMPARE(c.transport.state(), State::Playing); };
        play(); QTest::keyClick(&window, Qt::Key_Escape); QCOMPARE(c.transport.state(), State::Stopped); // One press outside Show mode.
        c.setShowMode(true); play();
        QTest::keyClick(&window, Qt::Key_Escape); c.transport.render(nullptr, 1, 0); QCOMPARE(c.transport.state(), State::Playing);
        QVERIFY(c.status.contains("Escape again"));
        QTest::keyClick(&window, Qt::Key_Escape); c.transport.render(nullptr, 1, 0); QCOMPARE(c.transport.state(), State::Stopped);
        play(); QTest::keyClick(&window, Qt::Key_Escape); QTest::qWait(700); QTest::keyClick(&window, Qt::Key_Escape);
        c.transport.render(nullptr, 1, 0); QCOMPARE(c.transport.state(), State::Playing); // Presses too far apart.
        c.stopAll(); c.setShowMode(false); c.dirty = false;
    }
    void inspectorTimesUseTimecode() {
        MainWindow window; window.show(); auto& c = window.controller();
        QVERIFY(c.edit([](Project& p) { Clip clip; clip.id = "t"; clip.text = "Hi"; clip.track = 0; clip.start = frames(1) + 7; clip.duration = frames(4); p.show.clips.push_back(clip); }));
        window.findChild<Timeline*>()->selectClip("t");
        auto* start = window.findChild<QDoubleSpinBox*>("clipStart"); QVERIFY(start);
        QCOMPARE(start->text(), QString("00:00:01:00"));
        // Leaving the field unedited keeps the sub-frame start.
        start->setFocus(); QVERIFY(QMetaObject::invokeMethod(start, "editingFinished")); QCOMPARE(c.project.show.clips[0].start, frames(1) + 7);
        const auto type = [&](const QString& text) { start->selectAll(); QTest::keyClicks(start, text); QTest::keyClick(start, Qt::Key_Return); };
        type("00:00:03:12"); QCOMPARE(c.project.show.clips[0].start, frames(3.5));
        type("0:05"); QCOMPARE(c.project.show.clips[0].start, frames(5));
        type("2.25"); QCOMPARE(c.project.show.clips[0].start, frames(2.25));
        c.dirty = false;
    }
    void quittingDuringShowModeRequiresConfirmation() {
        MainWindow window; window.show(); window.controller().setShowMode(true);
        bool asked = false;
        QTimer::singleShot(0, &window, [&] {
            auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget()); if (!box) return;
            asked = true; QCOMPARE(box->defaultButton(), box->button(QMessageBox::Cancel)); box->button(QMessageBox::Cancel)->click();
        });
        QVERIFY(!window.close()); QVERIFY(asked); QVERIFY(window.isVisible());
        QTimer::singleShot(0, &window, [&] {
            auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget()); if (!box) return;
            for (auto* button : box->buttons()) if (button->text() == "Stop and quit") button->click();
        });
        window.controller().dirty = false; QVERIFY(window.close());
    }
    void cueEditorSavesMidiImmediatelyAndRejectsIncompleteSysex() {
        MainWindow window; auto project = newProject();
        project.show.markers = {{"cue", "Select scene", frames(1), false, CueTiming::Arrival, {0xc0, 0}}};
        window.controller().replace(project); window.show();
        window.findChild<Timeline*>()->selectMarker("cue");
        auto* type = window.findChild<QComboBox*>("midiMessageType");
        auto* value = window.findChild<QSpinBox*>("midiValue");
        auto* timing = window.findChild<QComboBox*>("midiCueTiming"); QVERIFY(type && value && timing); QVERIFY(!timing->isEnabled());
        for (auto* b : window.findChildren<QPushButton*>()) QVERIFY(b->text() != "Apply cue");
        // Number fields save on change, without Enter or leaving the field.
        value->setValue(128);
        QVERIFY(window.controller().project.show.markers[0].message == std::vector<unsigned char>({0xc0, 127}));
        // Switching to raw bytes waits for a complete message; an incomplete one keeps the stored message.
        type->setCurrentIndex(8); QVERIFY(QMetaObject::invokeMethod(type, "activated", Q_ARG(int, 8)));
        QVERIFY(window.controller().project.show.markers[0].message == std::vector<unsigned char>({0xc0, 127}));
        auto* raw = window.findChild<QLineEdit*>("midiRawBytes"); QVERIFY(raw);
        raw->setFocus(); raw->selectAll(); QTest::keyClicks(raw, "F0 7D 01"); QVERIFY(QMetaObject::invokeMethod(raw, "editingFinished"));
        QVERIFY(window.controller().project.show.markers[0].message == std::vector<unsigned char>({0xc0, 127}));
        QVERIFY(window.controller().status.contains("F7"));
        QTest::keyClicks(raw, " F7"); QVERIFY(QMetaObject::invokeMethod(raw, "editingFinished"));
        QVERIFY(window.controller().project.show.markers[0].message == std::vector<unsigned char>({0xf0, 0x7d, 0x01, 0xf7}));
        // Choosing a musical action saves its defaults right away.
        type->setCurrentIndex(1); QVERIFY(QMetaObject::invokeMethod(type, "activated", Q_ARG(int, 1)));
        QVERIFY(window.controller().project.show.markers[0].message == std::vector<unsigned char>({0x90, 60, 100}));
        window.controller().undo(); QVERIFY(window.controller().project.show.markers[0].message == std::vector<unsigned char>({0xf0, 0x7d, 0x01, 0xf7}));
        window.controller().undo(); QVERIFY(window.controller().project.show.markers[0].message == std::vector<unsigned char>({0xc0, 127}));
        window.controller().undo(); QVERIFY(window.controller().project.show.markers[0].message == std::vector<unsigned char>({0xc0, 0}));
        window.controller().dirty = false;
    }
    void playAndSaveKeepInspectorInputTypedWithoutEnter() {
        MainWindow window; auto project = newProject();
        project.show.markers = {{"cue", "Select scene", frames(1), false, CueTiming::Arrival, {0xc0, 0}}};
        window.controller().replace(project); window.show(); window.activateWindow();
        window.findChild<Timeline*>()->selectMarker("cue");
        auto* value = window.findChild<QSpinBox*>("midiValue"); QVERIFY(value);
        // Typed digits without Enter: the spin box has not reported a value yet.
        value->setFocus(); value->selectAll(); QTest::keyClicks(value, "42");
        QVERIFY(window.controller().project.show.markers[0].message == std::vector<unsigned char>({0xc0, 0}));
        // Play from the button, which never takes focus from the field.
        QPushButton* play = nullptr;
        for (auto* b : window.findChildren<QPushButton*>()) if (b->text().contains("Play")) { play = b; break; }
        QVERIFY(play); QTest::mouseClick(play, Qt::LeftButton);
        QVERIFY(window.controller().project.show.markers[0].message == std::vector<unsigned char>({0xc0, 41}));
        window.controller().stopAll();
        // The same holds for a text field and for Play requested through the controller (remote, agent).
        window.findChild<Timeline*>()->selectMarker("cue");
        auto* name = window.findChildren<QLineEdit*>().first();
        for (auto* edit : window.findChildren<QLineEdit*>()) if (edit->text() == "Select scene") name = edit;
        QCOMPARE(name->text(), QString("Select scene"));
        name->setFocus(); name->selectAll(); QTest::keyClicks(name, "Blackout");
        QCOMPARE(window.controller().project.show.markers[0].name, std::string("Select scene"));
        window.controller().play();
        QCOMPARE(window.controller().project.show.markers[0].name, std::string("Blackout"));
        window.controller().stopAll();
        // Save from the shortcut, which also leaves focus in the field.
        QTemporaryDir dir; window.controller().path = dir.filePath("show.savshow");
        window.findChild<Timeline*>()->selectMarker("cue");
        auto* raw = window.findChild<QLineEdit*>("midiRawBytes"); auto* type = window.findChild<QComboBox*>("midiMessageType");
        type->setCurrentIndex(8); QVERIFY(QMetaObject::invokeMethod(type, "activated", Q_ARG(int, 8)));
        raw->setFocus(); raw->selectAll(); QTest::keyClicks(raw, "F0 7D 01 F7");
        QAction* save = nullptr; for (auto* a : window.findChildren<QAction*>()) if (a->text() == "Save") save = a;
        QVERIFY(save); save->trigger();
        QVERIFY(window.controller().project.show.markers[0].message == std::vector<unsigned char>({0xf0, 0x7d, 0x01, 0xf7}));
        QVERIFY(!window.controller().dirty);
        QVERIFY(readProject(window.controller().path).show.markers[0].message == std::vector<unsigned char>({0xf0, 0x7d, 0x01, 0xf7}));
    }
    void routingPresetsApplyMonoAtFullLevelAndUndo() {
        MainWindow window; window.show();
        auto* timeline = window.findChild<Timeline*>(); timeline->selectedTrack = 4;
        window.controller().setShowMode(false); // Refresh the inspector for the selected Guide track.
        auto* preset = window.findChild<QComboBox*>("trackRoutingPreset"); QVERIFY(preset);
        // Track fields apply as they are edited; there is no separate Apply button.
        preset->setCurrentIndex(preset->findData(3));
        QVERIFY(QMetaObject::invokeMethod(preset, "activated", Q_ARG(int, preset->currentIndex())));
        const auto& guide = window.controller().project.show.tracks[4];
        QCOMPARE(guide.left, 2); QCOMPARE(guide.right, -1); QCOMPARE(guide.pan, 0.);
        window.controller().undo(); QCOMPARE(window.controller().project.show.tracks[4].left, -1);
        QCOMPARE(window.controller().project.show.tracks[4].right, -1);
        window.findChild<QSpinBox*>("trackLeftOutput")->setValue(128);
        window.findChild<QSpinBox*>("trackRightOutput")->setValue(129);
        QVERIFY(QMetaObject::invokeMethod(window.findChild<QSpinBox*>("trackRightOutput"), "editingFinished"));
        QCOMPARE(window.controller().project.show.tracks[4].left, 127);
        QCOMPARE(window.controller().project.show.tracks[4].right, 128);
        window.controller().dirty = false;
    }
    void missingRememberedDevicesAreVisibleInOutputs() {
        QSettings().setValue("audio/device", "SimpleAVShow absent audio test destination");
        QSettings().setValue("audio/channels", 128);
        QSettings().setValue("midi/port", "SimpleAVShow absent MIDI test destination");
        MainWindow window; window.show(); bool audioMissing = false, midiMissing = false;
        whenShown(window, "outputSettingsDialog", [&](QDialog* dialog) {
            auto* audio = dialog->findChild<QComboBox*>("audioOutputDevice");
            auto* midi = dialog->findChild<QComboBox*>("midiOutputDevice");
            auto* apply = dialog->findChild<QPushButton*>("connectAudioOutput");
            auto* channels = dialog->findChild<QSpinBox*>("audioOutputChannels");
            audioMissing = audio && audio->currentText().contains("absent audio test destination (missing)") && apply && !apply->isEnabled() && channels && channels->value() == 128;
            midiMissing = midi && midi->currentText().contains("absent MIDI test destination (missing)");
            dialog->reject();
        });
        window.findChild<QPushButton*>("outputSettingsButton")->click();
        QVERIFY(audioMissing); QVERIFY(midiMissing);
    }
    void playbackSettingsInOutputs() {
        QSettings().setValue("audio/late", "gap");
        QTemporaryDir dir; QDir caches(detail::audioCacheDirectory());
        std::shared_ptr<const AudioData> held;
        const auto unused = importCacheKey(dir.filePath("unused.wav"), 4410), inUse = importCacheKey(dir.filePath("held.wav"), 4420, &held);
        MainWindow window; window.show(); bool shown = false, cleared = false;
        whenShown(window, "outputSettingsDialog", [&](QDialog* dialog) {
            auto* sources = dialog->findChild<QComboBox*>("audioSourcePreparation");
            auto* late = dialog->findChild<QComboBox*>("lateAudioPolicy");
            shown = sources && late && sources->currentData().toInt() == static_cast<int>(AudioPreparation::Prepared) && sources->toolTip().contains("Streaming") &&
                late->currentData().toInt() == static_cast<int>(LateAudio::Gap);
            if (late) { late->setCurrentIndex(late->findData(static_cast<int>(LateAudio::Freeze))); emit late->activated(late->currentIndex()); }
            // Clearing keeps caches in use and reports what it freed.
            if (auto* clear = dialog->findChild<QPushButton*>("clearAudioCache")) {
                clear->click();
                cleared = !QFileInfo::exists(caches.filePath(unused + ".pcm")) && QFileInfo::exists(caches.filePath(inUse + ".pcm")) &&
                    clear->text().startsWith("Clear audio cache · ");
            }
            dialog->reject();
        });
        window.findChild<QPushButton*>("outputSettingsButton")->click();
        QVERIFY(shown); QVERIFY(cleared); QCOMPARE(QSettings().value("audio/late").toString(), QString("freeze"));
        QVERIFY(std::isfinite(sampleAt(*held, 100)));
    }
    void guiPlacesTextCueAndLocksEdits() {
        MainWindow window; window.show(); QTest::qWait(40);
        auto find = [&](const char* name) { return window.findChild<QPushButton*>(name); };
        QVERIFY(find("addTextButton")); QTest::mouseClick(find("addTextButton"), Qt::LeftButton); QCOMPARE(window.controller().project.show.clips.size(), std::size_t{1});
        QVERIFY(find("addCueButton")); QTest::mouseClick(find("addCueButton"), Qt::LeftButton); QCOMPARE(window.controller().project.show.markers.size(), std::size_t{1});
        // A show requiring an unchosen MIDI destination must stay stopped, including in Show mode.
        QVERIFY(window.controller().edit([](Project& p) { p.show.markers[0].message = {0xc0, 0}; }));
        // Preflight lists the missing destination; the operator may still enter Show mode.
        QString preflight;
        QTimer::singleShot(0, &window, [&] {
            auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget()); if (!box) return;
            preflight = box->informativeText();
            for (auto* button : box->buttons()) if (button->text() == "Enter Show mode anyway") button->click();
        });
        QVERIFY(find("showModeButton")); QTest::mouseClick(find("showModeButton"), Qt::LeftButton); QVERIFY(window.controller().showMode);
        QVERIFY(preflight.contains("MIDI cues need a destination")); QVERIFY(preflight.contains("unsaved changes"));
        QTest::mouseClick(find("addTextButton"), Qt::LeftButton); QCOMPARE(window.controller().project.show.clips.size(), std::size_t{1});
        // Play reports the missing MIDI destination before opening audio.
        QTest::keyClick(&window, Qt::Key_Space); QCOMPARE(window.controller().transport.state(), State::Stopped);
        window.controller().dirty = false;
    }
    void outputsOpenAtMarkerHold_data() {
        QTest::addColumn<int>("entry");
        QTest::addColumn<bool>("async");
        QTest::newRow("Outputs button with async") << 0 << true;
        QTest::newRow("Show output menu with async") << 1 << true;
        QTest::newRow("Project menu with async") << 2 << true;
        QTest::newRow("Outputs button without async") << 0 << false;
    }
    void outputsOpenAtMarkerHold() {
        QFETCH(int, entry); QFETCH(bool, async);
        MainWindow window; auto& controller = window.controller();
        auto project = async ? demoProject() : newProject();
        project.show.markers = {{"hold", "Wait", 0, true, CueTiming::Arrival, {}}};
        controller.replace(std::move(project)); window.show();
        QVERIFY(controller.transport.command({Action::Play})); controller.transport.render(nullptr, 1, 0);
        QCOMPARE(controller.transport.state(), State::Held);
        QCOMPARE(controller.transport.asyncVoices(), async ? 1 : 0);

        bool opened = false, locked = false, playbackPreserved = false, unlockedAfterStop = false;
        whenShown(window, "outputSettingsDialog", [&](QDialog* dialog) {
            opened = dialog->isVisible();
            auto* audio = dialog->findChild<QPushButton*>("connectAudioOutput");
            auto* midi = dialog->findChild<QPushButton*>("connectMidiOutput");
            auto* host = dialog->findChild<QLineEdit*>("simpleAUHostUrl");
            auto* console = dialog->findChild<QLineEdit*>("grandMA3Host");
            auto* display = dialog->findChild<QPushButton*>("openProgramDisplay");
            auto* stop = dialog->findChild<QPushButton*>("stopForOutputSettings");
            auto* explanation = dialog->findChild<QLabel*>("outputConnectionStatus");
            locked = audio && midi && host && console && display && stop && explanation && !audio->isEnabled() && !midi->isEnabled() && !host->isEnabled() && !console->isEnabled() &&
                !midi->toolTip().isEmpty() && display->isEnabled() && stop->isVisible() && explanation->text().contains("stop marker");
            controller.transport.render(nullptr, 1, 0);
            playbackPreserved = controller.transport.state() == State::Held && controller.position() == 0 &&
                controller.transport.asyncVoices() == (async ? 1 : 0);
            if (stop) {
                QTest::mouseClick(stop, Qt::LeftButton);
                unlockedAfterStop = controller.transport.state() == State::Stopped && controller.transport.asyncVoices() == 0 &&
                    midi && midi->isEnabled() && host && host->isEnabled() && console && console->isEnabled() && stop->isHidden();
            }
            dialog->reject();
        });
        if (entry == 2) {
            auto* action = window.findChild<QAction*>("outputSettingsAction"); QVERIFY(action); QVERIFY(action->isEnabled()); action->trigger();
        } else if (entry == 1) {
            auto* arrow = window.findChild<QPushButton*>("showOutputMenuButton"); QVERIFY(arrow); QVERIFY(arrow->isEnabled());
            bool settingsEnabled = false;
            QTimer::singleShot(50, &window, [&] {
                auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget()); if (!menu) return;
                QAction* settings = nullptr; for (auto* action : menu->actions()) if (action->text() == "Output settings…") settings = action;
                menu->close(); if (settings && settings->isEnabled()) { settingsEnabled = true; settings->trigger(); }
            });
            QTest::mouseClick(arrow, Qt::LeftButton); QVERIFY(settingsEnabled);
        } else {
            auto* button = window.findChild<QPushButton*>("outputSettingsButton");
            QVERIFY(button); QVERIFY(button->isEnabled()); QTest::mouseClick(button, Qt::LeftButton);
        }
        QVERIFY(opened); QVERIFY(locked); QVERIFY(playbackPreserved); QVERIFY(unlockedAfterStop);
    }
    void programOutputUsesSecondaryScreen() {
        if (qEnvironmentVariable("SAV_TEST_DISPLAYS") != "1") QSKIP("Set SAV_TEST_DISPLAYS=1 with two displays and the native platform plugin");
        MainWindow window; window.show();
        auto* editorScreen = window.screen();
        const auto screens = QGuiApplication::screens();
        QScreen* target = nullptr;
        int targetIndex = -1;
        for (int i = 0; i < screens.size(); ++i) if (screens[i] != editorScreen) { target = screens[i]; targetIndex = i; break; }
        QVERIFY2(target, "This test requires a second display distinct from the editor's display");
        auto* outputs = window.findChild<QPushButton*>("outputSettingsButton"); QVERIFY(outputs);
        for (int attempt = 0; attempt < 2; ++attempt) {
            bool selected = false;
            whenShown(window, "outputSettingsDialog", [&](QDialog* dialog) {
                auto* displays = dialog->findChild<QComboBox*>("audienceOutputDisplay");
                auto* open = dialog->findChild<QPushButton*>("openProgramDisplay");
                if (displays && open) {
                    const int item = displays->findData(targetIndex);
                    if (item >= 0) { displays->setCurrentIndex(item); open->click(); selected = true; }
                }
                dialog->reject();
            });
            outputs->click(); QVERIFY(selected);
            QWidget* program = nullptr;
            for (auto* widget : window.findChildren<QWidget*>()) if (widget->windowTitle() == "SimpleAVShow — Program") { program = widget; break; }
            QVERIFY(program); QTRY_VERIFY(program->isVisible()); QVERIFY(program->isFullScreen());
            QTRY_COMPARE(program->screen(), target);
            QTRY_COMPARE(program->geometry(), target->geometry());
            QTRY_COMPARE(program->windowHandle()->geometry(), target->geometry());
            QVERIFY(window.isVisible()); QCOMPARE(window.screen(), editorScreen);
            program->hide();
        }
    }
    void outputEntryPointsShowWhenUnavailable() {
        MainWindow window; window.show();
        auto* outputs = window.findChild<QPushButton*>("outputSettingsButton");
        auto* showOutput = window.findChild<QPushButton*>("showOutputButton");
        auto* arrow = window.findChild<QPushButton*>("showOutputMenuButton");
        auto* action = window.findChild<QAction*>("outputSettingsAction");
        QVERIFY(outputs); QVERIFY(showOutput); QVERIFY(arrow); QVERIFY(action);
        window.controller().setShowMode(true);
        QVERIFY(!outputs->isEnabled()); QVERIFY(!action->isEnabled());
        QVERIFY(outputs->toolTip().contains("show mode"));
        // Opening the audience picture stays one click away during a show.
        QVERIFY(showOutput->isEnabled()); QVERIFY(arrow->isEnabled());
        window.controller().setShowMode(false);
        QVERIFY(outputs->isEnabled()); QVERIFY(action->isEnabled());
        window.controller().busy = true;
        QTRY_VERIFY(!outputs->isEnabled() && !action->isEnabled());
        QVERIFY(outputs->toolTip().contains("media preparation")); QVERIFY(showOutput->isEnabled());
        window.controller().busy = false;
        QTRY_VERIFY(outputs->isEnabled() && action->isEnabled());
    }
    void showOutputButtonTogglesProgramOutput() {
        MainWindow window; window.show(); QTest::qWait(20);
        auto* showOutput = window.findChild<QPushButton*>("showOutputButton"); QVERIFY(showOutput);
        QCOMPARE(showOutput->accessibleName(), QString("Open show output"));
        auto program = [&]() -> QWidget* { for (auto* w : window.findChildren<QWidget*>()) if (w->windowTitle() == "SimpleAVShow — Program") return w; return nullptr; };
        // Answers the next confirmation box (cover the editor / close during a show) with the given button.
        auto answer = [&](QMessageBox::StandardButton choice, QString* title = nullptr) {
            auto* timer = new QTimer(&window); auto started = std::make_shared<QElapsedTimer>(); started->start();
            QObject::connect(timer, &QTimer::timeout, &window, [timer, started, choice, title] {
                auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget());
                if (!box && !started->hasExpired(3000)) return;
                timer->stop(); timer->deleteLater(); if (!box) return;
                if (title) *title = box->text();
                box->button(choice)->click();
            });
            timer->start(5);
        };
        const bool editorOnly = QGuiApplication::screens().size() == 1;
        QString asked;
        if (editorOnly) answer(QMessageBox::Ok, &asked);
        QTest::mouseClick(showOutput, Qt::LeftButton);
        if (editorOnly) QVERIFY(asked.contains("cover it"));
        QVERIFY(program()); QTRY_VERIFY(program()->isVisible());
        QCOMPARE(showOutput->accessibleName(), QString("Close show output"));
        QTest::mouseClick(showOutput, Qt::LeftButton);
        QVERIFY(!program()->isVisible()); QCOMPARE(showOutput->accessibleName(), QString("Open show output"));
        // The remembered display opens again; in Show mode closing asks first.
        if (editorOnly) answer(QMessageBox::Ok);
        QTest::mouseClick(showOutput, Qt::LeftButton); QTRY_VERIFY(program()->isVisible());
        window.controller().setShowMode(true); QVERIFY(showOutput->isEnabled());
        asked.clear(); answer(QMessageBox::Cancel, &asked);
        QTest::mouseClick(showOutput, Qt::LeftButton);
        QVERIFY(asked.contains("no longer see")); QVERIFY(program()->isVisible());
        answer(QMessageBox::Close);
        QTest::mouseClick(showOutput, Qt::LeftButton);
        QVERIFY(!program()->isVisible()); QCOMPARE(showOutput->accessibleName(), QString("Open show output"));
        window.controller().setShowMode(false);
    }
    void crossfadeInspectorFollowsLinkedLoopAndUndo() {
        MainWindow window; window.resize(1400, 900); window.show(); auto& c = window.controller();
        MediaAsset video; video.id = "video"; video.name = "Clip.mov"; video.video = true; video.duration = 4;
        video.audio = std::make_shared<AudioData>(AudioData{std::vector<float>(static_cast<std::size_t>(frames(3)) * 2)});
        QVERIFY(c.edit([&](Project& p) {
            p.assets.insert(video.id, video);
            Clip picture; picture.id = "pic"; picture.assetId = "video"; picture.offset = frames(.5); picture.duration = frames(2); picture.link = "L";
            Clip sound = picture; sound.id = "snd"; sound.track = 2; p.show.clips = {picture, sound};
        }));
        auto* timeline = window.findChild<Timeline*>(); timeline->selectClip("pic");
        QCheckBox* loop = nullptr;
        for (auto* box : window.findChildren<QCheckBox*>()) if (box->text() == "Loop source") loop = box;
        auto* crossfade = window.findChild<QCheckBox*>("clipCrossfade");
        auto* length = window.findChild<QDoubleSpinBox*>("clipCrossfadeLength");
        QVERIFY(loop && crossfade && length); QVERIFY(!crossfade->isVisible()); QVERIFY(!length->isVisible());
        loop->click(); QVERIFY(crossfade->isVisible()); QVERIFY(!crossfade->isChecked());
        QVERIFY(length->isVisible()); QVERIFY(!length->isEnabled()); QCOMPARE(length->value(), .5);
        QCOMPARE(length->maximum(), 1.25); // Half the shorter linked source after Source in.
        crossfade->click(); QVERIFY(length->isEnabled());
        timeline->selectClip("snd"); QVERIFY(crossfade->isChecked());
        const auto before = c.undoCount();
        length->setLocale(QLocale::c()); length->setFocus(); length->selectAll(); QTest::keyClicks(length, "0.375"); QTest::keyClick(length, Qt::Key_Return);
        QCOMPARE(c.undoCount(), before + 1);
        for (const auto& clip : c.project.show.clips) {
            QVERIFY(clip.loop && clip.crossfade); QCOMPARE(clip.crossfadeLength, frames(.375));
            const auto range = clip.sourceRange(ownSourceLength(c.project, clip));
            QCOMPARE(range.end, frames(3)); QCOMPARE(range.restart(), frames(.875));
            QCOMPARE(clip.duration, frames(2));
        }
        c.undo(); QCOMPARE(length->value(), .5); c.redo(); QCOMPARE(length->value(), .375);
        timeline->selectClip("pic"); QCOMPARE(length->value(), .375);
        crossfade->click(); QVERIFY(!length->isEnabled());
        for (const auto& clip : c.project.show.clips) { QVERIFY(clip.loop && !clip.crossfade); QCOMPARE(clip.crossfadeLength, frames(.375)); }
        crossfade->click(); loop->click(); QVERIFY(!crossfade->isVisible()); QVERIFY(!length->isVisible());
        loop->click(); QVERIFY(crossfade->isChecked()); QCOMPARE(length->value(), .375);
        c.setShowMode(true); QVERIFY(!crossfade->isEnabled()); QVERIFY(!length->isEnabled());
        c.setShowMode(false); c.dirty = false;
    }
    void showModeKeepsSpaceOutOfTheMediaSearch() {
        MainWindow window; window.show(); QVERIFY(QTest::qWaitForWindowExposed(&window)); window.activateWindow();
        auto* search = window.findChild<QLineEdit*>("mediaSearch"); QVERIFY(search);
        search->setFocus(); QTRY_VERIFY(search->hasFocus());
        QTest::keyClicks(search, "a b"); QCOMPARE(search->text(), QString("a b"));
        window.controller().setShowMode(true);
        QTRY_VERIFY(!search->isEnabled()); QVERIFY(!search->hasFocus());
        window.controller().setShowMode(false);
        QTRY_VERIFY(search->isEnabled());
    }
    void mediaPoolSortingFilteringAndPersistence() {
        auto makeShow = [] {
            auto project = newProject();
            project.show.clips.clear(); project.show.markers.clear(); project.assets.clear();
            auto audio = std::make_shared<AudioData>();
            audio->samples.assign(static_cast<std::size_t>(frames(5)) * 2, .1f);
            auto addAsset = [&](QString id, QString name, bool image, bool video, double duration, bool offline = false) {
                MediaAsset a;
                a.id = id; a.name = name; a.image = image; a.video = video; a.duration = duration; a.offline = offline;
                a.path = "/tmp/" + name;
                if (!image && !video) a.audio = audio;
                if (offline) a.problem = "Missing file";
                project.assets.insert(a.id, a);
            };
            // Deliberately use scrambled IDs so QMap order does not match any meaningful sort order.
            addAsset("z-id", "channel-2.wav", false, false, 12.0);
            addAsset("a-id", "channel-10.wav", false, false, 4.0);
            addAsset("m-id", "Beta.mp4", false, true, 30.0);
            addAsset("b-id", "alpha.png", true, false, 60.0);
            addAsset("k-id", "channel-1.wav", false, false, 8.0, true);
            // Place clips: Beta.mp4 at 20 s (2 clips), channel-10.wav at 5 s (1 clip), alpha.png at 10 s (1 clip).
            // channel-2.wav and channel-1.wav remain unused.
            Clip c1; c1.id = "c1"; c1.assetId = "m-id"; c1.track = 0; c1.start = frames(20); c1.duration = frames(5);
            Clip c2; c2.id = "c2"; c2.assetId = "m-id"; c2.track = 0; c2.start = frames(40); c2.duration = frames(5);
            Clip c3; c3.id = "c3"; c3.assetId = "a-id"; c3.track = 2; c3.start = frames(5); c3.duration = frames(4); c3.audio = audio;
            Clip c4; c4.id = "c4"; c4.assetId = "b-id"; c4.track = 1; c4.start = frames(10); c4.duration = frames(5);
            project.show.clips = {c1, c2, c3, c4};
            return project;
        };
        MainWindow window;
        window.controller().replace(makeShow());
        auto* list = window.findChild<QListWidget*>("mediaLibrary");
        auto* search = window.findChild<QLineEdit*>("mediaSearch");
        auto* sortCombo = window.findChild<QComboBox*>("mediaSort");
        auto* sortDir = window.findChild<QToolButton*>("mediaSortDir");
        auto* filterCombo = window.findChild<QComboBox*>("mediaFilter");
        auto* emptyLabel = window.findChild<QLabel*>("mediaEmpty");
        QVERIFY(list && search && sortCombo && sortDir && filterCombo && emptyLabel);
        auto ids = [&] {
            QStringList out;
            for (int i = 0; i < list->count(); ++i) out << list->item(i)->data(Qt::UserRole).toString();
            return out;
        };
        // Default: natural case-insensitive Name ascending (alpha.png, Beta.mp4, channel-1.wav, channel-2.wav, channel-10.wav).
        QCOMPARE(ids(), QStringList({"b-id", "m-id", "k-id", "z-id", "a-id"}));
        // The plain C locale (minimal Linux setups) must sort numbers naturally too.
        const QLocale defaultLocale; QLocale::setDefault(QLocale::c()); window.controller().replace(makeShow());
        const QStringList cLocaleOrder = ids(); QLocale::setDefault(defaultLocale);
        QCOMPARE(cLocaleOrder, QStringList({"b-id", "m-id", "k-id", "z-id", "a-id"}));
        // Selection is preserved across sort changes and refreshes.
        list->setCurrentRow(2); // k-id (channel-1.wav)
        sortDir->click(); // Name descending
        QCOMPARE(ids(), QStringList({"a-id", "z-id", "k-id", "m-id", "b-id"}));
        QCOMPARE(list->currentItem()->data(Qt::UserRole).toString(), QString("k-id"));
        // Type ascending: Audio (channel-1, channel-2, channel-10), Image (alpha), Video (Beta).
        sortDir->click(); // back to ascending
        sortCombo->setCurrentIndex(sortCombo->findData("type"));
        QCOMPARE(ids(), QStringList({"k-id", "z-id", "a-id", "b-id", "m-id"}));
        // Type descending: Video (Beta), Image (alpha), Audio (channel-1, channel-2, channel-10).
        sortDir->click();
        QCOMPARE(ids(), QStringList({"m-id", "b-id", "k-id", "z-id", "a-id"}));
        // Duration ascending: 4s, 8s, 12s, 30s, 60s.
        sortDir->click();
        sortCombo->setCurrentIndex(sortCombo->findData("duration"));
        QCOMPARE(ids(), QStringList({"a-id", "k-id", "z-id", "m-id", "b-id"}));
        // Timeline order ascending: used earliest-to-latest (5s, 10s, 20s), then unused by natural name.
        sortCombo->setCurrentIndex(sortCombo->findData("timeline"));
        QCOMPARE(ids(), QStringList({"a-id", "b-id", "m-id", "k-id", "z-id"}));
        // Timeline order descending: used latest-to-earliest (20s, 10s, 5s), unused still last.
        sortDir->click();
        QCOMPARE(ids(), QStringList({"m-id", "b-id", "a-id", "k-id", "z-id"}));
        // Usage descending: Beta (2), then alpha & channel-10 (1 each, natural name), then unused (0 each).
        sortCombo->setCurrentIndex(sortCombo->findData("usage"));
        QCOMPARE(ids(), QStringList({"m-id", "b-id", "a-id", "k-id", "z-id"}));
        // Filter by type and status.
        filterCombo->setCurrentIndex(filterCombo->findData("audio"));
        QCOMPARE(ids(), QStringList({"a-id", "k-id", "z-id"}));
        filterCombo->setCurrentIndex(filterCombo->findData("video"));
        QCOMPARE(ids(), QStringList({"m-id"}));
        filterCombo->setCurrentIndex(filterCombo->findData("image"));
        QCOMPARE(ids(), QStringList({"b-id"}));
        filterCombo->setCurrentIndex(filterCombo->findData("used"));
        QCOMPARE(ids(), QStringList({"m-id", "b-id", "a-id"}));
        filterCombo->setCurrentIndex(filterCombo->findData("unused"));
        QCOMPARE(ids(), QStringList({"k-id", "z-id"}));
        filterCombo->setCurrentIndex(filterCombo->findData("offline"));
        QCOMPARE(ids(), QStringList({"k-id"}));
        // Search + empty-state handling.
        filterCombo->setCurrentIndex(filterCombo->findData("all"));
        search->setText("CHANNEL");
        QCOMPARE(ids(), QStringList({"a-id", "k-id", "z-id"}));
        QVERIFY(!emptyLabel->isVisible());
        search->setText("no-such-asset");
        QCOMPARE(list->count(), 0);
        QVERIFY(!emptyLabel->isHidden());
        QVERIFY(list->isHidden());
        search->clear();
        QCOMPARE(list->count(), 5);
        QVERIFY(emptyLabel->isHidden());
        QVERIFY(!list->isHidden());
        // Sort preference and direction persist across MainWindow instances.
        MainWindow restored;
        auto* restoredSort = restored.findChild<QComboBox*>("mediaSort");
        auto* restoredDir = restored.findChild<QToolButton*>("mediaSortDir");
        QVERIFY(restoredSort && restoredDir);
        QCOMPARE(restoredSort->currentData().toString(), QString("usage"));
        QCOMPARE(restoredDir->text(), QString("↓"));
        // Offline media with image=false, video=false falls back to extension (or unknown) instead of Audio.
        QSettings().clear();
        auto offlineShow = newProject();
        offlineShow.show.clips.clear(); offlineShow.show.markers.clear(); offlineShow.assets.clear();
        MediaAsset missingVideo; missingVideo.id = "mv"; missingVideo.name = "missing.mp4"; missingVideo.path = "/tmp/missing.mp4"; missingVideo.offline = true; missingVideo.problem = "Missing";
        MediaAsset missingImage; missingImage.id = "mi"; missingImage.name = "missing.png"; missingImage.path = "/tmp/missing.png"; missingImage.offline = true; missingImage.problem = "Missing";
        MediaAsset missingUnknown; missingUnknown.id = "mu"; missingUnknown.name = "mystery.bin"; missingUnknown.path = "/tmp/mystery.bin"; missingUnknown.offline = true; missingUnknown.problem = "Missing";
        offlineShow.assets.insert(missingVideo.id, missingVideo);
        offlineShow.assets.insert(missingImage.id, missingImage);
        offlineShow.assets.insert(missingUnknown.id, missingUnknown);
        MainWindow offlineWin;
        offlineWin.controller().replace(offlineShow);
        auto* offList = offlineWin.findChild<QListWidget*>("mediaLibrary");
        auto* offFilter = offlineWin.findChild<QComboBox*>("mediaFilter");
        auto* offSort = offlineWin.findChild<QComboBox*>("mediaSort");
        QVERIFY(offList && offFilter && offSort);
        auto offIds = [&] {
            QStringList out;
            for (int i = 0; i < offList->count(); ++i) out << offList->item(i)->data(Qt::UserRole).toString();
            return out;
        };
        offFilter->setCurrentIndex(offFilter->findData("audio"));
        QCOMPARE(offIds(), QStringList{});
        offFilter->setCurrentIndex(offFilter->findData("video"));
        QCOMPARE(offIds(), QStringList{"mv"});
        offFilter->setCurrentIndex(offFilter->findData("image"));
        QCOMPARE(offIds(), QStringList{"mi"});
        offFilter->setCurrentIndex(offFilter->findData("offline"));
        offSort->setCurrentIndex(offSort->findData("type"));
        QCOMPARE(offIds(), QStringList({"mi", "mv", "mu"}));
        // Explicit sort change scrolls the selected asset into view when it moves offscreen.
        QSettings().clear();
        auto tallShow = newProject();
        tallShow.show.clips.clear(); tallShow.show.markers.clear(); tallShow.assets.clear();
        for (int i = 1; i <= 25; ++i) {
            MediaAsset a;
            a.id = QString("id-%1").arg(i, 2, 10, QLatin1Char('0'));
            a.name = QString("track-%1.wav").arg(i, 2, 10, QLatin1Char('0'));
            a.path = "/tmp/" + a.name;
            a.duration = i;
            tallShow.assets.insert(a.id, a);
        }
        MainWindow scrollWin;
        scrollWin.controller().replace(tallShow);
        scrollWin.show(); QVERIFY(QTest::qWaitForWindowExposed(&scrollWin));
        auto* scrollList = scrollWin.findChild<QListWidget*>("mediaLibrary");
        auto* scrollDir = scrollWin.findChild<QToolButton*>("mediaSortDir");
        QVERIFY(scrollList && scrollDir);
        QVERIFY(scrollList->verticalScrollBar()->maximum() > 0);
        scrollList->setCurrentRow(0); // track-01.wav at top
        QCOMPARE(scrollList->currentItem()->data(Qt::UserRole).toString(), QString("id-01"));
        scrollDir->click(); // Reverse sort moves id-01 to the bottom
        QCOMPARE(scrollList->currentItem()->data(Qt::UserRole).toString(), QString("id-01"));
        QVERIFY(scrollList->viewport()->rect().intersects(scrollList->visualItemRect(scrollList->currentItem())));
    }
};
QTEST_MAIN(WindowTests)
#include "window_tests.moc"
