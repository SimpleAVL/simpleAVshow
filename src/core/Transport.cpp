#include "core/Transport.h"
#include <chrono>
#include <cmath>
#include <numeric>
#include <stdexcept>
#include <string_view>
#include <unordered_map>

namespace sav {
namespace {
// Envelope::at with a cached segment: key is the first keyframe after time. Playback moves
// forward, so the cached or following segment usually matches without a binary search.
double level(const Envelope& envelope, Frame time, double fallback, std::size_t& key) noexcept {
    const auto& p = envelope.points;
    if (p.empty()) return fallback;
    if (time <= p.front().time) return p.front().value;
    const auto holds = [&](std::size_t k) { return k > 0 && k <= p.size() && p[k - 1].time <= time && (k == p.size() || time < p[k].time); };
    if (!holds(key) && !holds(++key)) key = static_cast<std::size_t>(std::upper_bound(p.begin(), p.end(), time,
        [](Frame t, const Keyframe& k) { return t < k.time; }) - p.begin());
    if (key == p.size()) return p.back().value;
    return segment(p[key - 1], p[key], time);
}
void residentSample(const AudioData& audio, const SourceRange& range, Frame source, float& left, float& right) noexcept {
    left = audio.samples[source * 2]; right = audio.samples[source * 2 + 1];
    if (source >= range.fadeStart()) range.blend(source, left, right, audio.samples.data() + range.head(source) * 2);
}
// One connected leg carries the whole source at full level; pan has no meaning there.
void route(float* frame, unsigned channels, const Track& track, bool mono, float left, float right, double gain, double leftGain, double rightGain) noexcept {
    if ((track.left >= 0) != (track.right >= 0)) {
        const int leg = std::max(track.left, track.right);
        if (static_cast<unsigned>(leg) < channels) frame[leg] += static_cast<float>((mono ? left : (left + right) * .5) * gain);
        return;
    }
    if (track.left >= 0 && static_cast<unsigned>(track.left) < channels) frame[track.left] += static_cast<float>(left * gain * leftGain);
    if (track.right >= 0 && static_cast<unsigned>(track.right) < channels) frame[track.right] += static_cast<float>(right * gain * rightGain);
}
}
Transport::~Transport() { stopAudioWorker(); }
void Transport::stopAudioWorker() {
    audioStop_.store(true);
    if (audioWorker_.joinable()) audioWorker_.join();
}
void Transport::locate(Frame position) noexcept {
    active_.clear();
    for (const auto i : starts_) if (show_->clips[i].contains(position)) active_.push_back(i);
    nextStart_ = static_cast<std::size_t>(std::upper_bound(starts_.begin(), starts_.end(), position,
        [this](Frame t, std::size_t i) { return t < show_->clips[i].start; }) - starts_.begin());
    nextMarker_ = static_cast<std::size_t>(std::lower_bound(markers_.begin(), markers_.end(), position,
        [this](std::size_t i, Frame t) { return show_->markers[i].time < t; }) - markers_.begin());
    prime();
}
Frame Transport::entry(std::size_t i, Frame position) const noexcept {
    const auto& c = show_->clips[i];
    const Frame source = ranges_[i].wrap(c.offset + (c.contains(position) ? position - c.start : 0));
    return source < 0 ? c.offset : source;
}
// Point every disk source at the frame it will play next, so clips that already
// played read ahead again after a seek or Stop All instead of missing on entry.
void Transport::prime() noexcept {
    for (const auto i : starts_) if (buffers_[i])
        buffers_[i]->request(voices_[i].state == VoiceState::Running ? voices_[i].source : entry(i, position_));
}
// An audible voice stopping mid-waveform fades out from the frame it would have played next.
void Transport::cut(std::size_t i) noexcept {
    auto& voice = voices_[i];
    if (!voice.audible) return;
    voice.audible = false; voice.attack = 0;
    const Frame source = ranges_[i].wrap(voice.next);
    auto& release = releases_[i];
    if (release.frames == 0) releasing_.push_back(i);
    release = {source, voice.gain, voice.leftGain, voice.rightGain, fadeFrames, voice.left, voice.right, source < 0};
    if (release.hold) return; // The source itself ended on the frame the voice last played.
    float left, right;
    if (buffers_[i]) buffers_[i]->peek(source, left, right); // Hold the tail's block before the voice retargets.
}
// Find each clip's continuation. Control thread only, with starts_ sorted by clip start.
void Transport::join() {
    joins_.assign(show_->clips.size(), {});
    for (const auto i : starts_) {
        const auto& first = show_->clips[i];
        if (!first.audio || first.loop || show_->tracks[first.track].visual) continue;
        auto at = std::lower_bound(starts_.begin(), starts_.end(), first.end(), [this](std::size_t c, Frame t) { return show_->clips[c].start < t; });
        for (; at != starts_.end() && show_->clips[*at].start == first.end(); ++at) {
            const auto& second = show_->clips[*at];
            if (joins_[*at].continues || second.track != first.track || second.audio != first.audio || second.offset != first.offset + first.duration) continue;
            const auto same = [](double a, double b) { return std::abs(a - b) < 1e-6; };
            joins_[*at].continues = true;
            joins_[i].next = static_cast<int>(*at);
            joins_[i].seamless = same(first.volume.at(first.duration, first.gain), second.volume.at(0, second.gain)) &&
                same(first.balance.at(first.duration, first.pan), second.balance.at(0, second.pan));
            break;
        }
    }
}
// The voice before this continuation has just reached its timeline end. If this one plays the very next
// source frame at the same level, it carries on as the same sound, including an unfinished fade-in.
// Otherwise (edited levels, an async source moved on by a hold, a miss or a hold here) the two crossfade.
void Transport::takeOver(std::size_t i) noexcept {
    auto& voice = voices_[i];
    const auto from = static_cast<std::size_t>(voice.from);
    auto& previous = voices_[from];
    voice.from = -1;
    if (previous.audible && voice.ready && joins_[from].seamless && previous.next == voice.at) voice.attack = previous.attack;
    else if (previous.audible || previous.missed) { cut(from); voice.attack = fadeFrames; }
    previous = {};
}
void Transport::configure(std::shared_ptr<const Show> show, Frame position) {
    if (!show || show->duration <= 0 || show->duration > maxFrame) throw std::invalid_argument("Invalid show duration");
    // Failing partway (out of memory, no worker thread) must not leave voices without their buffers:
    // the transport disarms instead, rendering silence until a configure succeeds.
    armed_.store(false);
    try { load(std::move(show), position); } catch (...) { disarm(); throw; }
    armed_.store(true);
}
void Transport::disarm() noexcept {
    stopAudioWorker();
    show_.reset(); buffers_.clear(); ranges_.clear(); joins_.clear(); voices_.clear(); releases_.clear(); releasing_.clear();
    starts_.clear(); markers_.clear(); active_.clear(); pictures_.clear();
    publishedSourceCount_ = 0; publishedSources_.reset(); state_ = State::Stopped; heldMarker_ = -1;
    publishedState_.store(State::Stopped); publishedVoices_.store(0); armed_.store(false);
    // Queued cues belong to the dropped show; a new epoch also tells consumers to discard any in flight.
    CueEvent event; while (midi_.pop(event)) {}
    while (http_.pop(event)) {}
    while (osc_.pop(event)) {}
    epoch_.fetch_add(1);
}
void Transport::load(std::shared_ptr<const Show> show, Frame position) {
    stopAudioWorker();
    audioReadFailed_.store(false);
    // Edits re-arm often: unchanged disk clips keep their read-ahead and only retarget their entry.
    std::unordered_map<std::string_view, std::size_t> previous;
    if (show_) for (std::size_t i = 0; i < buffers_.size(); ++i) if (buffers_[i] && !buffers_[i]->failed()) previous.emplace(show_->clips[i].id, i);
    const auto retired = std::move(show_); auto reusable = std::move(buffers_);
    show_ = std::move(show);
    urgentStop_.store(false, std::memory_order_release);
    commands_.clear(); applied_ = 0; commandsApplied_.store(0, std::memory_order_release);
    midi_.reset(std::max(std::size_t{1024}, show_->markers.size()));
    const auto httpCues = show_->httpCueCount();
    http_.reset(httpCues ? std::max<std::size_t>(1024, httpCues) : 0);
    httpOverflow_.store(false);
    const auto oscCues = show_->oscCueCount();
    osc_.reset(oscCues ? std::max<std::size_t>(1024, oscCues) : 0);
    oscOverflow_.store(false);
    ranges_.assign(show_->clips.size(), {});
    voices_.assign(show_->clips.size(), {}); releases_.assign(show_->clips.size(), {});
    releasing_.clear(); releasing_.reserve(show_->clips.size());
    starts_.clear(); pictures_.clear(); active_.clear(); active_.reserve(show_->clips.size());
    publishedSources_ = std::make_unique<std::atomic<Frame>[]>(show_->clips.size()); publishedSourceCount_ = show_->clips.size();
    for (std::size_t i = 0; i < publishedSourceCount_; ++i) publishedSources_[i].store(dormantSource);
    buffers_.clear(); buffers_.resize(show_->clips.size());
    position_ = std::clamp(position, Frame{0}, maxFrame);
    for (std::size_t i = 0; i < show_->clips.size(); ++i) {
        const auto& c = show_->clips[i];
        if (c.track < 0 || static_cast<std::size_t>(c.track) >= show_->tracks.size()) continue;
        if (show_->tracks[c.track].visual) {
            // An async video gets a silent voice: the same clock as async audio, without mixing.
            if (show_->tracks[c.track].async && c.videoLength > c.offset) {
                ranges_[i] = c.sourceRange(c.videoLength); starts_.push_back(i); pictures_.push_back(i);
            }
            continue;
        }
        if (!c.audio) continue;
        ranges_[i] = c.sourceRange(c.audio->length());
        starts_.push_back(i);
        if (c.audio->storage) {
            const Frame from = entry(i, position_); bool resident = false;
            // A source rebound to the same content (a save that moved its file) keeps its read-ahead too.
            if (const auto found = previous.find(c.id); found != previous.end() && reusable[found->second] &&
                reusable[found->second]->matchesContent(c.audio.get(), ranges_[i])) {
                buffers_[i] = std::move(reusable[found->second]);
                buffers_[i]->rebindData(c.audio);
                resident = buffers_[i]->retarget(from);
            } else buffers_[i] = std::make_unique<AudioBuffer>(c.audio, ranges_[i], from);
            if (!resident) buffers_[i]->prebuffer(); // Before opening the device.
            if (buffers_[i]->failed()) audioReadFailed_.store(true);
        }
    }
    std::stable_sort(starts_.begin(), starts_.end(), [this](auto a, auto b) { return show_->clips[a].start < show_->clips[b].start; });
    join();
    markers_.resize(show_->markers.size()); std::iota(markers_.begin(), markers_.end(), 0);
    std::stable_sort(markers_.begin(), markers_.end(), [this](auto a, auto b) { return show_->markers[a].time < show_->markers[b].time; });
    locate(position_);
    state_ = State::Stopped; heldMarker_ = -1;
    epoch_.fetch_add(1);
    clipped_.store(false); overflow_.store(false); bufferWaits_.store(0); readRetries_.store(0); audioGaps_.store(0); sinceSeek_ = seekGrace;
    if (std::any_of(buffers_.begin(), buffers_.end(), [](const auto& buffer) { return bool(buffer); })) {
        audioStop_.store(false);
        audioWorker_ = std::thread([this] {
            while (!audioStop_.load()) {
                for (auto& buffer : buffers_) if (buffer) {
                    if (!buffer->service()) readRetries_.fetch_add(1, std::memory_order_relaxed);
                    if (buffer->failed()) audioReadFailed_.store(true);
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
        });
    }
    publish(0);
}

void Transport::dispatch(int marker) noexcept {
    const auto& cue = show_->markers[marker];
    const CueEvent event{marker, position_, epoch_.load()};
    if (!cue.message.empty() && !midi_.push(event)) overflow_.store(true);
    if (!cue.http.empty() && !http_.push(event)) httpOverflow_.store(true);
    if (cue.hasOsc() && !osc_.push(event)) oscOverflow_.store(true);
}
void Transport::apply(Command command) noexcept {
    ++applied_;
    // A revoked agent session's commands that were still queued are dropped, never applied.
    if (!isSourceValid(command.source, command.sourceEpoch)) return;
    switch (command.action) {
    case Action::Play:
        if (state_ == State::Playing || (position_ >= show_->duration && state_ != State::Held)) break;
        if (state_ == State::Held) {
            // Only the consumed group at this hold can send resume messages. They go out with the first frame
            // that renders, so under Freeze they never run ahead of audio that is still loading.
            auto begin = nextMarker_;
            while (begin > 0 && show_->markers[markers_[begin - 1]].time == position_) --begin;
            resumeBegin_ = begin; resumeEnd_ = nextMarker_;
        }
        state_ = State::Playing; heldMarker_ = -1;
        break;
    case Action::Pause:
        if (state_ == State::Playing) state_ = State::Paused;
        sendResumeCues(); // Play left the hold; its cues still belong to that.
        break;
    case Action::Seek: {
        // A stopped playhead may park past the end so editors can place items there (Play refuses from there).
        // While playing, a seek stops at the end so cues there still fire.
        const Frame next = std::clamp(command.position, Frame{0}, state_ == State::Playing ? show_->duration : maxFrame);
        for (std::size_t i = 0; i < show_->clips.size(); ++i) {
            if (!show_->clips[i].contains(next)) { cut(i); voices_[i] = {}; }
            else if (voices_[i].audible && next != position_ && !show_->tracks[show_->clips[i].track].async) cut(i); // A normal source jumps.
        }
        position_ = next; heldMarker_ = -1; locate(next); sinceSeek_ = 0; resumeBegin_ = resumeEnd_ = 0;
        if (state_ != State::Playing) state_ = State::Paused;
        epoch_.fetch_add(1);
        break;
    }
    case Action::StopAll:
        applyStopAll();
        break;
    }
}
void Transport::sendResumeCues() noexcept {
    for (auto m = resumeBegin_; m < resumeEnd_; ++m) {
        const auto i = markers_[m]; const auto& marker = show_->markers[i];
        if (marker.hold && marker.timing == CueTiming::Resume) dispatch(static_cast<int>(i));
    }
    resumeBegin_ = resumeEnd_ = 0;
}
void Transport::applyStopAll() noexcept {
    resumeBegin_ = resumeEnd_ = 0;
    for (std::size_t i = 0; i < voices_.size(); ++i) cut(i);
    std::fill(voices_.begin(), voices_.end(), Voice{}); state_ = State::Stopped; heldMarker_ = -1;
    epoch_.fetch_add(1); clipped_.store(false); prime();
}
void Transport::forceStopAll() noexcept {
    if (!show_) return;
    urgentStop_.store(false, std::memory_order_release);
    Command dropped; while (commands_.pop(dropped)) ++applied_;
    applyStopAll();
    // The stream is closed: drop the release tails Stop All started, so reopening audio while stopped is silent.
    releasing_.clear();
    std::fill(releases_.begin(), releases_.end(), Release{});
    publish(0);
}

void Transport::render(float* output, unsigned count, unsigned channels) noexcept {
    if (output) std::fill(output, output + static_cast<std::size_t>(count) * channels, 0.f);
    if (!show_) return;
    Command command;
    if (urgentStop_.load(std::memory_order_acquire)) {
        // An emergency Stop All (the queue was full): commands queued before it are moot, except where
        // the operator last sought, so the stop lands there.
        while (commands_.pop(command)) {
            if (command.action == Action::Seek) apply(command); else ++applied_;
        }
        applyStopAll();
        urgentStop_.store(false, std::memory_order_release);
    }
    while (commands_.pop(command)) apply(command);
    float peak = 0; bool waiting = false, gapCounted = false;
    const bool gap = lateAudio_.load(std::memory_order_relaxed) == LateAudio::Gap;
    for (unsigned f = 0; f < count; ++f) {
        if (waiting && releasing_.empty()) break; // Remaining device samples stay silent; retry at the same show/source time.
        float* const frame = output ? output + static_cast<std::size_t>(f) * channels : nullptr;
        if (!waiting) {
            const bool advancingAtBoundary = state_ == State::Playing;
            bool gapped = false; // This frame left a late voice silent.
            // A hold here stops normal voices on this frame; its cues and the hold itself are taken below,
            // once the frame can render, so a Freeze wait never sends cues ahead of their audio.
            bool holdHere = false;
            if (state_ == State::Playing) {
                while (nextStart_ < starts_.size() && show_->clips[starts_[nextStart_]].start <= position_) {
                    const auto i = starts_[nextStart_++];
                    if (show_->clips[i].contains(position_)) active_.push_back(i);
                }
                for (auto m = nextMarker_; m < markers_.size() && show_->markers[markers_[m]].time == position_; ++m)
                    holdHere = holdHere || show_->markers[markers_[m]].hold;
                if (!holdHere && position_ >= show_->duration) {
                    sendResumeCues(); // Resuming a final hold: nothing renders after it, but its cues still belong to it.
                    state_ = State::Ended; for (std::size_t i = 0; i < voices_.size(); ++i) cut(i);
                    std::fill(voices_.begin(), voices_.end(), Voice{}); active_.clear();
                }
            }
            bool ready = true;
            // Resolve all sources before mixing. Under Freeze a miss stops the whole sample
            // clock, so tracks remain aligned and no source frames are lost; under Gap only
            // the late voice falls silent while show time and async cursors keep moving.
            for (std::size_t cursor = 0; cursor < active_.size();) {
                const auto i = active_[cursor]; const auto& clip = show_->clips[i]; const auto& track = show_->tracks[clip.track]; auto& voice = voices_[i];
                voice.ready = false;
                if (!clip.contains(position_) && state_ == State::Playing) {
                    // A continuation takes over below, once it is known whether it can sound on this frame.
                    if (joins_[i].next >= 0) voices_[joins_[i].next].from = static_cast<int>(i);
                    else { cut(i); voice = {}; }
                    active_[cursor] = active_.back(); active_.pop_back(); continue;
                }
                ++cursor;
                Frame source;
                if (track.async) {
                    if (voice.state == VoiceState::Dormant && clip.contains(position_) && advancingAtBoundary && state_ != State::Ended) {
                        voice.state = VoiceState::Running; voice.source = clip.offset + position_ - clip.start;
                    }
                    if (voice.state != VoiceState::Running) continue;
                    source = voice.source;
                } else {
                    if (state_ != State::Playing || holdHere || !clip.contains(position_)) continue;
                    source = clip.offset + position_ - clip.start;
                }
                source = ranges_[i].wrap(source);
                if (source < 0) { if (track.async) voice.state = VoiceState::Finished; continue; }
                if (track.async) voice.source = source; // Keep loops' cursors bounded, including long holds.
                if (track.muted || track.visual) continue;
                if (buffers_[i]) {
                    if (!buffers_[i]->sample(source, voice.left, voice.right)) {
                        if (gap) { voice.missed = gapped = true; continue; }
                        ready = false; continue;
                    }
                } else residentSample(*clip.audio, ranges_[i], source, voice.left, voice.right);
                // Entering mid-source, at a split or returning after a gap fades in.
                if (!voice.audible && ((!track.async && (source != clip.offset || joins_[i].continues)) || voice.missed)) voice.attack = fadeFrames;
                voice.missed = false;
                voice.at = source; voice.ready = true;
            }
            // Health counters skip misses within seekGrace device frames of a seek, judged at the missed frame.
            const bool counted = sinceSeek_ + static_cast<Frame>(f) >= seekGrace;
            if (!ready) { if (counted) bufferWaits_.fetch_add(1, std::memory_order_relaxed); waiting = true; }
            gapCounted = gapCounted || (gapped && counted);
            if (!waiting && state_ == State::Playing) {
                sendResumeCues();
                while (nextMarker_ < markers_.size() && show_->markers[markers_[nextMarker_]].time == position_) {
                    const auto i = markers_[nextMarker_++]; const auto& marker = show_->markers[i];
                    if (marker.timing == CueTiming::Arrival) dispatch(static_cast<int>(i));
                    if (marker.hold) { state_ = State::Held; heldMarker_ = static_cast<int>(i); }
                    else if (marker.timing == CueTiming::Resume) dispatch(static_cast<int>(i));
                }
            }
            // Voices that stop sounding fade out. A miss fades every voice; normal voices fade back in once ready.
            for (const auto i : active_) {
                if (waiting) voices_[i].ready = false;
                if (voices_[i].from >= 0) takeOver(i);
                if (!voices_[i].ready) cut(i);
            }
            if (!waiting) for (const auto i : active_) {
                const auto& clip = show_->clips[i]; const auto& track = show_->tracks[clip.track]; auto& voice = voices_[i];
                if (track.async && voice.state == VoiceState::Running) {
                    ++voice.source;
                    if (clip.loop && voice.source == ranges_[i].end) voice.source = ranges_[i].restart();
                }
                if (!voice.ready) continue;
                voice.audible = true; voice.next = voice.at + 1;
                const Frame local = position_ - clip.start;
                voice.gain = track.gain * level(clip.volume, local, clip.gain, voice.volumeKey);
                if (voice.attack > 0) voice.gain *= 1. - static_cast<double>(--voice.attack) / fadeFrames;
                if ((track.left >= 0) == (track.right >= 0)) {
                    const double pan = std::clamp(track.pan + level(clip.balance, local, clip.pan, voice.balanceKey), -1., 1.);
                    if (pan != voice.pan) {
                        voice.pan = pan;
                        voice.leftGain = clip.audio->mono ? std::cos((pan + 1.) * 0.7853981633974483) : (pan > 0 ? 1. - pan : 1.);
                        voice.rightGain = clip.audio->mono ? std::sin((pan + 1.) * 0.7853981633974483) : (pan < 0 ? 1. + pan : 1.);
                    }
                }
                if (frame) route(frame, channels, track, clip.audio->mono, voice.left, voice.right, voice.gain, voice.leftGain, voice.rightGain);
            }
        }
        // Release tails never wait: a disk miss ends the fade. They leave show time and async cursors alone.
        for (std::size_t r = 0; r < releasing_.size();) {
            const auto i = releasing_[r]; const auto& clip = show_->clips[i]; auto& release = releases_[i];
            const Frame source = release.hold ? -1 : ranges_[i].wrap(release.source);
            release.hold = source < 0; // Past a one-shot's end the tail holds its last frame.
            float& left = release.left; float& right = release.right; bool read = true;
            if (!release.hold && buffers_[i]) read = buffers_[i]->peek(source, left, right);
            else if (!release.hold) residentSample(*clip.audio, ranges_[i], source, left, right);
            if (read) {
                release.source = source + 1; --release.frames;
                if (frame) route(frame, channels, show_->tracks[clip.track], clip.audio->mono, left, right,
                    release.gain * release.frames / fadeFrames, release.leftGain, release.rightGain);
                if (release.frames > 0) { ++r; continue; }
            }
            release.frames = 0; if (buffers_[i]) buffers_[i]->settle();
            releasing_[r] = releasing_.back(); releasing_.pop_back();
        }
        if (frame) for (unsigned c = 0; c < channels; ++c) {
            float& sample = frame[c];
            if (!std::isfinite(sample)) { sample = 0; clipped_.store(true, std::memory_order_relaxed); } // Drivers may turn NaN into full-scale noise.
            peak = std::max(peak, std::abs(sample));
            if (std::abs(sample) > 1.f) clipped_.store(true, std::memory_order_relaxed);
            sample = std::clamp(sample, -1.f, 1.f);
        }
        if (!waiting && state_ == State::Playing) ++position_;
    }
    if (gapCounted) audioGaps_.fetch_add(1, std::memory_order_relaxed);
    sinceSeek_ = std::min(seekGrace, sinceSeek_ + static_cast<Frame>(count));
    publish(peak);
}
void Transport::publish(float peak) noexcept {
    int active = 0;
    for (const auto i : active_) active += show_->tracks[show_->clips[i].track].async && voices_[i].state == VoiceState::Running;
    for (const auto i : pictures_) {
        const auto& voice = voices_[i];
        publishedSources_[i].store(voice.state == VoiceState::Running ? voice.source : voice.state == VoiceState::Finished ? finishedSource : dormantSource,
            std::memory_order_release);
    }
    publishedPosition_.store(position_, std::memory_order_release);
    publishedState_.store(state_, std::memory_order_release);
    publishedMarker_.store(heldMarker_); publishedVoices_.store(active); publishedPeak_.store(peak);
    // Published last (release): a reader that sees a command counted also sees the state it produced.
    commandsApplied_.store(applied_, std::memory_order_release);
}
}
