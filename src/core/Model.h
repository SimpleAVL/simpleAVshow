#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <memory>
#include <stdexcept>
#include <string>
#include <variant>
#include <vector>

namespace sav {
using Frame = std::int64_t;
inline constexpr int sampleRate = 48000;
// JSON stores times as doubles. Keep frame integers exactly representable,
// with ample headroom for timing arithmetic (rather than a show-duration cap).
inline constexpr Frame maxFrame = (Frame{1} << 53) - 1;
inline constexpr double maxSeconds = static_cast<double>(maxFrame / sampleRate);
inline Frame frames(double seconds) { return static_cast<Frame>(std::llround(seconds * sampleRate)); }
inline double seconds(Frame frame) { return static_cast<double>(frame) / sampleRate; }

// Each keyframe shapes the segment to the following keyframe. Bend (−1…1, 0 = straight)
// adjusts Curve (positive rises early, negative late) and S-curve (positive eases both ends).
enum class CurveShape { Linear, Hold, Curve, SCurve };
struct Keyframe {
    Frame time = 0; double value = 1.;
    CurveShape shape = CurveShape::Linear; double bend = 0.;
};
// Progress along a segment, 0 → 1, for t in [0, 1).
inline double shaped(const Keyframe& k, double t) noexcept {
    switch (k.shape) {
    case CurveShape::Linear: return t;
    case CurveShape::Hold: return 0;
    case CurveShape::Curve: return k.bend == 0 ? t : 1. - std::pow(1. - t, std::exp2(3. * k.bend));
    case CurveShape::SCurve: {
        if (k.bend == 0) return t;
        const double p = std::exp2(3. * k.bend);
        return t < .5 ? .5 * std::pow(2. * t, p) : 1. - .5 * std::pow(2. - 2. * t, p);
    }
    }
    return t;
}
inline double segment(const Keyframe& a, const Keyframe& b, Frame time) noexcept {
    const double t = static_cast<double>(time - a.time) / static_cast<double>(b.time - a.time);
    return a.value + shaped(a, t) * (b.value - a.value);
}
struct Envelope {
    std::vector<Keyframe> points;
    double at(Frame time, double fallback) const noexcept {
        if (points.empty()) return fallback;
        if (time <= points.front().time) return points.front().value;
        const auto right = std::upper_bound(points.begin(), points.end(), time,
            [](Frame t, const Keyframe& p) { return t < p.time; });
        if (right == points.end()) return points.back().value;
        return segment(*(right - 1), *right, time);
    }
};
// A source no longer matches what was prepared. Retrying cannot help; other
// read failures (locked or briefly unavailable files) are retried.
struct AudioSourceChanged : std::runtime_error { using std::runtime_error::runtime_error; };
class AudioStorage {
public:
    virtual ~AudioStorage() = default;
    virtual Frame length() const noexcept = 0;
    // Optional opaque identity for identical immutable audio content across path rebinding.
    virtual const void* contentIdentity() const noexcept { return nullptr; }
    // Worker-only: may perform disk I/O and throw on failure.
    virtual void read(Frame first, float* stereo, std::size_t count) const = 0;
    // Reads decode compressed media rather than copying prepared samples.
    virtual bool decodes() const noexcept { return false; }
    // Reads need the original media file (direct WAV or streamed), not a prepared cache.
    virtual bool readsSource() const noexcept { return false; }
};
struct AudioData {
    // Generated/test sources may stay resident. Imported sources use direct
    // PCM files or prepared disk caches. Reads return interleaved 48 kHz stereo.
    std::vector<float> samples;
    std::shared_ptr<const AudioStorage> storage;
    static constexpr Frame peakStride = 480;
    std::vector<float> peaks;
    bool mono = false;
    Frame length() const noexcept { return storage ? storage->length() : static_cast<Frame>(samples.size() / 2); }
    float peakAt(Frame frame) const noexcept {
        if (frame < 0 || frame >= length()) return 0;
        if (!peaks.empty()) return peaks[static_cast<std::size_t>(frame / peakStride)];
        return samples.empty() ? 0 : std::max(std::abs(samples[frame * 2]), std::abs(samples[frame * 2 + 1]));
    }
};
struct Track {
    std::string id, name;
    bool visual = false, async = false, muted = false;
    double gain = 1., pan = 0.;
    // Zero-based physical channels; -1 disconnects this leg.
    int left = 0, right = 1;
};
// Half-open source interval. The first pass starts at Source in. Later passes
// skip the head already played under the tail, even after a seek many loops in.
struct SourceRange {
    Frame start = 0, end = 0;
    bool loop = false;
    Frame crossfade = 0;
    bool operator==(const SourceRange&) const = default;
    Frame restart() const noexcept { return start + crossfade; }
    Frame wrap(Frame source) const noexcept {
        if (source < end) return source;
        if (!loop || end <= restart()) return -1;
        return restart() + (source - end) % (end - restart());
    }
    Frame fadeStart() const noexcept { return end - crossfade; }
    Frame head(Frame source) const noexcept { return start + (source - fadeStart()); }
    // Called only inside the overlap. Complementary weights keep identical
    // material at its original level and avoid a gain spike at the seam.
    double mix(Frame source) const noexcept {
        if (crossfade == 1) return .5; // Only one sample available for both sides.
        return static_cast<double>(source - fadeStart()) / crossfade;
    }
    void blend(Frame source, float& left, float& right, const float* incoming) const noexcept {
        const auto weight = static_cast<float>(mix(source));
        left = std::lerp(left, incoming[0], weight);
        right = std::lerp(right, incoming[1], weight);
    }
};
struct Clip {
    std::string id, assetId, text;
    // Clips sharing a non-empty link (a video and its audio) move, trim, split, and delete together.
    std::string link;
    int track = 0;
    Frame start = 0, duration = sampleRate * 10, offset = 0;
    bool loop = false, crossfade = false;
    Frame crossfadeLength = sampleRate / 2;
    double gain = 1., pan = 0., x = 0., y = 0., scale = 1., opacity = 1.;
    Envelope volume, balance, positionX, positionY, size, alpha;
    std::shared_ptr<const AudioData> audio;
    // Runtime only, set when arming picture clips: a video's source length, which clocks an async picture clip.
    Frame videoLength = 0;
    // Runtime only. Linked picture and sound can have slightly different media lengths.
    Frame linkedLoopSpan = 0;
    SourceRange sourceRange(Frame length) const noexcept {
        if (!loop || !crossfade || length <= offset) return {offset, length, loop, 0};
        if (linkedLoopSpan > 0) length = std::min(length, offset + linkedLoopSpan);
        // The incoming head and outgoing tail must not themselves overlap.
        return {offset, length, true, std::clamp(crossfadeLength, Frame{0}, (length - offset) / 2)};
    }
    Frame end() const noexcept { return start + duration; }
    bool contains(Frame time) const noexcept { return time >= start && time < end(); }
};
enum class CueTiming { Arrival, Resume }; // Shared by every output of a cue.
struct HttpRequest {
    std::string method, url, body; // JSON text, sent as UTF-8 without reformatting.
    bool simpleAUHost = false; // A built-in Tune action follows this computer's connection.
    bool operator==(const HttpRequest&) const = default;
};
struct OscMessage {
    std::string host;
    int port = 8000;
    std::string address, arguments; // Keep the typed text: 1 and 1.0 have different OSC types.
    bool operator==(const OscMessage&) const = default;
};
struct GrandMA3Goto {
    std::string cue;
    int sequence = 1;
    bool operator==(const GrandMA3Goto&) const = default;
};
// Only the guided action uses this computer's console connection.
using OscAction = std::variant<std::monostate, OscMessage, GrandMA3Goto>;
struct Marker {
    std::string id, name;
    Frame time = 0;
    bool hold = true;
    CueTiming timing = CueTiming::Arrival;
    std::vector<unsigned char> message;
    std::vector<HttpRequest> http{}; // In order, e.g. stage a key, then apply it.
    OscAction osc{};
    bool hasOsc() const noexcept { return !std::holds_alternative<std::monostate>(osc); }
    bool sends() const noexcept { return !message.empty() || !http.empty() || hasOsc(); }
    bool operator==(const Marker&) const = default;
};
struct Show {
    std::vector<Track> tracks;
    std::vector<Clip> clips;
    std::vector<Marker> markers;
    Frame duration = sampleRate * 60;
    // Null when no clip or cue has this id.
    Clip* clip(const std::string& id) { return find(clips, id); }
    const Clip* clip(const std::string& id) const { return find(clips, id); }
    Marker* marker(const std::string& id) { return find(markers, id); }
    const Marker* marker(const std::string& id) const { return find(markers, id); }
    std::size_t httpCueCount() const {
        return std::count_if(markers.begin(), markers.end(), [](const Marker& m) { return !m.http.empty(); });
    }
    std::size_t oscCueCount() const {
        return std::count_if(markers.begin(), markers.end(), [](const Marker& m) { return m.hasOsc(); });
    }
private:
    template <class Items> static auto find(Items& items, const std::string& id) -> decltype(items.data()) {
        const auto it = std::find_if(items.begin(), items.end(), [&](const auto& item) { return item.id == id; });
        return it == items.end() ? nullptr : &*it;
    }
};
}
