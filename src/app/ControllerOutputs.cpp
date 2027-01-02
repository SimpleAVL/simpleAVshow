#include "app/Controller.h"
#include "app/Settings.h"
#include <QMetaObject>
#include <algorithm>
#include <chrono>
#include <thread>

namespace sav {
namespace {
// The highest output any audible track plays on, at least one.
unsigned requiredOutputs(const Show& show) {
    unsigned required = 1;
    for (const auto& track : show.tracks) if (!track.visual && !track.muted)
        required = std::max(required, static_cast<unsigned>(std::max(track.left, track.right) + 1));
    return required;
}
QString tooFewOutputs(const DeviceDescription& device, unsigned required) {
    return QString("%1 has %2 outputs, but a track is routed to output %3. Choose a larger interface in Outputs or change track routing.")
        .arg(device.name).arg(device.channels).arg(required);
}
}

bool Controller::routesValid() const {
    for (const auto& track : project.show.tracks) {
        if (track.visual || track.muted) continue;
        if (track.left >= static_cast<int>(device.channels()) || track.right >= static_cast<int>(device.channels())) return false;
    }
    return true;
}

bool Controller::configureAudio(RtAudio::Api api, unsigned id, QString name, unsigned channels, unsigned buffer) {
    if (!canEdit()) return false;
    emit returnToProgram();
    return openAudio(api, id, std::move(name), channels, buffer);
}

bool Controller::configureAudioByName(RtAudio::Api api, const QString& wantedName, unsigned channels, unsigned buffer) {
    if (!canEdit()) return false;
    emit returnToProgram();
    const bool hadStream = configured_ && device.running();
    const RtAudio::Api prevApi = api_;
    const QString prevName = audioName;
    const unsigned prevChannels = channels_, prevBuffer = buffer_;
    QString resolvedName, error;
    unsigned resolvedId = deviceId_;
    if (device.openByName(api, wantedName, settings::audio().device, channels, buffer, resolvedName, error, &resolvedId)) {
        api_ = api; deviceId_ = resolvedId; channels_ = channels; buffer_ = buffer; audioName = resolvedName; configured_ = true;
        stall_.restart(); audioConnected();
        return true;
    }
    configured_ = false;
    if (hadStream && !prevName.isEmpty()) {
        QString restoredName, restoreErr;
        unsigned restoredId = deviceId_;
        if (device.openByName(prevApi, prevName, prevName, prevChannels, prevBuffer, restoredName, restoreErr, &restoredId)) {
            deviceId_ = restoredId;
            configured_ = true; stall_.restart();
            report("Audio output unavailable: " + error + " (kept previous connection: " + restoredName + ")");
        } else {
            report("Audio output unavailable: " + error + " (previous audio connection “" + prevName + "” was closed and could not be restored: " + restoreErr + ")");
        }
    } else {
        report("Audio output unavailable: " + error);
    }
    return false;
}

bool Controller::openAudio(RtAudio::Api api, unsigned id, QString name, unsigned channels, unsigned buffer) {
    api_ = api; deviceId_ = id; channels_ = channels; buffer_ = buffer; audioName = name;
    QString error;
    configured_ = device.open(api, id, channels, buffer, error); stall_.restart();
    if (configured_) audioConnected();
    else report("Audio output unavailable: " + error);
    return configured_;
}

void Controller::audioConnected() {
    playbackProblem.clear();
    settings::setAudio({api_, audioName, channels_, buffer_});
    report(QString("%1 · %2 channels · 48 kHz · %3 samples").arg(audioName).arg(channels_).arg(device.bufferFrames()));
}

void Controller::setLateAudio(LateAudio policy) {
    transport.setLateAudio(policy); QSettings().setValue("audio/late", policy == LateAudio::Gap ? "gap" : "freeze");
}

bool Controller::prepareAudio(bool forPreview) {
    if (device.running()) return true;
    if (busy || transport.state() == State::Playing || transport.state() == State::Held || transport.asyncVoices()) {
        report("Use Stop All before reconnecting audio in Outputs."); return false;
    }
    const auto saved = settings::audio(); const QString& remembered = saved.device; const auto api = saved.lookupApi();
    try {
        const auto selected = playbackDevice(device.devices(api), remembered);
        if (!selected) {
            report(remembered.isEmpty() ? "No audio output found. Plug in speakers or an interface, then press Play again." :
                "Audio output “" + remembered + "” is missing. Plug it in, or choose another device in Outputs."); return false;
        }
        unsigned required = requiredOutputs(project.show);
        // A multichannel show can still be edited on a laptop. An audition needs
        // only its own channels; Play still checks every show route before starting.
        if (forPreview && required > selected->channels) required = 1;
        if (required > selected->channels) { report(tooFewOutputs(*selected, required)); return false; }
        const unsigned channels = std::min(selected->channels, std::max(required, saved.channels));
        return openAudio(api, selected->id, selected->name, channels, saved.buffer);
    } catch (const std::exception& error) { report("Cannot prepare audio. Open Outputs to choose a device. " + QString::fromUtf8(error.what())); return false; }
}

void Controller::watchAudioDevice() {
    // A stream that stops calling back without reporting an error has stalled just the same.
    if (device.callbacks() != heartbeat_ || !device.running()) { heartbeat_ = device.callbacks(); stall_.restart(); }
    const bool stalled = configured_ && device.running() && stall_.hasExpired(750);
    if (configured_ && (!device.running() || stalled)) {
        const QString reason = stalled ? QString("stopped responding") : device.lastError().isEmpty() ? QString("stopped") : "failed: " + device.lastError();
        configured_ = false; device.close();
        // Once the device is closed, force-stop directly so even a full command queue cannot leave Playing behind.
        transport.forceStopAll();
        forgetCommands(); pausedLive_ = false; resetMediaState();
        report("Audio output " + reason + ". Press Play to reconnect, or choose another device in Outputs.");
        playbackProblem = status;
    }
}

void Controller::startMidiThread() {
    if (!armed_) return; // Nothing armed: no cues to send.
    const auto snapshot = armed_;
    midi.clearAbortSend();
    midiStop_.store(false);
    // std::jthread is unavailable in the libc++ shipped with older macOS SDKs.
    midiThread_ = std::thread([this, snapshot] {
        while (!midiStop_.load()) {
            CueEvent event;
            while (!midiStop_.load(std::memory_order_acquire) && transport.takeMidi(event)) {
                if (event.epoch != transport.epoch() || event.marker < 0 || static_cast<std::size_t>(event.marker) >= snapshot->markers.size()) continue;
                const auto& marker = snapshot->markers[event.marker]; QString error;
                auto allowCueSubmit = [&]() -> bool {
                    return !midiStop_.load(std::memory_order_acquire) && event.epoch == transport.epoch();
                };
                if (!midi.send(marker.message, error, allowCueSubmit) && !midiStop_.load(std::memory_order_acquire)) {
                    QMetaObject::invokeMethod(this, [this, error] { report(error); }, Qt::QueuedConnection);
                }
            }
            for (;;) {
                if (midiStop_.load()) break;
                PendingTestMidi item;
                std::shared_ptr<std::atomic<bool>> preSubmitCancel;
                // Nothing since the operator's click may have stopped, locked, replaced or started the show.
                const auto stillAllowed = [&] {
                    return !midiStop_.load(std::memory_order_acquire) &&
                        !showModeAtomic_.load(std::memory_order_acquire) &&
                        !(item.ownerCancelled && item.ownerCancelled->load(std::memory_order_acquire)) &&
                        item.epoch == transport.epoch() &&
                        item.gen == testMidiGen_.load(std::memory_order_acquire) &&
                        transport.state() != State::Playing && transport.state() != State::Held;
                };
                bool authorized = false;
                {
                    std::lock_guard lock(testMidiMutex_);
                    if (testMidiQueue_.empty()) break;
                    item = std::move(testMidiQueue_.front());
                    testMidiQueue_.pop_front();
                    authorized = stillAllowed();
                    if (authorized) {
                        preSubmitCancel = std::make_shared<std::atomic<bool>>(false);
                        inFlightTestCancel_ = preSubmitCancel;
                        inFlightTestOwner_ = item.owner;
                        testMidiInFlight_.store(true, std::memory_order_release);
                    }
                }
                if (!authorized) continue;
                const auto allowSubmit = [&] { return stillAllowed() && !preSubmitCancel->load(std::memory_order_acquire); };
                QString error;
                const bool sent = midi.send(item.bytes, error, allowSubmit);
                testMidiInFlight_.store(false, std::memory_order_release);
                {
                    std::lock_guard lock(testMidiMutex_);
                    if (inFlightTestCancel_ == preSubmitCancel) {
                        inFlightTestCancel_.reset();
                        inFlightTestOwner_.clear();
                    }
                }
                if (!sent && !midiStop_.load()) {
                    QMetaObject::invokeMethod(this, [this, error] { report(error); }, Qt::QueuedConnection);
                }
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
    });
}

void Controller::stopMidiThread() {
    midiStop_.store(true);
    midi.requestAbortSend();
    if (midiThread_.joinable()) midiThread_.join();
}

bool Controller::configureMidi(int port) {
    if (!canEdit()) return false;
    return openMidi(port);
}

bool Controller::configureMidiByName(const QString& portName) {
    if (!canEdit()) return false;
    const QString trimmed = portName.trimmed();
    if (trimmed.isEmpty() || trimmed.compare("none", Qt::CaseInsensitive) == 0 || trimmed.compare("off", Qt::CaseInsensitive) == 0)
        return openMidi(-1);
    stopMidiThread();
    cancelPendingTestMidi();
    QString error;
    const bool ok = midi.openByName(trimmed, error);
    startMidiThread();
    if (ok) { midiConnected(); settings::setMidiPort(midiName_); }
    report(ok ? ("MIDI output: " + midi.name()) : error);
    return ok;
}

void Controller::midiConnected() {
    midiName_ = midi.name();
    // Resolves the MIDI problem only; a missing-media warning outlives it.
    if (!midiProblem_.isEmpty() && playbackProblem == midiProblem_) playbackProblem.clear();
    midiProblem_.clear();
}

bool Controller::openMidi(int port) {
    stopMidiThread();
    cancelPendingTestMidi();
    QString error; const bool ok = midi.open(port, error); startMidiThread();
    if (ok) { midiConnected(); settings::setMidiPort(midiName_); }
    report(ok ? (port < 0 ? "MIDI output disconnected" : "MIDI output: " + midi.name()) : error); return ok;
}

void Controller::watchMidi() {
    if (!needsMidi() || midiName_.isEmpty() || busy) return;
    const bool present = midi.hasPortByName(midiName_);
    if (midi.connected() && !present) {
        stopMidiThread(); midi.close(); startMidiThread();
        report("MIDI destination “" + midiName_ + "” disconnected. MIDI messages are skipped until it reconnects."); playbackProblem = midiProblem_ = status;
    } else if (!midi.connected() && present && transport.state() != State::Stopped) {
        if (prepareMidi()) report("MIDI destination “" + midiName_ + "” reconnected.");
    }
}

bool Controller::needsMidi() const {
    return std::any_of(project.show.markers.begin(), project.show.markers.end(), [](const Marker& marker) { return !marker.message.empty(); });
}

bool Controller::prepareMidi() {
    if (midi.connected()) return true;
    // Automatic preparation is allowed in Show mode and while voices are live: queued cues wait in the transport.
    if (busy) { report("Wait for media preparation to finish."); return false; }
    const QString remembered = settings::midiPort();
    midiName_ = remembered;
    if (remembered.isEmpty()) {
        report("Choose a MIDI destination in Outputs once. It will reconnect automatically when you press Play."); return false;
    }
    stopMidiThread();
    QString error;
    const bool ok = midi.openByName(remembered, error);
    startMidiThread();
    if (ok) {
        midiConnected();
        report("MIDI output: " + midi.name());
        return true;
    }
    // Not found, or no MIDI system to look in (Linux without an ALSA sequencer): the destination is missing.
    // Other failures (several ports with that name, a port that changed while opening) say what happened.
    const bool ambiguous = error.startsWith("Multiple", Qt::CaseInsensitive);
    if (!ambiguous && (error.contains("not found", Qt::CaseInsensitive) || !midi.hasPortByName(remembered))) {
        const bool detail = !error.isEmpty() && !error.contains("not found", Qt::CaseInsensitive);
        report("MIDI destination “" + remembered + "” is missing. Plug it in, or choose another destination in Outputs." +
               (detail ? " (" + error + ")" : QString()));
    } else report(error);
    return false;
}

void Controller::cancelPendingTestMidi(const QString& owner) {
    // Non-blocking: discard queued test messages and flag any dequeued pre-driver submission
    // so it cancels before entering the driver, while letting an already submitted <=4 KiB
    // message finish naturally instead of calling midiOutReset on the shared show port.
    std::lock_guard lock(testMidiMutex_);
    if (owner.isEmpty()) {
        testMidiGen_.fetch_add(1, std::memory_order_release);
        testMidiQueue_.clear();
        if (inFlightTestCancel_) inFlightTestCancel_->store(true, std::memory_order_release);
    } else {
        std::erase_if(testMidiQueue_, [&](const PendingTestMidi& item) { return item.owner == owner; });
        if (inFlightTestCancel_ && inFlightTestOwner_ == owner)
            inFlightTestCancel_->store(true, std::memory_order_release);
    }
}

bool Controller::testMidi(const std::vector<unsigned char>& bytes, const QString& owner,
                          std::shared_ptr<std::atomic<bool>> ownerCancelled) {
    if (!canEdit() || bytes.empty()) return false;
    if (!validMidi(bytes)) { report("Complete the MIDI message before testing it."); return false; }
    if (!prepareMidi()) return false;
    // Dispatch off the GUI thread so Windows WinMM SysEx completion waits never freeze operator controls.
    {
        std::lock_guard lock(testMidiMutex_);
        if (testMidiQueue_.size() >= 4) {
            report("Too many MIDI test messages are already queued; wait for them to finish.");
            return false;
        }
        testMidiQueue_.push_back({bytes, transport.epoch(), testMidiGen_.load(std::memory_order_acquire), owner, std::move(ownerCancelled)});
    }
    report("Test message queued for " + midi.name() + ". External devices may keep playing until they receive a stop message.");
    return true;
}

bool Controller::testHttp(const std::vector<HttpRequest>& requests) {
    if (!canEdit()) return false;
    if (requests.empty()) { report("Choose an HTTP action before testing it."); return false; }
    for (const auto& request : requests) {
        const auto error = httpRequestError(request);
        if (!error.isEmpty()) { report(error); return false; }
    }
    if (tune::usesConnection(requests)) {
        if (const auto error = simpleAUHost().error(); !error.isEmpty()) { report(error); return false; }
    }
    if (!http_.test(requests)) { report("Wait for queued HTTP tests to finish."); return false; }
    report("HTTP test queued.");
    return true;
}

bool Controller::testOsc(const OscAction& action) {
    if (!canEdit()) return false;
    if (const auto error = OscOutput::test(action, console_); !error.isEmpty()) { report(error); return false; }
    report("OSC test sent. UDP does not confirm delivery. Check the receiver.");
    return true;
}

bool Controller::configureGrandMA3(const osc::Console& console) {
    if (!canEdit()) return false;
    if (const auto error = osc::saveConsole(console); !error.isEmpty()) { report(error); return false; }
    osc_.stop();
    // A queued cue for the previous console must never reach its replacement.
    CueEvent old;
    while (transport.takeOsc(old)) {}
    console_ = console;
    if (armed_) osc_.arm(*armed_, console_);
    emit grandMA3Changed();
    report("grandMA3 connection applied.");
    return true;
}

bool Controller::configureSimpleAUHost(const tune::Connection& connection) {
    if (!canEdit()) return false;
    const auto result = tune::saveConnection(simpleAUHost(), connection);
    if (result.applied) {
        http_.setConnection(connection, armed_);
        emit simpleAUHostChanged();
    }
    report(result.message);
    return result.applied;
}

QStringList Controller::preflight(bool probeHardware) {
    QStringList problems;
    if (dirty) problems << "The show has unsaved changes.";
    // Picture clips carry their video's audio but never play it; only audio tracks stream.
    QStringList streaming;
    for (const auto& clip : project.show.clips) {
        if (project.show.tracks[clip.track].visual || !clip.audio || !clip.audio->storage || !clip.audio->storage->decodes()) continue;
        const auto* asset = clipAsset(project, clip);
        const auto name = asset ? asset->name : QString("audio");
        if (!streaming.contains(name)) streaming << name;
    }
    // With Prepared chosen, a streaming source is one that could not be prepared: say which, and how to retry.
    if (!streaming.isEmpty())
        problems << (audioPreparation() == AudioPreparation::Prepared
            ? "Audio streams from the original media files for " + streaming.join(", ") + ": preparing them failed. Fix the cause, then choose Prepared audio sources in Outputs again to retry; they keep streaming meanwhile."
            : QString("Audio streams from the original media files. For the steadiest playback, choose Prepared audio sources in Outputs."));
    for (const auto& missing : missingMedia(probeHardware)) problems << "Media is missing: " + missing;
    if (std::any_of(project.show.markers.begin(), project.show.markers.end(), [](const Marker& m) { return tune::usesConnection(m.http); })) {
        if (const auto error = simpleAUHost().error(); !error.isEmpty()) problems << error;
    }
    if (std::any_of(project.show.markers.begin(), project.show.markers.end(), [](const Marker& m) { return std::holds_alternative<GrandMA3Goto>(m.osc); })) {
        if (const auto error = console_.error(); !error.isEmpty()) problems << error + " Check Outputs.";
    }
    if (needsMidi() && !midi.connected()) {
        const QString remembered = settings::midiPort();
        if (remembered.isEmpty()) problems << "MIDI cues need a destination. Choose one in Outputs.";
        else if (!probeHardware) problems << "MIDI destination “" + remembered + "” is not connected.";
        else if (!midi.hasPortByName(remembered)) problems << "MIDI destination “" + remembered + "” is missing.";
    }
    // Probe audio drivers only while nothing is playing and hardware probing is permitted.
    if (probeHardware && !device.running() && transport.state() != State::Playing && transport.state() != State::Held && !transport.asyncVoices()) {
        const auto saved = settings::audio(); const QString& remembered = saved.device;
        try {
            const auto selected = playbackDevice(device.devices(saved.lookupApi()), remembered);
            if (!selected) {
                problems << (remembered.isEmpty() ? "No audio output is available." : "Audio output “" + remembered + "” is missing.");
            } else if (const unsigned required = requiredOutputs(project.show); required > selected->channels) problems << tooFewOutputs(*selected, required);
        } catch (const std::exception& e) { problems << "Cannot check audio outputs: " + QString::fromUtf8(e.what()); }
    } else if (!device.running()) {
        const QString remembered = settings::audio().device;
        problems << (remembered.isEmpty()
            ? QString("Audio output is not connected.")
            : QString("Audio output “%1” is not connected.").arg(remembered));
    } else if (!routesValid()) {
        problems << "A track is routed to more outputs than the audio interface provides.";
    }
    return problems;
}
}
