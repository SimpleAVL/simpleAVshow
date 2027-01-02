#include "app/MainWindow.h"
#include "app/Inspector.h"
#include "app/MediaPool.h"
#include "app/Relink.h"
#include "app/Settings.h"
#include <QCloseEvent>
#include <QDialog>
#include <QFileDialog>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QLocale>
#include <QMenu>
#include <QMessageBox>
#include <QProgressDialog>
#include <QPushButton>
#include <QScreen>
#include <QTemporaryDir>
#include <QtConcurrent>
#include <algorithm>
#include <optional>
#include <stdexcept>

namespace sav {
namespace {
constexpr int maxRecentProjects = 10;
struct ProjectResult { Project project; QString error; };
struct MediaResult { std::vector<MediaAsset> assets; QStringList errors; };
class PackageProgress : public QProgressDialog {
public:
    using QProgressDialog::QProgressDialog;
    // Keep the modal wait alive until the worker completes, including Escape and window close.
    void reject() override {}
    void closeEvent(QCloseEvent* event) override { event->ignore(); }
};
}

template <class Work, class Done> bool MainWindow::runBusy(const QString& label, Work work, Done done) {
    using Result = std::invoke_result_t<Work&>;
    const quint64 lease = c_.acquireBusy();
    if (!lease) { c_.report("Wait for the current file operation to finish"); return false; }
    auto* progress = new QProgressDialog(label, QString(), 0, 0, this); progress->setWindowModality(Qt::WindowModal); progress->setMinimumDuration(0); progress->show();
    auto* watcher = new QFutureWatcher<Result>(this);
    connect(watcher, &QFutureWatcher<Result>::finished, this, [this, watcher, progress, lease, done = std::move(done)] {
        const auto result = watcher->result(); c_.releaseBusy(lease); progress->deleteLater(); watcher->deleteLater();
        done(result);
    });
    watcher->setFuture(QtConcurrent::run(std::move(work)));
    return true;
}

template <class Work> auto MainWindow::waitBusy(const QString& title, const QString& label, Work work) -> std::optional<std::invoke_result_t<Work&>> {
    using Result = std::invoke_result_t<Work&>;
    const quint64 lease = c_.acquireBusy();
    if (!lease) { c_.report("Wait for the current file operation to finish"); return {}; }
    updatePlayback();
    PackageProgress progress(label, QString(), 0, 0, this); progress.setWindowTitle(title);
    progress.setWindowModality(Qt::WindowModal); progress.setMinimumDuration(0);
    progress.setAutoClose(false); progress.setAutoReset(false); progress.setCancelButton(nullptr);
    std::optional<Result> result;
    QEventLoop loop;
    QFutureWatcher<Result> watcher;
    connect(&watcher, &QFutureWatcher<Result>::finished, &loop, [&] {
        result = watcher.result();
        c_.releaseBusy(lease); progress.hide(); loop.quit();
    });
    watcher.setFuture(QtConcurrent::run(std::move(work)));
    progress.show();
    if (!result) loop.exec();
    return result;
}

void MainWindow::importMedia() {
    if (!c_.canEdit()) return;
    inspector_->commit(); // The file dialog takes focus; typed text must not count as a concurrent change.
    const quint64 initialRev = c_.projectRevision();
    const auto paths = QFileDialog::getOpenFileNames(this, "Import media", {}, "Media (*." + importableSuffixes().join(" *.") + ");;All files (*)");
    if (paths.isEmpty()) return;
    if (!unchangedSince(initialRev, "Import")) return;
    importPaths(paths);
}

void MainWindow::importPaths(const QStringList& paths) {
    if (paths.isEmpty() || !c_.canEdit()) return;
    runBusy("Decoding and preparing media…", [paths, bin = mediaPool_->currentBin()] {
        MediaResult result;
        for (const auto& path : paths) {
            try { auto a = loadMedia(path); a.binId = bin; result.assets.push_back(std::move(a)); }
            catch (const std::exception& e) { result.errors << QFileInfo(path).fileName() + ": " + QString::fromUtf8(e.what()); }
        }
        return result;
    }, [this](const MediaResult& result) {
        if (!c_.canEdit()) { c_.report("Media import discarded because editing was locked."); return; }
        if (!result.assets.empty() && !c_.edit([&](Project& p) { for (const auto& a : result.assets) p.assets.insert(a.id, a); })) return;
        if (!result.errors.isEmpty()) QMessageBox::warning(this, "Some media could not be imported", result.errors.join("\n\n"));
        else c_.report("Imported " + counted(static_cast<qsizetype>(result.assets.size()), "media file") + ". Drag them onto the timeline.");
    });
}

void MainWindow::relinkMedia(bool afterOpening) {
    QStringList missing;
    // Files can vanish after opening too: anything playback needs and cannot find is offered.
    for (const auto& a : c_.mediaToRelink()) missing << a.name + "  —  " + (a.offline ? a.problem : "The file is no longer at " + a.path);
    if (missing.isEmpty()) { if (!afterOpening) c_.report("All media is online."); return; }
    if (!c_.canEdit()) return;
    inspector_->commit(); // As in importMedia(): the folder dialog must not turn typed text into a concurrent change.
    const quint64 initialRev = c_.projectRevision();
    if (afterOpening) {
        QMessageBox box(QMessageBox::Warning, "Media is missing", counted(missing.size(), "media file") + " could not be loaded. Their clips stay on the timeline but are silent or blank until relinked.", QMessageBox::Close, this);
        box.setDetailedText(missing.join("\n"));
        auto* locate = box.addButton("Locate folder…", QMessageBox::AcceptRole); box.setDefaultButton(locate); box.exec();
        if (box.clickedButton() != locate) return;
        if (!unchangedSince(initialRev, "Relink")) return;
    }
    const QString folder = QFileDialog::getExistingDirectory(this, "Folder containing the missing media");
    if (folder.isEmpty()) return;
    if (!unchangedSince(initialRev, "Relink")) return;
    runBusy("Searching for missing media…", [folder, assets = c_.project.assets] { return findMissingMedia(folder, {assets.cbegin(), assets.cend()}); }, [this, initialRev](const RelinkSearch& result) {
        if (!unchangedSince(initialRev, "Relink")) return;
        if (!result.missing) { c_.report("All media is online."); return; }
        // A replacement the show cannot use (shorter than a clip needs) is rejected as a whole; say why.
        auto errors = result.errors; std::size_t relinked = 0;
        for (const auto& item : result.ambiguous)
            errors << QString("%1: %2 files fit equally well. Choose a folder that contains only the right one.\n%3").arg(item.name).arg(item.files.size()).arg(item.files.join("\n"));
        if (!result.found.empty()) {
            if (c_.relink(result)) relinked = result.found.size();
            else errors << "The found files do not fit the show: " + c_.status;
        }
        const auto remaining = result.missing - relinked;
        const QString summary = "Relinked " + counted(static_cast<qsizetype>(relinked), "media file") + "." +
            (remaining ? QString(" %1 still missing.").arg(remaining) : "");
        if (!errors.isEmpty()) QMessageBox::warning(this, "Some media could not be relinked", summary + "\n\n" + errors.join("\n\n"));
        c_.report(summary);
    });
}

void MainWindow::reloadAudio(AudioPreparation previous) {
    // Undo and redo can bring back assets the show no longer holds; they are prepared too.
    const auto paths = c_.audioSources();
    if (paths.isEmpty()) { c_.report(audioPreparation() == AudioPreparation::Prepared ? "Audio will be prepared when imported." : "Audio will stream from media files."); return; }
    const bool preparing = audioPreparation() == AudioPreparation::Prepared;
    using Reloaded = std::pair<QMap<QString, std::shared_ptr<const AudioData>>, QStringList>;
    const bool started = runBusy(preparing ? "Preparing audio for playback…" : "Switching audio to stream from media files…", [paths, preparation = audioPreparation()] {
        Reloaded result;
        for (const auto& path : paths) {
            try {
                auto audio = loadMedia(path, preparation).audio;
                if (!audio) throw std::runtime_error("The file no longer contains audio");
                result.first.insert(path, std::move(audio));
            }
            catch (const std::exception& e) { result.second << QFileInfo(path).fileName() + ": " + QString::fromUtf8(e.what()); }
        }
        return result;
    }, [this, preparing, previous](const Reloaded& reloaded) {
        const auto& [audio, errors] = reloaded;
        const auto outcome = audio.isEmpty() ? Controller::AudioSwap::Applied : c_.replaceAudio(audio);
        if (outcome == Controller::AudioSwap::Rejected) {
            // The show could not use the reloaded audio; it keeps its sources, so the preference does too.
            const auto reason = c_.status; c_.setAudioPreparation(previous);
            c_.report("Audio sources were not changed: " + reason); return;
        }
        if (outcome == Controller::AudioSwap::ArmFailed) return; // The new sources stay; the failure stays on screen.
        if (!errors.isEmpty()) QMessageBox::warning(this, "Some audio kept its previous preparation", errors.join("\n\n"));
        else c_.report(QString("Audio sources set to %1; reloaded %2.").arg(preparing ? "Prepared cache" : "Stream", counted(audio.size(), "audio source")));
    });
    if (!started) {
        // The show keeps its sources, so the preference does too.
        c_.setAudioPreparation(previous); c_.report("Audio sources were not changed: wait for the current file operation to finish");
    }
}

void MainWindow::openPath(const QString& rawPath, bool discardPreviousAutosave) {
    if (!c_.canEdit()) return;
    const QString path = QFileInfo(rawPath).absoluteFilePath();
    const quint64 initialRev = c_.projectRevision();
    const QString previousAutosave = discardPreviousAutosave ? c_.autosavePath() : QString();
    const QString previousRecoveredAutosave = discardPreviousAutosave ? c_.recoveredAutosavePath() : QString();
    // A sidecar opens as unsaved edits to its show, so Save replaces the show rather than writing "x.savshow.autosave.savshow".
    QString source = path, target = isProjectPackage(path) ? QString() : path;
    bool recovered = path.endsWith(".savshow.autosave", Qt::CaseInsensitive);
    if (!recovered && !target.isEmpty()) target = openTarget(target);
    if (recovered) target = path == Controller::untitledAutosavePath() ? QString() : target.chopped(QString(".autosave").size());
    else if (!target.isEmpty()) {
        // Check both the canonical show's sidecar and (for legacy symlink opens) the symlink's own sidecar.
        const QDateTime savedMtime = QFileInfo(target).lastModified();
        QFileInfo newestSidecar;
        for (const QString& candidatePath : {target + ".autosave", path + ".autosave"}) {
            const QFileInfo candidate(candidatePath);
            if (!candidate.exists() || candidate.lastModified() <= savedMtime) continue;
            if (!newestSidecar.exists() || candidate.lastModified() > newestSidecar.lastModified())
                newestSidecar = candidate;
        }
        if (newestSidecar.exists()) {
            QMessageBox box(QMessageBox::Question, "Recover unsaved changes?",
                "An autosave of “" + QFileInfo(target).fileName() + "” from " + QLocale().toString(newestSidecar.lastModified(), QLocale::ShortFormat) + " is newer than the saved show.",
                QMessageBox::NoButton, this);
            box.setInformativeText("Recovering opens the autosave as unsaved changes. Opening the saved show keeps the autosave until the next autosave or save replaces it.");
            auto* recover = box.addButton("Recover autosave", QMessageBox::AcceptRole);
            box.addButton("Open saved show", QMessageBox::RejectRole); box.setDefaultButton(recover); box.exec();
            if (box.clickedButton() == recover) { source = newestSidecar.filePath(); recovered = true; }
        }
    }
    if (!unchangedSince(initialRev, "Open")) return;
    runBusy("Opening project and preparing media…", [source] {
        ProjectResult result;
        try { result.project = readProject(source); } catch (const std::exception& e) { result.error = QString::fromUtf8(e.what()); }
        return result;
    }, [this, path, source, target, recovered, initialRev, previousAutosave, previousRecoveredAutosave](const ProjectResult& result) {
        if (!result.error.isEmpty()) { QMessageBox::warning(this, "Could not open project", result.error); return; }
        if (!unchangedSince(initialRev, "Open")) return;
        if (!previousAutosave.isEmpty() && !sameFile(previousAutosave, source) && !sameFile(previousAutosave, path))
            QFile::remove(previousAutosave);
        if (!previousRecoveredAutosave.isEmpty() && !sameFile(previousRecoveredAutosave, source) && !sameFile(previousRecoveredAutosave, path))
            QFile::remove(previousRecoveredAutosave);
        timeline_->selectedClip.clear(); timeline_->selectedMarker.clear(); timeline_->selectedTrack = 0;
        const bool markDirty = recovered || isProjectPackage(path);
        QString readyMessage;
        if (recovered)
            readyMessage = target.isEmpty() ? "Recovered an unsaved show. Save it to keep it." : "Recovered autosave. Save to replace " + QFileInfo(target).fileName() + ".";
        else if (isProjectPackage(path))
            readyMessage = "Opened package. Save this show to keep an editable copy, or use Export package to share it.";
        c_.replace(result.project, target, markDirty, readyMessage, isProjectPackage(path) ? showName(path) : QString());
        // Record every successful open, even when the path did not change (e.g. reopening after clearing the list).
        if (!target.isEmpty()) addRecentProject(target);
        else if (isProjectPackage(path)) addRecentProject(path);
        if (recovered && !sameFile(source, c_.autosavePath()))
            c_.setRecoveredAutosavePath(source);
        QTimer::singleShot(0, this, [this] { if (std::any_of(c_.project.assets.cbegin(), c_.project.assets.cend(), [](const MediaAsset& a) { return a.offline; })) relinkMedia(true); });
    });
}

void MainWindow::addRecentProject(const QString& rawPath) {
    const QString path = QFileInfo(rawPath).absoluteFilePath();
    QStringList recent = settings::recentProjects();
    recent.removeAll(path); recent.prepend(path);
    while (recent.size() > maxRecentProjects) recent.removeLast();
    settings::setRecentProjects(recent);
    rebuildRecentMenu();
}

void MainWindow::rebuildRecentMenu() {
    if (!recentMenu_) return;
    recentMenu_->clear();
    const QStringList recent = settings::recentProjects();
    for (int i = 0; i < recent.size(); ++i) {
        const QString path = recent[i];
        const QFileInfo info(path);
        auto* action = recentMenu_->addAction(QString("&%1  %2").arg((i + 1) % 10).arg(info.fileName()), this, [this, path] {
            if (!QFileInfo::exists(path)) {
                if (QMessageBox::question(this, "Show not found", "“" + path + "” no longer exists. Remove it from the recent list?") == QMessageBox::Yes) {
                    QStringList list = settings::recentProjects(); list.removeAll(path);
                    settings::setRecentProjects(list); rebuildRecentMenu();
                }
                return;
            }
            replaceShow([this, path](bool discardAutosave) { openPath(path, discardAutosave); });
        });
        action->setToolTip(path);
        if (!info.exists()) action->setText(action->text() + "  (missing)");
    }
    if (recent.isEmpty()) recentMenu_->addAction("No recent shows")->setEnabled(false);
    else {
        recentMenu_->addSeparator();
        recentMenu_->addAction("Clear recent shows", this, [this] { settings::setRecentProjects({}); rebuildRecentMenu(); });
    }
}

void MainWindow::save(bool as) {
    if (!c_.canEdit()) return;
    inspector_->commit(); // A shortcut keeps focus in the field, so save what is typed there first.
    const quint64 initialRev = c_.projectRevision();
    QString target = c_.path;
    if (as || target.isEmpty()) target = QFileDialog::getSaveFileName(this, "Save show", target, "SimpleAVShow (*.savshow)");
    if (target.isEmpty()) return;
    if (!unchangedSince(initialRev, "Save")) return;
    if (!target.endsWith(".savshow", Qt::CaseInsensitive)) target += ".savshow";
    const auto failed = [this](const QString& reason) {
        c_.report("Save failed: " + reason); QMessageBox::warning(this, "Could not save", reason); refresh();
    };
    try { target = saveTarget(target); }
    catch (const std::exception& e) { failed(QString::fromUtf8(e.what())); return; }
    if (!c_.savingCopiesMedia()) { c_.save(target); return; }
    // Copying package media can take minutes; stage into a temporary sibling directory first so
    // a failed manifest write rolls back cleanly without leaving orphaned copies behind.
    const QString directory = Controller::mediaDirectory(target);
    const QString stageParent = QDir(directory).exists() ? directory : QFileInfo(target).absolutePath();
    const auto stage = std::make_shared<QTemporaryDir>(stageParent + "/.simpleavshow-save-XXXXXX");
    if (!stage->isValid()) { failed("Cannot create staging directory next to target file"); return; }
    struct Prepared { Project candidate; StagedProjectMedia staged; QString error; };
    auto prepared = waitBusy("Saving show", "Copying media next to the show…", [project = c_.project, stage, directory] {
        Prepared result{project, {}, {}};
        try { result.staged = stageProjectMedia(result.candidate, stage->path(), directory); }
        catch (const std::exception& e) { result.error = QString::fromUtf8(e.what()); }
        return result;
    });
    if (!prepared) return;
    if (!prepared->error.isEmpty()) { failed(prepared->error); return; }
    if (!unchangedSince(initialRev, "Save")) { refresh(); return; }
    if (QFileInfo(target).isSymLink()) { c_.report("Save cancelled because destination became a symbolic link."); refresh(); return; }
    PublishedMediaRollback rollback;
    try { rollback = publishStagedProjectMedia(prepared->candidate, stage->path(), directory, prepared->staged); }
    catch (const std::exception& e) { failed(QString::fromUtf8(e.what())); return; }
    if (!c_.commitSave(std::move(prepared->candidate), target)) {
        rollback.rollback();
        QMessageBox::warning(this, "Could not save", c_.status);
        refresh();
    }
}

void MainWindow::exportPackage() {
    if (!c_.canEdit()) return;
    inspector_->commit(); // As in save(): include what is typed in the inspector before the dialog takes focus.
    const quint64 initialRev = c_.projectRevision();
    const QString suggested = c_.path.isEmpty() ? "show.savpack" : QFileInfo(c_.path).absoluteDir().filePath(QFileInfo(c_.path).completeBaseName() + ".savpack");
    QFileDialog dialog(this, "Export show package", suggested, "SimpleAVShow package (*.savpack)");
    dialog.setAcceptMode(QFileDialog::AcceptSave); dialog.setDefaultSuffix("savpack");
    if (dialog.exec() != QDialog::Accepted || dialog.selectedFiles().isEmpty()) return;
    if (!unchangedSince(initialRev, "Export")) return;
    auto target = dialog.selectedFiles().front();
    if (!isProjectPackage(target)) {
        target += ".savpack";
        if (QFileInfo::exists(target) && QMessageBox::question(this, "Replace package?", "A package with this name already exists. Replace it?", QMessageBox::Yes | QMessageBox::No, QMessageBox::No) != QMessageBox::Yes) return;
        if (!unchangedSince(initialRev, "Export")) return;
    }
    writePackage(target);
}

void MainWindow::writePackage(const QString& path) {
    if (!c_.canEdit()) return;
    const auto error = waitBusy("Exporting show package", "Collecting show and media into a package…", [project = c_.project, path] {
        try { writeProjectPackage(project, path); return QString(); }
        catch (const std::exception& e) { return QString::fromUtf8(e.what()); }
    });
    if (!error) return;
    if (error->isEmpty()) c_.report("Exported " + QFileInfo(path).fileName());
    else { c_.report("Package failed: " + *error); QMessageBox::warning(this, "Could not write package", *error); }
    refresh();
}

void MainWindow::offerUntitledRecovery() {
    const QFileInfo sidecar(Controller::untitledAutosavePath());
    if (!sidecar.exists() || !c_.canEdit(false)) return;
    const auto answer = QMessageBox::question(this, "Recover unsaved show?",
        "SimpleAVShow closed before an untitled show was saved. Recover the autosave from " + QLocale().toString(sidecar.lastModified(), QLocale::ShortFormat) + "?",
        QMessageBox::Yes | QMessageBox::Discard, QMessageBox::Yes);
    if (answer == QMessageBox::Yes) openPath(sidecar.filePath());
    else QFile::remove(sidecar.filePath());
}

bool MainWindow::unchangedSince(quint64 revision, const QString& action) {
    if (c_.canEdit() && c_.projectRevision() == revision) return true;
    c_.report(action + " cancelled because the show changed.");
    return false;
}

void MainWindow::replaceShow(const std::function<void(bool)>& replace) {
    bool discardAutosave = false;
    // Playback can start while the operator is asked about unsaved changes.
    if (c_.canEdit() && checkDiscard(discardAutosave) && c_.canEdit()) replace(discardAutosave);
}

bool MainWindow::checkDiscard(bool& discardAutosave) {
    inspector_->commit(); // Typed text counts as an unsaved change before deciding whether to ask.
    discardAutosave = false;
    if (!c_.dirty) return true;
    const quint64 before = c_.projectRevision();
    const auto answer = QMessageBox::question(this, "Unsaved show", "Save changes to this show?", QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel);
    if (answer != QMessageBox::Save && answer != QMessageBox::Discard) return false;
    if (c_.projectRevision() != before) {
        c_.report(QString(answer == QMessageBox::Save ? "Save" : "Discard") + " cancelled because the show changed while the prompt was open.");
        return false;
    }
    if (answer == QMessageBox::Save) { save(); return !c_.dirty; }
    discardAutosave = true;
    return true;
}
}
