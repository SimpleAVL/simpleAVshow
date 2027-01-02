#include "app/MainWindow.h"
#include "app/Project.h"
#include "media/Media.h"
#include "media_fixtures.h"
#include <QAction>
#include <QCheckBox>
#include <QContextMenuEvent>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QPushButton>
#include <QScrollBar>
#include <QTimer>
#ifndef Q_OS_WIN
#include <unistd.h>
#endif

using namespace sav;
using namespace sav::test;
namespace {
struct PaintSpy : QObject {
    QRegion region; int count = 0;
    bool eventFilter(QObject*, QEvent* e) override { if (e->type() == QEvent::Paint) { region += static_cast<QPaintEvent*>(e)->region(); ++count; } return false; }
};
// A long, empty show: the playhead can travel without holds or clips.
Project longShow() { auto p = newProject(); p.show.clips.clear(); p.show.markers.clear(); p.show.duration = frames(600); return p; }
}
class TimelineTests : public QObject {
    Q_OBJECT
    Home home_;
private slots:
    void initTestCase() { home_.setUp("TimelineTests"); }
    void cleanupTestCase() { home_.removeCaches(); }
    void init() { resetSettings(); }
    void editsPastTheEndLengthenTheShow() {
        MainWindow window; window.show(); auto& c = window.controller();
        const auto act = [&](const QString& text) { for (auto* a : window.findChildren<QAction*>()) if (a->text() == text) { a->trigger(); return true; } return false; };
        QVERIFY(c.edit([](Project& p) { p.show.clips.clear(); p.show.markers.clear(); p.show.duration = frames(10); }));
        // A clip or cue placed past the end grows the show instead of being refused.
        QVERIFY(c.edit([](Project& p) { Clip clip; clip.id = "t"; clip.text = "Late"; clip.track = 0; clip.start = frames(8); clip.duration = frames(6); p.show.clips.push_back(clip); }));
        QCOMPARE(c.project.show.duration, frames(14));
        QVERIFY(c.edit([](Project& p) { p.show.markers.push_back({"m", "Late cue", frames(20), true}); }));
        QCOMPARE(c.project.show.duration, frames(20) + 1); // One sample past a cue that grows the show, so it fires.
        // Nudging past the end and duplicating at the end both extend it.
        auto* timeline = window.findChild<Timeline*>(); timeline->selectMarker("m");
        QVERIFY(act("Nudge right one second")); QCOMPARE(c.project.show.duration, frames(21) + 1);
        timeline->selectClip("t"); QVERIFY(act("Duplicate clip"));
        QCOMPARE(c.project.show.clips.size(), std::size_t{2}); QCOMPARE(c.project.show.duration, frames(21) + 1);
        QVERIFY(act("Duplicate clip")); QCOMPARE(c.project.show.duration, frames(26));
        c.undo(); QCOMPARE(c.project.show.duration, frames(21) + 1); QCOMPARE(c.project.show.clips.size(), std::size_t{2});
        c.redo(); QCOMPARE(c.project.show.duration, frames(26)); QCOMPARE(c.project.show.clips.size(), std::size_t{3});
        // A duration that is not positive is still refused, rather than silently fitted to the content.
        QVERIFY(!c.edit([](Project& p) { p.width = 1000; p.show.duration = 0; })); QCOMPARE(c.project.show.duration, frames(26));
        // Shortening the show keeps everything inside it; removing content leaves the length alone.
        QVERIFY(c.edit([](Project& p) { p.show.duration = frames(1); })); QCOMPARE(c.project.show.duration, frames(26));
        QVERIFY(c.edit([](Project& p) { p.show.clips.clear(); })); QCOMPARE(c.project.show.duration, frames(26));
        c.undo(); c.undo(); QCOMPARE(c.project.show.duration, frames(26));
        // The playhead can sit past the end, so items placed at it land there; Play refuses from there.
        const int range = timeline->horizontalScrollBar()->maximum();
        c.seek(frames(400)); emit c.tick(); QVERIFY(timeline->horizontalScrollBar()->maximum() > range); // A parked playhead stays reachable.
        c.seek(0); emit c.tick(); QCOMPARE(timeline->horizontalScrollBar()->maximum(), range); // and the range shrinks back after.
        c.seek(maxFrame); emit c.tick(); c.seek(0); emit c.tick(); QCOMPARE(timeline->horizontalScrollBar()->maximum(), range);
        c.seek(frames(40)); QCOMPARE(c.position(), frames(40));
        timeline->selectClip("t"); QVERIFY(act("Copy clip")); timeline->selectedTrack = 0; QVERIFY(act("Paste clip at playhead"));
        QCOMPARE(c.project.show.clips.back().start, frames(40)); QCOMPARE(c.position(), frames(40));
        QCOMPARE(c.project.show.duration, c.project.show.clips.back().end());
        c.seek(c.project.show.duration + frames(1)); QVERIFY(!c.toggle()); QVERIFY(c.status.contains("past the end")); c.transport.render(nullptr, 0, 0); QVERIFY(c.transport.state() != State::Playing);
        // A cue already inside the show, even exactly on its end, does not grow it.
        const Frame end = c.project.show.duration;
        QVERIFY(c.edit([=](Project& p) { p.show.markers.push_back({"edge", "Edge", end, false}); })); QCOMPARE(c.project.show.duration, end);
        c.dirty = false;
    }
    void splitAtPlayheadFromClipMenu() {
        MainWindow window; window.show(); auto& c = window.controller(); auto* timeline = window.findChild<Timeline*>();
        QVERIFY(c.edit([](Project& p) {
            p.show.clips.clear(); p.show.markers.clear();
            Clip clip; clip.id = "a"; clip.text = "A"; clip.track = 0; clip.start = frames(2); clip.duration = frames(6);
            clip.alpha.points = {{0, 0}, {frames(6), 1}}; p.show.clips.push_back(clip);
            clip.id = "other"; clip.track = 1; clip.alpha.points.clear(); p.show.clips.push_back(clip);
        }));
        timeline->resize(1200, 400); timeline->setZoom(22); timeline->horizontalScrollBar()->setValue(0);
        const auto& clips = c.project.show.clips; QStringList texts; bool enabled = false; QString tip;
        const auto openMenu = [&](QPoint at, bool choose) {
            texts.clear(); enabled = false; tip.clear();
            QObject scope; // Drops the timer if no menu opens.
            QTimer::singleShot(0, &scope, [&] {
                auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget()); if (!menu) return;
                for (auto* a : menu->actions()) { texts << a->text(); if (a->text() == "Split at playhead") { enabled = a->isEnabled(); tip = a->toolTip(); if (choose) menu->setActiveAction(a); } }
                if (enabled && choose) QTest::keyClick(menu, Qt::Key_Return); else menu->close();
            });
            auto* view = timeline->viewport(); QContextMenuEvent event(QContextMenuEvent::Mouse, at, view->mapToGlobal(at)); QApplication::sendEvent(view, &event);
        };
        const auto refused = [&](const char* reason) { return texts.contains("Split at playhead") && !enabled && tip.contains(reason); };
        const QPoint body(190 + 5 * 22, 58 + 10), point(190 + 2 * 22, 58 + 56 - 5 - 4);
        // Without a selection the shortcut's command explains itself.
        timeline->selectTrack(0);
        for (auto* a : window.findChildren<QAction*>()) if (a->text() == "Split clip at playhead") a->trigger();
        QVERIFY(c.status.contains("Select a clip")); QCOMPARE(clips.size(), std::size_t{2});
        // Off the clip, the entry is visible but says what to do. The edges count as outside.
        c.seek(frames(1)); openMenu(body, true); QCOMPARE(texts, QStringList{"Split at playhead"}); QVERIFY(refused("Move the playhead"));
        for (const int edge : {2, 8}) { c.seek(frames(edge)); openMenu(body, true); QVERIFY(refused("Move the playhead")); }
        // An unselected clip splits at the playhead, not at the pointer, and only that clip.
        c.seek(frames(4)); openMenu(body, true); QVERIFY(enabled);
        QCOMPARE(clips.size(), std::size_t{3}); QCOMPARE(clips[0].duration, frames(2)); QCOMPARE(clips[2].start, frames(4)); QCOMPARE(clips[2].track, 0);
        QCOMPARE(timeline->selectedClip, QString::fromStdString(clips[2].id));
        c.undo(); QCOMPARE(clips.size(), std::size_t{2});
        // Keyframe commands stay available next to it.
        openMenu(point, false); QVERIFY(texts.contains("Delete point") && texts.contains("Split at playhead"));
        timeline->selectClip("a"); openMenu(QPoint(190 + 5 * 22, (58 + 5 + 18 + 58 + 56 - 5 - 4) / 2), false);
        QVERIFY(texts.contains("S-curve") && !texts.contains("Delete point") && texts.contains("Split at playhead"));
        // Looping clips, and clips linked to one, are refused up front.
        QVERIFY(c.edit([](Project& p) { p.show.clips[0].loop = true; })); openMenu(body, true); QVERIFY(refused("Looping"));
        QVERIFY(c.edit([](Project& p) { p.show.clips[0].loop = false; p.show.clips[1].loop = true; for (auto& clip : p.show.clips) clip.link = "L"; }));
        openMenu(body, true); QVERIFY(refused("Looping"));
        QCOMPARE(clips.size(), std::size_t{2});
        c.dirty = false;
    }
    void splitClipsAtSelectedCue() {
        MainWindow window; window.show(); auto& c = window.controller();
        QAction* split = nullptr; for (auto* a : window.findChildren<QAction*>()) if (a->text() == "Split clips at selected cue") split = a;
        QVERIFY(split);
        QVERIFY(c.edit([](Project& p) {
            const auto add = [&](const char* id, int track, double start, double duration, const char* link) {
                Clip clip; clip.id = id; clip.text = id; clip.track = track; clip.link = link; clip.start = frames(start); clip.duration = frames(duration); p.show.clips.push_back(clip);
            };
            p.show.clips.clear(); p.show.tracks.clear();
            for (int i = 0; i < 5; ++i) p.show.tracks.push_back({newId().toStdString(), "Layer", true});
            p.show.tracks[2].muted = true;
            add("a", 0, 2, 4, "L"); add("b", 1, 1, 6, "L"); add("alone", 2, 0, 10, "");
            add("before", 3, 0, 4, ""); add("after", 3, 4, 2, ""); add("loop", 4, 0, 10, ""); p.show.clips.back().loop = true;
            p.show.markers = {{"cue", "Go & stop", frames(4), true}, {"end", "End", frames(20), true}, {"loops", "Loops", frames(8), true}};
        }));
        auto* timeline = window.findChild<Timeline*>(); const auto original = c.project.show.clips.size(); const auto& clips = c.project.show.clips;
        auto rev = c.projectRevision();
        timeline->selectClip("a"); split->trigger(); QCOMPARE(c.projectRevision(), rev); QVERIFY(c.status.contains("Select a cue"));
        timeline->selectMarker("end"); split->trigger(); QCOMPARE(c.projectRevision(), rev); QVERIFY(c.status.contains("No clips cross"));
        // Every spanning clip is cut once; clips that only touch the cue and looping clips are left alone.
        const auto check = [&] {
            QCOMPARE(clips.size(), original + 3); QCOMPARE(timeline->selectedMarker, QString("cue"));
            std::string link;
            for (std::size_t i = original; i < clips.size(); ++i) {
                QCOMPARE(clips[i].start, frames(4));
                if (clips[i].track > 1) { QVERIFY(clips[i].link.empty()); continue; }
                QVERIFY(!clips[i].link.empty() && clips[i].link != "L"); if (link.empty()) link = clips[i].link; QCOMPARE(clips[i].link, link);
            }
            for (const auto& clip : clips) if (clip.id == "loop") QCOMPARE(clip.duration, frames(10));
            QVERIFY2(c.status.contains("Split 3 clips") && c.status.contains("Left 1 looping"), qPrintable(c.status));
        };
        timeline->selectMarker("cue"); split->trigger(); check();
        c.undo(); QCOMPARE(clips.size(), original); // One undo step.
        // The cue flag's context menu does the same without selecting the cue first.
        timeline->resize(1200, 400); timeline->setZoom(22); timeline->horizontalScrollBar()->setValue(0); timeline->selectClip("alone");
        const auto openMenu = [&](int seconds, bool choose) {
            bool offered = false;
            QTimer::singleShot(0, [&] {
                auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget()); if (!menu) return;
                for (auto* a : menu->actions()) if (a->text() == "Split clips at this cue") { offered = true; if (choose) menu->setActiveAction(a); }
                if (offered && choose) QTest::keyClick(menu, Qt::Key_Return); else menu->close();
            });
            auto* view = timeline->viewport(); const QPoint at(190 + seconds * 22 + 3, 40);
            QContextMenuEvent event(QContextMenuEvent::Mouse, at, view->mapToGlobal(at)); QApplication::sendEvent(view, &event);
            return offered;
        };
        QVERIFY(!openMenu(6, true)); QVERIFY(openMenu(4, false)); QCOMPARE(clips.size(), original);
        QVERIFY(openMenu(4, true)); check();
        // A typed cue time that is not committed yet decides where to cut.
        c.undo(); timeline->selectMarker("cue");
        auto* time = window.findChild<QDoubleSpinBox*>("markerTime"); QVERIFY(time); time->setFocus(); time->selectAll(); QTest::keyClicks(time, "5"); split->trigger();
        QCOMPARE(clips.back().start, frames(5));
        // With only looping material under the cue, nothing changes.
        QVERIFY(c.edit([](Project& p) { std::erase_if(p.show.clips, [](const Clip& clip) { return !clip.loop; }); }));
        rev = c.projectRevision(); timeline->selectMarker("loops"); split->trigger();
        QCOMPARE(c.projectRevision(), rev); QVERIFY(c.status.contains("Looping clips"));
        // A clip linked to a looping partner stays whole too, and a cut through a curved fade is reported.
        QVERIFY(c.edit([](Project& p) {
            p.show.clips.back().link = "M"; Clip partner = p.show.clips.back(); partner.id = "partner"; partner.track = 0; partner.loop = false; p.show.clips.push_back(partner);
        }));
        rev = c.projectRevision(); split->trigger(); QCOMPARE(c.projectRevision(), rev);
        QVERIFY(c.edit([](Project& p) {
            Clip fade; fade.id = "fade"; fade.text = "Fade"; fade.track = 1; fade.start = frames(6); fade.duration = frames(4);
            fade.alpha.points = {{0, 0, CurveShape::SCurve, 1}, {frames(4), 1}}; p.show.clips.push_back(fade);
        }));
        split->trigger(); QCOMPARE(clips.size(), std::size_t{4});
        QVERIFY2(c.status.contains("Left 2 looping") && c.status.contains("changed shape on 1 clip;"), qPrintable(c.status));
        // Between close flags, the one under the pointer is chosen whatever their stored order.
        QVERIFY(c.edit([](Project& p) { p.show.markers = {{"right", "Right", frames(4) + frames(14. / 22), true}, {"left", "Left", frames(4), true}}; }));
        QTest::mouseClick(timeline->viewport(), Qt::LeftButton, {}, QPoint(190 + 4 * 22 + 5, 40)); QCOMPARE(timeline->selectedMarker, QString("left"));
        QTest::mouseClick(timeline->viewport(), Qt::LeftButton, {}, QPoint(190 + 4 * 22 + 14 + 5, 40)); QCOMPARE(timeline->selectedMarker, QString("right"));
        c.dirty = false;
    }
    void linkedPictureAndSoundMoveTrimSplitAndDeleteTogether() {
        MainWindow window; window.show(); auto& c = window.controller();
        const auto act = [&](const QString& text) { for (auto* a : window.findChildren<QAction*>()) if (a->text() == text) { a->trigger(); return true; } return false; };
        QTemporaryDir dir; writeBytes(dir.filePath("tone.wav"), waveBytes(16, 1, 2, 48000, false, frames(8)));
        QImage still(64, 36, QImage::Format_RGB32); still.fill(Qt::blue); QVERIFY(still.save(dir.filePath("still.png")));
        auto sound = loadMedia(dir.filePath("tone.wav")); auto image = loadMedia(dir.filePath("still.png"));
        QVERIFY(c.edit([&](Project& p) {
            p.assets.insert(sound.id, sound); p.assets.insert(image.id, image);
            Clip picture; picture.id = "pic"; picture.assetId = image.id.toStdString(); picture.track = 0; picture.start = frames(2); picture.duration = frames(4); picture.link = "L";
            Clip audio = picture; audio.id = "snd"; audio.assetId = sound.id.toStdString(); audio.track = 2;
            p.show.clips = {picture, audio};
        }));
        const auto clip = [&](const char* id) { for (const auto& x : c.project.show.clips) if (x.id == id) return x; return Clip{}; };
        auto* timeline = window.findChild<Timeline*>(); timeline->selectClip("pic");
        QVERIFY(act("Nudge right one second")); QCOMPARE(clip("snd").start, frames(3)); QCOMPARE(clip("pic").start, frames(3));
        auto* start = window.findChild<QDoubleSpinBox*>("clipStart"); start->setValue(4); QVERIFY(QMetaObject::invokeMethod(start, "editingFinished"));
        QCOMPARE(clip("snd").start, frames(4));
        c.seek(frames(5)); QVERIFY(act("Split clip at playhead"));
        QCOMPARE(c.project.show.clips.size(), std::size_t{4});
        const auto tails = std::count_if(c.project.show.clips.begin(), c.project.show.clips.end(), [&](const Clip& x) { return x.start == frames(5); });
        QCOMPARE(tails, 2); QCOMPARE(c.project.show.clips[2].link, c.project.show.clips[3].link); QVERIFY(c.project.show.clips[2].link != "L");
        // The link survives saving.
        writeProject(c.project, dir.filePath("linked.savshow")); QCOMPARE(readProject(dir.filePath("linked.savshow")).show.clips[0].link, std::string("L"));
        timeline->selectClip("pic"); window.findChild<Timeline*>()->setFocus(); QVERIFY(act("Delete selected clip / cue"));
        QCOMPARE(c.project.show.clips.size(), std::size_t{2});
        timeline->selectClip(QString::fromStdString(c.project.show.clips[0].id)); QVERIFY(act("Unlink clip"));
        QVERIFY(c.project.show.clips[0].link.empty()); QVERIFY(c.project.show.clips[1].link.empty());
        c.dirty = false;
    }
    void timelineKeyboardNavigationAndDescription() {
        MainWindow window; window.show(); auto& c = window.controller();
        QVERIFY(c.edit([](Project& p) {
            for (int i = 0; i < 3; ++i) { Clip clip; clip.id = "t" + std::to_string(i); clip.text = "Slide " + std::to_string(i); clip.track = 1; clip.start = frames(2 + 5 * i); clip.duration = frames(4); p.show.clips.push_back(clip); }
        }));
        auto* timeline = window.findChild<Timeline*>(); timeline->setFocus(); QTRY_VERIFY(timeline->hasFocus());
        QCOMPARE(timeline->selectedTrack, 0);
        QTest::keyClick(timeline, Qt::Key_Down); QCOMPARE(timeline->selectedTrack, 1);
        QVERIFY(timeline->accessibleDescription().startsWith("Track 2 of"));
        QTest::keyClick(timeline, Qt::Key_Right); QCOMPARE(timeline->selectedClip, QString("t0"));
        QTest::keyClick(timeline, Qt::Key_Right); QCOMPARE(timeline->selectedClip, QString("t1"));
        QVERIFY(timeline->accessibleDescription().startsWith("Clip Slide 1 on")); QVERIFY(timeline->accessibleDescription().contains("starts 00:00:07:00"));
        QTest::keyClick(timeline, Qt::Key_Left); QCOMPARE(timeline->selectedClip, QString("t0"));
        QTest::keyClick(timeline, Qt::Key_End); QCOMPARE(c.position(), c.project.show.duration);
        QTest::keyClick(timeline, Qt::Key_Home); QCOMPARE(c.position(), Frame{0});
        c.dirty = false;
    }
    void addingTracksPlacesNamesAndSelectsThem() {
        MainWindow window; window.show(); auto& c = window.controller(); auto* timeline = window.findChild<Timeline*>();
        const auto act = [&](const QString& text) { for (auto* a : window.findChildren<QAction*>()) if (a->text() == text) { a->trigger(); return true; } return false; };
        QVERIFY(c.edit([](Project& p) { Clip clip; clip.id = "t"; clip.text = "Title"; clip.track = 1; clip.duration = frames(2); p.show.clips.push_back(clip); }));
        const auto original = c.project.show.tracks; const auto& tracks = c.project.show.tracks;
        // The toolbar button offers just the two kinds; a picture track lands in front, and clips stay on their tracks.
        QStringList offered;
        QTimer::singleShot(0, &window, [&] {
            auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget()); if (!menu) return;
            for (auto* a : menu->actions()) offered << a->text();
            menu->close();
        });
        window.findChild<QPushButton*>("addTrackButton")->click();
        QCOMPARE(offered, QStringList({"Add picture track", "Add audio track"}));
        QVERIFY(act("Add picture track")); QCOMPARE(tracks.size(), original.size() + 1);
        QCOMPARE(tracks[0].name, std::string("Picture 1")); QVERIFY(tracks[0].visual); QCOMPARE(timeline->selectedTrack, 0); QCOMPARE(c.project.show.clips[0].track, 2);
        QVERIFY(act("Add picture track")); QCOMPARE(tracks[0].name, std::string("Picture 2"));
        QVERIFY(act("Add audio track")); QCOMPARE(tracks.back().name, std::string("Audio 1")); QVERIFY(!tracks.back().visual);
        QCOMPARE(timeline->selectedTrack, static_cast<int>(tracks.size()) - 1);
        c.undo(); c.undo(); c.undo(); QCOMPARE(tracks.size(), original.size()); QCOMPARE(c.project.show.clips[0].track, 1);
        // Show mode offers nothing.
        c.setShowMode(true); window.findChild<QPushButton*>("addTrackButton")->click(); QVERIFY(!QApplication::activePopupWidget());
        QVERIFY(act("Add audio track")); QCOMPARE(tracks.size(), original.size()); c.setShowMode(false);
        c.dirty = false;
    }
    void tracksReorderByDraggingKeysAndMenu() {
        MainWindow window; window.resize(1400, 900); window.show(); QVERIFY(QTest::qWaitForWindowExposed(&window)); auto& c = window.controller();
        QVERIFY(c.edit([](Project& p) { Clip clip; clip.id = "t"; clip.text = "Title"; clip.track = 1; clip.duration = frames(2); p.show.clips.push_back(clip); }));
        auto* timeline = window.findChild<Timeline*>(); auto* view = timeline->viewport(); const auto& tracks = c.project.show.tracks;
        const auto order = [&] { QStringList names; for (const auto& t : tracks) names << QString::fromStdString(t.name); return names; };
        const QStringList original{"Overlay", "Background", "Main audio", "Ambience", "Guide", "Click"}; QCOMPARE(order(), original);
        // Headers are 56 px rows below the 58 px ruler.
        const auto y = [&](double track) { return 58 + track * 56 - timeline->verticalScrollBar()->value(); };
        const auto send = [&](QEvent::Type type, double at, Qt::MouseButtons buttons) {
            QMouseEvent e(type, QPointF(60, at), view->mapToGlobal(QPointF(60, at)), type == QEvent::MouseMove ? Qt::NoButton : Qt::LeftButton, buttons, Qt::NoModifier); QApplication::sendEvent(view, &e);
        };
        const auto drag = [&](double from, double to) {
            send(QEvent::MouseButtonPress, y(from), Qt::LeftButton); send(QEvent::MouseMove, y((from + to) / 2), Qt::LeftButton);
            send(QEvent::MouseMove, y(to), Qt::LeftButton); send(QEvent::MouseButtonRelease, y(to), Qt::NoButton);
        };
        send(QEvent::MouseMove, y(.5), Qt::NoButton); QCOMPARE(view->cursor().shape(), Qt::OpenHandCursor);
        const auto revision = c.projectRevision();
        // A plain click, or a drop beside the track's own place, changes nothing.
        drag(1.5, 1.5); drag(1.5, 1.8); drag(1.5, 1.2); QCOMPARE(c.projectRevision(), revision); QCOMPARE(timeline->selectedTrack, 1);
        // Dropping on the lower half of a row lands below it, on the upper half above it. The clip follows its track.
        drag(1.5, 2.8); QCOMPARE(order(), QStringList({"Overlay", "Main audio", "Background", "Ambience", "Guide", "Click"}));
        QCOMPARE(timeline->selectedTrack, 2); QCOMPARE(c.project.show.clips[0].track, 2);
        drag(2.5, .2); QCOMPARE(order(), QStringList({"Background", "Overlay", "Main audio", "Ambience", "Guide", "Click"}));
        QCOMPARE(timeline->selectedTrack, 0); QCOMPARE(c.project.show.clips[0].track, 0);
        c.undo(); c.undo(); QCOMPARE(order(), original); QCOMPARE(c.project.show.clips[0].track, 1);
        // Scrolling under a still pointer moves the drop position along with the rows.
        auto* bar = timeline->verticalScrollBar(); bar->setValue(0); QVERIFY(bar->maximum() >= 56); const double still = y(.9);
        send(QEvent::MouseButtonPress, y(.5), Qt::LeftButton); send(QEvent::MouseMove, still, Qt::LeftButton); bar->setValue(56); send(QEvent::MouseButtonRelease, still, Qt::NoButton);
        QCOMPARE(order(), QStringList({"Background", "Overlay", "Main audio", "Ambience", "Guide", "Click"})); c.undo(); bar->setValue(0);
        // Past the visible rows the track lands at the nearest visible gap, not further off.
        bar->setValue(bar->maximum()); QVERIFY(bar->value() >= 56);
        send(QEvent::MouseButtonPress, y(4.5), Qt::LeftButton); send(QEvent::MouseMove, y(4), Qt::LeftButton); send(QEvent::MouseMove, -200, Qt::LeftButton);
        const int nearest = static_cast<int>(std::floor(bar->value() / 56. + .5)); send(QEvent::MouseButtonRelease, -200, Qt::NoButton);
        QCOMPARE(order().indexOf("Guide"), nearest); QVERIFY(nearest > 0); c.undo(); bar->setValue(0);
        // The dragged track moves even if a key selects another one before the drop.
        send(QEvent::MouseButtonPress, y(.5), Qt::LeftButton); send(QEvent::MouseMove, y(1), Qt::LeftButton); send(QEvent::MouseMove, y(1.8), Qt::LeftButton);
        QTest::keyClick(timeline, Qt::Key_Down); send(QEvent::MouseButtonRelease, y(1.8), Qt::NoButton);
        QCOMPARE(order(), QStringList({"Background", "Overlay", "Main audio", "Ambience", "Guide", "Click"})); QCOMPARE(timeline->selectedTrack, 1); c.undo();
        // Keys move the selected track and stop at the ends.
        timeline->selectTrack(1); timeline->setFocus();
        QTest::keyClick(timeline, Qt::Key_Up, Qt::AltModifier); QCOMPARE(order().first(), QString("Background")); QCOMPARE(timeline->selectedTrack, 0);
        const auto atTop = c.projectRevision(); QTest::keyClick(timeline, Qt::Key_Up, Qt::AltModifier); QCOMPARE(c.projectRevision(), atTop);
        QTest::keyClick(timeline, Qt::Key_Down, Qt::AltModifier); QCOMPARE(order(), original); QCOMPARE(timeline->selectedTrack, 1);
        // Right-clicking a header selects it and offers the track commands.
        QStringList offered; bool upEnabled = true;
        QTimer::singleShot(0, &window, [&] {
            auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget()); if (!menu) return;
            for (auto* a : menu->actions()) if (!a->isSeparator()) offered << a->text();
            upEnabled = menu->actions()[0]->isEnabled(); auto* down = menu->actions()[1]; menu->close(); down->trigger();
        });
        const QPoint at(60, static_cast<int>(y(.5))); QContextMenuEvent menu(QContextMenuEvent::Mouse, at, view->mapToGlobal(at)); QApplication::sendEvent(view, &menu);
        QCOMPARE(offered, QStringList({"Move track up", "Move track down", "Delete selected track…", "Add picture track", "Add audio track"}));
        QVERIFY(!upEnabled); QCOMPARE(order().first(), QString("Background")); QCOMPARE(timeline->selectedTrack, 1); c.undo();
        // The menu closes when something else selects another track, so its commands cannot hit the wrong one.
        bool opened = false, closed = false;
        QTimer::singleShot(0, &window, [&] {
            auto* popup = qobject_cast<QMenu*>(QApplication::activePopupWidget()); if (!popup) return;
            opened = true; timeline->selectTrack(2); closed = !popup->isVisible(); popup->close();
        });
        QApplication::sendEvent(view, &menu); QVERIFY(opened); QVERIFY(closed);
        // A name still being typed belongs to the track it was typed for, not to whatever moves into its place.
        timeline->selectTrack(1); QLineEdit* name = nullptr;
        for (auto* edit : window.findChildren<QLineEdit*>()) if (edit->text() == "Background" && edit->isVisible()) name = edit;
        QVERIFY(name); name->setFocus(); name->selectAll(); QTest::keyClicks(name, "Sky");
        for (auto* a : window.findChildren<QAction*>()) if (a->text() == "Move track up") a->trigger();
        QCOMPARE(order(), QStringList({"Sky", "Overlay", "Main audio", "Ambience", "Guide", "Click"}));
        // Show mode locks the order.
        c.setShowMode(true); const auto locked = c.projectRevision(); drag(.5, 2.8);
        QTest::keyClick(timeline, Qt::Key_Down, Qt::AltModifier); QCOMPARE(c.projectRevision(), locked); c.setShowMode(false);
        c.dirty = false;
    }
    void deletingATrackAsksAndKeepsTheLastOne() {
        MainWindow window; window.show(); auto& c = window.controller(); auto* timeline = window.findChild<Timeline*>();
        QVERIFY(c.edit([](Project& p) {
            for (int i = 0; i < 2; ++i) { Clip clip; clip.id = "t" + std::to_string(i); clip.text = "Title"; clip.track = i; clip.duration = frames(2); p.show.clips.push_back(clip); }
        }));
        const auto& show = c.project.show; auto* remove = window.findChild<QPushButton*>("deleteTrackButton"); QVERIFY(remove);
        QString question;
        const auto press = [&](QMessageBox::StandardButton answer) {
            question.clear();
            QTimer::singleShot(0, &window, [&, answer] {
                auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget()); if (!box) return;
                question = box->text(); box->button(answer)->click();
            });
            remove->click();
        };
        timeline->selectTrack(0); press(QMessageBox::Cancel); QVERIFY(question.contains("“Overlay” and its 1 clip?")); QCOMPARE(show.tracks.size(), std::size_t{6});
        press(QMessageBox::Yes); QCOMPARE(show.tracks.size(), std::size_t{5}); QCOMPARE(show.tracks[0].name, std::string("Background"));
        QCOMPARE(show.clips.size(), std::size_t{1}); QCOMPARE(show.clips[0].id, std::string("t1")); QCOMPARE(show.clips[0].track, 0);
        c.undo(); QCOMPARE(show.tracks.size(), std::size_t{6}); QCOMPARE(show.clips.size(), std::size_t{2});
        // A linked partner on another track stays, and its link goes with the clip it was linked to.
        QVERIFY(c.edit([](Project& p) { for (auto& clip : p.show.clips) clip.link = "pair"; }));
        timeline->selectTrack(0); press(QMessageBox::Yes);
        QCOMPARE(show.clips.size(), std::size_t{1}); QCOMPARE(show.clips[0].id, std::string("t1")); QVERIFY(show.clips[0].link.empty());
        c.undo(); QCOMPARE(show.clips[0].link, std::string("pair"));
        // Clips that still have a partner elsewhere stay linked to each other.
        QVERIFY(c.edit([](Project& p) { auto third = p.show.clips[1]; third.id = "t2"; third.start = frames(4); p.show.clips.push_back(third); }));
        timeline->selectTrack(0); press(QMessageBox::Yes);
        QCOMPARE(show.clips.size(), std::size_t{2}); for (const auto& clip : show.clips) QCOMPARE(clip.link, std::string("pair"));
        // A link the deleted track has no part in stays, such as one whose partner an agent adds later in the same batch.
        auto partial = show; partial.clips.resize(1); sav::deleteTrack(partial, 1); QCOMPARE(partial.clips[0].link, std::string("pair"));
        QVERIFY(c.edit([](Project& p) { p.show.clips.clear(); p.show.tracks.resize(1); })); QVERIFY(!remove->isEnabled());
        c.dirty = false;
    }
    void rippleAcrossTracksAndAutomation() {
        auto p = demoProject();
        auto& show = p.show;
        // The ambience spans the edit. The click starts and a MIDI hold fires exactly there.
        show.markers.push_back({"midi", "GO", frames(18), true, CueTiming::Resume, {0x90, 60, 127}});
        auto& bed = show.clips[2];
        for (int i = 0; i < 6; ++i)
            envelope(bed, i)->points = {{frames(16), .25}, {frames(20), .75, CurveShape::SCurve, .5}, {frames(23), .5}};
        show.clips[3].volume.points = {{0, 1}, {frames(1), 0}};
        rippleTime(p, frames(18), frames(3)); validate(p);
        QCOMPARE(show.duration, frames(73));
        QCOMPARE(show.clips[0].duration, frames(73));
        QCOMPARE(show.clips[3].start, frames(21));
        QCOMPARE(show.clips[3].volume.points.back().time, frames(1));
        QCOMPARE(show.markers[0].time, frames(12));
        QCOMPARE(show.markers.back().time, frames(21));
        QCOMPARE(show.markers.back().timing, CueTiming::Resume);
        QCOMPARE(show.markers.back().message.size(), std::size_t{3});
        QCOMPARE(bed.start, Frame{0}); QCOMPARE(bed.end(), frames(41)); QVERIFY(bed.loop);
        for (int i = 0; i < 6; ++i) {
            const auto& curve = *envelope(bed, i);
            QCOMPARE(curve.at(frames(17), 0), .375);
            QCOMPARE(curve.at(frames(20), 0), .5);
            QCOMPARE(curve.at(frames(22), 0), .625);
            QCOMPARE(curve.points.back().time, frames(26));
            QCOMPARE(curve.points[curve.points.size() - 2].shape, CurveShape::SCurve);
        }
        rippleTime(p, frames(18), -frames(3)); validate(p);
        QCOMPARE(show.markers.back().time, frames(18));
        QCOMPARE(show.clips[3].start, frames(18));
        QCOMPARE(bed.volume.at(frames(19), 0), .625);
        QCOMPARE(bed.end(), frames(38));
        // No room to extend the non-looping click. No partial edits or history entry.
        Controller c; c.replace(p);
        QVERIFY(!c.edit([](Project& next) { rippleTime(next, frames(19), frames(1)); }));
        QVERIFY(!c.edit([](Project& next) { rippleTime(next, 0, -next.show.duration); }));
        QVERIFY(!c.edit([](Project& next) { rippleTime(next, frames(69), -frames(2)); }));
        QVERIFY(!c.edit([](Project& next) { rippleTime(next, 0, maxFrame); }));
        QCOMPARE(c.undoCount(), std::size_t{0}); QCOMPARE(c.project.show.duration, frames(70));
        QCOMPARE(c.project.show.markers[1].time, frames(38));
    }
    void rippleRemovalBoundaries() {
        auto p = newProject();
        auto& show = p.show;
        Clip a; a.id = "a"; a.text = "A"; a.duration = frames(4);
        Clip b = a; b.id = "b"; b.start = frames(4); b.duration = frames(1);
        Clip d = a; d.id = "d"; d.start = frames(5); d.alpha.points = {{0, 0}, {frames(4), 1}};
        Clip bed = a; bed.id = "bed"; bed.track = 1; bed.duration = frames(12);
        bed.alpha.points = {{0, 1, CurveShape::Hold}, {frames(4), .5}, {frames(6), .25}, {frames(8), .75}};
        show.clips = {a, b, d, bed};
        show.markers = {{"left", "Left", frames(3)}, {"inside", "Inside", frames(5)}, {"right", "Right", frames(6)}};
        rippleTime(p, frames(3), -frames(3)); validate(p);
        QCOMPARE(show.duration, frames(57)); QCOMPARE(show.clips.size(), std::size_t{3});
        QCOMPARE(show.clips[0].end(), frames(3)); QCOMPARE(show.clips[1].start, frames(3));
        QCOMPARE(show.clips[1].offset, frames(1)); QCOMPARE(show.clips[1].duration, frames(3));
        QCOMPARE(show.clips[1].alpha.points.front().value, .25);
        QCOMPARE(show.clips[2].alpha.at(frames(3) - 1, 0), 1.);
        QCOMPARE(show.clips[2].alpha.at(frames(3), 0), .25);
        QCOMPARE(show.clips[2].alpha.points.back().time, frames(5));
        QCOMPARE(show.markers.size(), std::size_t{1}); QCOMPARE(show.markers[0].time, frames(3));
        QCOMPARE(show.markers[0].id, std::string("right"));
    }
    void rippleLoopStartsInsideCut() {
        auto p = demoProject();
        auto& bed = p.show.clips[2];
        bed.start = frames(3); bed.offset = frames(1);
        rippleTime(p, frames(2), -frames(3)); validate(p);
        QCOMPARE(bed.start, frames(2)); QCOMPARE(bed.duration, frames(36));
        QCOMPARE(bed.offset, frames(1)); QCOMPARE(bed.volume.at(0, 0), 1.);
        QCOMPARE(bed.volume.points.back().time, frames(14));
    }
    void rippleGapMenuAndRulerKeepBoundaryCue() {
        auto p = newProject();
        Clip title; title.id = "t"; title.text = "Title"; title.start = frames(4.5);
        p.show.clips = {title};
        p.show.markers = {{"hold", "Wait", frames(4)}, {"next", "Next", frames(10)}};
        Controller c; c.replace(p);
        Timeline timeline(c); timeline.resize(900, 300); timeline.show(); QVERIFY(QTest::qWaitForWindowExposed(&timeline));
        timeline.setZoom(22);
        auto* view = timeline.viewport();
        // Snap would put this click on the next clip instead of inside the gap.
        const QPoint pos(190 + 99 - 3, 12);
        QTimer::singleShot(0, &timeline, [&] {
            auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
            QVERIFY(menu);
            menu->setActiveAction(menu->actions().last());
            QTest::keyClick(menu, Qt::Key_Return);
            QTimer::singleShot(0, &timeline, [] {
                auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
                QVERIFY(dialog);
                dialog->accept();
            });
        });
        QContextMenuEvent event(QContextMenuEvent::Mouse, pos, view->mapToGlobal(pos));
        QApplication::sendEvent(view, &event);
        const auto check = [&] {
            QCOMPARE(c.project.show.clips[0].start, frames(4));
            QCOMPARE(c.project.show.markers.size(), std::size_t{2});
            QCOMPARE(c.project.show.markers[0].time, frames(4));
            QCOMPARE(c.project.show.markers[1].time, frames(9.5));
            QCOMPARE(c.project.show.duration, frames(59.5));
        };
        check();
        c.undo();
        const QPoint from(289, 12), to(278, 12);
        QTest::mousePress(view, Qt::LeftButton, Qt::ShiftModifier, from);
        QMouseEvent move(QEvent::MouseMove, to, view->mapToGlobal(to), Qt::NoButton, Qt::LeftButton, Qt::ShiftModifier);
        QApplication::sendEvent(view, &move);
        QTest::mouseRelease(view, Qt::LeftButton, Qt::ShiftModifier, to);
        check();
        c.dirty = false;
    }
    void rippleDragAndUndo() {
        auto p = newProject();
        Clip a; a.id = "a"; a.text = "A"; a.duration = frames(4); a.link = "pair";
        a.alpha.points = {{0, 1}, {frames(4), 0}};
        Clip b = a; b.id = "b"; b.track = 1;
        Clip next = a; next.id = "next"; next.start = frames(4); next.link.clear();
        p.show.clips = {a, b, next}; p.show.markers = {{"m", "Go", frames(4)}};
        Controller c; c.replace(p);
        Timeline timeline(c); timeline.resize(900, 300); timeline.show(); QVERIFY(QTest::qWaitForWindowExposed(&timeline));
        timeline.setZoom(50); auto* view = timeline.viewport();
        auto drag = [&](QPoint from, QPoint to, Qt::KeyboardModifiers modifiers) {
            const auto revision = c.projectRevision();
            QTest::mousePress(view, Qt::LeftButton, modifiers, from);
            QMouseEvent move(QEvent::MouseMove, to, view->mapToGlobal(to), Qt::NoButton, Qt::LeftButton, modifiers);
            QApplication::sendEvent(view, &move);
            view->repaint();
            QCOMPARE(c.projectRevision(), revision);
            QTest::mouseRelease(view, Qt::LeftButton, modifiers, to);
        };
        drag({388, 72}, {488, 72}, Qt::ShiftModifier);
        QCOMPARE(c.project.show.clips[0].end(), frames(6)); QCOMPARE(c.project.show.clips[1].end(), frames(6));
        QCOMPARE(c.project.show.clips[2].start, frames(6)); QCOMPARE(c.project.show.markers[0].time, frames(6));
        QCOMPARE(c.project.show.duration, frames(62)); QCOMPARE(c.undoCount(), std::size_t{1});
        QCOMPARE(c.project.show.clips[0].alpha.at(frames(3), 0), .5);
        c.undo(); QCOMPARE(c.project.show.clips[2].start, frames(4)); c.redo();
        drag({488, 72}, {338, 72}, Qt::ShiftModifier);
        QCOMPARE(c.project.show.clips[0].end(), frames(3)); QCOMPARE(c.project.show.clips[1].end(), frames(3));
        QCOMPARE(c.project.show.markers[0].time, frames(3)); QCOMPARE(c.project.show.duration, frames(59));
        QCOMPARE(c.project.show.clips[1].alpha.at(frames(1.5), 0), .5);
        drag({338, 72}, {288, 72}, Qt::NoModifier);
        QCOMPARE(c.project.show.clips[0].end(), frames(2)); QCOMPARE(c.project.show.clips[2].start, frames(3));
        drag({340, 12}, {440, 12}, Qt::ShiftModifier);
        QCOMPARE(c.project.show.clips[2].start, frames(5)); QCOMPARE(c.project.show.markers[0].time, frames(5));
        drag({440, 12}, {200, 12}, Qt::ShiftModifier);
        QCOMPARE(c.project.show.clips[2].start, frames(2)); QCOMPARE(c.project.show.markers[0].time, frames(2));
        QVERIFY(c.edit([](Project& next) { next.show.markers.push_back({"keep", "Keep cue", frames(1.5)}); }));
        bool warned = false;
        QTimer::singleShot(0, &timeline, [&] {
            auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget());
            if (!box) return;
            warned = box->text().contains("1 cue");
            box->reject();
        });
        drag({288, 72}, {238, 72}, Qt::ShiftModifier);
        QVERIFY(warned); QCOMPARE(c.project.show.clips[0].end(), frames(2));
        QCOMPARE(c.project.show.markers.size(), std::size_t{2});
        c.dirty = false;
    }
    void playbackCancelsRipplePreview() {
        Controller c; auto p = newProject();
        Clip title; title.id = "t"; title.text = "Title"; title.duration = frames(4);
        p.show.clips = {title};
        c.replace(p); Timeline timeline(c); timeline.resize(900, 300); timeline.show();
        QVERIFY(QTest::qWaitForWindowExposed(&timeline));
        timeline.setZoom(50);
        const auto startPlayback = [&] {
            QVERIFY(c.transport.command({Action::Play}));
            c.transport.render(nullptr, 1, 0);
            QCOMPARE(c.transport.state(), State::Playing);
            emit c.tick();
        };
        auto* view = timeline.viewport();
        const QPoint from(388, 72), to(438, 72);
        QTest::mousePress(view, Qt::LeftButton, Qt::ShiftModifier, from);
        QMouseEvent move(QEvent::MouseMove, to, view->mapToGlobal(to), Qt::NoButton, Qt::LeftButton, Qt::ShiftModifier);
        QApplication::sendEvent(view, &move);
        startPlayback();
        c.stopAll();
        QVERIFY(c.canEdit(false));
        // Release after stopping must not commit an earlier preview.
        QTest::mouseRelease(view, Qt::LeftButton, Qt::ShiftModifier, to);
        QCOMPARE(c.undoCount(), std::size_t{0});
        bool dismissed = false;
        QTimer::singleShot(0, &timeline, [&] {
            auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
            QVERIFY(dialog);
            startPlayback();
            dismissed = !dialog->isVisible();
            if (!dismissed) dialog->reject();
        });
        timeline.editTime(Timeline::TimeEdit::Insert, frames(1));
        QVERIFY(dismissed);
        QCOMPARE(c.undoCount(), std::size_t{0});
        QCOMPARE(c.project.show.clips[0].duration, frames(4));
        c.stopAll();
    }
    void rippleDialogsAndCancellation() {
        Controller c; auto p = newProject();
        Clip title; title.id = "title"; title.text = "Title"; title.start = frames(5);
        p.show.clips = {title}; p.show.markers = {{"cue", "Cue", frames(5)}};
        c.replace(p); Timeline timeline(c); timeline.show();
        auto enter = [&](Timeline::TimeEdit action, QString value, bool accept) {
            QTimer::singleShot(0, &timeline, [=] {
                auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
                QVERIFY(dialog);
                auto* field = dialog->findChild<QLineEdit*>();
                auto* ok = dialog->findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Ok);
                if (!value.isEmpty()) {
                    field->setText("0");
                    const bool invalidDisabled = !ok->isEnabled();
                    field->setText(value);
                    if (!invalidDisabled) { dialog->reject(); QFAIL("Zero duration enabled"); }
                }
                if (!ok->isEnabled()) { dialog->reject(); QFAIL("Valid duration disabled"); }
                if (accept) ok->click(); else dialog->reject();
            });
            timeline.editTime(action, frames(2));
        };
        enter(Timeline::TimeEdit::Remove, "6", false);
        QCOMPARE(c.undoCount(), std::size_t{0}); QCOMPARE(c.project.show.markers.size(), std::size_t{1});
        enter(Timeline::TimeEdit::Insert, "00:02:12", true);
        QCOMPARE(c.project.show.markers[0].time, frames(7.5));
        enter(Timeline::TimeEdit::Remove, "1.5", true);
        QCOMPARE(c.project.show.markers[0].time, frames(6));
        enter(Timeline::TimeEdit::CloseGap, {}, true);
        QCOMPARE(c.project.show.clips[0].start, Frame{0}); QCOMPARE(c.project.show.markers[0].time, Frame{0});
        c.undo(); QCOMPARE(c.project.show.clips[0].start, frames(6));
        QTimer::singleShot(0, &timeline, [&] { c.edit([](Project& next) { next.fps = 30; }); });
        timeline.editTime(Timeline::TimeEdit::Insert, 0);
        QCOMPARE(c.project.fps, 30.); QCOMPARE(c.project.show.clips[0].start, frames(6));
        c.dirty = false;
    }
    void timelineDragsAndTrimsPastTheEnd() {
        Controller c; auto project = newProject(); project.show.clips.clear(); project.show.markers.clear(); project.assets.clear();
        project.show.tracks = {{"audio", "Audio", false, false, false, 1, 0, 0, 1}}; project.show.duration = frames(4);
        auto audio = std::make_shared<AudioData>(); audio->samples.assign(static_cast<std::size_t>(frames(4)) * 2, 0.f);
        MediaAsset asset; asset.id = "tone"; asset.name = "Tone"; asset.audio = audio; project.assets.insert(asset.id, asset);
        Clip clip; clip.id = "a"; clip.assetId = "tone"; clip.audio = audio; clip.loop = true; clip.duration = frames(2); project.show.clips.push_back(clip);
        c.replace(project); Timeline timeline(c); timeline.resize(900, 300); timeline.show(); QVERIFY(QTest::qWaitForWindowExposed(&timeline));
        timeline.snapping = false; timeline.setZoom(50); timeline.horizontalScrollBar()->setValue(0); auto* view = timeline.viewport();
        auto send = [&](QEvent::Type type, int x, Qt::MouseButtons buttons) {
            QMouseEvent e(type, QPointF(x, 90), view->mapToGlobal(QPointF(x, 90)), Qt::LeftButton, buttons, Qt::NoModifier); QApplication::sendEvent(view, &e);
        };
        for (int x : {192, 288, 240}) {
            QMouseEvent hover(QEvent::MouseMove, QPointF(x, 65), view->mapToGlobal(QPointF(x, 65)), Qt::NoButton, Qt::NoButton, Qt::NoModifier); QApplication::sendEvent(view, &hover);
            QCOMPARE(view->cursor().shape(), x == 240 ? Qt::ArrowCursor : Qt::SizeHorCursor);
        }
        // Moving the clip from 0 s to 5 s carries it past the 4 s end, which grows to 7 s.
        send(QEvent::MouseButtonPress, 240, Qt::LeftButton); send(QEvent::MouseMove, 300, Qt::LeftButton); send(QEvent::MouseMove, 490, Qt::LeftButton);
        send(QEvent::MouseButtonRelease, 490, Qt::NoButton);
        QCOMPARE(c.project.show.clips[0].start, frames(5)); QCOMPARE(c.project.show.duration, frames(7));
        // Trimming its right edge further out lengthens the show again.
        send(QEvent::MouseButtonPress, 538, Qt::LeftButton); send(QEvent::MouseMove, 600, Qt::LeftButton); send(QEvent::MouseMove, 790, Qt::LeftButton);
        send(QEvent::MouseButtonRelease, 790, Qt::NoButton);
        QVERIFY(c.project.show.clips[0].end() > frames(11)); QCOMPARE(c.project.show.duration, c.project.show.clips[0].end());
        c.dirty = false;
    }
    void timelineDragPreviewMatchesTheCommittedEdit() {
        Controller c; auto project = newProject(); project.show.clips.clear(); project.show.markers.clear(); project.assets.clear();
        project.show.tracks = {{"one", "One", false, false, false, 1, 0, 0, 1}, {"two", "Two", false, false, false, 1, 0, 0, 1}}; project.show.duration = frames(60);
        auto audio = std::make_shared<AudioData>(); audio->samples.resize(static_cast<std::size_t>(frames(10)) * 2);
        for (std::size_t i = 0; i < audio->samples.size(); ++i) audio->samples[i] = static_cast<float>(i) / static_cast<float>(audio->samples.size());
        MediaAsset asset; asset.id = "tone"; asset.name = "Tone"; asset.audio = audio; project.assets.insert(asset.id, asset);
        Clip clip; clip.id = "a"; clip.assetId = "tone"; clip.audio = audio; clip.link = "pair"; clip.start = frames(2); clip.offset = frames(1); clip.duration = frames(8);
        clip.volume.points = {{0, 0}, {frames(4), 1}}; project.show.clips.push_back(clip);
        clip.id = "b"; clip.track = 1; project.show.clips.push_back(clip);
        c.replace(project); Timeline timeline(c); timeline.resize(900, 300); timeline.show(); QVERIFY(QTest::qWaitForWindowExposed(&timeline));
        timeline.snapping = false; timeline.setZoom(50); timeline.horizontalScrollBar()->setValue(0); timeline.selectClip("a"); auto* view = timeline.viewport();
        auto send = [&](QEvent::Type type, int x, Qt::MouseButtons buttons) {
            QMouseEvent e(type, QPointF(x, 70), view->mapToGlobal(QPointF(x, 70)), Qt::LeftButton, buttons, Qt::NoModifier); QApplication::sendEvent(view, &e);
        };
        // The clip spans x 290 to 690. Trim its start in and out, move it, and trim its end.
        for (const auto& [from, to] : {std::pair{292, 392}, {292, 262}, {600, 640}, {688, 588}}) for (const bool loop : {false, true}) {
            QVERIFY(c.edit([&](Project& p) { for (auto& x : p.show.clips) x.loop = loop; }));
            send(QEvent::MouseButtonPress, from, Qt::LeftButton); send(QEvent::MouseMove, (from + to) / 2, Qt::LeftButton); send(QEvent::MouseMove, to, Qt::LeftButton);
            const QImage preview = view->grab().toImage(); send(QEvent::MouseButtonRelease, to, Qt::NoButton);
            const auto& edited = c.project.show.clips[0]; const Frame moved = frames((to - from) / 50.);
            if (from == 292) {
                QCOMPARE(edited.start, frames(2) + moved); QCOMPARE(edited.end(), frames(10)); QCOMPARE(edited.offset, frames(1) + (loop ? 0 : moved));
            }
            QCOMPARE(preview, view->grab().toImage());
            c.undo(); c.undo();
        }
        c.dirty = false;
    }
    void timelineTrimStopsAtNonLoopingSourceEnd() {
        Controller c; auto project = newProject(); project.show.clips.clear(); project.show.markers.clear(); project.assets.clear();
        project.show.tracks = {{"audio", "Audio", false, false, false, 1, 0, 0, 1}}; project.show.duration = frames(60);
        auto audio = std::make_shared<AudioData>(); audio->samples.assign(static_cast<std::size_t>(frames(4)) * 2, 0.f);
        MediaAsset asset; asset.id = "tone"; asset.name = "Tone"; asset.audio = audio; project.assets.insert(asset.id, asset);
        Clip clip; clip.id = "a"; clip.assetId = "tone"; clip.audio = audio; clip.offset = frames(1); clip.duration = frames(2); project.show.clips.push_back(clip);
        c.replace(project); Timeline timeline(c); timeline.resize(900, 300); timeline.show(); QVERIFY(QTest::qWaitForWindowExposed(&timeline));
        timeline.setZoom(50); auto* view = timeline.viewport();
        auto send = [&](QEvent::Type type, int x, Qt::MouseButtons buttons) {
            QMouseEvent e(type, QPointF(x, 90), view->mapToGlobal(QPointF(x, 90)), Qt::LeftButton, buttons, Qt::NoModifier); QApplication::sendEvent(view, &e);
        };
        send(QEvent::MouseButtonPress, 288, Qt::LeftButton); send(QEvent::MouseMove, 500, Qt::LeftButton); send(QEvent::MouseMove, 800, Qt::LeftButton);
        send(QEvent::MouseButtonRelease, 800, Qt::NoButton);
        QCOMPARE(c.project.show.clips[0].duration, frames(3)); QCOMPARE(c.project.show.clips[0].offset, frames(1));
        c.undo(); QVERIFY(c.edit([](Project& p) { p.show.clips[0].loop = true; }));
        send(QEvent::MouseButtonPress, 288, Qt::LeftButton); send(QEvent::MouseMove, 800, Qt::LeftButton); send(QEvent::MouseButtonRelease, 800, Qt::NoButton);
        QVERIFY(c.project.show.clips[0].duration > frames(10)); c.dirty = false;
    }
    void loopedVideoWithSoundDragsPastItsSource() {
        MainWindow window; window.resize(1400, 900); window.show(); auto& c = window.controller();
        MediaAsset video; video.id = "video"; video.name = "Clip.mov"; video.video = true; video.duration = 4; video.fps = 24; video.path = "/nonexistent/clip.mov";
        video.audio = std::make_shared<AudioData>(AudioData{std::vector<float>(static_cast<std::size_t>(frames(4)) * 2)});
        QVERIFY(c.edit([&](Project& p) {
            p.assets.insert(video.id, video); p.show.tracks[1].async = true; p.show.duration = frames(60);
            Clip picture; picture.id = "pic"; picture.assetId = "video"; picture.track = 1; picture.start = frames(4); picture.duration = frames(4); picture.link = "L";
            picture.alpha.points = {{0, 0}, {frames(1), 1}};
            Clip sound = picture; sound.id = "snd"; sound.track = 3; sound.alpha.points.clear(); p.show.clips = {picture, sound};
        }));
        const auto clip = [&](const char* id) { for (const auto& x : c.project.show.clips) if (x.id == id) return x; return Clip{}; };
        auto* timeline = window.findChild<Timeline*>(); timeline->snapping = false; timeline->setZoom(20); timeline->horizontalScrollBar()->setValue(0);
        auto* view = timeline->viewport(); QCheckBox* loop = nullptr;
        for (auto* box : window.findChildren<QCheckBox*>()) if (box->text() == "Loop source") loop = box;
        QVERIFY(loop);
        // Drags an edge of a clip on the given track from one time to another, at 20 px per second.
        const auto drag = [&](int track, double from, double to, int inset) {
            const int y = 58 + 56 * track + 10; const QPointF a(190 + from * 20 + inset, y), b(190 + to * 20 + inset, y);
            const auto send = [&](QEvent::Type type, QPointF at, Qt::MouseButtons buttons) {
                QMouseEvent e(type, at, view->mapToGlobal(at), Qt::LeftButton, buttons, Qt::NoModifier); QApplication::sendEvent(view, &e);
            };
            send(QEvent::MouseButtonPress, a, Qt::LeftButton); send(QEvent::MouseMove, (a + b) / 2, Qt::LeftButton);
            send(QEvent::MouseMove, b, Qt::LeftButton); send(QEvent::MouseButtonRelease, b, Qt::NoButton);
        };
        // Looping the picture loops its sound, so either one can be pulled out over the whole song.
        timeline->selectClip("pic"); loop->click(); QVERIFY(clip("pic").loop); QVERIFY(clip("snd").loop);
        drag(3, 8, 30, -2);
        for (const char* id : {"pic", "snd"}) { QCOMPARE(clip(id).start, frames(4)); QCOMPARE(clip(id).end(), frames(30)); }
        drag(1, 30, 40, -2);
        for (const char* id : {"pic", "snd"}) QCOMPARE(clip(id).end(), frames(40));
        // The start extends too. The loop keeps its source in, and automation stays at its show time.
        drag(1, 4, 1, 2);
        for (const char* id : {"pic", "snd"}) { QCOMPARE(clip(id).start, frames(1)); QCOMPARE(clip(id).end(), frames(40)); QCOMPARE(clip(id).offset, Frame{0}); }
        QCOMPARE(clip("pic").alpha.points.back().time, frames(4));
        // Trimming back by more than one pass of the source works as well.
        drag(1, 1, 11, 2);
        for (const char* id : {"pic", "snd"}) { QCOMPARE(clip(id).start, frames(11)); QCOMPARE(clip(id).end(), frames(40)); QCOMPARE(clip(id).offset, Frame{0}); }
        // Without looping, both end with the source again.
        timeline->selectClip("snd"); loop->click();
        for (const char* id : {"pic", "snd"}) { QVERIFY(!clip(id).loop); QCOMPARE(clip(id).duration, frames(4)); }
        // The shorter source decides when the pair stops looping, whichever clip is selected.
        for (const char* selected : {"snd", "pic"}) {
            QVERIFY(c.edit([](Project& p) {
                p.assets["video"].duration = 3;
                for (auto& x : p.show.clips) { x.loop = true; x.duration = frames(20); }
            }));
            timeline->selectClip(selected); QVERIFY(loop->isChecked()); loop->click();
            for (const char* id : {"pic", "snd"}) { QVERIFY(!clip(id).loop); QCOMPARE(clip(id).duration, frames(3)); }
        }
        // A partner that already ends inside the source keeps its length.
        for (const char* selected : {"snd", "pic"}) {
            QVERIFY(c.edit([](Project& p) { for (auto& x : p.show.clips) { x.loop = true; x.duration = frames(x.id == "pic" ? 2 : 20); } }));
            timeline->selectClip(selected); QVERIFY(loop->isChecked()); loop->click();
            for (const char* id : {"pic", "snd"}) QVERIFY(!clip(id).loop);
            QCOMPARE(clip("pic").duration, frames(2)); QCOMPARE(clip("snd").duration, frames(3));
        }
        // Typing a length is limited by the shorter partner too, without an undo step when nothing changes.
        auto* lengthField = window.findChild<QDoubleSpinBox*>("clipDuration"); QVERIFY(lengthField);
        const auto type = [&](const char* text) { lengthField->setFocus(); lengthField->selectAll(); QTest::keyClicks(lengthField, text); QTest::keyClick(lengthField, Qt::Key_Return); };
        for (const char* selected : {"snd", "pic"}) {
            QVERIFY(c.edit([](Project& p) { p.assets["video"].duration = 5; for (auto& x : p.show.clips) x.duration = frames(2); })); // Sound lasts 4 s.
            timeline->selectClip(selected); type("5");
            for (const char* id : {"pic", "snd"}) QCOMPARE(clip(id).duration, frames(4));
            const auto revision = c.projectRevision(); type("5"); QCOMPARE(c.projectRevision(), revision);
            QCOMPARE(lengthField->value(), 4.);
        }
        c.dirty = false;
    }
    void automationShapesRoundTripTrimAndSplit() {
        QTemporaryDir dir; Project p = demoProject(); materializeProjectMedia(p, dir.filePath("show.media"));
        auto& clip = p.show.clips[0];
        clip.alpha.points = {{0, 0, CurveShape::SCurve, .5}, {frames(2), 1, CurveShape::Hold}, {frames(10), .5, CurveShape::Curve, -.25}, {frames(20), 0}};
        const auto path = dir.filePath("shapes.savshow"); writeProject(p, path);
        QFile input(path); QVERIFY(input.open(QIODevice::ReadOnly)); const auto root = QJsonDocument::fromJson(input.readAll()).object(); input.close();
        const auto saved = root["clips"].toArray()[0].toObject()["alpha"].toArray();
        QCOMPARE(saved[0].toArray(), (QJsonArray{0., 0., "scurve", .5})); QCOMPARE(saved[3].toArray(), (QJsonArray{static_cast<double>(frames(20)), 0.}));
        const auto loaded = readProject(path).show.clips[0].alpha.points;
        QCOMPARE(loaded.size(), std::size_t{4}); QVERIFY(loaded[1].shape == CurveShape::Hold); QVERIFY(loaded[2].shape == CurveShape::Curve); QCOMPARE(loaded[2].bend, -.25);
        auto invalid = p; invalid.show.clips[0].alpha.points[0].bend = 1.5; QVERIFY_THROWS_EXCEPTION(std::runtime_error, validate(invalid));
        auto edited = [&](const QJsonValue& point) {
            auto o = root; auto clips = o["clips"].toArray(); auto first = clips[0].toObject(); first["alpha"] = QJsonArray{point};
            clips[0] = first; o["clips"] = clips; return openFailure(dir.filePath("bad.savshow"), QJsonDocument(o).toJson());
        };
        QCOMPARE(edited(QJsonArray{0., 0., "wobble", 0.}), QString("Invalid automation shape"));
        QCOMPARE(edited(QJsonArray{0., 0., "hold"}), QString("Invalid automation data"));
        // A left trim inside the hold keeps holding from the new start.
        Clip trimmed = clip; retime(trimmed, trimmed.start + frames(4), trimmed.duration - frames(4), trimmed.offset + frames(4));
        QCOMPARE(trimmed.alpha.points.front().time, Frame{0}); QCOMPARE(trimmed.alpha.points.front().value, 1.);
        QVERIFY(trimmed.alpha.points.front().shape == CurveShape::Hold); QCOMPARE(trimmed.alpha.at(frames(5), 0), 1.);
    }
    void timelineEditsKeyframesWithTheMouse() {
        Controller c; auto project = newProject(); project.show.clips.clear(); project.show.markers.clear(); project.assets.clear();
        project.show.tracks = {{"audio", "Audio", false, false, false, 1, 0, 0, 1}}; project.show.duration = frames(60);
        auto audio = std::make_shared<AudioData>(); audio->samples.assign(static_cast<std::size_t>(frames(20)) * 2, 0.f);
        MediaAsset asset; asset.id = "tone"; asset.name = "Tone"; asset.audio = audio; project.assets.insert(asset.id, asset);
        Clip clip; clip.id = "a"; clip.assetId = "tone"; clip.audio = audio; clip.duration = frames(10); clip.volume.points = {{0, 0}, {frames(2), 1}};
        project.show.clips.push_back(clip);
        c.replace(project); Timeline timeline(c); timeline.resize(900, 300); timeline.show(); QVERIFY(QTest::qWaitForWindowExposed(&timeline));
        timeline.setZoom(50); timeline.selectClip("a"); auto* view = timeline.viewport();
        auto send = [&](QEvent::Type type, QPointF at, Qt::MouseButtons buttons, Qt::KeyboardModifiers modifiers = Qt::NoModifier) {
            QMouseEvent e(type, at, view->mapToGlobal(at), Qt::LeftButton, buttons, modifiers); QApplication::sendEvent(view, &e);
        };
        auto drag = [&](QPointF from, QPointF to, Qt::KeyboardModifiers modifiers = Qt::NoModifier) {
            send(QEvent::MouseButtonPress, from, Qt::LeftButton, modifiers); send(QEvent::MouseMove, (from + to) / 2, Qt::LeftButton, modifiers);
            send(QEvent::MouseMove, to, Qt::LeftButton, modifiers); send(QEvent::MouseButtonRelease, to, Qt::NoButton, modifiers);
        };
        // The clip spans y 63–109; its curve band runs from 81 (value 1) to 105 (value 0), at 50 px per second.
        const auto& points = [&]() -> const std::vector<Keyframe>& { return c.project.show.clips[0].volume.points; };
        drag({290, 81}, {340, 93});
        QCOMPARE(points().size(), std::size_t{2}); QCOMPARE(points()[1].time, frames(3)); QCOMPARE(points()[1].value, .5);
        QCOMPARE(c.project.show.clips[0].start, Frame{0}); // The clip itself stayed put.
        // Clicking the line adds a point on it; the double-click that follows keeps it, a later one deletes it.
        drag({215, 103}, {215, 103});
        QCOMPARE(points().size(), std::size_t{3}); QCOMPARE(points()[1].time, frames(.5)); QVERIFY(std::abs(points()[1].value - .5 / 6) < 1e-9);
        send(QEvent::MouseButtonDblClick, {215, 103}, Qt::LeftButton); send(QEvent::MouseButtonRelease, {215, 103}, Qt::NoButton);
        QCOMPARE(points().size(), std::size_t{3});
        QTest::qWait(QApplication::doubleClickInterval() + 50);
        send(QEvent::MouseButtonDblClick, {215, 103}, Qt::LeftButton); send(QEvent::MouseButtonRelease, {215, 103}, Qt::NoButton);
        QCOMPARE(points().size(), std::size_t{2});
        // Alt-dragging a straight segment upwards bends it into a rising-early curve.
        drag({240, 101}, {240, 71}, Qt::AltModifier);
        QVERIFY(points()[0].shape == CurveShape::Curve); QCOMPARE(points()[0].bend, .5);
        QVERIFY(points()[0].shape == CurveShape::Curve && c.project.show.clips[0].volume.at(frames(1), 0) > .5 / 3);
        c.undo(); QVERIFY(points()[0].shape == CurveShape::Linear);
        // Show mode locks keyframes like every other edit.
        c.showMode = true; drag({340, 93}, {390, 81}); QCOMPARE(points()[1].time, frames(3)); c.showMode = false;
        c.dirty = false;
    }
    void timelineZoomAnchorsPlayheadAndCursor() {
        Controller c; c.replace(longShow()); Timeline timeline(c); timeline.resize(900, 300); timeline.show(); QVERIFY(QTest::qWaitForWindowExposed(&timeline));
        auto x = [&](double t) { return 190 + t * timeline.zoom() - timeline.horizontalScrollBar()->value(); };
        c.seek(frames(20)); const double before = x(20); timeline.setZoom(40);
        QCOMPARE(timeline.zoom(), 40.); QVERIFY(std::abs(x(20) - before) <= 1); QVERIFY(timeline.horizontalScrollBar()->value() > 0);
        QSignalSpy zoomed(&timeline, &Timeline::zoomChanged);
        const double anchor = (400 - 190 + timeline.horizontalScrollBar()->value()) / timeline.zoom();
        QWheelEvent wheel(QPointF(400, 120), timeline.viewport()->mapToGlobal(QPointF(400, 120)), {}, {0, 120}, Qt::NoButton, Qt::ControlModifier, Qt::NoScrollPhase, false);
        QApplication::sendEvent(timeline.viewport(), &wheel);
        QCOMPARE(zoomed.count(), 1); QVERIFY(timeline.zoom() > 40); QVERIFY(std::abs(x(anchor) - 400) <= 1);
        timeline.zoomToFit(); QCOMPARE(zoomed.count(), 2); QCOMPARE(timeline.horizontalScrollBar()->maximum(), 0);
        QVERIFY(600 * timeline.zoom() <= timeline.viewport()->width() - 190);
    }
    void timelineScrollbarGapIgnoresClicks() {
        Controller c; c.replace(longShow()); Timeline timeline(c); timeline.resize(900, 300); timeline.show(); QVERIFY(QTest::qWaitForWindowExposed(&timeline));
        const int barTop = timeline.horizontalScrollBar()->mapTo(&timeline, QPoint()).y();
        QCOMPARE(barTop - timeline.viewport()->geometry().bottom() - 1, 20);
        const QPoint gap(400, barTop - 15);
        QVERIFY(timeline.rect().contains(gap));
        QVERIFY(!timeline.childAt(gap));
        const auto before = c.position();
        QTest::mouseClick(&timeline, Qt::LeftButton, Qt::NoModifier, gap);
        QTest::mouseDClick(&timeline, Qt::LeftButton, Qt::NoModifier, gap);
        QCOMPARE(c.position(), before);
    }
    void timelineFollowsPlayheadUnlessUserScrolled() {
        Controller c; c.replace(longShow()); Timeline timeline(c); timeline.resize(900, 300); timeline.show(); QVERIFY(QTest::qWaitForWindowExposed(&timeline));
        const double width = timeline.viewport()->width() - 190; QVERIFY(c.transport.command({Action::Play}));
        c.transport.render(nullptr, static_cast<unsigned>(frames(10)), 0); emit c.tick(); QCOMPARE(timeline.horizontalScrollBar()->value(), 0);
        c.transport.render(nullptr, static_cast<unsigned>(frames(20)), 0); emit c.tick();
        const double x = 190 + 30 * timeline.zoom() - timeline.horizontalScrollBar()->value(); QVERIFY(std::abs(x - (190 + width * .15)) <= 2);
        timeline.horizontalScrollBar()->setValue(0); c.transport.render(nullptr, static_cast<unsigned>(frames(10)), 0); emit c.tick();
        QCOMPARE(timeline.horizontalScrollBar()->value(), 0); c.stopAll();
    }
    void timelinePlayheadTicksRepaintOnlyStrips() {
        Controller c; c.replace(longShow()); Timeline timeline(c); timeline.resize(900, 300); timeline.show(); QVERIFY(QTest::qWaitForWindowExposed(&timeline));
        QTest::qWait(50); PaintSpy spy; timeline.viewport()->installEventFilter(&spy);
        QVERIFY(c.transport.command({Action::Play})); c.transport.render(nullptr, static_cast<unsigned>(frames(1)), 0); emit c.tick();
        QTRY_VERIFY(spy.count > 0); QVERIFY(spy.region.boundingRect().width() < 60); QCOMPARE(spy.region.boundingRect().height(), timeline.viewport()->height());
        spy.count = 0; emit c.tick(); QTest::qWait(50); QCOMPARE(spy.count, 0);
        timeline.viewport()->removeEventFilter(&spy); c.stopAll();
    }
    void timelineRulerDragScrubsPlayhead() {
        Controller c; auto project = newProject(); project.show.clips.clear(); project.show.markers.clear(); project.assets.clear();
        project.show.tracks = {{"audio", "Audio", false, false, false, 1, 0, 0, 1}}; project.show.duration = frames(60);
        auto audio = std::make_shared<AudioData>(); audio->samples.assign(static_cast<std::size_t>(frames(20)) * 2, .5f);
        MediaAsset asset; asset.id = "tone"; asset.name = "Tone"; asset.audio = audio; project.assets.insert(asset.id, asset);
        Clip clip; clip.id = "a"; clip.assetId = "tone"; clip.audio = audio; clip.start = frames(5); clip.duration = frames(10);
        project.show.clips.push_back(clip);
        project.show.markers.push_back({"m", "Cue", frames(10), false});
        c.replace(project); Timeline timeline(c); timeline.resize(900, 300); timeline.show(); QVERIFY(QTest::qWaitForWindowExposed(&timeline));
        timeline.setZoom(50); timeline.horizontalScrollBar()->setValue(0); auto* view = timeline.viewport();
        auto send = [&](QEvent::Type type, QPointF at, Qt::MouseButtons buttons) {
            QMouseEvent e(type, at, view->mapToGlobal(at), Qt::LeftButton, buttons, Qt::NoModifier); QApplication::sendEvent(view, &e);
        };
        // Dragging in small steps moves the playhead continuously without sticking to itself,
        // and snaps to clip edges and markers just like a click.
        send(QEvent::MouseButtonPress, {290, 15}, Qt::LeftButton);
        QCOMPARE(c.position(), frames(2));
        for (int x = 292; x <= 340; x += 2) send(QEvent::MouseMove, {static_cast<double>(x), 15}, Qt::LeftButton);
        QCOMPARE(c.position(), frames(3));
        send(QEvent::MouseMove, {436, 15}, Qt::LeftButton); // 4 px left of clip start (5 s = x 440).
        QCOMPARE(c.position(), frames(5));
        send(QEvent::MouseMove, {693, 15}, Qt::LeftButton); // 3 px right of marker (10 s = x 690).
        QCOMPARE(c.position(), frames(10));
        send(QEvent::MouseButtonRelease, {693, 15}, Qt::NoButton);
        send(QEvent::MouseMove, {340, 15}, Qt::NoButton);
        QCOMPARE(c.position(), frames(10));
        QCOMPARE(c.project.show.markers[0].time, frames(10)); // Scrubbing in the top ruler band does not move markers.
        // Turning off snapping disables clip/marker snapping during scrub.
        timeline.snapping = false;
        send(QEvent::MouseButtonPress, {290, 15}, Qt::LeftButton);
        send(QEvent::MouseMove, {436, 15}, Qt::LeftButton);
        send(QEvent::MouseButtonRelease, {436, 15}, Qt::NoButton);
        QCOMPARE(c.position(), frames((436. - 190.) / 50.));
        timeline.snapping = true;
        // Scrubbing while playing follows live without stopping playback and keeps the de-click fade.
        c.seek(frames(6)); QVERIFY(c.transport.command({Action::Play}));
        std::vector<float> out(static_cast<std::size_t>(Transport::fadeFrames) * 2);
        c.transport.render(out.data(), Transport::fadeFrames, 2);
        QCOMPARE(c.transport.state(), State::Playing);
        send(QEvent::MouseButtonPress, {540, 15}, Qt::LeftButton); // 7 s.
        QCOMPARE(c.transport.state(), State::Playing); QCOMPARE(c.position(), frames(7));
        c.transport.render(out.data(), Transport::fadeFrames, 2);
        QCOMPARE(c.transport.state(), State::Playing);
        send(QEvent::MouseMove, {640, 15}, Qt::LeftButton); // 9 s.
        QCOMPARE(c.transport.state(), State::Playing); QCOMPARE(c.position(), frames(9));
        c.transport.render(out.data(), Transport::fadeFrames, 2);
        QVERIFY(std::abs(out[(Transport::fadeFrames - 1) * 2] - .5f) < 1e-4f);
        send(QEvent::MouseButtonRelease, {640, 15}, Qt::NoButton);
        c.stopAll();
        // Show mode blocks ruler scrubbing.
        c.setShowMode(true);
        const Frame locked = c.position();
        send(QEvent::MouseButtonPress, {290, 15}, Qt::LeftButton);
        send(QEvent::MouseMove, {390, 15}, Qt::LeftButton);
        send(QEvent::MouseButtonRelease, {390, 15}, Qt::NoButton);
        QCOMPARE(c.position(), locked);
        c.setShowMode(false);
    }
};
QTEST_MAIN(TimelineTests)
#include "timeline_tests.moc"
