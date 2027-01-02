#include "app/McpTools.h"
#include "app/FilePublish.h"
#include "app/Relink.h"
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QTemporaryDir>
#include <algorithm>

namespace sav {
using namespace mcp;
namespace {
QString existingFolder(const QString& path) {
    const QFileInfo folder(path);
    if (!folder.isAbsolute() || !folder.isDir()) fail("Directory must be an existing absolute local folder");
    return folder.absoluteFilePath();
}
bool somethingAt(const QString& path) { return QFileInfo::exists(path) || QFileInfo(path).isSymLink(); }
QString mediaKindName(const QString& path) {
    switch (mediaKindOf(path)) {
    case MediaKind::Audio: return "audio";
    case MediaKind::Video: return "video";
    case MediaKind::Image: return "image";
    default: return {};
    }
}
}

void McpServer::listMediaFiles(const Call& call) {
    checkEnabledAndUnlocked();
    checkJobSlot();
    QString folder = stringArg(call.arguments, "directory").trimmed();
    if (folder.isEmpty()) {
        if (c_.path.isEmpty()) fail("Supply an absolute directory path (current show is unsaved)");
        folder = QFileInfo(c_.path).absolutePath();
    }
    folder = existingFolder(folder);
    const bool recursive = boolArg(call.arguments, "recursive");

    struct ScanResult { QJsonArray files; bool truncated = false; };
    runJob(call.cancelled, 0, [folder, recursive, cancelled = call.cancelled, editCancelled = editSessionCancelled_] {
        constexpr int maxMatches = 256, maxScanned = 4096;
        const QStringList suffixes = importableSuffixes();
        QStringList paths;
        ScanResult result;
        int scanned = 0;
        // Include directories in iteration so empty directory trees still count toward the scan budget.
        QDirIterator it(folder, QDir::Files | QDir::Dirs | QDir::NoDotAndDotDot,
                        recursive ? QDirIterator::Subdirectories : QDirIterator::NoIteratorFlags);
        while (it.hasNext() && !cancelled->load() && !editCancelled->load()) {
            const QFileInfo info(it.next());
            if (++scanned > maxScanned) { result.truncated = true; break; }
            if (!info.isFile() || !suffixes.contains(info.suffix().toLower())) continue;
            if (paths.size() >= maxMatches) { result.truncated = true; break; }
            paths << info.filePath();
        }
        paths.sort(Qt::CaseInsensitive);
        for (const auto& path : paths) {
            const QFileInfo info(path);
            result.files.append(QJsonObject{{"name", info.fileName()}, {"path", info.absoluteFilePath()},
                {"kind", mediaKindName(path)}, {"size_bytes", static_cast<double>(info.size())}});
        }
        return result;
    }, [this, folder, recursive, permission = editGeneration_, finish = call.finish](const ScanResult& result) {
        if (!mayStillEdit(permission)) { finish(errorResult("Directory listing cancelled because editing is no longer permitted or is locked")); return; }
        finish(toolResult({{"directory", folder}, {"recursive", recursive}, {"files", result.files}, {"count", result.files.size()}, {"truncated", result.truncated}}));
    });
}

void McpServer::relinkMedia(const Call& call) {
    checkWrite(call.arguments);
    checkJobSlot();
    const QString folder = existingFolder(stringArg(call.arguments, "directory").trimmed());
    // Answers the call itself when the result no longer applies.
    const auto unchanged = [this, revision = revision_, permission = editGeneration_, finish = call.finish] {
        if (!mayStillEdit(permission)) finish(errorResult("Relink finished, but editing is no longer permitted or is locked"));
        else if (revision_ != revision) finish(errorResult("Revision conflict during relink; read get_show and retry"));
        else return true;
        return false;
    };
    const auto report = [this, finish = call.finish](const QJsonObject& relink) {
        auto result = snapshot(); result.insert("relink", relink); finish(toolResult(result));
    };
    // Looking at the files can stall on a network share, so a worker does it. The show is locked, which ends
    // the operator's audition of a source, only when something is missing. Until then the operator can go on
    // working, so everything that allows the change is checked again right before.
    runJob(call.cancelled, 0, [assets = c_.project.assets] { return std::any_of(assets.cbegin(), assets.cend(), needsRelink); },
           [this, folder, call, unchanged, report](bool missing) {
        if (!unchanged()) return;
        if (!missing) {
            report({{"relinked", 0}, {"remaining_offline", 0}, {"ambiguous", QJsonArray{}}, {"errors", QJsonArray{}}});
            return;
        }
        quint64 lease = 0;
        try { checkWrite(call.arguments); lease = acquireBusyLease(call.cancelled); }
        catch (const std::exception& e) { call.finish(errorResult(QString::fromUtf8(e.what()))); return; }
        runJob(call.cancelled, lease, [folder, assets = c_.project.assets, cancelled = call.cancelled, editCancelled = editSessionCancelled_] {
            constexpr int maxScanned = 32768;
            return findMissingMedia(folder, {assets.cbegin(), assets.cend()}, maxScanned, [&] { return cancelled->load() || editCancelled->load(); });
        }, [this, unchanged, report, finish = call.finish](const RelinkSearch& search) {
            if (!unchanged()) return;
            if (!search.found.empty()) {
                if (!c_.relink(search)) { finish(errorResult(c_.status)); return; }
                const QString summary = "Agent relinked " + counted(search.found.size(), "media file") + ".";
                c_.report(summary);
                emit showModified(summary);
            }
            const auto candidates = [](const std::vector<RelinkSearch::Candidates>& items) {
                QJsonArray result;
                for (const auto& item : items) result.append(QJsonObject{{"id", item.id}, {"name", item.name},
                    {"original_path", item.originalPath}, {"candidates", QJsonArray::fromStringList(item.files)}});
                return result;
            };
            QJsonObject relink{{"relinked", static_cast<int>(search.found.size())},
                {"remaining_offline", static_cast<int>(search.missing - search.found.size())}, {"ambiguous", candidates(search.ambiguous)},
                {"errors", QJsonArray::fromStringList(search.errors)}, {"truncated", search.truncated}};
            if (search.truncated) {
                relink.insert("partial_candidates", candidates(search.partial));
                relink.insert("note", "Directory scan reached the safety limit before completing; no media was relinked. Narrow the directory and retry.");
            }
            report(relink);
        });
    });
}

QJsonObject McpServer::importStatus() const {
    QJsonArray assets; for (const auto& a : imported_) assets.append(assetInfo(a));
    return {{"job_id", importId_}, {"state", importState_}, {"error", importError_}, {"assets", assets}};
}

void McpServer::checkImportJob(const QJsonObject& arguments) const {
    if (importId_.isEmpty() || arguments["job_id"] != importId_) fail("Unknown import job");
}

void McpServer::getImport(const Call& call) {
    checkImportJob(call.arguments);
    call.finish(toolResult(importStatus()));
}

void McpServer::importMedia(const Call& call) {
    checkWrite(call.arguments);
    const auto files = call.arguments["paths"].toArray();
    if (files.isEmpty() || files.size() > 64) fail("Supply between 1 and 64 local file paths");
    if (importState_ == "preparing") fail("Media preparation is already running");
    checkJobSlot();
    QStringList paths;
    for (const auto& value : files) {
        const QFileInfo file(value.toString());
        if (!value.isString() || !file.isAbsolute() || !file.isFile()) fail("Media path must be an existing absolute local file");
        paths << value.toString();
    }
    renew(importCancelled_);
    importId_ = newId(); importState_ = "preparing"; importError_.clear(); imported_.clear();
    importShowEpoch_ = c_.showEpoch(); importPreparation_ = audioPreparation(); importOwnerBearer_ = call.bearerToken;
    struct Prepared { std::vector<MediaAsset> assets; QString error; };
    // The request is answered at once, so only the import's own flag can cancel this job.
    runJob({}, 0, [paths, cancelled = importCancelled_, preparation = importPreparation_] {
        Prepared result;
        const auto isCancelled = [&] { return cancelled->load(); };
        try {
            for (const auto& path : paths) {
                throwIfCancelled(isCancelled, "Import cancelled");
                result.assets.push_back(loadMedia(path, preparation, isCancelled));
            }
        } catch (const std::exception& e) { result.error = QString::fromUtf8(e.what()); result.assets.clear(); }
        return result;
    }, [this, job = importId_](Prepared prepared) {
        if (job != importId_ || importState_ != "preparing") return; // Replaced or cancelled meanwhile.
        importError_ = prepared.error; imported_ = std::move(prepared.assets); importState_ = importError_.isEmpty() ? "ready" : "failed";
        c_.report(importError_.isEmpty() ? "Agent media is prepared and waiting to be added to the show." : "Agent media preparation failed: " + importError_);
    });
    call.finish(toolResult(importStatus()));
}

void McpServer::commitImport(const Call& call) {
    checkImportJob(call.arguments);
    checkWrite(call.arguments);
    if (importState_ != "ready") fail("Import job is not ready to commit");
    if (c_.showEpoch() != importShowEpoch_) fail("Staged import belongs to a different show; re-import media for the current show");
    // Staged audio was prepared for the preference at import time; committing it under another would mix the two.
    if (importPreparation_ != audioPreparation()) fail("The operator changed Audio sources since this import was prepared. Import the files again");
    if (!c_.edit([&](Project& p) { for (const auto& asset : imported_) p.assets.insert(asset.id, asset); })) fail(c_.status);
    importState_ = "committed";
    const QString summary = "Agent imported " + counted(imported_.size(), "media file") + ".";
    c_.report(summary + " Undo restores the previous show.");
    emit showModified(summary);
    auto result = snapshot(); result.insert("import", importStatus());
    imported_.clear();
    call.finish(toolResult(result));
}

void McpServer::cancelImport(const QString& reason) {
    renew(importCancelled_);
    if (importState_ != "preparing" && importState_ != "ready") return;
    imported_.clear(); importState_ = "cancelled"; importError_ = reason;
}

void McpServer::projectAction(const Call& call) {
    checkEnabledAndUnlocked();
    checkJobSlot();
    const auto& a = call.arguments;
    const QString action = stringArg(a, "action"), path = stringArg(a, "path").trimmed();
    const bool discard = boolArg(a, "discard_unsaved"), overwrite = boolArg(a, "overwrite");
    const bool replacesShow = action == "new_show" || action == "open_demo" || action == "open_project";
    if ((replacesShow || a.contains("expected_revision")) && !atRevision(a))
        fail("Revision conflict or missing expected_revision. Read get_show and retry with the current revision");
    if (replacesShow && c_.dirty && !discard) fail("Current show has unsaved changes. Save first or pass discard_unsaved: true");

    if (action == "save" || action == "save_as") saveShow(call, action, path, overwrite);
    else if (action == "export_package") exportPackage(call, path, overwrite);
    else if (action == "open_project") openProject(call, path, discard);
    else if (replacesShow) {
        if (c_.dirty) c_.discardAutosave();
        if (action == "open_demo") {
            c_.replace(demoProject(), {}, true, {}, demoName);
            emit showModified("Agent opened the demonstration show.");
        } else {
            c_.replace(newProject());
            emit showModified("Agent created a new show.");
        }
        finishProjectAction(call, action);
    } else fail("Unknown project action: " + action);
}

void McpServer::finishProjectAction(const Call& call, const QString& action, const QString& targetPath) {
    auto result = snapshot(); result.insert("action", action); result.insert("target_path", targetPath);
    call.finish(toolResult(result));
}

void McpServer::saveShow(const Call& call, const QString& action, const QString& path, bool overwrite) {
    QString target = (action == "save" && path.isEmpty()) ? c_.path : path;
    if (target.isEmpty()) fail("Provide an absolute path to save an untitled show");
    if (!QFileInfo(target).isAbsolute()) fail("Save path must be an absolute local file path");
    if (!target.endsWith(".savshow", Qt::CaseInsensitive)) target += ".savshow";
    // Ordinary `save` may update the current project file; `save_as` (or saving to a different path)
    // requires explicit `overwrite: true` and publishes atomically without replacement by default.
    const bool currentFile = !c_.path.isEmpty() && sameFile(target, c_.path);
    const bool allowOverwrite = overwrite || (action == "save" && currentFile);
    if (allowOverwrite) {
        // When saving through a symlink to an existing show, resolve to the canonical manifest path so
        // relative media paths and sibling .media staging match the actual manifest directory, while
        // refusing to follow a symlink onto a non-.savshow file or a referenced media asset.
        target = saveTarget(target);
        refuseMediaTarget(c_.project, target);
    } else {
        if (somethingAt(target)) fail("Destination file already exists; pass overwrite: true to replace it");
        if (!currentFile && somethingAt(target + ".autosave"))
            fail("Destination recovery file (.autosave) already exists; pass overwrite: true to replace it");
    }
    if (!c_.savingCopiesMedia()) {
        if (!c_.save(target, allowOverwrite)) fail(c_.status);
        finishProjectAction(call, action, target);
        return;
    }
    const QString mediaFolder = Controller::mediaDirectory(target);
    const quint64 lease = acquireBusyLease(call.cancelled);
    // Stage inside an existing .media directory so same-filesystem rename succeeds even if .media is a mountpoint or symlink.
    const QString stageParent = QDir(mediaFolder).exists() ? mediaFolder : QFileInfo(target).absolutePath();
    const auto stage = std::make_shared<QTemporaryDir>(stageParent + "/.simpleavshow-save-XXXXXX");
    if (!stage->isValid()) { releaseBusyLease(lease); fail("Cannot create staging directory next to target file"); }
    struct Prepared { Project candidate; StagedProjectMedia staged; QString error; };
    runJob(call.cancelled, lease, [project = c_.project, stage, mediaFolder, cancelled = call.cancelled, editCancelled = editSessionCancelled_] {
        Prepared result{project, {}, {}};
        try { result.staged = stageProjectMedia(result.candidate, stage->path(), mediaFolder, [&] { return cancelled->load() || editCancelled->load(); }); }
        catch (const std::exception& e) { result.error = QString::fromUtf8(e.what()); }
        return result;
    }, [this, call, action, target, allowOverwrite, stage, mediaFolder, revision = revision_, permission = editGeneration_](Prepared prepared) {
        if (!prepared.error.isEmpty()) { call.finish(errorResult(prepared.error)); return; }
        if (!mayStillEdit(permission) || revision_ != revision) {
            call.finish(errorResult("Save could not complete because show state or permissions changed")); return;
        }
        if (QFileInfo(target).isSymLink()) {
            call.finish(errorResult("Save cancelled because destination path became a symbolic link while staging")); return;
        }
        PublishedMediaRollback rollback;
        try { rollback = publishStagedProjectMedia(prepared.candidate, stage->path(), mediaFolder, prepared.staged); }
        catch (const std::exception& e) { call.finish(errorResult(QString::fromUtf8(e.what()))); return; }
        if (!c_.commitSave(std::move(prepared.candidate), target, allowOverwrite)) {
            rollback.rollback();
            call.finish(errorResult(c_.status)); return;
        }
        finishProjectAction(call, action, target);
    });
}

void McpServer::exportPackage(const Call& call, QString path, bool overwrite) {
    if (path.isEmpty() || !QFileInfo(path).isAbsolute()) fail("Provide an absolute local path for .savpack export");
    if (!isProjectPackage(path)) path += ".savpack";
    if (!overwrite && somethingAt(path)) fail("Destination package already exists; pass overwrite: true to replace it");
    if (overwrite && QFileInfo::exists(path) && !QFileInfo(path).isWritable()) fail("Destination package is read-only");
    refuseMediaTarget(c_.project, path);
    const quint64 lease = acquireBusyLease(call.cancelled);
    const auto stage = std::make_shared<QTemporaryDir>(QFileInfo(path).absolutePath() + "/.simpleavshow-export-XXXXXX");
    if (!stage->isValid()) { releaseBusyLease(lease); fail("Cannot create staging directory next to target package"); }
    const QString staged = stage->filePath("staged.savpack");
    runJob(call.cancelled, lease, [project = c_.project, stage, staged, path, cancelled = call.cancelled, editCancelled = editSessionCancelled_] {
        try { writeProjectPackage(project, staged, [&] { return cancelled->load() || editCancelled->load(); }, path); return QString(); }
        catch (const std::exception& e) { return QString::fromUtf8(e.what()); }
    }, [this, call, path, overwrite, stage, staged, revision = revision_, permission = editGeneration_](const QString& error) {
        if (!error.isEmpty()) { call.finish(errorResult(error)); return; }
        if (!mayStillEdit(permission) || revision_ != revision) {
            call.finish(errorResult("Export could not complete because show state or permissions changed")); return;
        }
        try { publishFile(staged, path, overwrite); }
        catch (const std::exception& e) { call.finish(errorResult(QString::fromUtf8(e.what()))); return; }
        c_.report("Agent exported " + QFileInfo(path).fileName());
        finishProjectAction(call, "export_package", path);
    });
}

void McpServer::openProject(const Call& call, const QString& path, bool discard) {
    if (path.isEmpty() || !QFileInfo(path).isAbsolute() || !QFileInfo(path).isFile())
        fail("Provide an existing absolute .savshow or .savpack file path");
    const bool package = isProjectPackage(path);
    const bool autosave = path.endsWith(".savshow.autosave", Qt::CaseInsensitive);
    if (!package && !autosave && !path.endsWith(".savshow", Qt::CaseInsensitive))
        fail("Project path must be a .savshow, .savshow.autosave, or .savpack file");
    QString target; // Empty for a package and for the recovered copy of an untitled show.
    if (autosave) {
        if (!sameFile(path, Controller::untitledAutosavePath())) target = path.chopped(QString(".autosave").size());
    } else if (!package) target = openTarget(path);

    struct Loaded { Project project; QString error; };
    runJob(call.cancelled, acquireBusyLease(call.cancelled), [path, cancelled = call.cancelled, editCancelled = editSessionCancelled_] {
        Loaded result;
        try { result.project = readProject(path, [&] { return cancelled->load() || editCancelled->load(); }); }
        catch (const std::exception& e) { result.error = QString::fromUtf8(e.what()); }
        return result;
    }, [this, call, path, target, package, autosave, discard, revision = revision_, permission = editGeneration_](Loaded loaded) {
        if (!loaded.error.isEmpty()) { call.finish(errorResult(loaded.error)); return; }
        if (!mayStillEdit(permission) || revision_ != revision || (c_.dirty && !discard)) {
            call.finish(errorResult("Open could not complete because show state or permissions changed")); return;
        }
        if (c_.dirty) for (const auto& old : {c_.autosavePath(), c_.recoveredAutosavePath()})
            if (!old.isEmpty() && !sameFile(path, old)) QFile::remove(old);
        c_.replace(std::move(loaded.project), target, package || autosave, {}, package ? showName(path) : QString());
        if (autosave && !sameFile(path, c_.autosavePath())) c_.setRecoveredAutosavePath(path);
        emit showModified("Agent opened " + QFileInfo(path).fileName() + ".");
        finishProjectAction(call, "open_project", target);
    });
}
}
