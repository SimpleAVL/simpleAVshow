#include "app/FilePublish.h"
#include "app/MainWindow.h"
#include "app/Project.h"
#include "app/Relink.h"
#include "media/AudioSources.h"
#include "media/Media.h"
#include "media_fixtures.h"
#include <QAction>
#include <QFile>
#include <QFileDialog>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLineEdit>
#include <QProcess>
#include <QTimer>
#include <QUuid>
#include <archive.h>
#include <archive_entry.h>
#include <chrono>
#include <filesystem>
#ifndef Q_OS_WIN
#include <unistd.h>
#endif

using namespace sav;
using namespace sav::test;
namespace {
struct ZipEntry { QString name; QByteArray data; bool symlink = false; };
QByteArray zipBytes(const std::vector<ZipEntry>& entries, bool zip64 = false, bool compressed = false) {
    qsizetype capacity = 4096;
    for (const auto& e : entries) capacity += e.data.size() + e.name.size() * 4 + 1024;
    QByteArray bytes(capacity, '\0'); size_t used = 0;
    std::unique_ptr<archive, decltype(&archive_write_free)> writer(archive_write_new(), archive_write_free);
    auto check = [&](int code) { if (code != ARCHIVE_OK) throw std::runtime_error(archive_error_string(writer.get())); };
    check(archive_write_set_format_zip(writer.get()));
    if (!compressed) check(archive_write_zip_set_compression_store(writer.get()));
    if (zip64) check(archive_write_set_options(writer.get(), "zip:zip64"));
    check(archive_write_open_memory(writer.get(), bytes.data(), static_cast<size_t>(bytes.size()), &used));
    for (const auto& value : entries) {
        std::unique_ptr<archive_entry, decltype(&archive_entry_free)> entry(archive_entry_new(), archive_entry_free);
        archive_entry_set_pathname(entry.get(), value.name.toUtf8().constData());
        archive_entry_set_filetype(entry.get(), value.symlink ? AE_IFLNK : AE_IFREG);
        archive_entry_set_perm(entry.get(), 0644);
        if (value.symlink) archive_entry_set_symlink(entry.get(), "../../outside");
        archive_entry_set_size(entry.get(), value.symlink ? 0 : value.data.size());
        check(archive_write_header(writer.get(), entry.get()));
        if (!value.symlink && archive_write_data(writer.get(), value.data.constData(), value.data.size()) != value.data.size())
            throw std::runtime_error("Could not write ZIP fixture");
        check(archive_write_finish_entry(writer.get()));
    }
    check(archive_write_close(writer.get())); bytes.resize(static_cast<qsizetype>(used)); return bytes;
}
QMap<QString, QByteArray> zipEntries(const QString& path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) throw std::runtime_error("Could not open ZIP fixture");
    const auto bytes = file.readAll();
    std::unique_ptr<archive, decltype(&archive_read_free)> reader(archive_read_new(), archive_read_free);
    auto check = [&](int code) { if (code != ARCHIVE_OK) throw std::runtime_error(archive_error_string(reader.get())); };
    check(archive_read_support_format_zip(reader.get()));
    check(archive_read_open_memory(reader.get(), bytes.constData(), static_cast<size_t>(bytes.size())));
    QMap<QString, QByteArray> entries; archive_entry* entry = nullptr;
    for (;;) {
        const auto result = archive_read_next_header(reader.get(), &entry);
        if (result == ARCHIVE_EOF) break;
        check(result);
        QByteArray data(static_cast<qsizetype>(archive_entry_size(entry)), '\0');
        const auto count = archive_read_data(reader.get(), data.data(), static_cast<size_t>(data.size()));
        if (count != data.size()) throw std::runtime_error("Incomplete ZIP fixture");
        entries.insert(QString::fromUtf8(archive_entry_pathname(entry)), data);
    }
    return entries;
}
// A valid manifest referencing one image under the exporter's UUID naming.
struct PackageFixture { QByteArray manifest, image; QString name; };
PackageFixture packageFixture(const QString& directory) {
    PackageFixture f; f.name = "media/" + newId() + ".png";
    QImage image(4, 4, QImage::Format_RGB32); image.fill(Qt::red);
    if (!QDir().mkpath(directory + "/media") || !image.save(directory + "/" + f.name)) throw std::runtime_error("Cannot write package fixture");
    Project p = newProject(); auto asset = loadMedia(directory + "/" + f.name); p.assets.insert(asset.id, asset);
    writeProject(p, directory + "/project.savshow");
    QFile manifest(directory + "/project.savshow"), source(directory + "/" + f.name);
    if (!manifest.open(QIODevice::ReadOnly) || !source.open(QIODevice::ReadOnly)) throw std::runtime_error("Cannot read package fixture");
    f.manifest = manifest.readAll(); f.image = source.readAll(); return f;
}
}
class PackageTests : public QObject {
    Q_OBJECT
    Home home_;
private slots:
    void initTestCase() { home_.setUp("PackageTests"); }
    void cleanupTestCase() { home_.removeCaches(); }
    void init() { resetSettings(); }
    void packageCollectsMediaAndSurvivesMissingOriginals() {
        QTemporaryDir originals, destination;
        Controller c; c.replace(demoProject()); c.save(originals.filePath("opening.savshow"));
        QVERIFY2(!c.path.isEmpty(), qPrintable(c.status));
        // Unused library items, same-name files, Unicode paths, and duplicate source references.
        for (const auto& folder : {QString::fromUtf8("Bühne 一"), QString("second")}) {
            QVERIFY(QDir().mkpath(originals.filePath(folder)));
            const auto source = originals.filePath(folder + "/picture.png");
            QImage image(4, 4, QImage::Format_RGB32); image.fill(folder == "second" ? Qt::blue : Qt::red);
            QVERIFY(image.save(source)); auto asset = loadMedia(source); c.project.assets.insert(asset.id, asset);
            if (folder == "second") { asset.id = newId(); c.project.assets.insert(asset.id, asset); }
        }
        c.dirty = true;
        const Project expected = c.project;
        const auto originalPath = c.path;
        const auto package = destination.filePath(QString::fromUtf8("Première 一.savpack"));
        writeProjectPackage(c.project, package);
        QCOMPARE(c.path, originalPath); QVERIFY(c.dirty);
        for (const auto& asset : c.project.assets) QCOMPARE(asset.path, expected.assets[asset.id].path);
        const auto entries = zipEntries(package);
        QCOMPARE(entries.size(), c.project.assets.size()); // Manifest + unique media (one alias).
        const auto root = QJsonDocument::fromJson(entries["project.savshow"]).object();
        QCOMPARE(root["version"].toInt(), 1); QCOMPARE(root["title"].toString(), QString::fromUtf8("Première 一"));
        for (const auto& value : root["assets"].toArray()) {
            const auto asset = value.toObject(); const auto source = asset["path"].toString();
            QVERIFY(source.startsWith("media/")); QVERIFY(!source.contains("..")); QVERIFY(entries.contains(source));
            QFile original(expected.assets[asset["id"].toString()].path); QVERIFY(original.open(QIODevice::ReadOnly));
            QCOMPARE(entries[source], original.readAll());
        }
        QVERIFY(QDir(originals.path()).removeRecursively());
        const auto moved = destination.filePath("moved.SAVPACK"); QVERIFY(QFile::rename(package, moved));
        auto loaded = readProject(moved);
        QCOMPARE(loaded.assets.size(), expected.assets.size()); QCOMPARE(loaded.show.clips.size(), expected.show.clips.size());
        QCOMPARE(loaded.show.markers.size(), expected.show.markers.size());
        QVERIFY(loaded.packageDirectory);
        for (const auto& asset : loaded.assets) {
            QVERIFY(QFileInfo::exists(asset.path)); QCOMPARE(asset.name, expected.assets[asset.id].name);
            if (asset.audio) QCOMPARE(asset.audio->length(), expected.assets[asset.id].audio->length());
        }
        const auto temporary = loaded.packageDirectory->path();
        { Project snapshot = loaded; loaded = newProject(); QVERIFY(QFileInfo::exists(temporary)); }
        QVERIFY(!QFileInfo::exists(temporary));
    }
    void generatedPackageCanBeOpenedEditedAndSavedAsProject() {
        QTemporaryDir dir;
        Project generated = demoProject(); const auto package = dir.filePath("demo.savpack");
        generated.show.clips[2].crossfade = true; generated.show.clips[2].crossfadeLength = 12345;
        writeProjectPackage(generated, package);
        for (const auto& asset : generated.assets) QVERIFY(asset.path.isEmpty());
        MainWindow window; window.openPath(package); QTRY_VERIFY_WITH_TIMEOUT(!window.controller().busy, 15000);
        auto& c = window.controller();
        QCOMPARE(c.showName(), QString("demo")); QVERIFY(c.path.isEmpty()); QVERIFY(c.dirty);
        QVERIFY(c.project.packageDirectory);
        const auto temporary = c.project.packageDirectory->path();
        QVERIFY(c.edit([](Project& p) { p.width = 1000; }));
        c.save(dir.filePath("edited.savshow")); QVERIFY2(!c.dirty, qPrintable(c.status));
        QVERIFY(!c.project.packageDirectory);
        for (const auto& asset : c.project.assets) {
            QVERIFY(asset.path.startsWith(dir.filePath("edited.media") + "/")); QVERIFY(QFileInfo::exists(asset.path));
        }
        // Undo history follows the saved media, so the extraction is released and undo never restores its paths.
        QVERIFY(!QFileInfo::exists(temporary));
        c.undo(); QVERIFY(!c.project.packageDirectory); QCOMPARE(c.project.width, generated.width);
        for (const auto& asset : c.project.assets) QVERIFY(asset.path.startsWith(dir.filePath("edited.media") + "/"));
        const auto autosave = dir.filePath("undone.savshow"); writeProject(c.project, autosave);
        QCOMPARE(readProject(autosave).width, generated.width);
        c.redo(); QCOMPARE(c.project.width, 1000);
        c.replace(newProject());
        const auto restored = readProject(dir.filePath("edited.savshow")); QCOMPARE(restored.width, 1000);
        const auto original = readProject(package); QCOMPARE(original.width, generated.width);
        for (const Project* p : {&original, &restored}) {
            QVERIFY(p->show.clips[2].crossfade); QCOMPARE(p->show.clips[2].crossfadeLength, Frame{12345});
        }
    }
    void savingAnOpenedPackageCopiesMediaOffTheGuiThread() {
        QTemporaryDir dir; const auto package = dir.filePath("demo.savpack"); writeProjectPackage(demoProject(), package);
        MainWindow window; window.openPath(package); QTRY_VERIFY_WITH_TIMEOUT(!window.controller().busy, 15000);
        auto& c = window.controller(); QVERIFY(c.savingCopiesMedia());
        c.path = dir.filePath("copy.savshow"); QAction* save = nullptr;
        for (auto* action : window.findChildren<QAction*>()) if (action->text() == "Save") save = action;
        QVERIFY(save); save->trigger();
        QVERIFY2(!c.dirty, qPrintable(c.status)); QVERIFY(!c.busy); QVERIFY(!c.savingCopiesMedia());
        for (const auto& asset : c.project.assets) { QVERIFY(asset.path.startsWith(dir.filePath("copy.media") + "/")); QVERIFY(QFileInfo::exists(asset.path)); }
        QCOMPARE(readProject(c.path).assets.size(), c.project.assets.size());
    }
    void packagedPcmSurvivesSaveAsAfterExtractionIsReleased() {
        QTemporaryDir dir; const auto package = dir.filePath("demo.savpack");
        writeProjectPackage(demoProject(), package);
        Controller controller; controller.replace(readProject(package));
        const auto extracted = controller.project.packageDirectory->path();
        controller.save(dir.filePath("saved.savshow")); QVERIFY2(!controller.dirty, qPrintable(controller.status));
        QCOMPARE(controller.path, dir.filePath("saved.savshow"));
        QVERIFY(!QFileInfo::exists(extracted)); QVERIFY(!controller.transport.audioReadFailed());
        for (const auto& clip : controller.project.show.clips) if (clip.audio) {
            QCOMPARE(clip.audio, controller.project.assets[QString::fromStdString(clip.assetId)].audio);
            QVERIFY(std::isfinite(sampleAt(*clip.audio, clip.audio->length() - 1)));
        }
        Transport transport; transport.configure(std::make_shared<Show>(controller.project.show));
        QVERIFY(!transport.audioReadFailed());
    }
    void packageExportFailurePreservesDestination() {
        QTemporaryDir dir; Controller c; c.replace(demoProject()); c.save(dir.filePath("source.savshow"));
        const auto target = dir.filePath("existing.savpack");
        QFile file(target); QVERIFY(file.open(QIODevice::WriteOnly)); file.write("previous package"); file.close();
        const auto media = c.project.assets.first().path; QVERIFY(QFile::remove(media));
        QVERIFY_THROWS_EXCEPTION(std::runtime_error, writeProjectPackage(c.project, target));
        QVERIFY(file.open(QIODevice::ReadOnly)); QCOMPARE(file.readAll(), QByteArray("previous package")); file.close();
        QVERIFY(c.project.assets.first().path == media);
        auto valid = demoProject();
        const auto missingDirectory = dir.filePath("absent/show.savpack");
        QVERIFY_THROWS_EXCEPTION(std::runtime_error, writeProjectPackage(valid, missingDirectory));
        QVERIFY(!QFileInfo::exists(missingDirectory));
    }
    void unsafeAndCorruptPackagesAreRejected() {
        QTemporaryDir dir; const auto path = dir.filePath("bad.savpack");
        const QByteArray manifest = R"({"assets":[]})";
        const std::vector<std::vector<ZipEntry>> fixtures = {
            {{"../outside", "escape"}, {"project.savshow", manifest}},
            {{"/absolute", "escape"}, {"project.savshow", manifest}},
            {{"media/../outside", "escape"}, {"project.savshow", manifest}},
            {{"media\\outside.png", "escape"}, {"project.savshow", manifest}},
            {{"media/link.png", {}, true}, {"project.savshow", manifest}},
            {{"project.savshow", manifest}, {"project.savshow", manifest}},
            {{"media/a.png", "one"}, {"media/A.png", "two"}, {"project.savshow", manifest}},
            {{"media/a.png", "no manifest"}},
            {{"project.savshow", R"({"assets":[{"path":"../outside.png"}]})"}},
            {{"project.savshow", R"({"assets":[{"path":"media/missing.png"}]})"}},
            {{"project.savshow", "not JSON"}}
        };
        auto reject = [&](const QByteArray& bytes) { QVERIFY(!openFailure(path, bytes).isEmpty()); };
        for (const auto& fixture : fixtures) reject(zipBytes(fixture));
        const auto valid = packageFixture(dir.filePath("fixture"));
        auto bytes = zipBytes({{valid.name, valid.image}, {"project.savshow", valid.manifest}});
        QCOMPARE(openFailure(path, bytes), QString());
        const auto offset = bytes.indexOf(valid.image); QVERIFY(offset >= 0); bytes[offset + valid.image.size() / 2] ^= 1;
        QVERIFY(openFailure(path, bytes).contains("CRC"));
        reject(bytes.left(bytes.size() / 2));
        reject("not a ZIP");
        QVERIFY(!QFileInfo::exists(dir.filePath("outside")));
    }
    void packageMediaMustBeStoredReferencedAndExporterNamed() {
        QTemporaryDir dir; const auto path = dir.filePath("test.savpack"); const auto fixture = packageFixture(dir.filePath("fixture"));
        const ZipEntry manifest{"project.savshow", fixture.manifest}, image{fixture.name, fixture.image};
        QCOMPARE(openFailure(path, zipBytes({manifest, image})), QString());
        // Deflated media could expand far beyond its declared budget; only the manifest may be compressed.
        QVERIFY(openFailure(path, zipBytes({manifest, image}, false, true)).contains(fixture.name));
        const auto unused = "media/" + newId() + ".png";
        QVERIFY(openFailure(path, zipBytes({manifest, image, {unused, fixture.image}})).contains("unreferenced"));
        for (const QString name : {QString("media/CON"), QString("media/NUL.wav"), QString("media/picture.png"),
                 "media/" + newId().toUpper() + ".png", fixture.name.chopped(4)}) {
            auto renamed = fixture.manifest; renamed.replace(fixture.name.toUtf8(), name.toUtf8());
            QVERIFY(openFailure(path, zipBytes({{"project.savshow", renamed}, {name, fixture.image}})).startsWith("Unsafe"));
        }
    }
    void failedMaterializationRemovesCreatedFiles() {
        QTemporaryDir dir; const auto target = dir.filePath("show.media");
        Project p = newProject(); MediaAsset image; image.id = "a-image"; image.image = true;
        image.still = QImage(4, 4, QImage::Format_RGB32); image.still.fill(Qt::red); p.assets.insert(image.id, image);
        MediaAsset broken; broken.id = "z-broken"; p.assets.insert(broken.id, broken);
        QVERIFY_THROWS_EXCEPTION(std::runtime_error, materializeProjectMedia(p, target)); QVERIFY(!QFileInfo::exists(target));
        QVERIFY(QDir().mkpath(target));
        QVERIFY_THROWS_EXCEPTION(std::runtime_error, materializeProjectMedia(p, target));
        QVERIFY(QFileInfo::exists(target)); QVERIFY(QDir(target).isEmpty());
        // Copies of extracted package media are removed as well.
        const auto package = dir.filePath("demo.savpack"); writeProjectPackage(demoProject(), package);
        auto packaged = readProject(package); packaged.assets.insert(broken.id, broken);
        QVERIFY_THROWS_EXCEPTION(std::runtime_error, materializeProjectMedia(packaged, target));
        QVERIFY(QDir(target).isEmpty()); QVERIFY(packaged.packageDirectory);
    }
    void stalePackageDirectoriesAreRemoved() {
        auto make = [](const QString& prefix) {
            const auto path = QDir::temp().filePath(prefix + QUuid::createUuid().toString(QUuid::Id128));
            QDir().mkpath(path + "/media"); QFile file(path + "/media/a.wav"); if (file.open(QIODevice::WriteOnly)) file.write("x");
            return path;
        };
        auto age = [](const QString& path) {
            std::filesystem::last_write_time(std::filesystem::path(path.toStdU16String()),
                std::filesystem::file_time_type::clock::now() - std::chrono::hours(48));
        };
        const auto stale = make("simpleavshow-package-"), staging = make("simpleavshow-export-"),
            fresh = make("simpleavshow-package-"), unrelated = make("simpleavshow-other-");
        for (const auto& path : {stale, staging, unrelated}) age(path);
        // A package open in a running instance keeps its lock, however old its folder is.
        QTemporaryDir dir; const auto package = dir.filePath("demo.savpack"); writeProjectPackage(demoProject(), package);
        auto open = readProject(package); const auto live = open.packageDirectory->path(); age(live);
        removeStalePackageDirectories();
        QVERIFY(!QFileInfo::exists(stale)); QVERIFY(!QFileInfo::exists(staging));
        QVERIFY(QFileInfo::exists(fresh)); QVERIFY(QFileInfo::exists(unrelated)); QVERIFY(QFileInfo::exists(live + "/media"));
        open = newProject(); QVERIFY(!QFileInfo::exists(live));
        for (const auto& path : {fresh, unrelated}) QVERIFY(QDir(path).removeRecursively());
    }
    void packageExportActionRespectsEditingLocks() {
        MainWindow window;
        auto* action = window.findChild<QAction*>("exportPackageAction"); QVERIFY(action); QVERIFY(action->isEnabled());
        window.controller().setShowMode(true); QTRY_VERIFY(!action->isEnabled());
        window.controller().setShowMode(false); QTRY_VERIFY(action->isEnabled());
        window.controller().busy = true; QTRY_VERIFY(!action->isEnabled());
        window.controller().busy = false; QTRY_VERIFY(action->isEnabled());
    }
    void exportPackageThroughFileMenu() {
        QTemporaryDir dir; const auto package = dir.filePath("menu-export.savpack");
        const bool nativeDisabled = QApplication::testAttribute(Qt::AA_DontUseNativeDialogs);
        QApplication::setAttribute(Qt::AA_DontUseNativeDialogs, true);
        MainWindow window; auto& c = window.controller(); c.replace(demoProject()); c.dirty = true;
        bool selected = false;
        QTimer::singleShot(0, &window, [&] {
            auto* dialog = qobject_cast<QFileDialog*>(QApplication::activeModalWidget());
            if (!dialog) return;
            // Some Qt versions apply the dialog's own initial name after selectFile; the name field is what accept reads.
            selected = true; dialog->setDirectory(dir.path()); dialog->selectFile(dir.filePath("menu-export"));
            if (auto* name = dialog->findChild<QLineEdit*>("fileNameEdit")) name->setText("menu-export");
            QMetaObject::invokeMethod(dialog, "accept", Qt::QueuedConnection);
        });
        window.findChild<QAction*>("exportPackageAction")->trigger();
        QApplication::setAttribute(Qt::AA_DontUseNativeDialogs, nativeDisabled);
        QVERIFY(selected); QVERIFY2(QFileInfo::exists(package), qPrintable(c.status + " / " + QDir(dir.path()).entryList().join(","))); QVERIFY(!c.busy); QVERIFY(c.dirty); QVERIFY(c.path.isEmpty());
        QCOMPARE(c.status, QString("Exported menu-export.savpack"));
        for (const auto& asset : c.project.assets) QVERIFY(asset.path.isEmpty());
        const auto loaded = readProject(package); QCOMPARE(loaded.assets.size(), c.project.assets.size());
    }
    void packageExportWorksWithSymlinkedTempDirAndLegacySymlinkShowOpens() {
#ifndef Q_OS_WIN
        // Exporting a package when TMPDIR points to a symlink (e.g. /tmp -> /private/tmp on macOS)
        // must produce relative media/ paths that readProjectPackage accepts on reopen.
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString realTmp = dir.filePath("real-tmp");
        const QString linkTmp = dir.filePath("link-tmp");
        QVERIFY(QDir().mkpath(realTmp));
        QVERIFY(QFile::link(realTmp, linkTmp));
        const QByteArray oldTmpDir = qgetenv("TMPDIR");
        qputenv("TMPDIR", linkTmp.toUtf8());
        const QString package = dir.filePath("symlink-tmp.savpack");
        try {
            writeProjectPackage(demoProject(), package);
            const auto reopened = readProject(package);
            QCOMPARE(reopened.assets.size(), demoProject().assets.size());
            for (const auto& a : reopened.assets) QVERIFY(!a.offline);
        } catch (...) {
            if (oldTmpDir.isEmpty()) qunsetenv("TMPDIR"); else qputenv("TMPDIR", oldTmpDir);
            throw;
        }
        if (oldTmpDir.isEmpty()) qunsetenv("TMPDIR"); else qputenv("TMPDIR", oldTmpDir);

        // Opening a legacy symlinked show (no pathBase) preserves origin/main alias-directory resolution
        // even when a colliding file exists in targetDir, while falling back to targetDir when missing.
        // Canonical shows written by writeProject() (pathBase == "canonical") always resolve against targetDir.
        const QString aliasDir = dir.filePath("alias-dir");
        const QString targetDir = dir.filePath("target-dir");
        QVERIFY(QDir().mkpath(aliasDir));
        QVERIFY(QDir().mkpath(targetDir));
        QImage green(16, 16, QImage::Format_RGB32); green.fill(Qt::green);
        QImage blue(16, 16, QImage::Format_RGB32); blue.fill(Qt::blue);
        QVERIFY(green.save(aliasDir + "/cue.png"));
        QVERIFY(blue.save(targetDir + "/cue.png"));
        QVERIFY(blue.save(targetDir + "/canonical-only.png"));
        Project legacyProj = newProject();
        MediaAsset cueAsset = loadMedia(targetDir + "/cue.png");
        MediaAsset canonicalOnlyAsset = loadMedia(targetDir + "/canonical-only.png");
        legacyProj.assets.insert(cueAsset.id, cueAsset);
        legacyProj.assets.insert(canonicalOnlyAsset.id, canonicalOnlyAsset);
        // Also verify projectJson() produces clean relative paths even when passed a symlinked base directory.
        const QString symlinkedBase = dir.filePath("link-target-dir");
        QVERIFY(QFile::link(targetDir, symlinkedBase));
        const QJsonObject relCheck = projectJson(legacyProj, symlinkedBase);
        for (const auto& v : relCheck["assets"].toArray())
            QVERIFY(!v.toObject()["path"].toString().contains(".."));
        // Simulate a legacy origin/main manifest (no pathBase) in targetDir referencing "cue.png" and "canonical-only.png".
        QJsonObject legacyRoot = projectJson(legacyProj, targetDir);
        const QString targetShow = targetDir + "/show.savshow";
        QFile mf(targetShow);
        QVERIFY(mf.open(QIODevice::WriteOnly));
        mf.write(QJsonDocument(legacyRoot).toJson());
        mf.close();
        const QString aliasShow = aliasDir + "/show.savshow";
        QVERIFY(QFile::link(targetShow, aliasShow));
        const Project loadedLegacy = readProject(aliasShow);
        QVERIFY(!loadedLegacy.assets[cueAsset.id].offline);
        QCOMPARE(QFileInfo(loadedLegacy.assets[cueAsset.id].path).canonicalFilePath(),
                 QFileInfo(aliasDir + "/cue.png").canonicalFilePath());
        QVERIFY(!loadedLegacy.assets[canonicalOnlyAsset.id].offline);
        QCOMPARE(QFileInfo(loadedLegacy.assets[canonicalOnlyAsset.id].path).canonicalFilePath(),
                 QFileInfo(targetDir + "/canonical-only.png").canonicalFilePath());
        // Now save with writeProject() (sets pathBase == "canonical"): reopening via aliasShow must resolve targetDir/cue.png.
        writeProject(legacyProj, targetShow);
        const Project loadedCanonical = readProject(aliasShow);
        QVERIFY(!loadedCanonical.assets[cueAsset.id].offline);
        QCOMPARE(QFileInfo(loadedCanonical.assets[cueAsset.id].path).canonicalFilePath(),
                 QFileInfo(targetDir + "/cue.png").canonicalFilePath());

        // Saving a show with a symlinked media subdirectory (project/media -> ../vol-a) must store
        // "media/title.png" verbatim so repointing the symlink to ../vol-b loads from vol-b on reopen.
        const QString projDir = dir.filePath("sym-media-proj");
        const QString volA = dir.filePath("vol-a");
        const QString volB = dir.filePath("vol-b");
        QVERIFY(QDir().mkpath(projDir));
        QVERIFY(QDir().mkpath(volA));
        QVERIFY(QDir().mkpath(volB));
        QVERIFY(green.save(volA + "/title.png"));
        QVERIFY(blue.save(volB + "/title.png"));
        const QString mediaLink = projDir + "/media";
        QVERIFY(QFile::link(volA, mediaLink));
        Project symMediaProj = newProject();
        MediaAsset titleAsset = loadMedia(mediaLink + "/title.png");
        symMediaProj.assets.insert(titleAsset.id, titleAsset);
        const QString symShowPath = projDir + "/show.savshow";
        writeProject(symMediaProj, symShowPath);
        {
            QFile checkFile(symShowPath);
            QVERIFY(checkFile.open(QIODevice::ReadOnly));
            const auto doc = QJsonDocument::fromJson(checkFile.readAll()).object();
            QCOMPARE(doc["assets"].toArray()[0].toObject()["path"].toString(), QString("media/title.png"));
        }
        QVERIFY(QFile::remove(mediaLink));
        QVERIFY(QFile::link(volB, mediaLink));
        const Project repointed = readProject(symShowPath);
        QVERIFY(!repointed.assets[titleAsset.id].offline);
        QCOMPARE(repointed.assets[titleAsset.id].still.pixelColor(0, 0), QColor(Qt::blue));

        // Even when a media symlink points to an enclosing ancestor (root/show/media -> root),
        // saving root/show/show.savshow must still store "media/title.png" rather than "../title.png".
        const QString parentSymRoot = dir.filePath("parent-sym-root");
        const QString parentSymShowDir = parentSymRoot + "/show";
        QVERIFY(QDir().mkpath(parentSymShowDir));
        QVERIFY(green.save(parentSymRoot + "/title.png"));
        const QString parentMediaLink = parentSymShowDir + "/media";
        QVERIFY(QFile::link(parentSymRoot, parentMediaLink));
        Project parentSymProj = newProject();
        MediaAsset parentSymAsset = loadMedia(parentMediaLink + "/title.png");
        parentSymProj.assets.insert(parentSymAsset.id, parentSymAsset);
        const QString parentSymShowPath = parentSymShowDir + "/show.savshow";
        writeProject(parentSymProj, parentSymShowPath);
        {
            QFile checkFile(parentSymShowPath);
            QVERIFY(checkFile.open(QIODevice::ReadOnly));
            const auto doc = QJsonDocument::fromJson(checkFile.readAll()).object();
            QCOMPARE(doc["assets"].toArray()[0].toObject()["path"].toString(), QString("media/title.png"));
        }

        // Save As into the target of a media symlink (show/media -> vol-a, asset show/media/pictures/title.png,
        // saved as vol-a/pictures/new.savshow) must keep the show/media symlink rather than collapsing to "title.png".
        const QString saveAsRoot = dir.filePath("saveas-sym-root");
        const QString saveAsShowDir = saveAsRoot + "/show";
        const QString saveAsVolA = saveAsRoot + "/vol-a";
        const QString saveAsVolB = saveAsRoot + "/vol-b";
        QVERIFY(QDir().mkpath(saveAsShowDir));
        QVERIFY(QDir().mkpath(saveAsVolA + "/pictures"));
        QVERIFY(QDir().mkpath(saveAsVolB + "/pictures"));
        QVERIFY(green.save(saveAsVolA + "/pictures/title.png"));
        QVERIFY(blue.save(saveAsVolB + "/pictures/title.png"));
        const QString saveAsMediaLink = saveAsShowDir + "/media";
        QVERIFY(QFile::link(saveAsVolA, saveAsMediaLink));
        Project saveAsProj = newProject();
        MediaAsset saveAsAsset = loadMedia(saveAsMediaLink + "/pictures/title.png");
        saveAsProj.assets.insert(saveAsAsset.id, saveAsAsset);
        const QString saveAsPath = saveAsVolA + "/pictures/new.savshow";
        writeProject(saveAsProj, saveAsPath);
        {
            QFile checkFile(saveAsPath);
            QVERIFY(checkFile.open(QIODevice::ReadOnly));
            const auto doc = QJsonDocument::fromJson(checkFile.readAll()).object();
            QCOMPARE(doc["assets"].toArray()[0].toObject()["path"].toString(), QString("../../show/media/pictures/title.png"));
        }
        QVERIFY(QFile::remove(saveAsMediaLink));
        QVERIFY(QFile::link(saveAsVolB, saveAsMediaLink));
        const Project saveAsRepointed = readProject(saveAsPath);
        QVERIFY(!saveAsRepointed.assets[saveAsAsset.id].offline);
        QCOMPARE(saveAsRepointed.assets[saveAsAsset.id].still.pixelColor(0, 0), QColor(Qt::blue));

        // Sibling media symlink pointing directly at the manifest directory (media -> vol-a,
        // asset media/title.png, saved as vol-a/show.savshow) must store "../media/title.png"
        // rather than pinning to "title.png".
        const QString sibRoot = dir.filePath("sib-sym-root");
        const QString sibVolA = sibRoot + "/vol-a";
        const QString sibVolB = sibRoot + "/vol-b";
        QVERIFY(QDir().mkpath(sibVolA));
        QVERIFY(QDir().mkpath(sibVolB));
        QVERIFY(green.save(sibVolA + "/title.png"));
        QVERIFY(blue.save(sibVolB + "/title.png"));
        const QString sibMediaLink = sibRoot + "/media";
        QVERIFY(QFile::link(sibVolA, sibMediaLink));
        Project sibProj = newProject();
        MediaAsset sibAsset = loadMedia(sibMediaLink + "/title.png");
        sibProj.assets.insert(sibAsset.id, sibAsset);
        const QString sibShowPath = sibVolA + "/show.savshow";
        writeProject(sibProj, sibShowPath);
        {
            QFile checkFile(sibShowPath);
            QVERIFY(checkFile.open(QIODevice::ReadOnly));
            const auto doc = QJsonDocument::fromJson(checkFile.readAll()).object();
            QCOMPARE(doc["assets"].toArray()[0].toObject()["path"].toString(), QString("../media/title.png"));
        }
        QVERIFY(QFile::remove(sibMediaLink));
        QVERIFY(QFile::link(sibVolB, sibMediaLink));
        const Project sibRepointed = readProject(sibShowPath);
        QVERIFY(!sibRepointed.assets[sibAsset.id].offline);
        QCOMPARE(sibRepointed.assets[sibAsset.id].still.pixelColor(0, 0), QColor(Qt::blue));
#endif
    }
    void zip64AndCompressedPackagesCanBeOpened() {
        QTemporaryDir dir;
        writeProject(newProject(), dir.filePath("empty.savshow"));
        QFile manifest(dir.filePath("empty.savshow")); QVERIFY(manifest.open(QIODevice::ReadOnly));
        const auto json = manifest.readAll();
        for (const bool compressed : {false, true}) {
            const auto bytes = zipBytes({{"project.savshow", json}}, true, compressed);
            const auto path = dir.filePath("zip64.savpack"); QFile file(path); QVERIFY(file.open(QIODevice::WriteOnly));
            QCOMPARE(file.write(bytes), bytes.size()); file.close();
            const auto loaded = readProject(path); QVERIFY(loaded.assets.isEmpty());
        }
    }
    void packagedVideoAndEmbeddedAudioSurviveSaveAs() {
        const QString ffmpeg = QStandardPaths::findExecutable("ffmpeg"); if (ffmpeg.isEmpty()) QSKIP("ffmpeg fixture generation unavailable");
        QTemporaryDir originals, destination; const auto source = originals.filePath("video.mkv");
        QProcess process; process.start(ffmpeg, {"-hide_banner", "-loglevel", "error", "-y", "-f", "lavfi", "-i", "color=red:s=320x180:r=24:d=1", "-f", "lavfi", "-i", "sine=frequency=440:sample_rate=44100:duration=1", "-c:v", "ffv1", "-c:a", "pcm_s16le", source});
        QVERIFY(process.waitForFinished(15000)); QCOMPARE(process.exitCode(), 0);
        Project p = newProject(); p.width = 320; p.height = 240;
        auto asset = loadMedia(source); QVERIFY(asset.video && asset.audio); p.assets.insert(asset.id, asset);
        Clip picture; picture.id = newId().toStdString(); picture.assetId = asset.id.toStdString(); picture.track = 0; picture.duration = frames(1);
        p.show.clips.push_back(picture); Clip audio = picture; audio.id = newId().toStdString(); audio.track = 2; p.show.clips.push_back(audio); bindAudio(p);
        const auto package = destination.filePath("video.savpack"); writeProjectPackage(p, package);
        QVERIFY(QDir(originals.path()).removeRecursively());
        Controller c; c.replace(readProject(package));
        const auto temporary = c.project.packageDirectory->path();
        QCOMPARE(c.project.assets.first().audio->length(), frames(1)); QVERIFY(c.project.assets.first().audio->storage);
        c.seek(frames(.2));
        QTRY_VERIFY_WITH_TIMEOUT(c.compose().pixelColor(160, 120).red() > 200, 3000);
        c.save(destination.filePath("video.savshow")); QVERIFY2(!c.path.isEmpty(), qPrintable(c.status));
        QVERIFY(!QFileInfo::exists(temporary));
        c.seek(frames(.4));
        QTRY_VERIFY_WITH_TIMEOUT(c.compose().pixelColor(160, 120).red() > 200, 3000);
        const auto reloaded = readProject(c.path); QCOMPARE(reloaded.assets.first().audio->length(), frames(1));
        float peak = 0;
        for (Frame i = 0; i < frames(.05); ++i) peak = std::max(peak, std::abs(sampleAt(*reloaded.assets.first().audio, i)));
        QVERIFY(peak > .1);
    }
    void undoKeepsPackageMediaAliveAcrossSaves() {
        // Opened package, relink the extracted file to an outside copy, Save twice, Undo: the
        // extracted original the undo step still uses must outlive both saves.
        QTemporaryDir dir; const auto source = dir.filePath("cue.wav"); writeBytes(source, waveBytes(16, 1, 2, sampleRate, false, 48000 + 31));
        auto project = newProject(); project.show.clips.clear(); project.show.markers.clear(); project.assets.clear();
        project.show.tracks = {{"audio", "Audio", false, false, false, 1, 0, 0, 1}};
        auto asset = loadMedia(source); project.assets.insert(asset.id, asset);
        Clip clip; clip.id = "a"; clip.assetId = asset.id.toStdString(); clip.audio = asset.audio; clip.duration = asset.audio->length(); project.show.clips.push_back(clip);
        const auto package = dir.filePath("show.savpack"); writeProjectPackage(project, package);
        Controller c; c.replace(readProject(package)); const auto extracted = c.project.assets[asset.id].path;
        QVERIFY(c.project.packageDirectory); QVERIFY(extracted.startsWith(c.project.packageDirectory->path()));
        const auto outside = dir.filePath("outside.wav"); QVERIFY(QFile::copy(source, outside));
        auto relinked = loadMedia(outside); relinked.id = asset.id; relinked.name = asset.name;
        QVERIFY(c.edit([&](Project& p) { p.assets.insert(relinked.id, relinked); }));
        c.save(dir.filePath("one.savshow")); QVERIFY2(!c.dirty, qPrintable(c.status));
        QVERIFY(c.edit([](Project& p) { p.fps = 30; }));
        c.save(dir.filePath("two.savshow")); QVERIFY2(!c.dirty, qPrintable(c.status));
        c.undo(); c.undo();
        QCOMPARE(c.project.assets[asset.id].path, extracted); QVERIFY(QFileInfo::exists(extracted));
    }
    void replacingAnArmedPackageRemovesItsExtraction() {
        // The armed transport streams from the extraction; replacing the show must release those files
        // before the extraction is removed (Windows cannot remove a folder whose files are open).
        setAudioPreparation(AudioPreparation::Stream);
        QTemporaryDir dir; const auto source = dir.filePath("cue.wav"); writeBytes(source, waveBytes(16, 1, 2, 44100, false, 44100 + 59));
        auto project = newProject(); project.show.clips.clear(); project.show.markers.clear(); project.assets.clear();
        project.show.tracks = {{"audio", "Audio", false, false, false, 1, 0, 0, 1}};
        auto asset = loadMedia(source); project.assets.insert(asset.id, asset);
        Clip clip; clip.id = "a"; clip.assetId = asset.id.toStdString(); clip.audio = asset.audio; clip.duration = asset.audio->length(); project.show.clips.push_back(clip);
        const auto package = dir.filePath("show.savpack"); writeProjectPackage(project, package);
        QString extraction;
        {
            Controller c; setAudioPreparation(AudioPreparation::Stream); // The controller applied the saved preference.
            c.replace(readProject(package));
            QVERIFY(c.project.assets.first().audio->storage->decodes()); extraction = c.project.packageDirectory->path();
            c.replace(newProject());
            QVERIFY2(!QFileInfo::exists(extraction), qPrintable(extraction));
        }
    }
    void extractionStillInUseIsRemovedLater() {
        // A decoder can still be closing an extracted file on the background sweep when its project
        // closes; Windows then cannot remove the folder, so removal is retried once the file is free.
        QTemporaryDir dir; const auto source = dir.filePath("cue.wav"); writeBytes(source, waveBytes(16, 1, 2, 44100, false, 4410));
        auto project = newProject(); project.show.clips.clear(); project.show.markers.clear(); project.assets.clear();
        auto asset = loadMedia(source); project.assets.insert(asset.id, asset);
        const auto package = dir.filePath("held.savpack"); writeProjectPackage(project, package);
        auto opened = readProject(package); const auto extraction = opened.packageDirectory->path();
        QFile held(opened.assets.first().path); QVERIFY(held.open(QIODevice::ReadOnly));
        opened = Project{};
        held.close(); retryPackageRemovals(true);
        QVERIFY2(!QFileInfo::exists(extraction), qPrintable(extraction));
    }
    void stagedSaveRebindsStreamedPackageAudio() {
        // Save As from an opened package copies its media next to the show; streamed audio must follow
        // the copy, or playback reads the extraction that the save releases.
        setAudioPreparation(AudioPreparation::Stream);
        QTemporaryDir dir; const auto source = dir.filePath("cue.wav"); writeBytes(source, waveBytes(16, 1, 2, 44100, false, 4410));
        auto project = newProject(); project.show.clips.clear(); project.show.markers.clear(); project.assets.clear();
        auto asset = loadMedia(source); QVERIFY(asset.audio->storage->decodes()); project.assets.insert(asset.id, asset);
        const auto package = dir.filePath("show.savpack"); writeProjectPackage(project, package);
        auto opened = readProject(package); const auto extraction = opened.packageDirectory->path();
        const auto target = dir.filePath("saved.savshow"), media = Controller::mediaDirectory(target);
        QTemporaryDir staging(dir.filePath(".stage-XXXXXX"));
        const auto staged = stageProjectMedia(opened, staging.path(), media);
        publishStagedProjectMedia(opened, staging.path(), media, staged);
        retryPackageRemovals(true); QVERIFY2(!QFileInfo::exists(extraction), qPrintable(extraction));
        const auto& saved = opened.assets.first(); QVERIFY(saved.path.startsWith(media + "/"));
        std::vector<float> samples(200); saved.audio->storage->read(0, samples.data(), 100);
        QVERIFY(std::any_of(samples.begin(), samples.end(), [](float s) { return s != 0; }));
    }
};
QTEST_MAIN(PackageTests)
#include "package_tests.moc"
