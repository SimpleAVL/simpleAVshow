#include "app/FilePublish.h"
#include "app/MainWindow.h"
#include "app/Project.h"
#include "app/Relink.h"
#include "media/AudioSources.h"
#include "media/Media.h"
#include "media/MidiOutput.h"
#include "media_fixtures.h"
#include <QAction>
#include <QDialog>
#include <QFile>
#include <QFileDialog>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QPushButton>
#include <QTimer>
#include <limits>
#ifndef Q_OS_WIN
#include <unistd.h>
#endif

using namespace sav;
using namespace sav::test;
class ProjectTests : public QObject {
    Q_OBJECT
    Home home_;
private slots:
    void initTestCase() { home_.setUp("ProjectTests"); }
    void cleanupTestCase() { home_.removeCaches(); }
    void init() { resetSettings(); }
    void autosaveRecoveryReplacesTheShowAndIsRemovedOnSave() {
        QTemporaryDir dir; const auto show = dir.filePath("show.savshow");
        Project saved = newProject(); saved.width = 1000; writeProject(saved, show);
        Project edited = saved; edited.width = 1200; writeProject(edited, show + ".autosave");
        QFile sidecar(show + ".autosave"); QVERIFY(sidecar.open(QIODevice::ReadWrite));
        QVERIFY(sidecar.setFileTime(QFileInfo(show).lastModified().addSecs(60), QFileDevice::FileModificationTime)); sidecar.close();
        MainWindow window; auto& c = window.controller(); bool asked = false;
        QTimer::singleShot(0, &window, [&] {
            auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget()); if (!box) return;
            asked = true; for (auto* button : box->buttons()) if (button->text() == "Recover autosave") button->click();
        });
        window.openPath(show); QTRY_VERIFY_WITH_TIMEOUT(!c.busy, 15000);
        QVERIFY(asked); QCOMPARE(c.project.width, 1200); QCOMPARE(c.path, show); QVERIFY(c.dirty);
        c.save(c.path); QVERIFY(!c.dirty); QVERIFY(!QFileInfo::exists(show + ".autosave"));
        QCOMPARE(readProject(show).width, 1200);
        // Opening a sidecar directly also targets its show.
        writeProject(saved, show + ".autosave"); window.openPath(show + ".autosave"); QTRY_VERIFY_WITH_TIMEOUT(!c.busy, 15000);
        QCOMPARE(c.path, show); QVERIFY(c.dirty); QCOMPARE(c.project.width, 1000);
        QCOMPARE(c.autosavePath(), show + ".autosave");
        c.path.clear(); QVERIFY(c.autosavePath().endsWith("/Untitled.savshow.autosave"));
    }
    void showIsNamedAfterItsFile() {
        QCOMPARE(showName("/a/Act 1.final.savshow"), QString("Act 1.final")); QCOMPARE(showName("/a/Act 1.savshow.autosave"), QString("Act 1"));
        QCOMPARE(showName("/a/Tour.SAVPACK"), QString("Tour")); QCOMPARE(showName("/a/.savshow"), QString(".savshow"));
        const auto storedTitle = [](const QString& path) {
            QFile file(path); return file.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(file.readAll()).object()["title"].toString() : QString();
        };
        QTemporaryDir dir; const QString first = dir.filePath("Act 1.savshow"), second = dir.filePath("Act 2.savshow");
        MainWindow window; auto& c = window.controller(); QCOMPARE(c.showName(), QString("Untitled show"));
        QVERIFY(c.edit([](Project& p) { p.fps = 25; })); QVERIFY(c.save(first)); QCOMPARE(c.showName(), QString("Act 1"));
        QVERIFY(c.save(second)); QCOMPARE(c.showName(), QString("Act 2")); QVERIFY(window.windowTitle().startsWith("Act 2 "));
        // Versions up to 1.5 need a title in the file.
        QCOMPARE(storedTitle(first), QString("Act 1")); QCOMPARE(storedTitle(second), QString("Act 2"));
        // Undo and a failed save leave the name alone.
        c.undo(); QCOMPARE(c.showName(), QString("Act 2"));
        QVERIFY(!c.save(dir.filePath("missing/Act 3.savshow"))); QCOMPARE(c.showName(), QString("Act 2")); c.dirty = false;
        // A file renamed outside the app, or without a title, opens under its file name.
        const QString renamed = dir.filePath("Renamed.savshow"); QVERIFY(QFile::rename(first, renamed));
        window.openPath(renamed); QTRY_VERIFY_WITH_TIMEOUT(!c.busy, 15000); QCOMPARE(c.showName(), QString("Renamed"));
        auto root = projectJson(newProject()); QVERIFY(!root.contains("title")); parseProject(QJsonDocument(root).toJson(), dir.path());
        // A package has no show file yet, so it goes by its own name until it is saved.
        const QString package = dir.filePath("Tour.savpack"); writeProjectPackage(newProject(), package);
        window.openPath(package); QTRY_VERIFY_WITH_TIMEOUT(!c.busy, 15000);
        QVERIFY(c.path.isEmpty()); QCOMPARE(c.showName(), QString("Tour")); c.dirty = false;
        c.replace(newProject()); QCOMPARE(c.showName(), QString("Untitled show"));
        c.replace(newProject(), dir.filePath("Tour 100%4K.savshow"));
        const auto labels = window.findChildren<QLabel*>();
        QVERIFY(std::any_of(labels.cbegin(), labels.cend(), [](const QLabel* label) {
            return label->text().contains("Tour 100%4K<") && label->text().contains("1920 × 1080 · 24 fps"); }));
    }
    void legacyShowsKeepTheirPictureStacking() {
        // Before "layerOrder", track 0 was the back layer. Old files flip their picture tracks; audio stays put.
        Project old; old.show.tracks = {{"bg", "Background", true}, {"au", "Audio", false}, {"ov", "Overlay", true}};
        for (const auto& [id, track] : {std::pair{"b", 0}, std::pair{"o", 2}}) { Clip c; c.id = id; c.text = id; c.track = track; c.duration = frames(1); old.show.clips.push_back(c); }
        QTemporaryDir oldDir; const QString oldPath = oldDir.filePath("old.savshow"); writeProject(old, oldPath);
        QFile oldFile(oldPath); QVERIFY(oldFile.open(QIODevice::ReadOnly));
        auto root = QJsonDocument::fromJson(oldFile.readAll()).object(); root.remove("layerOrder");
        const QByteArray legacy = QJsonDocument(root).toJson();
        Project p; try { p = parseProject(legacy, QDir::tempPath()); } catch (const std::exception& e) { QFAIL(e.what()); }
        QCOMPARE(p.show.tracks[0].id, std::string("ov")); QCOMPARE(p.show.tracks[1].id, std::string("au")); QCOMPARE(p.show.tracks[2].id, std::string("bg"));
        QCOMPARE(p.show.clips[0].track, 2); QCOMPARE(p.show.clips[1].track, 0);
        // Files written now are already top-first and load unchanged.
        QTemporaryDir dir; const QString path = dir.filePath("new.savshow"); Project again;
        try { writeProject(p, path); again = readProject(path); } catch (const std::exception& e) { QFAIL(e.what()); }
        QCOMPARE(again.show.tracks[0].id, std::string("ov")); QCOMPARE(again.show.clips[1].track, 0);
    }
    void recentProjectsMenuListsSavedShows() {
        MainWindow window; window.show();
        QTemporaryDir dir; const QString path = dir.filePath("recent.savshow");
        window.controller().save(path);
        QTRY_VERIFY(QSettings().value("recent/projects").toStringList().value(0) == QFileInfo(path).absoluteFilePath());
        auto* menu = window.findChild<QMenu*>("recentMenu"); QVERIFY(menu);
        QVERIFY(std::any_of(menu->actions().cbegin(), menu->actions().cend(), [](QAction* a) { return a->text().contains("recent.savshow"); }));
    }
    void missingMediaOpensOfflineAndRelinks() {
        QTemporaryDir dir; QDir().mkpath(dir.filePath("a")); QDir().mkpath(dir.filePath("b"));
        writeBytes(dir.filePath("a/sound.wav"), waveBytes(16, 1, 2, 48000));
        Project project = newProject(); auto asset = loadMedia(dir.filePath("a/sound.wav")); project.assets.insert(asset.id, asset);
        Clip clip; clip.id = "c"; clip.assetId = asset.id.toStdString(); clip.track = 2; clip.duration = asset.audio->length(); project.show.clips.push_back(clip);
        bindAudio(project); writeProject(project, dir.filePath("show.savshow"));
        QVERIFY(QFile::rename(dir.filePath("a/sound.wav"), dir.filePath("b/sound.wav")));
        auto opened = readProject(dir.filePath("show.savshow"));
        QVERIFY(opened.assets.first().offline); QCOMPARE(opened.show.clips.size(), std::size_t{1});
        Controller c; c.replace(opened, dir.filePath("show.savshow"));
        QCOMPARE(c.missingMedia(), QStringList{dir.filePath("a/sound.wav")});
        c.toggle(); QCOMPARE(c.transport.state(), State::Stopped); QVERIFY(c.status.contains("missing"));
        // Saving keeps the original reference so a later relink or restored drive still finds it.
        c.save(dir.filePath("show.savshow")); QVERIFY(readProject(dir.filePath("show.savshow")).assets.first().offline);
        auto relinked = loadMedia(dir.filePath("b/sound.wav")); relinked.id = asset.id; relinked.name = asset.name;
        QVERIFY(c.edit([&](Project& p) { p.assets.insert(relinked.id, relinked); }));
        QVERIFY(c.missingMedia().isEmpty()); QVERIFY(c.project.show.clips[0].audio);
    }
    void relinkMatchesSameNamedFilesByTheirFolders() {
        QTemporaryDir dir;
        for (const char* folder : {"act1", "act2", "spare"}) {
            QDir().mkpath(dir.filePath(folder)); writeBytes(dir.filePath(QString(folder) + "/intro.wav"), waveBytes(16, 1, 2, 48000));
        }
        const auto missing = [](const QString& id, const QString& path) { MediaAsset a; a.id = id; a.name = id; a.path = path; a.binId = "bin"; a.offline = true; return a; };
        const auto search = findMissingMedia(dir.path(), {missing("one", "/old/act1/intro.wav"), missing("two", "/old/act2/INTRO.wav"),
            missing("unclear", "/old/act9/intro.wav"), missing("absent", "/old/outro.wav")});
        QCOMPARE(search.missing, std::size_t{4}); QCOMPARE(search.found.size(), std::size_t{2}); QVERIFY(search.errors.isEmpty()); QVERIFY(!search.truncated);
        QCOMPARE(search.found[0].id, QString("one")); QVERIFY(search.found[0].path.endsWith("act1/intro.wav"));
        QCOMPARE(search.found[1].id, QString("two")); QVERIFY(search.found[1].path.endsWith("act2/intro.wav")); QCOMPARE(search.found[1].binId, QString("bin"));
        QCOMPARE(search.ambiguous.size(), std::size_t{1}); QCOMPARE(search.ambiguous[0].id, QString("unclear")); QCOMPARE(search.ambiguous[0].files.size(), 3);
        // An incomplete scan could have missed a better match, so it loads nothing.
        const auto cut = findMissingMedia(dir.path(), {missing("one", "/old/act1/intro.wav")}, 2);
        QVERIFY(cut.truncated); QVERIFY(cut.found.empty());
        QVERIFY(findMissingMedia(dir.path(), {missing("one", "/old/act1/intro.wav")}, 0, [] { return true; }).found.empty());
        // The search itself picks out what is missing, so that looking for the files never holds up the controls.
        MediaAsset here; here.id = "here"; here.video = true; here.path = dir.filePath("act1/intro.wav");
        auto vanished = here; vanished.id = "vanished"; vanished.path = "/old/act1/intro.wav";
        const auto mixed = findMissingMedia(dir.path(), {here, vanished});
        QCOMPARE(mixed.missing, std::size_t{1}); QCOMPARE(mixed.found.size(), std::size_t{1}); QCOMPARE(mixed.found[0].id, QString("vanished"));
    }
    void relinkFromTheMenuRestoresEveryMissingFile() {
        QTemporaryDir dir; QDir().mkpath(dir.filePath("new/a")); QDir().mkpath(dir.filePath("new/b"));
        MainWindow window; window.show(); auto& c = window.controller(); auto project = newProject();
        for (const char* folder : {"a", "b"}) {
            writeBytes(dir.filePath(QString("new/%1/take.wav").arg(folder)), waveBytes(16, 1, 2, 48000));
            MediaAsset gone; gone.id = folder; gone.name = folder; gone.path = QString("/gone/%1/take.wav").arg(folder); gone.offline = true; project.assets.insert(gone.id, gone);
        }
        c.replace(project);
        QTimer::singleShot(0, &window, [&] {
            auto* dialog = qobject_cast<QFileDialog*>(QApplication::activeModalWidget()); if (!dialog) return;
            dialog->setDirectory(dir.filePath("new")); dialog->findChild<QLineEdit*>()->setText(dir.filePath("new"));
            static_cast<QDialog*>(dialog)->accept();
        });
        QAction* relink = nullptr;
        for (auto* action : window.findChildren<QAction*>()) if (action->text() == "Relink missing media…") relink = action;
        QVERIFY(relink); relink->trigger();
        QTRY_COMPARE(c.status, QString("Relinked 2 media files."));
        QVERIFY(c.project.assets["a"].path.endsWith("new/a/take.wav")); QVERIFY(c.project.assets["b"].path.endsWith("new/b/take.wav"));
        QVERIFY(c.mediaToRelink().empty()); c.dirty = false;
    }
    void publishingAFileNeverReplacesAnotherUnasked() {
        QTemporaryDir dir; const auto fresh = dir.filePath("fresh"), target = dir.filePath("target");
        writeBytes(fresh, "new"); writeBytes(target, "old");
        const auto contents = [](const QString& path) { QFile file(path); return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray(); };
        QVERIFY_THROWS_EXCEPTION(std::runtime_error, publishFile(fresh, target, false));
        QCOMPARE(contents(target), QByteArray("old")); QCOMPARE(contents(fresh), QByteArray("new"));
        QFile::setPermissions(target, QFile::ReadOwner | QFile::WriteOwner); const auto permissions = QFile::permissions(target);
        publishFile(fresh, target, true);
        QCOMPARE(contents(target), QByteArray("new")); QCOMPARE(QFile::permissions(target), permissions); QVERIFY(!QFile::exists(fresh));
        writeBytes(fresh, "other"); publishFile(fresh, dir.filePath("unused"), false);
        QCOMPARE(contents(dir.filePath("unused")), QByteArray("other")); QVERIFY(!QFile::exists(fresh));
        writeBytes(fresh, "blocked"); QFile::setPermissions(target, QFile::ReadOwner);
        QVERIFY_THROWS_EXCEPTION(std::runtime_error, publishFile(fresh, target, true)); QCOMPARE(contents(target), QByteArray("new"));
        QFile::setPermissions(target, QFile::ReadOwner | QFile::WriteOwner);
    }
    void demoSaveReloadAndDecodedAudio() {
        QTemporaryDir dir; QVERIFY(dir.isValid());
        Controller c; c.replace(demoProject()); c.save(dir.filePath("opening.savshow"));
        QVERIFY2(!c.path.isEmpty(), qPrintable(c.status));
        const Project loaded = readProject(c.path);
        QCOMPARE(loaded.show.clips.size(), c.project.show.clips.size());
        QCOMPARE(loaded.assets.size(), c.project.assets.size()); QCOMPARE(loaded.width, 1920); QCOMPARE(loaded.fps, 24.);
        for (const auto& a : loaded.assets) {
            QVERIFY(QFileInfo::exists(a.path)); QCOMPARE(a.name, c.project.assets[a.id].name);
            if (a.audio) {
                const auto expected = c.project.assets[a.id].audio;
                QCOMPARE(a.audio->mono, expected->mono);
                QCOMPARE(a.audio->length(), expected->length());
                for (Frame i : {Frame{10}, Frame{200}, Frame{1000}}) QVERIFY(std::abs(sampleAt(*a.audio, i) - sampleAt(*expected, i)) < .0001);
            }
        }
        // Relative paths remain usable after moving the entire show folder.
        const QString moved = dir.path() + "-moved";
        QVERIFY(QDir().rename(dir.path(), moved));
        auto restored = readProject(moved + "/opening.savshow"); QCOMPARE(restored.show.markers.size(), std::size_t{3});
        QVERIFY(QDir(moved).removeRecursively());
    }
    void projectJsonTypesAreStrictBeforeMediaLoads() {
        QTemporaryDir dir; Project p = demoProject(); materializeProjectMedia(p, dir.filePath("show.media"));
        const auto path = dir.filePath("show.savshow"); writeProject(p, path);
        QFile input(path); QVERIFY(input.open(QIODevice::ReadOnly)); const auto saved = QJsonDocument::fromJson(input.readAll()).object(); input.close();
        auto edited = [](QJsonObject root, const char* array, int index, const char* key, const QJsonValue& value) {
            auto items = root[array].toArray(); auto item = items[index].toObject();
            if (value.isUndefined()) item.remove(key); else item[key] = value;
            items[index] = item; root[array] = items; return root;
        };
        auto failure = [&](const QJsonObject& root) { return openFailure(dir.filePath("typed.savshow"), QJsonDocument(root).toJson()); };
        // Optional fields omitted by hand-written version-1 files keep their defaults.
        auto sparse = saved;
        for (const char* key : {"name", "muted", "gain", "pan"}) sparse = edited(sparse, "tracks", 2, key, QJsonValue::Undefined);
        for (const char* key : {"text", "loop", "crossfade", "crossfadeLength", "gain", "scale", "opacity"}) sparse = edited(sparse, "clips", 0, key, QJsonValue::Undefined);
        QCOMPARE(failure(sparse), QString());
        const auto loaded = readProject(dir.filePath("typed.savshow"));
        QCOMPARE(loaded.show.tracks[2].gain, 1.); QVERIFY(!loaded.show.tracks[2].muted); QCOMPARE(loaded.show.clips[0].scale, 1.);
        QVERIFY(!loaded.show.clips[0].crossfade); QCOMPARE(loaded.show.clips[0].crossfadeLength, frames(.5));
        // Every asset is unreachable, so structural errors must be reported before any media is opened.
        auto missing = saved; auto assets = missing["assets"].toArray();
        for (auto&& value : assets) { auto asset = value.toObject(); asset["path"] = "absent/" + asset["path"].toString(); value = asset; }
        missing["assets"] = assets;
        // Missing media opens offline; clips keep their places until relinked.
        QCOMPARE(failure(missing), QString());
        const auto offline = readProject(dir.filePath("typed.savshow"));
        for (const auto& asset : offline.assets) { QVERIFY(asset.offline); QVERIFY(asset.problem.startsWith("Media file is missing")); }
        QCOMPARE(offline.show.clips.size(), loaded.show.clips.size());
        const struct { const char* array; int index; const char* key; QJsonValue value; } cases[] = {
            {"tracks", 2, "gain", "x"}, {"tracks", 2, "left", 1e10}, {"tracks", 2, "right", 1.5}, {"tracks", 2, "muted", 1},
            {"tracks", 0, "name", QJsonValue::Null}, {"clips", 0, "loop", "yes"}, {"clips", 0, "track", "0"}, {"clips", 0, "opacity", true},
            {"clips", 2, "crossfade", 1},
            {"markers", 0, "hold", "true"}, {"markers", 0, "timing", 1}, {"assets", 0, "name", 5}, {"assets", 0, "path", QJsonValue::Null}
        };
        for (const auto& c : cases)
            QCOMPARE(failure(edited(missing, c.array, c.index, c.key, c.value)), QString("Invalid project field: ") + c.key);
        for (const QJsonValue& bad : QJsonArray{"24000", -1, 1.25, 1e17, QJsonValue::Null})
            QCOMPARE(failure(edited(missing, "clips", 2, "crossfadeLength", bad)), QString("Invalid frame field: crossfadeLength"));
        QCOMPARE(failure(edited(missing, "clips", 2, "crossfadeLength", 0)), QString("Invalid loop crossfade length"));
        auto tracks = missing["tracks"].toArray(); tracks[0] = 5; auto entry = missing; entry["tracks"] = tracks;
        QCOMPARE(failure(entry), QString("Invalid project entry"));
        missing["width"] = 1920.5; QCOMPARE(failure(missing), QString("Invalid project field: width"));
    }
    void asyncPictureLayersNeedAsyncLinkedSound() {
        Project p = newProject(); p.show.tracks[1].async = true;
        MediaAsset video; video.id = "video"; video.name = "Clip.mov"; video.video = true; video.duration = 4; video.path = "/nonexistent/clip.mov";
        video.audio = std::make_shared<AudioData>(AudioData{std::vector<float>(static_cast<std::size_t>(frames(4)) * 2)});
        p.assets.insert(video.id, video);
        Clip picture; picture.id = "picture"; picture.assetId = "video"; picture.track = 1; picture.duration = frames(4); picture.link = "L";
        Clip sound = picture; sound.id = "sound"; sound.track = 2; p.show.clips = {picture, sound}; bindAudio(p);
        QVERIFY_THROWS_EXCEPTION(std::runtime_error, validate(p));
        p.show.clips[1].track = 3; validate(p); // Ambience is async.
        p.show.tracks[1].async = false; validate(p);
    }
    void malformedProjectsAreRejected() {
        QTemporaryDir dir; Controller c; c.replace(demoProject()); const QString path = dir.filePath("show.savshow"); c.save(path);
        QFile input(path); QVERIFY(input.open(QIODevice::ReadOnly)); auto root = QJsonDocument::fromJson(input.readAll()).object(); input.close();
        auto clips = root["clips"].toArray(); auto first = clips[0].toObject(); first["start"] = -20; clips[0] = first; root["clips"] = clips;
        QFile broken(dir.filePath("broken.savshow")); QVERIFY(broken.open(QIODevice::WriteOnly)); broken.write(QJsonDocument(root).toJson()); broken.close();
        QVERIFY_THROWS_EXCEPTION(std::runtime_error, readProject(broken.fileName()));
        auto invalid = demoProject(); invalid.show.tracks[2].left = -2; QVERIFY_THROWS_EXCEPTION(std::runtime_error, validate(invalid));
        invalid = demoProject(); invalid.show.clips.push_back(invalid.show.clips[0]); invalid.show.clips.back().id = newId().toStdString();
        QVERIFY_THROWS_EXCEPTION(std::runtime_error, validate(invalid));
    }
    void largeProjectsRoundTripWithoutPrototypeCaps() {
        QTemporaryDir dir; auto p = newProject(); p.show.duration = frames(48 * 3600);
        for (int i = 0; i < 70; ++i) p.show.tracks.push_back({newId().toStdString(), "Layer", true});
        p.show.tracks[2].left = 127;
        for (int i = 0; i < 300; ++i) {
            Clip c; c.id = newId().toStdString(); c.text = "Cue"; c.track = 0; c.start = frames(i * 2); c.duration = frames(1);
            for (int k = 0; k < 300; ++k) c.alpha.points.push_back({k, k / 300.});
            p.show.clips.push_back(c);
            MediaAsset a; a.id = newId(); a.name = "Still"; a.image = true; a.path = dir.filePath(a.id + ".png");
            a.still = QImage(1, 1, QImage::Format_RGB32); a.still.fill(Qt::black); QVERIFY(a.still.save(a.path));
            p.assets.insert(a.id, a);
        }
        for (int i = 0; i < 700; ++i) p.show.markers.push_back({newId().toStdString(), "Cue", frames(i), false});
        const QString path = dir.filePath("large.savshow"); writeProject(p, path); const auto loaded = readProject(path);
        QCOMPARE(loaded.show.duration, p.show.duration); QCOMPARE(loaded.show.tracks.size(), p.show.tracks.size());
        QCOMPARE(loaded.show.clips.size(), std::size_t{300}); QCOMPARE(loaded.assets.size(), 300);
        QCOMPARE(loaded.show.markers.size(), std::size_t{700}); QCOMPARE(loaded.show.clips[0].alpha.points.size(), std::size_t{300});
        QCOMPARE(loaded.show.tracks[2].left, 127);
        p.show.clips[0].start = p.show.duration; p.show.clips[0].duration = std::numeric_limits<Frame>::max();
        QVERIFY_THROWS_EXCEPTION(std::runtime_error, validate(p));
    }
    void midiMessagesValidateLengthsAndSysex() {
        QVERIFY(validMidi({0x90, 60, 100})); QVERIFY(validMidi({0xc2, 10})); QVERIFY(validMidi({0xf0, 0x7d, 1, 0xf7}));
        QVERIFY(validMidi({0xfa})); QVERIFY(validMidi({0xf2, 0, 2}));
        QVERIFY(!validMidi({60, 100})); QVERIFY(!validMidi({0x90, 60})); QVERIFY(!validMidi({0xc0, 1, 2}));
        QVERIFY(!validMidi({0xf0, 1})); QVERIFY(!validMidi({0xf0, 0x90, 0xf7})); QVERIFY(!validMidi({0x90, 128, 1}));
    }
    void editingIsTransactionalAndUndoWorks() {
        Controller c; const double original = c.project.fps;
        QVERIFY(c.edit([](Project& p) { p.fps = 30; })); QCOMPARE(c.project.fps, 30.);
        QVERIFY(!c.edit([](Project& p) { p.width = -1; })); QCOMPARE(c.project.width, 1920); QCOMPARE(c.project.fps, 30.);
        c.undo(); QCOMPARE(c.project.fps, original); c.redo(); QCOMPARE(c.project.fps, 30.);
        c.setShowMode(true); QVERIFY(!c.edit([](Project& p) { p.fps = 50; })); QCOMPARE(c.project.fps, 30.);
        c.seek(frames(3)); QCOMPARE(c.position(), Frame{0}); c.setShowMode(false); c.seek(frames(3)); QCOMPARE(c.position(), frames(3));
    }
    void saveLeavesARelinkedAssetsHistoryAlone() {
        // Undo after relink and Save restores the asset as it was, not the relinked file.
        QTemporaryDir dir; const auto first = dir.filePath("a.wav"), second = dir.filePath("b.wav");
        writeBytes(first, waveBytes(16, 1, 2, sampleRate, false, 48000)); writeBytes(second, waveBytes(16, 1, 2, sampleRate, false, 96000));
        Controller c; auto project = newProject(); project.show.clips.clear(); project.show.markers.clear(); project.assets.clear();
        project.show.tracks = {{"audio", "Audio", false, false, false, 1, 0, 0, 1}};
        auto original = loadMedia(first); project.assets.insert(original.id, original);
        Clip clip; clip.id = "a"; clip.assetId = original.id.toStdString(); clip.audio = original.audio; clip.duration = original.audio->length(); project.show.clips.push_back(clip);
        c.replace(project);
        auto relinked = loadMedia(second); relinked.id = original.id; relinked.name = original.name;
        QVERIFY(c.edit([&](Project& p) { p.assets.insert(relinked.id, relinked); }));
        c.save(dir.filePath("show.savshow")); QVERIFY2(!c.dirty, qPrintable(c.status));
        c.undo(); QCOMPARE(c.project.assets[original.id].path, original.path); QCOMPARE(c.project.assets[original.id].audio, original.audio);
    }
    void saveKeepsUndoStepsThatSavedMediaWouldInvalidate() {
        // Opened package; remove a clip that starts 0.8 s into its source; the extracted file then
        // shrinks to 0.3 s and is reloaded; Save; Undo must restore a valid, playable clip on its old
        // audio. A prepared cache keeps the old samples (a direct WAV would read the shrunk file and
        // report it changed, which is the truth about that file).
        setAudioPreparation(AudioPreparation::Prepared);
        QTemporaryDir dir; const auto source = dir.filePath("cue.wav"); writeBytes(source, waveBytes(16, 1, 2, 44100, false, 44100 + 37));
        auto project = newProject(); project.show.clips.clear(); project.show.markers.clear(); project.assets.clear();
        project.show.tracks = {{"audio", "Audio", false, false, false, 1, 0, 0, 1}};
        auto asset = loadMedia(source); project.assets.insert(asset.id, asset);
        Clip clip; clip.id = "a"; clip.assetId = asset.id.toStdString(); clip.audio = asset.audio; clip.offset = frames(.8); clip.duration = frames(.2); project.show.clips.push_back(clip);
        const auto package = dir.filePath("show.savpack"); writeProjectPackage(project, package);
        Controller c; c.replace(readProject(package)); const auto extracted = c.project.assets[asset.id].path; const auto before = c.project.show.clips[0].audio;
        QVERIFY(c.edit([](Project& p) { p.show.clips.clear(); }));
        writeBytes(extracted, waveBytes(16, 1, 2, 44100, false, 13230));
        QCOMPARE(c.replaceAudio({{extracted, loadMedia(extracted).audio}}), Controller::AudioSwap::Applied);
        c.save(dir.filePath("show.savshow")); QVERIFY2(!c.dirty, qPrintable(c.status));
        c.undo(); QCOMPARE(c.project.show.clips.size(), std::size_t{1}); QCOMPARE(c.project.show.clips[0].audio, before);
        validate(c.project); QVERIFY(!before->storage->readsSource()); QVERIFY(!c.transport.audioReadFailed());
    }
};
QTEST_MAIN(ProjectTests)
#include "project_tests.moc"
