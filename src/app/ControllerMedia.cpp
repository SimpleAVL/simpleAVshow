#include "app/Controller.h"
#include "media/AudioSources.h"
#include <QSet>
#include <algorithm>
#include <chrono>
#include <thread>

namespace sav {
void Controller::setAudioPreparation(AudioPreparation preparation) {
    sav::setAudioPreparation(preparation); QSettings().setValue("audio/sources", preparation == AudioPreparation::Prepared ? "prepared" : "stream");
}

QStringList Controller::audioSources() const {
    QStringList paths;
    const auto collect = [&](const Project& p) { for (const auto& a : p.assets) if (a.audio && a.audio->storage && !a.offline && !paths.contains(a.path)) paths << a.path; };
    collect(project);
    for (const auto* history : {&undo_, &redo_}) for (const auto& p : *history) collect(p);
    return paths;
}

bool Controller::audioDiffersFrom(AudioPreparation preparation) const {
    // Direct WAVs read their source in both modes; generated audio has no storage.
    const auto differs = [preparation](const Project& p) {
        return std::any_of(p.assets.cbegin(), p.assets.cend(), [preparation](const MediaAsset& a) {
            const auto* storage = a.audio ? a.audio->storage.get() : nullptr;
            return storage && (preparation == AudioPreparation::Prepared ? storage->decodes() : !storage->readsSource());
        });
    };
    return differs(project) || std::any_of(undo_.cbegin(), undo_.cend(), differs) || std::any_of(redo_.cbegin(), redo_.cend(), differs);
}

Controller::AudioSwap Controller::replaceAudio(const QMap<QString, std::shared_ptr<const AudioData>>& audio) {
    if (!canEdit()) return AudioSwap::Rejected;
    // Matching by path keeps a relinked asset (same id, other file) on its own source.
    const auto swap = [&](Project& p) {
        for (auto& a : p.assets) if (a.audio && a.audio->storage && audio.contains(a.path)) {
            a.audio = audio.value(a.path);
            if (!a.video && !a.image) a.duration = seconds(a.audio->length()); // The file may have changed since import; new clips use it.
        }
        bindAudio(p);
    };
    Project next = project;
    try { swap(next); validate(next); }
    catch (const std::exception& e) { report(QString::fromUtf8(e.what())); return AudioSwap::Rejected; }
    // A history snapshot the new audio would invalidate (an offset beyond a shorter replacement)
    // keeps its previous audio rather than becoming a state undo cannot arm.
    for (auto* history : {&undo_, &redo_}) for (auto& p : *history) {
        Project candidate = p;
        try { swap(candidate); validate(candidate); p = std::move(candidate); } catch (const std::exception&) {}
    }
    // Committed: a failure to re-arm leaves the transport disarmed (Play retries) and the new audio in place.
    project = std::move(next);
    const auto outcome = arm(position()) ? AudioSwap::Applied : AudioSwap::ArmFailed;
    emit changed(); return outcome;
}

bool Controller::needsRelink(const MediaAsset& a) {
    const bool readsSource = a.audio && a.audio->storage && a.audio->storage->readsSource();
    return a.offline || ((a.video || readsSource) && !a.path.isEmpty() && !detail::present(a.path));
}

std::vector<MediaAsset> Controller::mediaToRelink() const {
    std::vector<MediaAsset> missing;
    std::copy_if(project.assets.cbegin(), project.assets.cend(), std::back_inserter(missing), needsRelink);
    return missing;
}

bool Controller::relink(const std::vector<MediaAsset>& found) {
    if (!edit([&](Project& p) { for (const auto& a : found) p.assets.insert(a.id, a); })) return false;
    if (!armFailed_ && mediaToRelink().empty()) playbackProblem.clear(); // Still disarmed: keep that warning.
    return true;
}

void Controller::mediaToCheck(QStringList& offline, QStringList& needed) const {
    QSet<QString> seen, wanted; // Large shows reuse files across many clips: listed once each, in show order.
    for (const auto& clip : project.show.clips) {
        const auto* asset = clipAsset(project, clip);
        if (!asset) continue;
        if (asset->offline) { if (!seen.contains(asset->path)) { seen.insert(asset->path); offline << asset->path; } continue; }
        // Picture clips need their video; audio clips need the file only while they play from it rather than
        // from a prepared cache (a video's soundtrack on an audio track included).
        const bool visual = project.show.tracks[clip.track].visual;
        const bool needs = visual ? static_cast<bool>(asset->video) : asset->audio && asset->audio->storage && asset->audio->storage->readsSource();
        if (needs && !wanted.contains(asset->path)) { wanted.insert(asset->path); needed << asset->path; }
    }
    if (!seen.isEmpty()) needed.removeIf([&](const QString& path) { return seen.contains(path); });
}

QStringList Controller::missingMedia(bool probeFilesystem) const {
    QStringList missing, needed; mediaToCheck(missing, needed); // Each file is looked up once, however many clips use it.
    // Without probing (Show mode, where a stalled share must not block), report offline assets plus what
    // the last background check confirmed missing.
    if (!probeFilesystem) return lastMissingMedia(missing, needed);
    for (const auto& path : needed) if (!detail::present(path)) missing << path;
    return missing;
}

QString Controller::mediaWarning(const QStringList& missing) {
    return QString("%1 media file%2 missing: %3. Relink it from File, or remove its clips.").arg(missing.size()).arg(missing.size() == 1 ? " is" : "s are", missing.join(", "));
}
QString Controller::missingMediaWarning() const { return missingWarning_; }

void Controller::resetMediaState() {
    // A finished check's absences are kept for the open readers before its result is dropped.
    { const std::lock_guard lock(mediaCheck_->mutex); for (const auto& path : mediaCheck_->missing) missingSeen_.insert(path); }
    mediaCheck_ = std::make_shared<MediaCheck>(); // A check still running finishes into the old state, unread.
    if (!reportedProblem_.isEmpty() && playbackProblem == reportedProblem_) playbackProblem.clear();
    if (!reportedProblem_.isEmpty() && status == reportedProblem_) report(QString()); // Not left on screen either.
    if (!missingNow_.isEmpty()) lastComposed_ = -1; // A picture composed around missing files is not reused.
    missingNow_.clear(); missingWarning_.clear(); reportedProblem_.clear(); wasHeld_ = false; wasLive_ = false;
}
QStringList Controller::lastMissingMedia() const { QStringList offline, needed; mediaToCheck(offline, needed); return lastMissingMedia(offline, needed); }

QStringList Controller::lastMissingMedia(const QStringList& offline, const QStringList& needed, bool* claimCheck) const {
    QSet<QString> found;
    {
        const std::lock_guard lock(mediaCheck_->mutex);
        found = QSet<QString>(mediaCheck_->missing.cbegin(), mediaCheck_->missing.cend());
        if (claimCheck && (*claimCheck = !mediaCheck_->running)) mediaCheck_->running = true;
    }
    // A check from before an edit or relink can name files the show no longer uses.
    QStringList missing = offline;
    for (const auto& path : needed) if (found.contains(path)) missing << path;
    return missing;
}

QStringList Controller::lastMissingMediaAndCheck(const QStringList& offline, const QStringList& needed) {
    bool start = false;
    const auto missing = lastMissingMedia(offline, needed, &start);
    if (start) startMediaCheck(mediaCheck_, needed, false);
    return missing;
}

void Controller::checkMediaDuringShow() {
    // During a live show, media is checked in the background; a hold says when a later cue's file goes missing.
    const State state = transport.state();
    if (busy || !showLive(state)) return;
    wasLive_ = true; // This check's results belong to a live show.
    QStringList offline, needed; mediaToCheck(offline, needed);
    // The finished check is read and the next one reserved under one lock, so no result goes unseen.
    const auto missing = lastMissingMediaAndCheck(offline, needed);
    // Each file found again reopens its pictures (a reader that failed while it was gone stays
    // failed), whatever else is still missing.
    const QSet<QString> still(missing.cbegin(), missing.cend());
    QSet<QString> back; for (const auto& path : missingNow_) if (!still.contains(path)) back.insert(path);
    if (!back.isEmpty()) {
        for (const auto& clip : project.show.clips)
            if (const auto* asset = clipAsset(project, clip); asset && back.contains(asset->path)) retireVideo(clip.id);
        for (const auto& path : back) missingSeen_.remove(path); // Its readers are new now.
        lastComposed_ = -1;
    }
    const bool changed = missing != missingNow_, held = state == State::Held;
    missingNow_ = missing; missingWarning_ = missing.isEmpty() ? QString() : mediaWarning(missing);
    for (const auto& path : missing) missingSeen_.insert(path);
    // The warning replaces only itself (or nothing), never another problem; the hold banner shows it
    // on its own line regardless.
    const bool ours = !reportedProblem_.isEmpty() && playbackProblem == reportedProblem_;
    if (missing.isEmpty()) {
        if (ours) {
            playbackProblem.clear(); report("Missing media is back online.");
            promoteVideoWarning(); // A picture still frozen for another reason keeps its warning.
            if (!playbackProblem.isEmpty()) report(playbackProblem);
        }
        reportedProblem_.clear();
    } else if ((ours && changed) || (held && (!wasHeld_ || changed) && (ours || playbackProblem.isEmpty()))) {
        report(missingWarning_); playbackProblem = reportedProblem_ = status; // Each hold says it again.
    }
    wasHeld_ = held;
}

void Controller::checkMediaInBackground(bool wait) {
    QStringList offline, needed; mediaToCheck(offline, needed);
    const auto check = mediaCheck_;
    for (;;) {
        { const std::lock_guard lock(check->mutex); if (!check->running) { check->running = true; break; } }
        if (!wait) return;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    startMediaCheck(check, needed, wait);
}

void Controller::startMediaCheck(const std::shared_ptr<MediaCheck>& check, const QStringList& needed, bool wait) {
    // Lookups can stall on a share, so they run on a thread of their own, never the show's controls.
    auto run = [check, needed] {
        QStringList missing; QSet<QString> before;
        { const std::lock_guard lock(check->mutex); before = QSet<QString>(check->missing.cbegin(), check->missing.cend()); }
        // A lookup that cannot tell (a share dropping out) keeps what the last one found.
        try {
            for (const auto& path : needed) {
                const auto here = detail::presentIfKnown(path);
                if (here ? !*here : before.contains(path)) missing << path;
            }
        } catch (...) { missing = QStringList(before.cbegin(), before.cend()); }
        const std::lock_guard lock(check->mutex); check->missing = missing; check->running = false;
    };
    if (!wait) try { std::thread(run).detach(); return; } catch (...) { const std::lock_guard lock(check->mutex); check->running = false; return; }
    run();
}
}
