#include "core/Transport.h"
#include "core/PreviewOutput.h"
#include <cmath>
#include <iostream>
#include <stdexcept>
#include <functional>
#include <chrono>
#include <cstdlib>
#include <new>
#include <thread>

thread_local bool checkingCallback = false;
thread_local unsigned callbackAllocations = 0;
void* operator new(std::size_t size) {
    if (checkingCallback) ++callbackAllocations;
    if (auto* p = std::malloc(size ? size : 1)) return p;
    throw std::bad_alloc();
}
void operator delete(void* p) noexcept { std::free(p); }
void* operator new[](std::size_t size) { return ::operator new(size); }
void operator delete[](void* p) noexcept { ::operator delete(p); }

using namespace sav;
namespace {
constexpr int fade = Transport::fadeFrames;
void expect(bool condition, const char* message) { if (!condition) throw std::runtime_error(message); }
void near(float actual, double expected, const char* message) { if (std::abs(actual - expected) > 1e-5) throw std::runtime_error(message); }
std::shared_ptr<AudioData> audio(std::initializer_list<float> mono) {
    auto data = std::make_shared<AudioData>(); for (auto value : mono) { data->samples.push_back(value); data->samples.push_back(value); } return data;
}
std::shared_ptr<Show> show(bool async = true) {
    auto p = std::make_shared<Show>(); p->duration = 20;
    p->tracks.push_back({"a", "Main", false, async});
    Clip c; c.id = "clip"; c.duration = 20; c.audio = audio({.1f, .2f, .3f, .4f, .5f, .6f, .7f, .8f});
    p->clips.push_back(c); return p;
}
class PatternStorage : public AudioStorage {
public:
    explicit PatternStorage(Frame length) : length_(length) {}
    Frame length() const noexcept override { return length_; }
    static float value(Frame frame) { return static_cast<float>(frame % 97) / 200.f; }
    void read(Frame first, float* out, std::size_t count) const override {
        if (checkingCallback) callbackReads.store(true);
        reads.fetch_add(1);
        if (changed.load()) throw AudioSourceChanged("Test source changed");
        if (fail.load()) throw std::runtime_error("Test cache failure");
        std::this_thread::sleep_for(std::chrono::milliseconds(delay.load()));
        for (std::size_t i = 0; i < count; ++i) out[i * 2] = out[i * 2 + 1] = value(first + static_cast<Frame>(i));
    }
    mutable std::atomic<bool> callbackReads{false};
    mutable std::atomic<unsigned> reads{0};
    std::atomic<bool> fail{false}, changed{false};
    std::atomic<int> delay{0};
private:
    Frame length_;
};
std::shared_ptr<AudioData> diskAudio(const std::shared_ptr<PatternStorage>& storage) {
    auto data = std::make_shared<AudioData>(); data->storage = storage; return data;
}
// What splitLinked makes of a clip (src/app/Project.cpp): two abutting halves of one source, with the
// automation value at the cut ending one half and starting the other.
std::shared_ptr<Show> splitShow(const Show& whole, Frame time) {
    auto p = std::make_shared<Show>(whole); std::vector<Clip> tails;
    for (auto& head : p->clips) {
        const Frame cut = time - head.start; Clip tail = head;
        tail.id += "-tail"; tail.start = time; tail.duration -= cut; tail.offset += cut; head.duration = cut;
        for (auto envelope : {&Clip::volume, &Clip::balance}) {
            auto& first = (head.*envelope).points; auto& second = (tail.*envelope).points;
            if (first.empty()) continue;
            Keyframe at{0, (head.*envelope).at(cut, 1)};
            for (const auto& k : first) if (k.time <= cut) { at.shape = k.shape; at.bend = k.bend; }
            second = {at};
            for (auto k : first) if (k.time > cut) { k.time -= cut; second.push_back(k); }
            std::erase_if(first, [=](const Keyframe& k) { return k.time >= cut; }); first.push_back({cut, at.value});
        }
        tails.push_back(tail);
    }
    p->clips.insert(p->clips.end(), tails.begin(), tails.end()); return p;
}
std::shared_ptr<AudioData> steady(int length) {
    auto data = std::make_shared<AudioData>();
    for (int i = 0; i < length; ++i) for (double phase : {0., 1.}) data->samples.push_back(static_cast<float>(.3 + .05 * std::sin(i * .05 + phase)));
    return data;
}
void checkedRender(Transport& t, float* out, unsigned count, unsigned channels) {
    checkingCallback = true; t.render(out, count, channels); checkingCallback = false;
    expect(callbackAllocations == 0, "callback must never allocate");
}
void play(Transport& t) { expect(t.command({Action::Play}), "play command accepted"); }
void render(Transport& t, unsigned count, std::vector<float>& output, unsigned channels = 2) { output.resize(count * channels); t.render(output.data(), count, channels); }
}
int main() {
    int passed = 0;
    const std::vector<std::pair<const char*, std::function<void()>>> tests = {
        {"source monitoring uses only the chosen outputs and cannot advance or mask a show", [] {
            auto showData = show();
            showData->markers.push_back({"wait", "Hold", 1, true, CueTiming::Arrival, {0xc0, 5}});
            Transport program;
            program.configure(showData);
            auto source = show(false);
            source->tracks.front().left = 2;
            source->tracks.front().right = 3;
            auto player = std::make_shared<Transport>();
            player->configure(source);
            play(*player);
            PreviewOutput monitor;
            monitor.set(player);
            float out[8]{};
            const auto renderBoth = [&] {
                checkingCallback = true;
                program.render(out, 2, 4);
                monitor.render(program, out, 2, 4);
                checkingCallback = false;
                expect(callbackAllocations == 0, "source callback must never allocate");
            };
            renderBoth();
            near(out[0], 0, "first pair silent"); near(out[1], 0, "first pair silent");
            near(out[2], .1, "source on third output"); near(out[7], .2, "source on fourth output");
            CueEvent event;
            expect(program.position() == 0 && !program.takeMidi(event), "source never advances or fires the show");
            play(program);
            renderBoth();
            expect(program.state() == State::Held && program.takeMidi(event), "program retains its hold");
            near(out[0], .1, "program first output"); near(out[2], 0, "no source at a hold");
            play(program);
            renderBoth();
            expect(program.state() == State::Playing && player->position() == 2, "source cannot advance over program");
            program.command({Action::Pause});
            renderBoth();
            expect(program.asyncVoices() && player->position() == 2, "async program wins when paused too");
            monitor.set({});
            program.command({Action::StopAll});
            renderBoth();
            expect(player->position() == 2, "dismissing the preview prevents later playback");
        }},
        {"source readers retire safely during rapid selection changes", [] {
            Transport program;
            program.configure(show(false));
            PreviewOutput monitor;
            std::atomic<bool> stop{false};
            std::atomic<int> callbacks{0};
            std::thread device([&] {
                float out[64]{};
                while (!stop.load()) {
                    monitor.render(program, out, 32, 2);
                    ++callbacks;
                }
            });
            while (!callbacks.load()) std::this_thread::yield();
            const auto data = show(false);
            for (int i = 0; i < 300; ++i) {
                auto player = std::make_shared<Transport>();
                player->configure(data);
                play(*player);
                monitor.set(std::move(player));
                if (i % 3 == 0) monitor.set({});
                monitor.collect();
            }
            monitor.set({});
            stop.store(true);
            device.join();
            monitor.collect();
        }},
        {"async clip beginning exactly at a hold starts on arrival", [] {
            auto p = show(); p->markers.push_back({"hold", "Hold", 0, true}); Transport t; t.configure(p); play(t);
            std::vector<float> out; render(t, 3, out); expect(t.state() == State::Held && t.position() == 0, "held at zero"); near(out[0], .1, "first sample plays at arrival"); near(out[4], .3, "ambient continues at zero-time hold");
        }},
        {"hold freezes show time, not async source or automation value", [] {
            auto p = show(); p->markers.push_back({"hold", "Hold", 3, true}); p->clips[0].volume.points = {{3, 1}, {5, 0}};
            Transport t; t.configure(p); play(t); std::vector<float> out; render(t, 5, out);
            expect(t.position() == 3 && t.state() == State::Held, "exact marker boundary");
            near(out[6], .4, "async continues at hold"); near(out[8], .5, "automation held at marker gain");
            play(t); render(t, 3, out); near(out[0], .6, "resume preserves source"); near(out[2], .35, "fade follows resumed show time"); near(out[4], 0, "fade reaches zero");
        }},
        {"normal audio stops at hold, resumes at the same sample", [] {
            auto p = show(false); p->markers.push_back({"hold", "Hold", 3, true});
            Transport t; t.configure(p); play(t); std::vector<float> out; render(t, 8, out);
            near(out[4], .3, "last sample before hold");
            for (int i = 3; i < 8; ++i) near(out[i * 2], (.1 + .1 * i) * (fade - (i - 2)) / fade, "held normal audio fades out past the hold");
            play(t); render(t, 1, out); near(out[0], .4 / fade + .8 * (fade - 6) / fade, "normal audio resumes from hold position, fading in over the ended tail");
        }},
        {"manual pause preserves async source", [] {
            Transport t; t.configure(show()); play(t); std::vector<float> out; render(t, 2, out);
            t.command({Action::Pause}); render(t, 2, out); expect(t.position() == 2, "manual pause freezes show"); near(out[0], .3, "async keeps running");
            play(t); render(t, 1, out); near(out[0], .5, "resume continues async source");
        }},
        {"seek inside active async clip preserves its source, outside stops it", [] {
            auto p = show(); p->clips[0].duration = 10;
            Transport t; t.configure(p); play(t); std::vector<float> out; render(t, 2, out);
            t.command({Action::Seek, 6}); render(t, 1, out); near(out[0], .3, "source retained on interior seek"); expect(t.position() == 7, "show seeks independently");
            t.command({Action::Seek, 12}); render(t, 8, out); near(out[0], .4 * (fade - 1) / fade, "exterior seek fades the async source out"); near(out[10], .8 * (fade - 6) / fade, "past the source end the tail holds its last sample");
            expect(t.asyncVoices() == 0, "no lingering async voice");
            t.command({Action::Seek, 1}); render(t, 1, out); near(out[0], .2 + .8 * (fade - 9) / fade, "inactive clip starts at seek position over the old tail");
        }},
        {"seek to exclusive clip end stops paused async voice", [] {
            auto p = show(); p->clips[0].duration = 6; Transport t; t.configure(p); play(t);
            std::vector<float> out; render(t, 1, out); t.command({Action::Pause}); t.command({Action::Seek, 6}); render(t, 2, out);
            near(out[0], .2 * (fade - 1) / fade, "end is outside clip; the voice fades out"); expect(t.asyncVoices() == 0, "paused seek stops voice");
        }},
        {"looping and non-looping ambience survive an arbitrarily long hold", [] {
            auto p = show(); p->markers.push_back({"hold", "Hold", 1, true}); p->clips[0].loop = true;
            Transport t; t.configure(p); play(t); std::vector<float> out; render(t, 100, out);
            near(out[198], .4, "loop wraps through source on hold"); expect(t.position() == 1, "show remains held"); expect(t.asyncVoices() == 1, "loop still active");
            p = show(); p->markers.push_back({"hold", "Hold", 1, true}); t.configure(p); play(t); render(t, 8 + fade, out);
            near(out[16], .8 * (fade - 1) / fade, "one-shot ramps down from its last sample"); near(out[(8 + fade - 1) * 2], 0, "one-shot ends"); expect(t.asyncVoices() == 0, "one-shot is finished"); play(t); render(t, 1, out); near(out[0], 0, "one-shot does not restart on resume");
        }},
        {"loop crossfade overlaps both channels, then continues past the played head", [] {
            auto p = show(false); auto& clip = p->clips[0];
            auto stereo = std::make_shared<AudioData>();
            for (int i = 0; i < 10; ++i) { stereo->samples.push_back(i / 10.f); stereo->samples.push_back(.25f - i / 10.f); }
            clip.audio = stereo; clip.offset = 2; clip.loop = clip.crossfade = true; clip.crossfadeLength = 3;
            clip.volume.points = {{0, 1}, {16, .5}};
            Transport t; t.configure(p); play(t);
            float out[32]; checkedRender(t, out, 6, 2); checkedRender(t, out + 12, 10, 2);
            const double expected[] = {.2, .3, .4, .5, .6, .7, (.8 * 2 + .3) / 3, (.9 + .4 * 2) / 3,
                                        .5, .6, .7, (.8 * 2 + .3) / 3, (.9 + .4 * 2) / 3, .5, .6, .7};
            for (int i = 0; i < 16; ++i) {
                const double gain = 1. - i / 32.;
                near(out[i * 2], expected[i] * gain, "left blends before show-time automation");
                near(out[i * 2 + 1], (.25 - expected[i]) * gain, "right uses the same phase");
            }
            expect(t.position() == 16, "a crossfade does not change show time");
            t.command({Action::StopAll}); checkedRender(t, out, 3, 2);
            for (int i = 0; i < 3; ++i)
                near(out[i * 2], expected[6 + i] * (1. - 15. / 32.) * (fade - i - 1) / fade, "release continues the blend through a wrap");
        }},
        {"loop crossfade is opt-in and limited to half the available source", [] {
            auto p = show(false); auto& c = p->clips[0];
            c.offset = 2; c.crossfade = true; c.crossfadeLength = maxFrame;
            Transport t; float out[24]; t.configure(p); play(t); checkedRender(t, out, 7, 2);
            near(out[10], .8, "one-shot does not mix in its start"); near(out[12], .8 * (fade - 1) / fade, "one-shot ends normally");
            c.loop = true; c.crossfade = false; t.configure(p); play(t); checkedRender(t, out, 7, 2);
            near(out[10], .8, "hard loop keeps its tail"); near(out[12], .3, "hard loop returns to source in");
            c.crossfade = true; t.configure(p); play(t); checkedRender(t, out, 12, 2);
            for (int i = 3; i < 12; ++i) near(out[i * 2], .6, "overlong fade limited to three frames");
            c.offset = 6; t.configure(p); play(t); checkedRender(t, out, 12, 2);
            for (int i = 1; i < 12; ++i) near(out[i * 2], .75, "a single overlap sample blends both sides");
            c.offset = 7; t.configure(p); play(t); checkedRender(t, out, 12, 2);
            for (int i = 0; i < 12; ++i) near(out[i * 2], .8, "one-frame loop remains playable");
        }},
        {"OSC, HTTP and MIDI share frame timing but use independent queues", [] {
            const HttpRequest post{"POST", "http://127.0.0.1:52719/api/v1/actions/tune/apply", "{}"};
            auto p = show(false);
            p->markers = {{"http", "HTTP only", 1, false, CueTiming::Arrival, {}, {post}},
                          {"all", "On arrival", 3, true, CueTiming::Arrival, {0xc0, 3}, {post}, GrandMA3Goto{"1", 6}},
                          {"resume", "On continue", 3, true, CueTiming::Resume, {0xc0, 4}, {post, post}, GrandMA3Goto{"2", 6}},
                          {"empty", "No action", 3, false}, {"midi", "MIDI only", 4, false, CueTiming::Arrival, {0xfa}},
                          {"osc", "OSC only", 1, false, CueTiming::Arrival, {}, {}, OscMessage{"127.0.0.1", 8000, "/go", ""}}};
            Transport t; t.configure(p); play(t);
            CueEvent h, m, o; float samples[20]{};
            checkedRender(t, samples, 10, 2);
            expect(t.state() == State::Held, "arrived at hold");
            expect(t.takeMidi(m) && m.marker == 1 && !t.takeMidi(m), "HTTP-only cue needs no MIDI destination");
            expect(t.takeHttp(h) && h.marker == 0 && h.time == 1, "timed HTTP-only cue");
            expect(t.takeHttp(h) && h.marker == m.marker && h.time == m.time && h.epoch == m.epoch, "same arrival");
            expect(t.takeOsc(o) && o.marker == 5 && o.time == 1, "timed OSC only");
            expect(t.takeOsc(o) && o.marker == m.marker && o.time == m.time && o.epoch == m.epoch, "same OSC arrival");
            checkedRender(t, samples, 10, 2);
            expect(!t.takeHttp(h) && !t.takeMidi(m) && !t.takeOsc(o), "no repeats while held");
            play(t); checkedRender(t, samples, 2, 2);
            expect(t.takeHttp(h) && t.takeMidi(m) && h.marker == 2 && m.marker == 2 && h.time == 3 && m.time == 3, "same resume");
            expect(t.takeOsc(o) && o.marker == m.marker && o.time == m.time && o.epoch == m.epoch && !t.takeOsc(o), "same OSC resume");
            expect(!t.takeHttp(h) && t.takeMidi(m) && m.marker == 4 && !t.takeMidi(m), "one event per output per cue");
            t.command({Action::Pause}); t.command({Action::Seek, 1}); checkedRender(t, samples, 0, 2);
            expect(h.epoch != t.epoch() && !t.takeHttp(h) && !t.takeMidi(m) && !t.takeOsc(o), "seek invalidates pending sends and sends nothing");
            play(t); checkedRender(t, samples, 1, 2);
            expect(t.takeHttp(h) && h.marker == 0 && h.epoch == t.epoch(), "exact landing rearms HTTP");
            expect(t.takeOsc(o) && o.marker == 5 && o.epoch == t.epoch(), "exact landing rearms OSC");
            t.command({Action::StopAll}); checkedRender(t, samples, 0, 2);
            expect(h.epoch != t.epoch() && o.epoch != t.epoch(), "Stop All invalidates queued HTTP and OSC");
        }},
        {"arrival and resume MIDI fire once; seeks do not send", [] {
            auto p = show(false); p->markers = {{"arrive", "Arrival", 2, true, MidiTiming::Arrival, {0x90, 60, 100}},
                {"resume", "Resume", 5, true, MidiTiming::Resume, {0xc0, 4}}};
            Transport t; t.configure(p); play(t); std::vector<float> out; render(t, 20, out);
            MidiEvent event; expect(t.takeMidi(event) && event.marker == 0 && event.time == 2, "arrival fires"); expect(!t.takeMidi(event), "arrival only once");
            play(t); render(t, 20, out); expect(t.position() == 5, "next hold reached"); expect(!t.takeMidi(event), "resume message waits");
            play(t); render(t, 1, out); expect(t.takeMidi(event) && event.marker == 1 && event.time == 5, "resume message fires"); expect(!t.takeMidi(event), "resume only once");
            t.command({Action::Pause}); t.command({Action::Seek, 2}); render(t, 0, out); expect(!t.takeMidi(event), "seek sends no MIDI");
            play(t); render(t, 1, out); expect(t.takeMidi(event) && event.marker == 0, "landing on a marker arms it for play");
        }},
        {"multiple same-time holds are consumed together", [] {
            auto p = show(); p->markers = {{"a", "A", 2, true}, {"b", "B", 2, true, MidiTiming::Resume, {0xc0, 2}}};
            Transport t; t.configure(p); play(t); std::vector<float> out; render(t, 4, out); play(t); render(t, 1, out);
            expect(t.position() == 3 && t.state() == State::Playing, "resume does not hit same marker again"); MidiEvent e; expect(t.takeMidi(e) && e.marker == 1, "same-time resume MIDI fires");
        }},
        {"multichannel routes are synchronous and remain isolated", [] {
            auto p = show(false); p->tracks[0].left = 0; p->tracks[0].right = 1;
            p->tracks.push_back({"guide", "Guide", false, false, false, 1, 0, 2, -1}); p->tracks.push_back({"click", "Click", false, false, false, 1, 0, 3, -1});
            auto guide = p->clips[0]; guide.track = 1; guide.audio = audio({.2f}); p->clips.push_back(guide);
            auto click = p->clips[0]; click.track = 2; click.audio = audio({.3f}); p->clips.push_back(click);
            Transport t; t.configure(p); play(t); std::vector<float> out; render(t, 1, out, 6);
            near(out[0], .1, "main left"); near(out[1], .1, "main right"); near(out[2], .2, "guide only on channel 3"); near(out[3], .3, "click only on channel 4"); near(out[4], 0, "unused channel silent"); near(out[5], 0, "unused channel silent");
        }},
        {"Stop All stops ambience without resetting show time", [] {
            Transport t; t.configure(show()); play(t); std::vector<float> out; render(t, 2, out); t.command({Action::StopAll}); render(t, fade + 4, out);
            expect(t.position() == 2 && t.state() == State::Stopped && t.asyncVoices() == 0, "hard stop state");
            for (int i = 0; i < fade; ++i) near(out[i * 2], (i < 6 ? .3 + .1 * i : .8) * (fade - 1 - i) / fade, "Stop All fades out, holding the source's last sample past its end");
            for (int i = fade * 2; i < (fade + 4) * 2; ++i) near(out[i], 0, "silence after the fade");
        }},
        {"show end stops all voices", [] {
            auto p = show(); p->duration = 4; p->clips[0].duration = 4; p->clips[0].loop = true;
            Transport t; t.configure(p); play(t); std::vector<float> out; render(t, 12, out);
            expect(t.state() == State::Ended && t.position() == 4, "show end boundary"); near(out[8], .5 * (fade - 1) / fade, "async fades out at project end");
            expect(t.asyncVoices() == 0, "project end clears voices"); render(t, fade, out); near(out[(fade - 8) * 2], 0, "async silent after the fade");
        }},
        {"playhead parks past the end without playing", [] {
            auto p = show(); p->duration = 4; p->clips[0].duration = 4;
            Transport t; t.configure(p, 9); expect(t.position() == 9, "arming keeps a playhead past the end");
            t.command({Action::Seek, 12}); std::vector<float> out; render(t, 2, out);
            expect(t.position() == 12 && t.state() == State::Paused, "seek parks past the end");
            play(t); render(t, 2, out); expect(t.position() == 12 && t.state() != State::Playing, "play refuses past the end");
            // Seeking back and playing in one queue runs from the new position.
            t.command({Action::Seek, 1}); play(t); render(t, 1, out); expect(t.state() == State::Playing && t.position() == 2, "queued seek then play");
        }},
        {"seek past the end while playing still fires the final cue", [] {
            auto p = show(); p->duration = 4; p->clips[0].duration = 4; p->markers.push_back({"final", "Final", 4, true, MidiTiming::Arrival, {0xfc}});
            Transport t; t.configure(p); play(t); std::vector<float> out; render(t, 1, out);
            t.command({Action::Seek, 50}); render(t, 1, out);
            expect(t.state() == State::Held && t.position() == 4, "final hold reached after seeking past the end");
            MidiEvent e; expect(t.takeMidi(e), "final cue MIDI delivered");
        }},
        {"a non-hold cue one sample before the end fires, also from Play on it", [] {
            auto p = show(); p->duration = 5; p->clips[0].duration = 4; p->markers.push_back({"last", "Last", 4, false, MidiTiming::Arrival, {0xfc}});
            Transport t; t.configure(p); play(t); std::vector<float> out; render(t, 8, out); MidiEvent e;
            expect(t.takeMidi(e) && t.state() == State::Ended && t.position() == 5, "played through: the cue fires, then the show ends");
            t.configure(p, 4); play(t); render(t, 2, out); expect(t.takeMidi(e) && t.state() == State::Ended, "play on the cue fires it");
        }},
        {"mixing clamps overload and reports clipping", [] {
            auto p = show(false); p->clips[0].gain = 4;
            Transport t; t.configure(p); play(t); std::vector<float> out; render(t, 5, out);
            near(out[8], 1, "output is bounded"); expect(t.clipped(), "overload visible to UI");
        }},
        {"final hold can resume into end of show", [] {
            auto p = show(); p->duration = 4; p->clips[0].duration = 4;
            p->markers.push_back({"final", "Final", 4, true, CueTiming::Resume, {0xfc}, {{"POST", "http://localhost/stop", "{}"}}, GrandMA3Goto{"1", 1}});
            Transport t; t.configure(p); play(t); std::vector<float> out; render(t, 10, out); expect(t.state() == State::Held && t.position() == 4, "final hold reached");
            play(t); render(t, 1, out); expect(t.state() == State::Ended && t.asyncVoices() == 0, "resume ends the show"); MidiEvent e; expect(t.takeMidi(e), "final resume MIDI delivered");
            CueEvent h; expect(t.takeHttp(h) && h.time == 4 && h.epoch == t.epoch(), "final HTTP cue remains deliverable after show end");
            expect(t.takeOsc(h) && h.time == 4 && h.epoch == t.epoch(), "final OSC cue remains deliverable after show end");
        }},
        {"mono constant-power pan and a disconnected leg", [] {
            auto p = show(false); auto source = std::make_shared<AudioData>(*p->clips[0].audio); source->mono = true; p->clips[0].audio = source;
            p->tracks[0].pan = -1; p->tracks[0].right = -1;
            Transport t; t.configure(p); play(t); std::vector<float> out; render(t, 1, out, 4);
            near(out[0], .1, "mono hard left full gain"); near(out[1], 0, "disconnected leg"); near(out[2], 0, "unrouted channel"); near(out[3], 0, "unrouted channel");
        }},
        {"muting an async track does not restart its source", [] {
            auto p = show(); p->tracks[0].muted = true;
            Transport t; t.configure(p); play(t); std::vector<float> out; render(t, 3, out); expect(t.asyncVoices() == 1, "muted source still advances"); near(out[0], 0, "mute is silent");
        }},
        {"async picture clips keep a silent source clock through holds", [] {
            auto p = show(false); p->tracks.push_back({"v", "Video", true, true}); p->markers.push_back({"hold", "Hold", 3, true});
            Clip picture; picture.id = "picture"; picture.track = 1; picture.duration = 20; picture.offset = 2; picture.videoLength = 8; p->clips.push_back(picture);
            Transport t; t.configure(p); expect(t.asyncSource(1) == Transport::dormantSource, "dormant before play");
            play(t); std::vector<float> out; render(t, 5, out);
            near(out[0], .1, "the picture clock adds no sound"); near(out[4], .3, "only the audio clip is mixed");
            expect(t.state() == State::Held && t.position() == 3 && t.asyncSource(1) == 7, "picture source advances while held");
            expect(t.asyncVoices() == 1, "a running picture counts as async activity");
            render(t, 2, out); expect(t.asyncSource(1) == Transport::finishedSource && t.asyncVoices() == 0, "one-shot picture finishes at source end");
            play(t); render(t, 1, out); expect(t.asyncSource(1) == Transport::finishedSource, "a finished picture does not restart on resume");
        }},
        {"async picture loops survive seeks and clear on Stop All", [] {
            auto p = show(false); p->tracks.push_back({"v", "Video", true, true}); p->markers.push_back({"hold", "Hold", 3, true});
            Clip picture; picture.id = "picture"; picture.track = 1; picture.duration = 20; picture.offset = 2; picture.videoLength = 8; picture.loop = true; p->clips.push_back(picture);
            Transport t; t.configure(p); play(t); std::vector<float> out; render(t, 10, out);
            expect(t.asyncSource(1) == 6, "picture loop wraps to its source-in point");
            t.command({Action::Seek, 10}); render(t, 0, out); expect(t.asyncSource(1) == 6, "an interior seek keeps the picture clock");
            t.command({Action::StopAll}); render(t, 0, out); expect(t.asyncSource(1) == Transport::dormantSource && t.asyncVoices() == 0, "Stop All clears it");
            p->tracks[1].async = false; t.configure(p); play(t); render(t, 4, out);
            expect(t.asyncSource(1) == Transport::dormantSource && t.asyncVoices() == 0, "ordinary picture layers have no clock");
        }},
        {"mixing overload remains bounded on a held async track", [] {
            auto p = show(); p->clips[0].gain = 4; p->markers.push_back({"hold", "Hold", 3, true});
            Transport t; t.configure(p); play(t); std::vector<float> out; render(t, 5, out);
            expect(t.state() == State::Held && t.position() == 3, "overload does not disturb hold timing");
            near(out[8], 1, "output is bounded"); expect(t.clipped(), "overload visible to UI");
        }},
        {"large unsorted timelines schedule boundaries without fixed capacities", [] {
            auto p = show(false); p->clips.clear(); p->duration = frames(48 * 3600);
            for (int i = 700; i >= 0; --i) {
                Clip c; c.track = 0; c.start = i * 2; c.duration = 1; c.audio = audio({.1f, 0.f}); p->clips.push_back(c);
                p->markers.push_back({"m", "Cue", i * 2, false, MidiTiming::Arrival, {0xfa}});
            }
            Transport t; t.configure(p); play(t); std::vector<float> out(2804);
            checkedRender(t, out.data(), 1402, 2);
            for (int i = 0; i < 701; ++i) { near(out[i * 4], .1, "scheduled clip onset"); near(out[i * 4 + 2], 0, "exclusive clip end"); }
            MidiEvent event; int count = 0;
            while (t.takeMidi(event)) { expect(event.time == count * 2, "unsorted markers delivered in time order"); ++count; }
            expect(count == 701 && !t.eventOverflow(), "large cue group delivered");
            t.command({Action::Seek, 200}); checkedRender(t, out.data(), 1, 2); near(out[0], .1, "seek rebuilds active set");
            p = show(false); p->markers.assign(2000, {"m", "Cue", 0, false, CueTiming::Arrival, {0xfa}, {{"POST", "http://localhost/test", "{}"}}, GrandMA3Goto{"1", 1}});
            t.configure(p); play(t); checkedRender(t, out.data(), 1, 2); count = 0;
            while (t.takeMidi(event)) ++count;
            expect(count == 2000 && !t.eventOverflow(), "MIDI capacity scales to simultaneous project cues");
            expect(!t.takeHttpOverflow(), "HTTP capacity scales to simultaneous project cues");
            expect(!t.takeOscOverflow(), "OSC capacity scales to simultaneous project cues");
            // A second pass with deliberately stalled network consumers must leave MIDI and audio alone.
            t.command({Action::Seek, 0}); checkedRender(t, out.data(), 1, 2);
            count = 0; while (t.takeMidi(event)) ++count;
            expect(count == 2000 && !t.eventOverflow() && t.state() == State::Playing, "HTTP overflow leaves MIDI and playback running");
            expect(t.takeHttpOverflow() && !t.takeHttpOverflow(), "HTTP overflow is reported once");
            expect(t.takeOscOverflow() && !t.takeOscOverflow(), "OSC overflow is reported once");
            t.disarm();
            expect(!t.takeOsc(event), "disarm discards queued OSC");
        }},
        {"disk read-ahead rotates safely with no callback reads or allocations", [] {
            auto storage = std::make_shared<PatternStorage>(frames(48 * 3600));
            auto p = show(false); p->duration = storage->length(); p->clips[0].duration = p->duration; p->clips[0].audio = diskAudio(storage);
            Transport t; t.configure(p); play(t); std::vector<float> out(1024 * 2);
            for (int block = 0; block < 128; ++block) {
                checkedRender(t, out.data(), 1024, 2);
                for (int i = 0; i < 1024; ++i) near(out[i * 2], PatternStorage::value(block * 1024 + i), "disk audio matches exact source frame");
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            expect(t.bufferWaits() == 0, "read-ahead keeps up with callback blocks");
            expect(!storage->callbackReads.load(), "disk access never runs on callback thread");
            expect(storage->reads.load() < 24, "disk reads occur per block rather than sample");
        }},
        {"cache miss waits without advancing any track and recovers at exact seek frame", [] {
            auto storage = std::make_shared<PatternStorage>(frames(48 * 3600));
            auto p = show(false); p->duration = storage->length(); p->clips[0].duration = p->duration; p->clips[0].audio = diskAudio(storage);
            auto companion = p->clips[0]; companion.audio = audio({.1f, .2f, .3f, .4f}); companion.loop = true; p->clips.push_back(companion);
            Transport t; t.configure(p); play(t); float out[2]; checkedRender(t, out, 1, 2);
            storage->delay.store(30);
            const Frame destination = frames(30 * 3600) + 123;
            t.command({Action::Seek, destination}); checkedRender(t, out, 1, 2);
            expect(t.position() == destination && t.bufferWaits() == 0, "seek miss freezes sample clock without counting a wait");
            near(out[0], (PatternStorage::value(1) + .2) * (fade - 1) / fade, "all tracks wait together; only the old frames fade out");
            for (int i = 0; i < 1000 && t.position() == destination; ++i) {
                std::this_thread::sleep_for(std::chrono::milliseconds(1)); checkedRender(t, out, 1, 2);
            }
            expect(t.position() == destination + 1, "buffering recovers");
            std::vector<float> after(fade * 2); checkedRender(t, after.data(), fade, 2);
            near(after[(fade - 1) * 2], PatternStorage::value(destination + fade) + .1 * (1 + (destination + fade) % 4), "recovery skips no samples on either track");
            expect(!storage->callbackReads.load(), "seek never reads disk on callback");
        }},
        {"gap policy keeps show time running and returns the late track in sync", [] {
            auto storage = std::make_shared<PatternStorage>(frames(48 * 3600));
            auto p = show(false); p->duration = storage->length(); p->clips[0].duration = p->duration; p->clips[0].audio = diskAudio(storage);
            auto companion = p->clips[0]; companion.audio = audio({.1f, .2f, .3f, .4f}); companion.loop = true; p->clips.push_back(companion);
            Transport t; t.setLateAudio(LateAudio::Gap); t.configure(p); play(t); float out[2]; checkedRender(t, out, 1, 2);
            storage->delay.store(30);
            const Frame destination = frames(30 * 3600) + 123;
            t.command({Action::Seek, destination}); checkedRender(t, out, 1, 2);
            expect(t.position() == destination + 1 && t.bufferWaits() == 0 && t.audioGaps() == 0, "a seek miss leaves an uncounted gap instead of freezing");
            near(out[0], (PatternStorage::value(1) + .2) * (fade - 1) / fade + .1 * (1 + destination % 4) / fade, "the resident track keeps playing on time");
            std::this_thread::sleep_for(std::chrono::milliseconds(200)); // The late block arrives.
            std::vector<float> after(fade * 2 * 2); checkedRender(t, after.data(), fade * 2, 2);
            const Frame last = destination + fade * 2;
            near(after[(fade * 2 - 1) * 2], PatternStorage::value(last) + .1 * (1 + last % 4), "the late track returns at show time, not where it stopped");
            t.setLateAudio(LateAudio::Freeze); expect(t.lateAudio() == LateAudio::Freeze, "policy switches live");
            expect(!storage->callbackReads.load(), "gaps never read disk on callback");
        }},
        {"the seek grace ends at its frame, not at the next callback", [] {
            auto storage = std::make_shared<PatternStorage>(frames(48 * 3600));
            auto p = show(false); p->duration = storage->length(); p->clips[0].duration = p->duration; p->clips[0].audio = diskAudio(storage);
            Transport t; t.setLateAudio(LateAudio::Gap); t.configure(p); play(t);
            storage->delay.store(300); // The sought block stays late for the whole test.
            t.command({Action::Seek, frames(30 * 3600)}); std::vector<float> out(2048 * 2);
            for (int i = 0; i < 5; ++i) checkedRender(t, out.data(), 2048, 2);
            expect(t.audioGaps() == 0, "gaps inside the grace are not counted");
            checkedRender(t, out.data(), 2048, 2); // Frames 10240-12287 straddle the 12000-frame grace.
            expect(t.audioGaps() == 1, "a gap past the grace counts even mid-callback");
        }},
        {"under Freeze, cues and holds wait for their audio", [] {
            auto storage = std::make_shared<PatternStorage>(frames(48 * 3600));
            auto p = show(false); p->duration = storage->length(); p->clips[0].duration = p->duration; p->clips[0].audio = diskAudio(storage);
            const Frame cue = frames(30 * 3600), hold = frames(31 * 3600);
            p->markers.push_back({"cue", "Cue", cue, false, MidiTiming::Arrival, {0x90, 60, 100}});
            p->markers.push_back({"hold", "Hold", hold, true, MidiTiming::Resume, {0x90, 61, 100}});
            Transport t; t.configure(p); std::vector<float> out(64 * 2); MidiEvent event;
            storage->delay.store(60); // Every block read from here on is late.
            t.command({Action::Seek, cue}); play(t);
            checkedRender(t, out.data(), 16, 2);
            expect(t.position() == cue && !t.takeMidi(event), "a cue at an uncached place waits with the audio");
            for (int i = 0; i < 400 && t.position() == cue; ++i) { std::this_thread::sleep_for(std::chrono::milliseconds(1)); checkedRender(t, out.data(), 16, 2); }
            int cues = 0; while (t.takeMidi(event)) cues += event.marker == 0;
            expect(t.position() > cue && cues == 1, "the cue goes out once, with its first audio frame");
            // Audio stops at a hold, so reaching one needs no audio; continuing from it does, and the hold's
            // resume cue waits for that audio instead of going out while the show is still frozen.
            t.command({Action::Seek, hold}); play(t);
            checkedRender(t, out.data(), 16, 2);
            expect(t.state() == State::Held && t.position() == hold, "the hold is taken at once");
            play(t); checkedRender(t, out.data(), 16, 2);
            expect(t.position() == hold && !t.takeMidi(event), "the resume cue waits while the audio after the hold loads");
            for (int i = 0; i < 400 && t.position() == hold; ++i) { std::this_thread::sleep_for(std::chrono::milliseconds(1)); checkedRender(t, out.data(), 16, 2); }
            int resumes = 0; while (t.takeMidi(event)) resumes += event.marker == 1;
            expect(t.position() > hold && resumes == 1, "continuing sends the resume cue once");
        }},
        {"revoked agent commands are dropped, applied ones are kept, and an emergency stop always lands", [] {
            auto p = show(false); p->duration = 2000;
            Transport t; t.configure(p); std::vector<float> out(64 * 2);
            // A session's queued commands are dropped once it is revoked; the operator's are not.
            t.command({Action::Seek, 500, CommandSource::ChatAgent, t.chatAgentEpoch()});
            t.command({Action::Play, 0, CommandSource::ChatAgent, t.chatAgentEpoch()});
            t.invalidateChatAgentCommands();
            t.command({Action::Seek, 300, CommandSource::Operator, 0});
            checkedRender(t, out.data(), 16, 2);
            expect(t.position() == 300 && t.state() == State::Paused, "revoked chat seek and play are dropped");
            expect(t.commandsApplied() == 3, "dropped commands still count as handled");
            // Revoking one domain leaves the other's commands alone.
            t.command({Action::Play, 0, CommandSource::ExternalAgent, t.externalAgentEpoch()});
            t.invalidateChatAgentCommands();
            checkedRender(t, out.data(), 16, 2);
            expect(t.state() == State::Playing, "an external client's play survives revoking the chat");
            // Nothing applied is undone: playback an agent started keeps going after its session ends.
            t.invalidateAllAgentCommands();
            const Frame playing = t.position();
            checkedRender(t, out.data(), 16, 2);
            expect(t.state() == State::Playing && t.position() > playing, "revocation does not stop or rewind playback");
            // A new command from the agent carries the new epoch and works.
            t.command({Action::Pause, 0, CommandSource::ChatAgent, t.chatAgentEpoch()});
            checkedRender(t, out.data(), 16, 2);
            expect(t.state() == State::Paused, "commands after revocation use the new epoch");
            // Emergency Stop All (a full queue): queued commands are moot except the last seek, and nothing
            // but Stop All is accepted until it lands.
            play(t); checkedRender(t, out.data(), 16, 2);
            t.command({Action::Seek, 900, CommandSource::Operator, 0});
            t.command({Action::Play, 0, CommandSource::Operator, 0});
            t.requestStopAll();
            expect(t.stopAllPending() && !t.command({Action::Play, 0, CommandSource::Operator, 0}), "only Stop All is queued while one is pending");
            checkedRender(t, out.data(), 16, 2);
            expect(!t.stopAllPending() && t.state() == State::Stopped && t.position() == 900, "emergency stop lands at the last seek");
            // A seek past the end queued while playing still stops at the end (the controller predicts the same).
            play(t); checkedRender(t, out.data(), 16, 2);
            t.command({Action::Seek, 5000, CommandSource::Operator, 0}); t.requestStopAll(); checkedRender(t, out.data(), 16, 2);
            expect(t.state() == State::Stopped && t.position() == 2000, "a playing seek past the end lands at the end");
        }},
        {"arming: a rejected show keeps the armed one, nothing plays unarmed", [] {
            Transport t; expect(!t.armed(), "a new transport is not armed");
            std::vector<float> out; render(t, 4, out); expect(out[0] == 0 && t.state() == State::Stopped, "unarmed renders silence");
            t.configure(show()); expect(t.armed(), "configure arms");
            auto invalid = show(); invalid->duration = 0;
            try { t.configure(invalid); expect(false, "invalid show accepted"); } catch (const std::invalid_argument&) {}
            expect(t.armed(), "a show rejected before loading leaves the armed one"); play(t); render(t, 1, out); near(out[0], .1, "and it still plays");
        }},
        {"late sources count as waits or gaps only outside the seek grace", [] {
            for (const auto policy : {LateAudio::Freeze, LateAudio::Gap}) {
                auto storage = std::make_shared<PatternStorage>(frames(48 * 3600));
                auto p = show(false); p->duration = storage->length(); p->clips[0].duration = p->duration; p->clips[0].audio = diskAudio(storage);
                Transport t; t.setLateAudio(policy); t.configure(p); play(t);
                // Playing faster than a slow disk reads drains the read-ahead during steady playback.
                storage->delay.store(50); std::vector<float> out(AudioBuffer::blockFrames * 2);
                for (int i = 0; i < 8 && !(t.bufferWaits() || t.audioGaps()); ++i) checkedRender(t, out.data(), AudioBuffer::blockFrames, 2);
                expect(policy == LateAudio::Freeze ? t.bufferWaits() > 0 && !t.audioGaps() : t.audioGaps() > 0 && !t.bufferWaits(), "a steady-state miss is counted");
            }
        }},
        {"disk async loop keeps offset through hold, pause, seek, and Stop All", [] {
            auto storage = std::make_shared<PatternStorage>(17003);
            auto p = show(); p->clips[0].audio = diskAudio(storage); p->clips[0].offset = 8131; p->clips[0].loop = true;
            p->markers.push_back({"hold", "Hold", 0, true}); Transport t; t.configure(p); play(t);
            std::vector<float> out(40000 * 2); checkedRender(t, out.data(), 40000, 2);
            for (Frame i = 0; i < 40000; ++i) near(out[i * 2], PatternStorage::value(8131 + i % (17003 - 8131)), "loop wraps to source in");
            expect(t.state() == State::Held && t.position() == 0 && t.asyncVoices() == 1, "async hold continues on disk");
            t.command({Action::Pause}); checkedRender(t, out.data(), 1, 2);
            t.command({Action::Seek, 10}); checkedRender(t, out.data(), 1, 2);
            near(out[0], PatternStorage::value(8131 + 40001 % (17003 - 8131)), "interior seek retains async cursor");
            t.command({Action::StopAll}); checkedRender(t, out.data(), fade + 1, 2); near(out[fade * 2], 0, "disk voice stops after its fade");
            near(out[0], PatternStorage::value(8131 + 40002 % (17003 - 8131)) * (fade - 1) / fade, "disk voice fades out");
            expect(!storage->callbackReads.load() && !t.bufferWaits(), "short loop is fully prebuffered");
        }},
        {"disk crossfades span blocks, follow held picture clocks and invalidate on edit", [] {
            auto storage = std::make_shared<PatternStorage>(32011);
            auto p = show(); p->duration = frames(60); p->tracks.push_back({"v", "Video", true, true});
            auto& audioClip = p->clips[0]; audioClip.audio = diskAudio(storage); audioClip.offset = 1021;
            audioClip.loop = audioClip.crossfade = true; audioClip.duration = p->duration;
            Clip video = audioClip; video.id = "video"; video.track = 1; video.videoLength = storage->length(); p->clips.push_back(video);
            const Frame at = 1000000, span = 32011 - 1021;
            p->markers.push_back({"hold", "Hold", at, true});
            Transport t; std::vector<float> out(80000 * 2);
            for (Frame overlap : {12700, 8600, 0}) {
                for (auto& clip : p->clips) { clip.crossfade = overlap > 0; if (overlap) clip.crossfadeLength = overlap; }
                const Frame period = span - overlap;
                const auto source = [&](Frame local) { return 1021 + overlap + (local - span) % period; };
                t.configure(p, at); play(t);
                const Frame untilWrap = storage->length() - source(at);
                checkedRender(t, out.data(), static_cast<unsigned>(untilWrap), 2);
                expect(t.asyncSource(1) == 1021 + overlap, "the published cursor is wrapped even at a callback boundary");
                checkedRender(t, out.data() + untilWrap * 2, static_cast<unsigned>(80000 - untilWrap), 2);
                for (Frame i = 0; i < 80000; ++i) {
                    const Frame tail = source(at + i), remaining = storage->length() - tail;
                    double expected = PatternStorage::value(tail);
                    if (remaining < overlap) expected += (PatternStorage::value(tail - period) - expected) * (1. - double(remaining) / overlap);
                    near(out[i * 2], expected, "read-ahead contains the correct overlap after re-arming");
                }
                expect(t.position() == at && t.state() == State::Held && t.asyncSource(1) == source(at + 80000), "held audio and video advance together");
                t.command({Action::Seek, 100}); checkedRender(t, out.data(), 16, 2);
                expect(t.asyncSource(1) == source(at + 80016), "interior seek keeps the crossfaded loop phase");
                expect(!storage->callbackReads && !t.audioReadFailed() && !t.bufferWaits(), "blending avoids callback I/O and waits");
            }
        }},
        {"unreadable disk cache is reported outside the callback", [] {
            auto storage = std::make_shared<PatternStorage>(frames(10)); storage->fail.store(true);
            auto p = show(false); p->clips[0].audio = diskAudio(storage);
            Transport t; t.configure(p); expect(t.audioReadFailed(), "pre-roll reports storage failure");
            play(t); float out[2]; checkedRender(t, out, 1, 2); near(out[0], 0, "failure does not emit garbage");
            expect(t.position() == 0 && !storage->callbackReads.load(), "failure never advances or accesses disk on callback");
        }},
        {"disk clip replays without a miss after seeking back before it", [] {
            auto storage = std::make_shared<PatternStorage>(frames(60));
            auto p = show(false); p->duration = frames(120); p->clips[0].start = 1000; p->clips[0].duration = storage->length(); p->clips[0].audio = diskAudio(storage);
            Transport t; t.configure(p); play(t); std::vector<float> out(512 * 2);
            for (int block = 0; block < 100; ++block) { checkedRender(t, out.data(), 512, 2); std::this_thread::sleep_for(std::chrono::milliseconds(1)); }
            const auto waits = t.bufferWaits();
            t.command({Action::Seek, 0}); checkedRender(t, out.data(), 1, 2);
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
            checkedRender(t, out.data(), 512, 2); checkedRender(t, out.data(), 512, 2);
            expect(t.bufferWaits() == waits, "seek back re-reads the clip entry before it is needed");
            near(out[(1000 - 513) * 2], PatternStorage::value(0), "replay starts at the source-in frame");
            expect(!storage->callbackReads.load(), "retargeting never reads disk on callback");
        }},
        {"re-arming keeps resident read-ahead for unchanged disk clips", [] {
            auto storage = std::make_shared<PatternStorage>(frames(60));
            auto p = show(false); p->duration = frames(120); p->clips[0].duration = storage->length(); p->clips[0].audio = diskAudio(storage);
            Transport t; t.configure(p); const auto reads = storage->reads.load(); expect(reads > 0, "first arm prebuffers");
            auto edited = std::make_shared<Show>(*p); edited->markers.push_back({"m", "Cue", frames(90), true});
            t.configure(edited); expect(storage->reads.load() == reads, "unchanged clip performs no new reads");
            play(t); std::vector<float> out(64 * 2); checkedRender(t, out.data(), 64, 2);
            for (int i = 0; i < 64; ++i) near(out[i * 2], PatternStorage::value(i), "reused read-ahead plays the entry");
            expect(t.bufferWaits() == 0 && !storage->callbackReads.load(), "reuse never misses");
            edited = std::make_shared<Show>(*edited); edited->clips[0].offset = 10; t.configure(edited);
            expect(storage->reads.load() > reads, "changed offset prebuffers again");
            play(t); checkedRender(t, out.data(), 64, 2); near(out[0], PatternStorage::value(10), "new offset plays");
            const auto moved = storage->reads.load(); t.configure(edited, frames(30));
            expect(storage->reads.load() > moved, "a non-resident entry prebuffers"); expect(t.bufferWaits() == 0, "re-arm resets wait count");
        }},
        {"transient read failures retry, then recover without latching", [] {
            auto storage = std::make_shared<PatternStorage>(frames(48 * 3600));
            auto p = show(false); p->duration = storage->length(); p->clips[0].duration = p->duration; p->clips[0].audio = diskAudio(storage);
            Transport t; t.configure(p); play(t); float out[2]; checkedRender(t, out, 1, 2);
            storage->fail.store(true);
            const Frame destination = frames(20 * 3600);
            t.command({Action::Seek, destination});
            // Bounded by wall-clock time, well inside the retry window: sleeps overshoot on loaded CI runners.
            const auto started = std::chrono::steady_clock::now();
            while (t.readRetries() < 3 && std::chrono::steady_clock::now() - started < AudioBuffer::retryWindow / 2) {
                checkedRender(t, out, 1, 2); std::this_thread::sleep_for(std::chrono::milliseconds(2));
            }
            checkedRender(t, out, 1, 2);
            expect(t.position() == destination && t.readRetries() >= 3 && !t.audioReadFailed(), "a locked file waits and retries");
            storage->fail.store(false);
            for (int i = 0; i < 1000 && t.position() == destination; ++i) { std::this_thread::sleep_for(std::chrono::milliseconds(1)); checkedRender(t, out, 1, 2); }
            expect(t.position() == destination + 1 && !t.audioReadFailed(), "playback resumes once the file is readable");
            std::vector<float> after(fade * 2); checkedRender(t, after.data(), fade, 2);
            near(after[(fade - 1) * 2], PatternStorage::value(destination + fade), "recovery resumes at the exact frame");
        }},
        {"persistent read failures latch after the retry window; changed sources latch at once", [] {
            for (const bool sourceChanged : {false, true}) {
                auto storage = std::make_shared<PatternStorage>(frames(48 * 3600));
                auto p = show(false); p->duration = storage->length(); p->clips[0].duration = p->duration; p->clips[0].audio = diskAudio(storage);
                Transport t; t.configure(p); play(t); float out[2]; checkedRender(t, out, 1, 2);
                (sourceChanged ? storage->changed : storage->fail).store(true);
                t.command({Action::Seek, frames(20 * 3600)}); checkedRender(t, out, 1, 2);
                const auto started = std::chrono::steady_clock::now();
                while (!t.audioReadFailed() && std::chrono::steady_clock::now() - started < std::chrono::seconds(4))
                    std::this_thread::sleep_for(std::chrono::milliseconds(5));
                const auto elapsed = std::chrono::steady_clock::now() - started;
                expect(t.audioReadFailed(), "unrecoverable reads are reported");
                expect(sourceChanged ? elapsed < std::chrono::milliseconds(500) : elapsed >= AudioBuffer::retryWindow - std::chrono::milliseconds(100),
                    sourceChanged ? "changed source fails without retrying" : "transient failures retry for the full window");
            }
        }},
        {"a single connected leg carries the whole source", [] {
            auto p = show(false); p->tracks[0].left = 1; p->tracks[0].right = -1; p->tracks[0].pan = .7;
            auto stereo = std::make_shared<AudioData>(); stereo->samples = {.2f, .4f}; p->clips[0].audio = stereo; p->clips[0].loop = true;
            Transport t; t.configure(p); play(t); float out[2]; checkedRender(t, out, 1, 2);
            near(out[0], 0, "disconnected leg stays silent"); near(out[1], .3, "stereo sums to mono at full level, ignoring pan");
            auto mono = audio({.5f}); mono->mono = true; p->clips[0].audio = mono; p->tracks[0].left = -1; p->tracks[0].right = 0;
            t.configure(p); play(t); checkedRender(t, out, 1, 2); near(out[0], .5, "mono source keeps full level on one leg");
        }},
        {"non-finite samples are silenced and flagged", [] {
            auto p = show(false); p->clips[0].audio = audio({std::nanf(""), .25f});
            auto companion = p->clips[0]; companion.audio = audio({.25f}); companion.loop = true; p->clips.push_back(companion);
            Transport t; t.configure(p); play(t); float out[4]; checkedRender(t, out, 2, 2);
            near(out[0], 0, "NaN never reaches the device"); expect(t.clipped(), "NaN latches the overload indicator");
            near(out[2], .5, "following samples mix normally");
        }},
        {"cached envelope segments and pan gains match per-sample evaluation", [] {
            auto p = show(); p->duration = 4000; p->clips[0].duration = 4000; p->clips[0].loop = true;
            auto source = audio({.5f}); source->mono = true; p->clips[0].audio = source;
            p->clips[0].volume.points = {{100, 0, CurveShape::Curve, .6}, {1100, 1, CurveShape::Hold}, {1101, .2, CurveShape::SCurve, -.4}, {1150, .25, CurveShape::SCurve, .8}, {3000, .75}};
            p->clips[0].balance.points = {{0, -1}, {2000, 1}, {2500, -.5}};
            const auto expected = [&](Frame local) {
                const double pan = std::clamp(p->clips[0].balance.at(local, 0), -1., 1.), gain = .5 * p->clips[0].volume.at(local, 1);
                return std::pair{gain * std::cos((pan + 1.) * 0.7853981633974483), gain * std::sin((pan + 1.) * 0.7853981633974483)};
            };
            const auto check = [&](const std::vector<float>& out, Frame from, Frame count) {
                for (Frame f = 0; f < count; ++f) {
                    const auto [left, right] = expected(from + f);
                    expect(std::abs(out[f * 2] - left) < 1e-4 && std::abs(out[f * 2 + 1] - right) < 1e-4, "automation matches Envelope::at");
                }
            };
            Transport t; t.configure(p); play(t); std::vector<float> out(4000 * 2);
            checkedRender(t, out.data(), 3990, 2); check(out, 0, 3990);
            t.command({Action::Seek, 1090}); checkedRender(t, out.data(), 200, 2); check(out, 1090, 200);
        }},
        {"cut voices fade out and mid-source voices fade in without moving show time", [] {
            auto ramp = std::make_shared<AudioData>(); for (int i = 0; i < 1000; ++i) ramp->samples.insert(ramp->samples.end(), {i / 1000.f, i / 1000.f});
            const auto out = [](Frame k) { return 1. - static_cast<double>(std::min<Frame>(k + 1, fade)) / fade; }; // Release gain k frames after a cut.
            const auto in = [](Frame k) { return static_cast<double>(std::min<Frame>(k + 1, fade)) / fade; }; // Attack gain k frames after a start.
            auto p = show(false); p->duration = 2000; p->clips[0].duration = 800; p->clips[0].audio = ramp; p->markers.push_back({"hold", "Hold", 100, true});
            Transport t; t.configure(p); play(t); std::vector<float> buffer(400 * 2);
            const auto check = [&](Frame count, const std::function<double(Frame)>& expected, const char* message) {
                checkedRender(t, buffer.data(), static_cast<unsigned>(count), 2);
                for (Frame k = 0; k < count; ++k) near(buffer[k * 2], expected(k), message);
            };
            check(400, [&](Frame k) { return k < 100 ? k / 1000. : (k - 100 < fade ? k / 1000. * out(k - 100) : 0.); }, "hold fades normal audio out past the marker");
            expect(t.position() == 100 && t.state() == State::Held, "fade leaves the hold in place");
            play(t); check(200, [&](Frame k) { return (100 + k) / 1000. * in(k); }, "resume from a hold fades in");
            t.command({Action::Pause}); check(200, [&](Frame k) { return k < fade ? (300 + k) / 1000. * out(k) : 0.; }, "manual pause fades out");
            expect(t.position() == 300, "fade leaves paused show time in place");
            play(t); check(200, [&](Frame k) { return (300 + k) / 1000. * in(k); }, "resume from a pause fades in");
            t.command({Action::Seek, 200}); check(200, [&](Frame k) { return (k < fade ? (500 + k) / 1000. * out(k) : 0.) + (200 + k) / 1000. * in(k); }, "a seek crossfades the jump");
            t.command({Action::Seek, 600});
            check(300, [&](Frame k) { return (k < fade ? (400 + k) / 1000. * out(k) : 0.) + (600 + k) / 1000. * (k < 200 ? in(k) : out(k - 200)); },
                "a clip cut by its timeline end fades out past it");
            expect(t.position() == 900, "fades never move show time");
        }},
        {"playback across an untouched split matches the unsplit clip", [] {
            // Steps drive both transports alike; their output is compared sample by sample.
            using Steps = std::function<void(const std::function<void(Action, Frame)>&, const std::function<void(unsigned)>&)>;
            const Steps through = [](const auto& send, const auto& run) { send(Action::Play, 0); run(700); run(18000); };
            const auto compare = [](const std::string& name, const std::shared_ptr<Show>& p, Frame cut, const Steps& steps, LateAudio policy = LateAudio::Freeze) {
                Transport whole, halves; whole.setLateAudio(policy); halves.setLateAudio(policy);
                whole.configure(p); halves.configure(splitShow(*p, cut)); std::vector<float> a, b;
                steps([&](Action action, Frame position) { whole.command({action, position}); halves.command({action, position}); },
                    [&](unsigned count) {
                        a.assign(count * 2, 0); b.assign(count * 2, 0);
                        checkedRender(whole, a.data(), count, 2); checkedRender(halves, b.data(), count, 2);
                        expect(whole.position() == halves.position() && whole.state() == halves.state(), "a split leaves show time alone");
                        for (std::size_t i = 0; i < a.size(); ++i) if (std::abs(a[i] - b[i]) > 1e-5)
                            throw std::runtime_error(name + ", frame " + std::to_string(i / 2) + ": unsplit " + std::to_string(a[i]) + ", split " + std::to_string(b[i]));
                    });
                expect(!whole.clipped() && !halves.clipped(), name.c_str()); // Clamped output would hide a mismatch.
                expect(!whole.bufferWaits() && !halves.bufferWaits() && !halves.audioGaps(), "both halves are read ahead");
            };
            for (const bool async : {false, true}) for (const bool disk : {false, true}) {
                const std::string kind = std::string(async ? "async " : "normal ") + (disk ? "disk" : "resident");
                const auto storage = std::make_shared<PatternStorage>(30000);
                const auto source = [&] {
                    auto p = show(async); p->duration = 25000; auto& c = p->clips[0]; c.duration = 20000; c.offset = 50;
                    c.audio = disk ? diskAudio(storage) : steady(30000); return p;
                };
                // Cuts inside a read-ahead block and exactly on a block boundary.
                for (const Frame cut : {Frame{10000}, 2 * AudioBuffer::blockFrames - 50}) compare(kind, source(), cut, through);
                auto p = source(); p->clips[0].gain = .7; p->clips[0].pan = -.3;
                compare(kind + " with a fixed gain and pan", p, 10000, through);
                p = source(); p->clips[0].volume.points = {{9900, 1}, {10100, .1}}; p->clips[0].balance.points = {{9950, -1}, {10020, .8}};
                compare(kind + " with steep automation across the cut", p, 10000, through);
                p = source(); p->clips[0].volume.points = {{9000, 1, CurveShape::Hold}, {10000, .2}, {10500, .9}};
                compare(kind + " with a level step on the cut", p, 10000, through);
                p = source(); auto other = p->clips[0]; other.id = "other"; other.gain = .5; p->clips.push_back(other); p->tracks.push_back(p->tracks[0]); other.track = 1; other.id = "third"; p->clips.push_back(other);
                compare(kind + " with several clips cut at once", p, 10000, through);
                expect(!storage->callbackReads.load(), "a split never reads disk on callback");
                if (async) continue; // A paused async clip runs on, apart from show time.
                compare(kind + " while still fading in", source(), 10000, [](const auto& send, const auto& run) { send(Action::Seek, 9950); run(1); send(Action::Play, 0); run(2000); });
                compare(kind + " from the cut", source(), 10000, [](const auto& send, const auto& run) { send(Action::Seek, 10000); send(Action::Play, 0); run(2000); });
                compare(kind + " paused on the cut", source(), 10000, [](const auto& send, const auto& run) {
                    send(Action::Play, 0); run(10000); send(Action::Pause, 0); run(300); send(Action::Play, 0); run(2000);
                });
                compare(kind + " paused and resumed on the cut between callbacks", source(), 10000, [](const auto& send, const auto& run) {
                    send(Action::Play, 0); run(10000); send(Action::Pause, 0); send(Action::Play, 0); run(2000);
                });
                p = source(); p->markers.push_back({"hold", "Hold", 10000, true});
                for (const auto policy : {LateAudio::Freeze, LateAudio::Gap})
                    compare(kind + " held on the cut", p, 10000, [](const auto& send, const auto& run) { send(Action::Play, 0); run(10400); send(Action::Play, 0); run(2000); }, policy);
            }
            auto p = show(); p->duration = 25000; p->clips[0].duration = 20000; p->clips[0].audio = steady(30000); p->markers.push_back({"hold", "Hold", 10000, true});
            compare("async held on the cut", p, 10000, [](const auto& send, const auto& run) { send(Action::Play, 0); run(12000); send(Action::Play, 0); run(2000); });
        }},
        {"only an unbroken continuation skips its immediate start", [] {
            const auto in = [](Frame k) { return static_cast<double>(std::min<Frame>(k + 1, fade)) / fade; };
            const auto source = [] {
                auto p = show(false); p->duration = 2000; p->clips[0].duration = 1000;
                auto data = std::make_shared<AudioData>(); data->samples.assign(8000, .25f); p->clips[0].audio = data;
                return splitShow(*p, 500);
            };
            std::vector<float> out(700 * 2);
            const auto start = [&](const std::shared_ptr<Show>& p, double expected, const char* message) {
                Transport t; t.configure(p, 500); play(t); checkedRender(t, out.data(), 1, 2); near(out[0], expected, message);
            };
            start(source(), .25 / fade, "the second half of a split starts mid-material");
            auto p = source(); p->clips.erase(p->clips.begin()); start(p, .25, "a clip trimmed onto a transient starts at once");
            p = source(); p->clips[1].offset += 7; start(p, .25, "so does one that jumps to another place in the source");
            p = source(); p->clips[0].duration -= 1; start(p, .25, "or has a gap before it");
            p = source(); p->clips[1].audio = std::make_shared<AudioData>(*p->clips[0].audio); start(p, .25, "or plays another source");
            p = source(); p->tracks.push_back(p->tracks[0]); p->clips[1].track = 1; start(p, .25, "or sits on another track");
            // A level changed on one half after splitting crossfades instead of stepping or doubling.
            p = source(); p->clips[1].gain = .4;
            Transport t; t.configure(p); play(t); checkedRender(t, out.data(), 700, 2);
            for (Frame k = 0; k < 200; ++k) near(out[(500 + k) * 2], .25 * (1 + (.4 - 1) * in(k)), "an edited level ramps across the cut");
        }},
        {"an async half that no longer lines up crossfades to its own source start", [] {
            auto p = show(); p->duration = 2000; p->clips[0].duration = 1000;
            auto ramp = std::make_shared<AudioData>(); for (int i = 0; i < 4000; ++i) ramp->samples.insert(ramp->samples.end(), {i / 5000.f, i / 5000.f});
            p->clips[0].audio = ramp; p->markers.push_back({"hold", "Hold", 100, true});
            Transport t; t.configure(splitShow(*p, 500)); play(t); std::vector<float> out(700 * 2);
            checkedRender(t, out.data(), 700, 2); play(t); checkedRender(t, out.data(), 700, 2);
            near(out[399 * 2], 1099 / 5000., "the first half ran on through the hold");
            for (Frame k = 0; k < 200; ++k) {
                const double in = static_cast<double>(std::min<Frame>(k + 1, fade)) / fade;
                near(out[(400 + k) * 2], (1100 + k) / 5000. * (1 - in) + (500 + k) / 5000. * in, "the jump back never doubles the level");
            }
        }},
        {"a one-shot ending mid-waveform ramps to silence instead of clicking", [] {
            const auto tail = [](Frame k) { return static_cast<double>(fade - 1 - std::min<Frame>(k, fade - 1)) / fade; }; // Gain k frames past the end.
            const auto ramp = [](Frame i) { return .5 + i / 2000.; };
            auto data = std::make_shared<AudioData>(); for (int i = 0; i < 1000; ++i) data->samples.insert(data->samples.end(), {static_cast<float>(ramp(i)), static_cast<float>(ramp(i))});
            auto p = show(false); p->duration = 3000; p->clips[0].duration = 2000; p->clips[0].audio = data;
            Transport t; t.configure(p); play(t); std::vector<float> out((1000 + fade + 10) * 2);
            checkedRender(t, out.data(), 1000 + fade + 10, 2);
            for (Frame k = 0; k < 1000; ++k) near(out[k * 2], ramp(k), "the source plays unaltered to its last frame");
            for (Frame k = 0; k < fade + 10; ++k) near(out[(1000 + k) * 2], ramp(999) * tail(k), "past its end the last frame ramps to silence");
            for (Frame k = 1000; k < 1000 + fade + 10; ++k) expect(std::abs(out[k * 2] - out[(k - 1) * 2]) <= ramp(999) / fade + 1e-5, "no step at the source end");
            // A cut shortly before the end: its release runs into the end and holds the last frame.
            t.configure(p); play(t); checkedRender(t, out.data(), 995, 2); t.command({Action::Pause});
            checkedRender(t, out.data(), fade + 5, 2);
            for (Frame k = 0; k < fade + 5; ++k) near(out[k * 2], ramp(std::min<Frame>(995 + k, 999)) * tail(k), "a release crossing the source end holds its last frame");
            // A streamed source ends the same way.
            auto storage = std::make_shared<PatternStorage>(1000); p->clips[0].audio = diskAudio(storage);
            t.configure(p); play(t); checkedRender(t, out.data(), 1000 + fade + 10, 2);
            near(out[999 * 2], PatternStorage::value(999), "the streamed source plays to its last frame");
            for (Frame k = 0; k < fade + 10; ++k) near(out[(1000 + k) * 2], PatternStorage::value(999) * tail(k), "a streamed one-shot ramps to silence");
        }},
        {"a release tail that misses on disk ends silently without waiting", [] {
            auto storage = std::make_shared<PatternStorage>(frames(60)); const Frame end = 4 * AudioBuffer::blockFrames;
            auto p = show(false); p->duration = 40000; p->clips[0].duration = end; p->clips[0].audio = diskAudio(storage);
            auto companion = p->clips[0]; companion.duration = 40000; companion.audio = audio({.25f}); companion.loop = true; p->clips.push_back(companion);
            Transport t; t.configure(p); storage->fail.store(true); play(t);
            std::vector<float> out((end + 8) * 2); checkedRender(t, out.data(), static_cast<unsigned>(end + 8), 2);
            near(out[(end - 1) * 2], PatternStorage::value(end - 1) + .25, "disk clip plays to its timeline end");
            for (Frame i = 0; i < 8; ++i) near(out[(end + i) * 2], .25, "a tail beyond resident blocks is silent");
            expect(t.position() == end + 8 && t.bufferWaits() == 0 && !storage->callbackReads.load(), "a tail miss never freezes the show");
        }},
        {"envelope interpolation follows exact frame position", [] {
            Envelope e{{{10, .2}, {20, .8}}}; near(e.at(0, 1), .2, "before first key"); near(e.at(15, 1), .5, "linear middle"); near(e.at(30, 1), .8, "after last key");
        }},
        {"segment shapes hold, bend and ease between keyframes", [] {
            Envelope e{{{0, 0, CurveShape::Hold}, {100, 1, CurveShape::Curve, 1}, {200, 0, CurveShape::Curve, -1}, {300, 1, CurveShape::SCurve, 1}, {400, 0}}};
            near(e.at(99, 1), 0, "hold keeps the value until the next key"); near(e.at(100, 1), 1, "hold reaches the next key");
            near(e.at(150, 1), std::pow(.5, 8), "positive bend moves early"); near(e.at(250, 1), 1 - std::pow(.5, .125), "negative bend moves late");
            near(e.at(325, 1), 1 - .5 * std::pow(.5, 8), "s-curve eases out of the key"); near(e.at(350, 1), .5, "s-curve crosses the midpoint");
            near(e.at(375, 1), .5 * std::pow(.5, 8), "s-curve eases into the key");
            for (auto shape : {CurveShape::Curve, CurveShape::SCurve}) {
                Envelope straight{{{0, 0, shape, 0}, {10, 1}}}; near(straight.at(3, 1), .3, "zero bend is linear");
            }
        }},
    };
    for (const auto& [name, test] : tests) {
        try { test(); ++passed; std::cout << "PASS " << name << '\n'; }
        catch (const std::exception& e) { std::cerr << "FAIL " << name << ": " << e.what() << '\n'; return 1; }
    }
    std::cout << passed << " transport scenarios passed\n";
}
