#include "app/Controller.h"
#include "app/Settings.h"
#include "media/AudioSources.h"
#include <QDir>
#include <QFileInfo>
#include <QStandardPaths>
#include <algorithm>
#include <utility>
#include <optional>
#include <stdexcept>

namespace sav {
Controller::Controller(QObject* parent) : QObject(parent), project(newProject()), device(transport) {
    connect(&http_, &HttpOutput::message, this, &Controller::report);
    connect(&osc_, &OscOutput::message, this, &Controller::report);
    midiName_ = settings::midiPort();
    transport.setLateAudio(QSettings().value("audio/late").toString() == "gap" ? LateAudio::Gap : LateAudio::Freeze);
    sav::setAudioPreparation(QSettings().value("audio/sources").toString() == "prepared" ? AudioPreparation::Prepared : AudioPreparation::Stream);
    arm(0);
    timer_.setInterval(16);
    connect(&timer_, &QTimer::timeout, this, [this] {
        device.preview.collect();
        watchShowEnd();
        watchAudioDevice();
        reportPlaybackFaults();
        if (midiWatch_.hasExpired(1000)) {
            midiWatch_.restart(); watchMidi(); closeIdleStreams(); retryPackageRemovals();
            checkMediaDuringShow();
        }
        emit tick();
    }); timer_.start(); midiWatch_.start(); stall_.start();
    autosave_.setInterval(60000);
    connect(&autosave_, &QTimer::timeout, this, &Controller::autosave);
    autosave_.start();
}

Controller::~Controller() {
    timer_.stop(); osc_.stop(); http_.stop(); stopMidiThread(); device.close();
}
void Controller::report(QString text) { status = text; emit message(text); }

void Controller::watchShowEnd() {
    if (transport.state() != State::Held) wasHeld_ = false; // Each hold, however short the gap, is a new one.
    // Leaving a live show (a seek, the end, Stop All) drops what its checks found: a stale list would
    // keep fresh readers of restored files from holding the picture while they open.
    if (const bool live = showLive(transport.state()); std::exchange(wasLive_, live) && !live) resetMediaState();
}

void Controller::reportPlaybackFaults() {
    if (transport.eventOverflow() && transport.state() != State::Stopped) {
        stopAll(); report("MIDI event queue overflow. Playback is stopped; inspect the project.");
    }
    if (transport.takeHttpOverflow()) report("HTTP queue full. Some HTTP cues were skipped.");
    if (transport.takeOscOverflow()) report("OSC queue full. Some OSC cues were skipped.");
    if (transport.audioReadFailed() && transport.state() != State::Stopped) {
        stopAll(); report("Audio source changed or could not be read. Playback is stopped; restore missing media and press Play to retry, or reopen the project to rebuild changed caches."); playbackProblem = status;
    }
}

quint64 Controller::acquireBusy() {
    if (busy) return 0;
    emit returnToProgram();
    busy = true;
    busyLease_ = nextBusyLease_++;
    return busyLease_;
}

void Controller::releaseBusy(quint64 lease) {
    if (lease != 0 && lease == busyLease_) {
        busyLease_ = 0;
        busy = false;
    }
}

bool Controller::showLive(State state) const {
    return state == State::Playing || state == State::Held || transport.asyncVoices() || (state == State::Paused && pausedLive_);
}
void Controller::forgetCommands() { commandsPosted_ = 0; operatorStopSeq_ = 0; pendingCommands_.clear(); }

bool Controller::postTransportCommand(Action action, CommandSource source, Frame position) {
    const Command cmd{action, position, source, transport.epochFor(source)};
    if (!transport.command(cmd)) { report("Transport command queue is full"); return false; }
    const std::uint64_t applied = transport.commandsApplied();
    while (!pendingCommands_.empty() && pendingCommands_.front().seq <= applied)
        pendingCommands_.pop_front();
    ++commandsPosted_;
    pendingCommands_.push_back({commandsPosted_, cmd});
    return true;
}

std::pair<State, Frame> Controller::predictTransport(bool* hasPendingPlay) const {
    if (hasPendingPlay) *hasPendingPlay = false;
    // Disarmed after a failed arm: nothing plays, and Play arms again where the operator last sought.
    if (armFailed_) return {State::Stopped, pendingPosition_};
    const std::uint64_t applied = transport.commandsApplied();
    State state = transport.state();
    Frame pos = transport.position();
    if (transport.stopAllPending()) {
        for (const auto& entry : pendingCommands_) {
            if (entry.seq <= applied) continue;
            if (entry.command.action == Action::Seek &&
                transport.isSourceValid(entry.command.source, entry.command.sourceEpoch)) {
                // Only seeks run before the stop, under the state they find: a playing seek stops at the end.
                pos = std::clamp(entry.command.position, Frame{0}, state == State::Playing ? project.show.duration : maxFrame);
                if (state != State::Playing) state = State::Paused;
            }
        }
        return {State::Stopped, pos};
    }
    for (const auto& entry : pendingCommands_) {
        if (entry.seq <= applied) continue;
        const auto& cmd = entry.command;
        if (!transport.isSourceValid(cmd.source, cmd.sourceEpoch)) continue;
        switch (cmd.action) {
        case Action::Play:
            if (pos < project.show.duration || state == State::Held) {
                state = State::Playing;
                if (hasPendingPlay) *hasPendingPlay = true;
            }
            break;
        case Action::Pause:
            if (state == State::Playing) state = State::Paused;
            break;
        case Action::Seek:
            // Mirrors the transport: a stopped playhead may park past the end; a playing one stops at it.
            pos = std::clamp(cmd.position, Frame{0}, state == State::Playing ? project.show.duration : maxFrame);
            if (state != State::Playing) state = State::Paused;
            break;
        case Action::StopAll:
            state = State::Stopped;
            if (hasPendingPlay) *hasPendingPlay = false;
            break;
        }
    }
    return {state, pos};
}

State Controller::effectiveState() const {
    return predictTransport().first;
}

Frame Controller::effectivePosition() const {
    return predictTransport().second;
}

bool Controller::playInFlight() const {
    bool pendingPlay = false;
    predictTransport(&pendingPlay);
    return pendingPlay;
}

bool Controller::canEdit(bool reportFailure) {
    // Acquire commandsApplied() first so publishedState_ and publishedVoices_ reflect every applied command.
    const bool playPending = playInFlight();
    const bool allowed = !showMode && !busy && !playPending && !transport.stopAllPending() &&
        transport.state() != State::Playing && transport.state() != State::Held &&
        transport.asyncVoices() == 0;
    if (!allowed && reportFailure) report(showMode ? "Leave show mode to edit" : "Use Stop All before editing; async audio or video may still be playing");
    return allowed;
}

bool Controller::edit(const std::function<void(Project&)>& mutation) {
    if (!canEdit()) return false;
    try {
        Project next = project; mutation(next); bindAudio(next);
        // Edits never fail for running past the end: the show grows to hold them. A non-positive duration is still an error.
        if (next.show.duration <= 0) throw std::runtime_error("Project duration must be positive");
        fitDuration(next); validate(next);
        // The previous state moves into history rather than being copied again.
        undo_.push_back(std::move(project)); if (undo_.size() > 32) undo_.pop_front(); redo_.clear();
        project = std::move(next); dirty = true; ++projectRevision_; ++historyEpoch_; arm(); emit changed(); return true;
    } catch (const std::exception& e) { report(QString::fromUtf8(e.what())); return false; }
}

void Controller::replace(Project next, QString projectPath, bool markDirty, QString readyMessage, QString unsavedName) {
    validate(next);
    // Drop the previous show's audition before arming can resume the shared stream.
    emit returnToProgram();
    // Readers hold extracted package files open; Windows cannot remove them while open. The previous
    // project and its history (which may own an extraction) outlive re-arming, which releases the
    // transport's streamed decoders, and are destroyed at the end of this function.
    forgetVideos(); missingSeen_.clear();
    auto retired = std::move(project); auto retiredUndo = std::move(undo_), retiredRedo = std::move(redo_);
    project = std::move(next); path = std::move(projectPath); unsavedName_ = std::move(unsavedName); dirty = markDirty; playbackProblem.clear();
    recoveredAutosavePath_.clear();
    undo_.clear(); redo_.clear(); ++projectRevision_; ++historyEpoch_; ++showEpoch_;
    if (arm(0)) {
        QStringList outputs;
        if (project.show.httpCueCount()) outputs << "HTTP";
        if (project.show.oscCueCount()) outputs << "OSC";
        if (!outputs.isEmpty()) readyMessage.prepend("Review " + outputs.join(" and ") + " destinations in Cues before pressing Play. ");
        report(readyMessage.isEmpty() ? "Project ready. Space plays or pauses; Stop All stops async audio and video." : readyMessage.trimmed());
    }
    emit changed();
}

QString Controller::showName() const {
    if (!path.isEmpty()) return sav::showName(path);
    return unsavedName_.isEmpty() ? QString("Untitled show") : unsavedName_;
}
void Controller::undo() { stepHistory(undo_, redo_); }
void Controller::redo() { stepHistory(redo_, undo_); }

void Controller::stepHistory(std::deque<Project>& from, std::deque<Project>& to) {
    if (!canEdit() || from.empty()) return;
    to.push_back(std::move(project)); project = std::move(from.back()); from.pop_back(); dirty = true; ++projectRevision_; ++historyEpoch_;
    arm(); emit changed();
}

bool Controller::arm(std::optional<Frame> position) {
    pausedLive_ = false; resetMediaState(); // Arming starts over from position, with the show as it is now.
    // Where Play arms again if this fails before armOrThrow resolves the exact target.
    pendingPosition_ = std::clamp(position ? *position : effectivePosition(), Frame{0}, maxFrame);
    // Callers have already committed their change; a failure (out of memory, no worker thread) must not
    // escape into Qt or leave the previous snapshot playing. The stream closes (so the device watchdog
    // keeps quiet), the transport disarms, and Play or the next edit arms again at the kept position.
    try {
        armOrThrow(position); armFailed_ = false;
        if (!armProblem_.isEmpty() && playbackProblem == armProblem_) playbackProblem.clear(); // Recovered.
        armProblem_.clear(); return true;
    } catch (const std::exception& e) {
        // The previous snapshot goes too, so nothing (a MIDI consumer started from Outputs) acts on it.
        osc_.stop(); http_.stop(); stopMidiThread(); device.close(); configured_ = false; transport.disarm(); armed_.reset();
        forgetCommands();
        armFailed_ = true;
        report("Playback could not be prepared: " + QString::fromUtf8(e.what()) + ". Press Play to try again.");
        playbackProblem = armProblem_ = status; return false;
    }
}

void Controller::armOrThrow(std::optional<Frame> position) {
    osc_.stop();
    http_.stop();
    stopMidiThread();
    // The callback must be stopped before configure; a healthy stream only pauses.
    const bool keep = configured_ && device.running();
    if (keep) device.pause(); else device.close();
    // Resolve the target position AFTER pausing the audio callback so any queued valid Seek
    // (whether already applied by a racing callback or still pending in pendingCommands_) is preserved.
    // A playhead parked past the end stays there, so items placed at it land where the operator clicked.
    const Frame targetPosition = position ? *position : effectivePosition();
    pendingPosition_ = std::clamp(targetPosition, Frame{0}, maxFrame);
    // A video warning about readers being replaced goes with them.
    for (const auto& [clip, problem] : videoProblems_) {
        if (playbackProblem == problem) playbackProblem.clear();
        if (status == problem) report(QString());
    }
    // missingSeen_ stays: a confirmed absence still needs a confirmed return, even after re-arming.
    forgetVideos(); lateFrames = 0;
    auto armed = std::make_shared<Show>(project.show);
    for (auto& clip : armed->clips) {
        if (!armed->tracks[clip.track].visual) continue;
        const auto* asset = clipAsset(project, clip);
        if (asset && asset->video && !asset->offline) clip.videoLength = frames(asset->duration);
    }
    armed_ = std::move(armed); transport.configure(armed_, targetPosition);
    forgetCommands();
    if (keep && device.resume()) stall_.restart();
    else if (configured_) {
        // Reopening detaches the preview player. Cancel pending preparation too,
        // so an old audition cannot start on the replacement stream.
        emit returnToProgram();
        QString error;
        bool reopened = false;
        if (!audioName.isEmpty()) {
            QString resolvedName;
            reopened = device.openByName(api_, audioName, audioName, channels_, buffer_, resolvedName, error, &deviceId_);
            if (reopened) audioName = resolvedName;
        } else {
            reopened = device.open(api_, deviceId_, channels_, buffer_, error);
        }
        if (!reopened) { configured_ = false; report("Audio output unavailable: " + error); }
        stall_.restart();
    }
    http_.arm(armed_);
    osc_.arm(*armed_, console_);
    startMidiThread();
}

bool Controller::play(CommandSource source) {
    if (busy) return false;
    emit returnToProgram();
    emit aboutToPlay();
    // Hold agent Play/Continue until the audio thread acknowledges any pending Operator Stop All
    // so an agent cannot restart playback in the same callback as an Operator Stop All.
    if (source != CommandSource::Operator &&
        (transport.stopAllPending() || operatorStopSeq_ > transport.commandsApplied())) {
        report("Operator Stop All is in progress; wait for playback to stop before starting.");
        return false;
    }
    // The transport refuses Play at or past the end (the playhead may park there while editing); say so.
    if (const auto [predicted, at] = predictTransport(); predicted != State::Playing && predicted != State::Held && at >= project.show.duration) {
        report("The playhead is at or past the end of the show. Move it earlier to play."); return false;
    }
    http_.cancelTests();
    cancelPendingTestMidi();
    const State state = transport.state();
    const bool starting = state != State::Playing;
    const bool recovering = starting && !playbackProblem.isEmpty();
    QString warning; // A problem this resume continues past; reconnecting a device must not clear it.
    if (starting) {
        // A failed arm left nothing armed; preparing again (at any position sought since) comes first.
        if ((armFailed_ || !transport.armed()) && !arm(armFailed_ ? std::optional<Frame>(pendingPosition_) : std::nullopt)) return false;
        playbackProblem.clear();
        // Re-arming retries sources that were briefly unavailable; changed sources still need reopening.
        if (transport.audioReadFailed() && state != State::Held && !transport.asyncVoices() && !arm()) return false;
        if (transport.audioReadFailed()) { report("Audio source is unreadable. Restore missing media and press Play to retry, or reopen the project to rebuild changed or damaged caches."); playbackProblem = status; return false; }
        // Resuming a live show never blocks on picture or MIDI; it warns and continues.
        const bool resuming = state == State::Held || transport.asyncVoices() || (state == State::Paused && device.running());
        // Test MIDI is permitted while Paused (without async voices), so block playback start/resume
        // from any non-Held, non-async state until an in-flight test transfer finishes on the MIDI worker.
        const bool liveResume = state == State::Held || transport.asyncVoices();
        if (!liveResume && needsMidi() && testMidiInFlight_.load(std::memory_order_acquire)) {
            report("Wait for the in-flight MIDI test message to finish before starting playback.");
            playbackProblem = status;
            return false;
        }
        // Continuing a live show does not look for missing files itself: a stalled share would hold up the
        // cue. It warns with what the background check last found. Paused after Stop All or a seek is a
        // fresh start and checks.
        const bool live = showLive(state);
        // A fresh start first takes in what the last background check confirmed missing.
        if (!live) { const std::lock_guard lock(mediaCheck_->mutex); for (const auto& path : mediaCheck_->missing) missingSeen_.insert(path); }
        auto missing = live ? lastMissingMedia() : missingMedia();
        if (!live && !missingSeen_.isEmpty()) {
            // A file confirmed missing earlier counts as back only when a lookup confirms it; an inconclusive
            // one (a share still dropping out) keeps it missing.
            QStringList offline, needed; mediaToCheck(offline, needed);
            for (const auto& path : needed)
                if (missingSeen_.contains(path) && !missing.contains(path) && detail::presentIfKnown(path) != std::optional<bool>(true)) missing << path;
        }
        // A fresh start's own check is the latest: background checks continue from it.
        if (!live) {
            resetMediaState(); { const std::lock_guard lock(mediaCheck_->mutex); mediaCheck_->missing = missing; }
            for (const auto& path : missing) missingSeen_.insert(path); // Kept even if this start stops.
            // Pictures that failed while a file was gone open again now that it is back.
            if (missing.isEmpty()) {
                // Also readers of files seen missing since they opened (Stop All forgets the check, not this):
                // one may still be blocked on the old file without reporting an error.
                std::vector<std::string> failed(videoErrors_.begin(), videoErrors_.end());
                for (const auto& [clip, reader] : videos_) {
                    if (videoErrors_.contains(clip)) continue;
                    const auto* found = project.show.clip(clip); const auto* asset = found ? clipAsset(project, *found) : nullptr;
                    if (!reader->error().isEmpty() || (asset && missingSeen_.contains(asset->path))) failed.push_back(clip);
                }
                missingSeen_.clear();
                for (const auto& clip : failed) retireVideo(clip);
                lastComposed_ = -1;
            }
        }
        if (!missing.isEmpty()) {
            report(mediaWarning(missing));
            // Tracked as the missing-media warning, so an edit, relink or stop that resolves it clears it.
            playbackProblem = reportedProblem_ = warning = status;
            if (!live) return false; // Only a live show continues past missing media (it warned above).
        }
        if (needsMidi() && !prepareMidi()) { playbackProblem = midiProblem_ = status; if (!resuming) return false; if (warning.isEmpty()) warning = status; }
        if (!prepareAudio()) { playbackProblem = status; return false; }
        if (!routesValid()) { report("A track needs more output channels. Open Outputs to increase channels, or change the track's routing."); playbackProblem = status; return false; }
    }
    // Always enqueue Action::Play so a Play queued immediately after a Pause is honored in arrival order.
    if (!postTransportCommand(Action::Play, source)) return false;
    if (source == CommandSource::Operator) operatorStopSeq_ = 0;
    pausedLive_ = false;
    if (starting && warning.isEmpty()) {
        // A video that still cannot play keeps its warning: Play resolves what it checked, not that.
        promoteVideoWarning();
        if (!playbackProblem.isEmpty()) warning = playbackProblem;
    }
    if (!warning.isEmpty()) { report(warning); playbackProblem = warning; }
    else if (recovering) report("Playback resumed."); // Replaces the resolved problem in the status bar.
    return true;
}

bool Controller::pause(CommandSource source) {
    if (busy) return false;
    const bool wasPlaying = effectiveState() == State::Playing;
    // Always enqueue Action::Pause (never Play) so a Pause queued behind Play runs in order and
    // a Playing → Held transition can never accidentally resume a hold.
    if (!postTransportCommand(Action::Pause, source)) return false;
    if (wasPlaying) pausedLive_ = true; // Paused during playback: Play continues the live show.
    if (!device.streamActive()) transport.render(nullptr, 0, 0);
    return true;
}

bool Controller::toggle() {
    if (busy) return false;
    return effectiveState() == State::Playing ? pause() : play();
}

bool Controller::seek(Frame time, CommandSource source) {
    if (busy || showMode) { report(showMode ? "Leave show mode to jump on the timeline" : "Media is loading"); return false; }
    emit returnToProgram();
    // Disarmed after a failed arm: the transport cannot take the seek, so it is where Play arms again.
    if (armFailed_) { pendingPosition_ = std::clamp(time, Frame{0}, maxFrame); lastComposed_ = -1; pausedLive_ = false; return true; }
    if (!postTransportCommand(Action::Seek, source, time)) return false;
    if (!device.streamActive()) transport.render(nullptr, 0, 0);
    lastComposed_ = -1; pausedLive_ = false;
    return true;
}

bool Controller::stopAll(CommandSource source) {
    emit returnToProgram();
    // Nothing is armed after a failed arm, so nothing plays; the transport could not take the command.
    if (armFailed_) { http_.cancelTests(); cancelPendingTestMidi(); return true; }
    pausedLive_ = false; resetMediaState();
    // The operator's Stop All also drops agent commands still queued (an agent's Play must not undo it);
    // agents' later commands carry the new epoch and work as usual.
    if (source == CommandSource::Operator) transport.invalidateAllAgentCommands();
    // Post Stop All to the transport FIRST so operator Stop All is never delayed by MIDI work.
    if (!postTransportCommand(Action::StopAll, source)) {
        if (source != CommandSource::Operator) return false;
        // Emergency operator Stop All must never be rejected by a full bounded command queue.
        transport.requestStopAll();
    } else if (source == CommandSource::Operator) {
        operatorStopSeq_ = commandsPosted_;
    }
    if (!device.streamActive()) transport.render(nullptr, 0, 0);
    http_.cancelTests();
    cancelPendingTestMidi();
    return true;
}

const Marker* Controller::nextCue() const {
    const Frame now = position(); const bool held = transport.state() == State::Held; const Marker* upcoming = nullptr;
    for (const auto& m : project.show.markers)
        if ((m.time > now || (m.time == now && !held)) && (!upcoming || m.time < upcoming->time)) upcoming = &m;
    return upcoming;
}

const Marker* Controller::adjacentCue(bool forward) const {
    const Frame now = position(); const Marker* target = nullptr;
    for (const auto& m : project.show.markers)
        if (forward ? m.time > now && (!target || m.time < target->time) : m.time < now && (!target || m.time > target->time)) target = &m;
    return target;
}

void Controller::setShowMode(bool enabled) {
    if (enabled) emit returnToProgram();
    showMode = enabled;
    showModeAtomic_.store(enabled, std::memory_order_release);
    if (enabled) {
        transport.invalidateAllAgentCommands();
        http_.cancelTests();
        cancelPendingTestMidi();
    }
    emit changed();
}

void Controller::autosave() {
    // Extracted package media is temporary, and generated media has no file to reference yet.
    if (!dirty || busy || project.packageDirectory) return;
    const bool untitled = path.isEmpty();
    if (untitled && std::any_of(project.assets.cbegin(), project.assets.cend(), [](const MediaAsset& a) { return a.path.isEmpty(); })) return;
    try {
        if (untitled) QDir().mkpath(QFileInfo(autosavePath()).absolutePath());
        writeProject(project, autosavePath());
    } catch (const std::exception& e) { report("Autosave failed: " + QString::fromUtf8(e.what())); }
}

QString Controller::untitledAutosavePath() {
    return QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + "/Untitled.savshow.autosave";
}
QString Controller::autosavePath() const { return path.isEmpty() ? untitledAutosavePath() : path + ".autosave"; }

void Controller::discardAutosave() {
    QFile::remove(autosavePath());
    removeRecoveredAutosave();
}

void Controller::removeRecoveredAutosave() {
    if (!recoveredAutosavePath_.isEmpty()) {
        QFile::remove(recoveredAutosavePath_);
        recoveredAutosavePath_.clear();
    }
}

QString Controller::mediaDirectory(const QString& target) {
    return QFileInfo(target).absolutePath() + "/" + QFileInfo(target).completeBaseName() + ".media";
}

bool Controller::savingCopiesMedia() const {
    return project.packageDirectory || std::any_of(project.assets.cbegin(), project.assets.cend(), [](const MediaAsset& a) { return a.path.isEmpty(); });
}

bool Controller::save(QString target, bool allowOverwrite) {
    if (!canEdit()) return false;
    try { Project candidate = project; materializeProjectMedia(candidate, mediaDirectory(target)); return commitSave(std::move(candidate), target, allowOverwrite); }
    catch (const std::exception& e) { report("Save failed: " + QString::fromUtf8(e.what())); return false; }
}

bool Controller::commitSave(Project candidate, QString target, bool allowOverwrite) {
    try {
        const auto sourceDirectory = project.packageDirectory;
        const auto preSaveAssets = project.assets;
        const QString previous = path;
        const bool sameTarget = sameFile(target, previous);
        if (!allowOverwrite && !sameTarget) {
            const QString targetAutosave = target + ".autosave";
            if (QFileInfo::exists(targetAutosave) || QFileInfo(targetAutosave).isSymLink())
                throw std::runtime_error("Destination recovery file (.autosave) already exists; pass overwrite: true to replace it");
        }
        writeProject(candidate, target, allowOverwrite);
        // The media this Save moved (extracted package files, generated audio), by asset and previous path.
        QMap<QString, QString> moved;
        for (const auto& a : candidate.assets)
            if (const auto before = project.assets.constFind(a.id); before != project.assets.cend() && before->path != a.path) moved.insert(a.id, before->path);
        project.assets = std::move(candidate.assets); bindAudio(project); project.packageDirectory.reset(); path = target; dirty = false; ++projectRevision_;
        // Undo must not restore temporary package paths or unsaved generated media. Only those follow the
        // saved copy, and only where a snapshot still holds the pre-save asset (same path and offline
        // state): other snapshots keep their own media, such as an asset before a relink, or audio a
        // preparation reload left valid for that snapshot alone. Each snapshot is checked against its
        // OWN packageDirectory so a second save never deletes an extraction an Undo state still uses.
        for (auto* history : {&undo_, &redo_}) for (auto& snapshot : *history) {
            Project candidate = snapshot; bool extracted = false;
            for (auto it = candidate.assets.begin(); it != candidate.assets.end(); ++it) {
                const auto before = preSaveAssets.constFind(it.key());
                if (const auto from = moved.constFind(it.key()); from != moved.cend() && *from == it->path &&
                    before != preSaveAssets.cend() && it->offline == before->offline) {
                    const auto& saved = project.assets[it.key()]; it->path = saved.path; it->audio = saved.audio;
                }
                // Each snapshot keeps its own extraction alive while any of its media still lives there.
                else extracted |= candidate.packageDirectory && it->path.startsWith(candidate.packageDirectory->path() + "/");
            }
            if (!extracted) candidate.packageDirectory.reset();
            bindAudio(candidate);
            // A snapshot the saved media would invalidate (audio reloaded shorter since) keeps its own media
            // and extraction instead of becoming a state undo cannot arm.
            try { validate(candidate); snapshot = std::move(candidate); } catch (const std::exception&) {}
        }
        if (sourceDirectory) arm();
        // The edits now live in target; a sidecar left next to the previous file would offer them again.
        // Only remove target's sidecar when overwriting or saving back to the same project path.
        if (allowOverwrite || sameTarget) QFile::remove(target + ".autosave");
        if (!previous.isEmpty()) QFile::remove(previous + ".autosave");
        removeRecoveredAutosave();
        QFile::remove(untitledAutosavePath());
        report("Saved " + QFileInfo(target).fileName()); emit changed();
        return true;
    } catch (const std::exception& e) { report("Save failed: " + QString::fromUtf8(e.what())); return false; }
}
}
