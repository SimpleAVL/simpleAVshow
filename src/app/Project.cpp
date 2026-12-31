#include "app/Project.h"
#include "app/Osc.h"
#include "app/SimpleAUHost.h"
#include "media/AudioSources.h"
#include "media/MidiOutput.h"
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QSet>
#include <QTemporaryFile>
#include <QUrl>
#include <QUuid>
#include <QPainter>
#include <QDataStream>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <map>
#include <set>
#include <limits>
#include <stdexcept>
#include <string_view>
#ifdef Q_OS_WIN
#include <io.h>
#include <windows.h>
#else
#include <fcntl.h>
#include <unistd.h>
#ifdef Q_OS_LINUX
#include <linux/fs.h>
#include <sys/syscall.h>
#endif
#endif

namespace sav {
namespace {
bool nativeSameFsRename(const QString& src, const QString& dst, QString& error) {
#ifdef Q_OS_WIN
    const std::wstring s = src.toStdWString();
    const std::wstring d = dst.toStdWString();
    // Never pass MOVEFILE_COPY_ALLOWED so GUI-thread publish cannot fall back to a synchronous cross-volume copy.
    if (!MoveFileExW(s.c_str(), d.c_str(), 0)) {
        error = QString("Win32 error %1").arg(GetLastError());
        return false;
    }
    return true;
#else
    if (::rename(QFile::encodeName(src).constData(), QFile::encodeName(dst).constData()) != 0) {
        error = QString::fromLocal8Bit(std::strerror(errno));
        return false;
    }
    return true;
#endif
}
}
QString newId() { return QUuid::createUuid().toString(QUuid::WithoutBraces); }
QString timecode(Frame position, double fps) {
    const auto whole = position / sampleRate;
    const int frame = static_cast<int>(std::floor((position % sampleRate) * fps / sampleRate));
    return QString("%1:%2:%3:%4").arg(whole / 3600, 2, 10, QChar('0')).arg(whole / 60 % 60, 2, 10, QChar('0'))
        .arg(whole % 60, 2, 10, QChar('0')).arg(frame, 2, 10, QChar('0'));
}
std::optional<double> parseTime(QString text, double fps) {
    text = text.trimmed(); const auto parts = text.split(':'); bool ok = true; double total = 0;
    if (parts.size() > 4 || text.isEmpty()) return std::nullopt;
    if (parts.size() >= 3) {
        // The last field counts frames; the rest are [hours:]minutes:seconds.
        const double frame = parts.back().toInt(&ok); if (!ok || frame < 0 || frame >= std::ceil(fps)) return std::nullopt;
        for (int i = 0; i + 1 < parts.size(); ++i) { const int field = parts[i].toInt(&ok); if (!ok || field < 0) return std::nullopt; total = total * 60 + field; }
        return total + frame / fps;
    }
    for (const auto& part : parts) { const double field = part.toDouble(&ok); if (!ok || field < 0) return std::nullopt; total = total * 60 + field; }
    return total;
}
QString countdown(Frame duration) {
    const auto total = static_cast<qint64>(std::ceil(seconds(std::max<Frame>(0, duration))));
    return total >= 3600 ? QString("%1:%2:%3").arg(total / 3600).arg(total / 60 % 60, 2, 10, QChar('0')).arg(total % 60, 2, 10, QChar('0'))
                         : QString("%1:%2").arg(total / 60).arg(total % 60, 2, 10, QChar('0'));
}
Frame sourceLength(const Project& project, const Clip& clip) {
    if (clip.loop || !clip.text.empty()) return std::numeric_limits<Frame>::max();
    const auto asset = project.assets.value(QString::fromStdString(clip.assetId));
    Frame length = asset.video && asset.duration > 0 ? frames(asset.duration) : 0;
    if (clip.audio) length = std::max(length, clip.audio->length());
    return length > 0 ? length : std::numeric_limits<Frame>::max();
}
void retime(Clip& clip, Frame start, Frame duration, Frame offset) {
    // Left trims keep automation at its show time. A loop's left trim keeps its source in, so its fixed end tells it from a move.
    const Frame shift = start - clip.start;
    if (shift != 0 && (offset - clip.offset == shift || (clip.loop && start + duration == clip.end()))) for (int property = 0; property < 6; ++property) {
        auto* e = envelope(clip, property);
        if (e->points.empty()) continue;
        Keyframe atTrim = cutPoint(*e, shift, propertyValue(clip, property)); atTrim.time = 0;
        for (auto& point : e->points) point.time -= shift;
        std::erase_if(e->points, [](const Keyframe& point) { return point.time < 0; });
        if (e->points.empty() || e->points.front().time > 0) e->points.insert(e->points.begin(), atTrim);
    }
    clip.start = start; clip.duration = duration; clip.offset = offset;
}
void retimeLinked(Project& p, const std::string& id, Frame start, Frame duration, Frame offset) {
    const auto it = std::find_if(p.show.clips.begin(), p.show.clips.end(), [&](const Clip& c) { return c.id == id; });
    if (it == p.show.clips.end()) return;
    const Frame dStart = start - it->start, dDuration = duration - it->duration, dOffset = offset - it->offset; const auto link = it->link;
    retime(*it, start, duration, offset);
    if (!link.empty()) for (auto& c : p.show.clips) if (c.link == link && c.id != id) retime(c, c.start + dStart, c.duration + dDuration, c.offset + dOffset);
}
void setLinkedLoop(Project& p, const Clip& settings) {
    const auto ids = linkedClips(p, settings.id);
    for (auto& c : p.show.clips) if (std::find(ids.begin(), ids.end(), c.id) != ids.end()) {
        c.loop = settings.loop; c.crossfade = settings.crossfade; c.crossfadeLength = settings.crossfadeLength;
    }
}
Frame ownSourceLength(const Project& p, const Clip& clip) {
    if (!p.show.tracks[clip.track].visual) return clip.audio ? clip.audio->length() : 0;
    const auto asset = p.assets.constFind(QString::fromStdString(clip.assetId));
    return asset != p.assets.cend() && asset->video ? frames(asset->duration) : 0;
}
bool fitLinkedToSource(Project& p, const std::string& id) {
    const auto ids = linkedClips(p, id); Frame limit = std::numeric_limits<Frame>::max(); bool changed = false;
    const auto linked = [&](const Clip& c) { return std::find(ids.begin(), ids.end(), c.id) != ids.end(); };
    for (const auto& c : p.show.clips) if (linked(c) && !c.loop)
        if (const Frame length = ownSourceLength(p, c); length > 0) limit = std::min(limit, std::max<Frame>(1, length - c.offset));
    for (auto& c : p.show.clips) if (linked(c) && c.duration > limit) { c.duration = limit; changed = true; }
    return changed;
}
namespace {
void rippleCurve(Envelope& curve, Frame cut, Frame delta, bool atEnd) {
    auto& points = curve.points;
    if (points.empty() || points.back().time < cut) return;
    const auto before = [](const Keyframe& k, Frame t) { return k.time < t; };
    auto first = std::lower_bound(points.begin(), points.end(), cut, before);
    const Frame cutEnd = cut - std::min<Frame>(0, delta);
    const bool ramp = first != points.begin() && (first - 1)->shape != CurveShape::Hold &&
                      (first - 1)->value != first->value;
    // Leave flat sections alone. When trimming a fade's endpoint, keep its ramp
    // connected to the new end instead of adding a hold or a one-sample step.
    if (first->time >= cutEnd && (!ramp || (atEnd && first->time == cutEnd))) {
        for (auto it = first; it != points.end(); ++it) it->time += delta;
        return;
    }
    if (delta > 0) {
        // Pause a ramp across the new interval. A held step at the boundary moves intact.
        auto resume = cutPoint(curve, cut, 0);
        for (auto it = first; it != points.end(); ++it) it->time += delta;
        resume.time += delta;
        if (first->time != resume.time) first = points.insert(first, resume);
        points.insert(first, {cut, resume.value, CurveShape::Hold});
        return;
    }
    // Keep the samples either side of the splice independent, including when a
    // keyframe exactly at the far edge moves onto the cut.
    const auto left = cutPoint(curve, cut - 1, 0);
    auto right = cutPoint(curve, cutEnd, 0);
    right.time = cut;
    const bool anchorLeft = first == points.begin() || (first - 1)->time < cut - 1;
    first = points.erase(first, std::lower_bound(first, points.end(), cutEnd, before));
    for (auto it = first; it != points.end(); ++it) it->time += delta;
    if (first == points.end() || first->time != cut) first = points.insert(first, right);
    if (anchorLeft) points.insert(first, left);
}
}
void rippleTime(Project& p, Frame at, Frame delta, RippleMode mode, const std::string& trimId) {
    auto& show = p.show;
    if (at < 0 || at > show.duration || delta < at - show.duration || delta <= -show.duration ||
        delta > maxFrame - show.duration)
        throw std::runtime_error("Choose a range inside the show and leave a positive show duration.");
    if (!delta) return;
    const Frame cutEnd = at - std::min<Frame>(0, delta);
    const auto trim = trimId.empty() ? std::vector<std::string>{} : linkedClips(p, trimId);
    if (mode == RippleMode::Cut)
        std::erase_if(show.markers, [=](const Marker& m) { return m.time >= at && m.time < cutEnd; });
    for (auto& m : show.markers) if (m.time >= cutEnd) m.time += delta;
    std::erase_if(show.clips, [=](const Clip& c) { return c.start >= at && c.end() <= cutEnd; });
    for (auto& c : show.clips) {
        if (c.start >= cutEnd) { c.start += delta; continue; }
        const bool extend = delta > 0 && c.end() == at && std::find(trim.begin(), trim.end(), c.id) != trim.end();
        if (c.end() <= at && !extend) continue;
        if (c.start >= at) {
            // The head was removed. Advance the source like a left trim, then
            // close the gap. A loop restarts at its original loop point.
            const Frame skip = cutEnd - c.start, offset = c.offset;
            retime(c, cutEnd, c.duration - skip, offset + skip);
            if (c.loop) c.offset = offset;
            c.start = at;
            continue;
        }
        if (delta > 0 && c.duration + delta > sourceLength(p, c) - c.offset)
            throw std::runtime_error("A clip would run past its source. Shorten the insertion, split the clip or enable Loop source.");
        if (c.end() < cutEnd) {
            // Only a prefix survives. As with a regular end trim, leave its curve intact.
            c.duration = at - c.start;
            continue;
        }
        for (int i = 0; i < 6; ++i) rippleCurve(*envelope(c, i), at - c.start, delta, c.end() == cutEnd);
        c.duration += delta;
    }
    show.duration += delta;
}
Frame contentEnd(const Show& show) {
    Frame end = 0;
    for (const auto& c : show.clips) end = std::max(end, c.end());
    for (const auto& m : show.markers) end = std::max(end, m.time);
    return end;
}
void fitDuration(Project& p) {
    Frame end = p.show.duration;
    for (const auto& c : p.show.clips) end = std::max(end, c.end());
    // A cue that grows the show ends it one sample later: the transport ends the show before it would fire a
    // cue sitting exactly on the end. Cues already inside the show (even exactly on its end) leave it alone.
    for (const auto& m : p.show.markers) if (m.time > p.show.duration) end = std::max(end, m.time + std::min<Frame>(1, maxFrame - m.time));
    p.show.duration = end;
}
void moveTrack(Show& show, int from, int to) {
    const auto first = show.tracks.begin();
    if (from < to) std::rotate(first + from, first + from + 1, first + to + 1);
    else std::rotate(first + to, first + from, first + from + 1);
    for (auto& clip : show.clips) {
        if (clip.track == from) clip.track = to;
        else if (from < to && clip.track > from && clip.track <= to) --clip.track;
        else if (to < from && clip.track >= to && clip.track < from) ++clip.track;
    }
}
std::vector<std::string> linkedClips(const Project& p, const std::string& id) {
    std::vector<std::string> ids{id}; std::string link;
    for (const auto& c : p.show.clips) if (c.id == id) link = c.link;
    if (!link.empty()) for (const auto& c : p.show.clips) if (c.link == link && c.id != id) ids.push_back(c.id);
    return ids;
}
namespace {
// Whether a cut at time lands inside a bent segment, whose two halves cannot keep its exact curve.
bool cutsShapedCurve(const Clip& c, Frame time) {
    if (time <= c.start || time >= c.end()) return false;
    const Frame cut = time - c.start;
    for (int property = 0; property < 6; ++property) {
        const auto* e = envelope(c, property);
        const auto right = std::upper_bound(e->points.begin(), e->points.end(), cut,
            [](Frame t, const Keyframe& k) { return t < k.time; });
        if (right == e->points.begin() || right == e->points.end()) continue;
        const auto& prev = *(right - 1);
        if (prev.time < cut && (prev.shape == CurveShape::SCurve || prev.shape == CurveShape::Curve) && prev.bend != 0) return true;
    }
    return false;
}
}
std::string splitLinked(Project& p, const std::string& id, Frame time, const std::string& tailId, bool rejectShapedCut) {
    const auto primary = std::find_if(p.show.clips.begin(), p.show.clips.end(), [&](const Clip& c) { return c.id == id; });
    if (primary == p.show.clips.end()) throw std::runtime_error("Unknown clip ID");
    if (time <= primary->start || time >= primary->end()) throw std::runtime_error("Split time must fall strictly inside the clip");
    const auto ids = linkedClips(p, id);
    for (const auto& c : p.show.clips) {
        if (std::find(ids.begin(), ids.end(), c.id) == ids.end()) continue;
        if (c.loop) throw std::runtime_error("Looping clips cannot be split; their loop starts at the clip's source in");
        if (rejectShapedCut && cutsShapedCurve(c, time))
            throw std::runtime_error("Cannot split inside a shaped Curve or S-curve automation segment without altering its curve; adjust or flatten that segment first");
    }
    const auto link = primary->link.empty() ? std::string() : newId().toStdString();
    std::string second;
    std::vector<Clip> tails;
    for (auto& c : p.show.clips) {
        if (std::find(ids.begin(), ids.end(), c.id) == ids.end()) continue;
        if (c.start >= time) {
            // A linked partner wholly after the cut belongs to the tail half.
            c.link = link;
            continue;
        }
        if (c.end() <= time) continue; // Wholly before the cut: stays with the head half.
        const Frame cut = time - c.start;
        Clip tail = c;
        tail.id = (c.id == ids.front() && !tailId.empty()) ? tailId : newId().toStdString();
        tail.link = link; tail.start = time; tail.duration = c.duration - cut; tail.offset = c.offset + cut;
        if (c.id == ids.front()) second = tail.id;
        // Clip-relative automation continues across the cut with the value at the cut.
        for (int property = 0; property < 6; ++property) {
            auto* head = envelope(c, property); auto* rest = envelope(tail, property);
            if (head->points.empty()) continue;
            Keyframe at = cutPoint(*head, cut, propertyValue(c, property)); at.time = 0;
            rest->points.clear(); rest->points.push_back(at);
            for (auto point : head->points) if (point.time > cut) { point.time -= cut; rest->points.push_back(point); }
            std::erase_if(head->points, [=](const Keyframe& point) { return point.time >= cut; }); head->points.push_back({cut, at.value});
        }
        c.duration = cut; tails.push_back(std::move(tail));
    }
    p.show.clips.insert(p.show.clips.end(), tails.begin(), tails.end());
    return second;
}
SplitCount splitAllClips(Project& p, Frame time) {
    const auto spans = [time](const Clip& c) { return c.start < time && time < c.end(); };
    SplitCount count; std::vector<std::string> ids;
    for (const auto& c : p.show.clips) {
        if (!spans(c)) continue;
        const bool looping = std::any_of(p.show.clips.begin(), p.show.clips.end(),
            [&](const Clip& other) { return other.loop && (other.id == c.id || (!c.link.empty() && other.link == c.link)); });
        if (looping) { ++count.looping; continue; }
        ids.push_back(c.id);
        if (cutsShapedCurve(c, time)) ++count.reshaped;
    }
    if (ids.empty()) throw std::runtime_error(count.looping ? "Looping clips and clips linked to them cannot be split; no other clips cross this cue" : "No clips cross this cue");
    count.split = static_cast<int>(ids.size());
    for (const auto& id : ids) {
        // Splitting a clip also splits its linked partners, which then end at the cut.
        const auto clip = std::find_if(p.show.clips.begin(), p.show.clips.end(), [&](const Clip& c) { return c.id == id; });
        if (spans(*clip)) splitLinked(p, id, time);
    }
    return count;
}
Envelope* envelope(Clip& clip, int property) {
    switch (property) { case 0: return &clip.volume; case 1: return &clip.balance; case 2: return &clip.positionX;
        case 3: return &clip.positionY; case 4: return &clip.size; default: return &clip.alpha; }
}
const Envelope* envelope(const Clip& clip, int property) { return envelope(const_cast<Clip&>(clip), property); }
double propertyValue(const Clip& clip, int property) {
    switch (property) { case 0: return clip.gain; case 1: return clip.pan; case 2: return clip.x;
        case 3: return clip.y; case 4: return clip.scale; default: return clip.opacity; }
}
std::pair<double, double> propertyRange(int property) {
    switch (property) { case 0: return {0, 4}; case 1: return {-1, 1}; case 2: case 3: return {-2, 2};
        case 4: return {.01, 8}; default: return {0, 1}; }
}
Keyframe cutPoint(const Envelope& e, Frame time, double fallback) {
    Keyframe point{time, e.at(time, fallback)};
    const auto right = std::upper_bound(e.points.begin(), e.points.end(), time, [](Frame t, const Keyframe& k) { return t < k.time; });
    if (right != e.points.begin() && right != e.points.end()) { point.shape = (right - 1)->shape; point.bend = (right - 1)->bend; }
    return point;
}
QString shapeName(CurveShape shape) {
    switch (shape) { case CurveShape::Hold: return "hold"; case CurveShape::Curve: return "curve"; case CurveShape::SCurve: return "scurve"; default: return "linear"; }
}
Project newProject() {
    Project p;
    p.show.tracks = {
        {newId().toStdString(), "Overlay", true}, {newId().toStdString(), "Background", true},
        {newId().toStdString(), "Main audio", false, false, false, 1, 0, 0, 1},
        {newId().toStdString(), "Ambience", false, true, false, 1, 0, 0, 1},
        {newId().toStdString(), "Guide", false, false, false, 1, 0, -1, -1},
        {newId().toStdString(), "Click", false, false, false, 1, 0, -1, -1}
    };
    return p;
}
Project demoProject() {
    Project p = newProject(); p.show.duration = frames(70);
    MediaAsset image; image.id = "demo-backdrop"; image.name = "Stage backdrop (generated)"; image.image = true;
    image.duration = 70; image.width = 1920; image.height = 1080;
    image.still = QImage(1920, 1080, QImage::Format_RGB32);
    QPainter painter(&image.still); QLinearGradient gradient(0, 0, 1920, 1080);
    gradient.setColorAt(0, QColor("#121c30")); gradient.setColorAt(.55, QColor("#26364d")); gradient.setColorAt(1, QColor("#765948"));
    painter.fillRect(image.still.rect(), gradient);
    painter.setPen(QColor(255, 255, 255, 24));
    for (int i = 0; i < 10; ++i) painter.drawEllipse(QPointF(1300, 450), 120 + i * 95, 120 + i * 95);
    painter.end(); p.assets.insert(image.id, image);
    Clip backdrop; backdrop.id = newId().toStdString(); backdrop.assetId = image.id.toStdString(); backdrop.track = 1; backdrop.duration = frames(70);
    p.show.clips.push_back(backdrop);
    Clip title; title.id = newId().toStdString(); title.track = 0; title.text = "THE OPENING SCENE\nA moment before the story begins";
    title.start = frames(2); title.duration = frames(36); title.alpha.points = {{0, 0}, {frames(2), 1}, {frames(25), 1}, {frames(28), 0}};
    p.show.clips.push_back(title);
    auto tone = [&](const QString& id, const QString& name, double duration, bool click) {
        MediaAsset a; a.id = id; a.name = name; a.duration = duration;
        auto pcm = std::make_shared<AudioData>(); pcm->mono = true; pcm->samples.resize(frames(duration) * 2);
        for (Frame i = 0; i < pcm->length(); ++i) {
            const double t = seconds(i);
            const double value = click ? (std::fmod(t, .5) < .025 ? std::sin(t * 2 * 3.141592653589793 * 880) * .06 : 0)
                : (std::sin(t * 2 * 3.141592653589793 * 110) + .4 * std::sin(t * 2 * 3.141592653589793 * 165)) * .04;
            pcm->samples[i * 2] = pcm->samples[i * 2 + 1] = static_cast<float>(value);
        }
        a.audio = pcm; p.assets.insert(a.id, a); return a.id.toStdString();
    };
    Clip ambience; ambience.id = newId().toStdString(); ambience.track = 3; ambience.assetId = tone("demo-ambience", "Ambient bed (generated)", 8, false);
    ambience.duration = frames(38); ambience.loop = true;
    ambience.volume.points = {{0, 0, CurveShape::SCurve, .5}, {frames(2), 1}, {frames(12), 1, CurveShape::Curve, .5}, {frames(16), 0}};
    p.show.clips.push_back(ambience);
    Clip click; click.id = newId().toStdString(); click.track = 5; click.assetId = tone("demo-click", "Click · 120 BPM (generated)", 20, true);
    click.start = frames(18); click.duration = frames(20); p.show.clips.push_back(click);
    p.show.markers = {{newId().toStdString(), "Wait for the actor", frames(12), true, MidiTiming::Arrival, {}},
        {newId().toStdString(), "Scene change", frames(38), true, MidiTiming::Arrival, {}}, {newId().toStdString(), "Curtain", frames(60), true, MidiTiming::Arrival, {}}};
    bindAudio(p); return p;
}
void bindAudio(Project& p) {
    // Container and decoded audio durations can differ. Use the shorter span
    // for a linked crossfade so the picture and sound never drift on repeats.
    std::map<std::string, Frame> spans;
    for (auto& clip : p.show.clips) {
        clip.audio = p.assets.value(QString::fromStdString(clip.assetId)).audio;
        clip.linkedLoopSpan = 0;
        // Binding also runs before validation of imported clips and edits.
        if (!clip.loop || clip.link.empty() || clip.offset < 0 || clip.track < 0 || static_cast<std::size_t>(clip.track) >= p.show.tracks.size()) continue;
        const Frame length = ownSourceLength(p, clip);
        if (length <= clip.offset) continue;
        auto [it, inserted] = spans.try_emplace(clip.link, length - clip.offset);
        if (!inserted) it->second = std::min(it->second, length - clip.offset);
    }
    if (!spans.empty()) for (auto& clip : p.show.clips)
        if (const auto it = spans.find(clip.link); it != spans.end()) clip.linkedLoopSpan = it->second;
}
void removeMediaBin(Project& p, QString id) {
    if (!p.bins.contains(id)) throw std::runtime_error("Media bin no longer exists");
    const auto parent = p.bins.take(id).parentId;
    for (auto& bin : p.bins) if (bin.parentId == id) bin.parentId = parent;
    for (auto& asset : p.assets) if (asset.binId == id) asset.binId = parent;
}
namespace {
void validateBins(const Project& p) {
    QSet<QPair<QString, QString>> names;
    QSet<QString> resolved;
    for (auto it = p.bins.cbegin(); it != p.bins.cend(); ++it) {
        const QString name = it->name.trimmed();
        if (it.key().isEmpty() || name.isEmpty() || name.contains('\n') || name.contains('\r'))
            throw std::runtime_error("A media bin needs an ID and a single-line name");
        const auto key = qMakePair(it->parentId, name.toCaseFolded());
        if (names.contains(key)) throw std::runtime_error("Two bins here would have the same name. Rename one first.");
        names.insert(key);
        // Walk each link at most once, even in a deeply nested manifest.
        QSet<QString> path;
        for (auto id = it.key(); !id.isEmpty() && !resolved.contains(id); ) {
            if (path.contains(id)) throw std::runtime_error("A media bin cannot contain itself");
            path.insert(id);
            const auto bin = p.bins.constFind(id);
            if (bin == p.bins.cend()) throw std::runtime_error("Missing parent media bin");
            id = bin->parentId;
        }
        resolved.unite(path);
    }
    for (const auto& a : p.assets) if (!a.binId.isEmpty() && !p.bins.contains(a.binId))
        throw std::runtime_error("Media references a missing bin");
}
}
QString httpRequestError(const HttpRequest& request) {
    if (request.simpleAUHost && !tune::isCanonicalAction(request))
        return "Only a built-in SimpleAUHost Tune action can use the configured connection.";
    if (request.method != "POST" && request.method != "PUT" && request.method != "PATCH")
        return "Choose POST, PUT or PATCH for the HTTP request.";
    const QUrl url(QString::fromStdString(request.url), QUrl::StrictMode);
    if (!url.isValid() || (url.scheme() != "http" && url.scheme() != "https") || url.host().isEmpty() || url.port() == 0)
        return "Enter a full HTTP or HTTPS URL with a host.";
    if (url.authority().contains('@') || url.hasFragment())
        return "Remove credentials and fragments from the HTTP URL.";
    // QJsonDocument accepts only objects and arrays at the top level on Qt 6.4.
    // Wrapping also accepts a single JSON scalar. Always send the original bytes.
    QJsonParseError error;
    const auto json = QJsonDocument::fromJson('[' + QByteArray::fromStdString(request.body) + ']', &error);
    if (error.error != QJsonParseError::NoError)
        return QString("Invalid JSON near byte %1 (%2).").arg(error.offset).arg(error.errorString());
    if (json.array().size() != 1) return "Enter one JSON value for the HTTP body. Use {} for an empty object.";
    // Qt also accepts unknown escapes, literal controls and incomplete decimals.
    // A strict receiver would reject these even though fromJson succeeded.
    const auto& body = request.body;
    bool quoted = false;
    const auto digit = [](char c) { return c >= '0' && c <= '9'; };
    for (std::size_t i = 0; i < body.size(); ++i) {
        const char ch = body[i];
        if (ch == '"') quoted = !quoted;
        else if (quoted && ch == '\\') {
            if (++i == body.size() || std::string_view(R"("\/bfnrtu)").find(body[i]) == std::string_view::npos)
                return QString("Invalid JSON escape at byte %1.").arg(i);
        } else if (quoted && static_cast<unsigned char>(ch) < 0x20)
            return QString("Escape the control character in the JSON string at byte %1.").arg(i + 1);
        else if (!quoted && ch == '.' && (!i || !digit(body[i - 1]) || i + 1 == body.size() || !digit(body[i + 1])))
            return QString("Invalid JSON number at byte %1. Use digits on both sides of the decimal point.").arg(i + 1);
    }
    return {};
}
void validate(const Project& p) {
    validateBins(p);
    auto fail = [](const char* message) { throw std::runtime_error(message); };
    if (p.width < 320 || p.width > 7680 || p.height < 240 || p.height > 4320 ||
        !std::isfinite(p.fps) || p.fps < 1 || p.fps > 120) fail("Invalid project picture settings");
    if (p.show.duration <= 0 || p.show.duration > maxFrame) fail("Project duration is outside representable frame timing");
    if (p.show.tracks.empty() || p.show.tracks.size() > static_cast<std::size_t>(std::numeric_limits<int>::max()) ||
        p.show.clips.size() > static_cast<std::size_t>(std::numeric_limits<int>::max()) ||
        p.show.markers.size() > static_cast<std::size_t>(std::numeric_limits<int>::max())) fail("Project indices cannot be represented");
    std::set<std::string> ids;
    for (const auto& t : p.show.tracks) {
        if (t.id.empty() || !ids.insert(t.id).second) fail("Duplicate or missing track ID");
        if (t.left < -1 || t.right < -1 || t.left == std::numeric_limits<int>::max() || t.right == std::numeric_limits<int>::max() || !std::isfinite(t.gain) || t.gain < 0 || t.gain > 4 ||
            !std::isfinite(t.pan) || std::abs(t.pan) > 1) fail("Invalid audio track routing or gain");
    }
    ids.clear();
    auto curve = [&](const Envelope& e, double min, double max) {
        Frame previous = -1;
        for (const auto& point : e.points) {
            if (point.time < 0 || point.time > maxFrame || point.time <= previous || !std::isfinite(point.value) || point.value < min || point.value > max ||
                !std::isfinite(point.bend) || std::abs(point.bend) > 1) fail("Invalid automation keyframe");
            previous = point.time;
        }
    };
    for (const auto& c : p.show.clips) {
        if (c.id.empty() || !ids.insert(c.id).second) fail("Duplicate or missing clip ID");
        if (c.track < 0 || static_cast<std::size_t>(c.track) >= p.show.tracks.size() || c.start < 0 || c.start > p.show.duration || c.duration <= 0 ||
            c.duration > p.show.duration - c.start || c.offset < 0 || c.offset > maxFrame) fail("Clip is outside the project or its track");
        if (c.crossfadeLength <= 0 || c.crossfadeLength > maxFrame) fail("Invalid loop crossfade length");
        if (!c.assetId.empty() && !p.assets.contains(QString::fromStdString(c.assetId))) fail("Clip references a missing asset");
        const bool visualTrack = p.show.tracks[c.track].visual;
        const auto asset = p.assets.constFind(QString::fromStdString(c.assetId));
        if (asset != p.assets.cend() && asset->offline) {} // Source checks resume once the media is relinked.
        else if (visualTrack) {
            if (c.text.empty() && (asset == p.assets.cend() || (!asset->image && !asset->video))) fail("Visual clip has no picture source");
            if (asset != p.assets.cend() && asset->video && seconds(c.offset) >= asset->duration) fail("Video offset is beyond the source");
        } else if (!c.audio || c.offset >= c.audio->length()) fail("Audio clip has no source or an invalid offset");
        if (!std::isfinite(c.gain) || c.gain < 0 || c.gain > 4 || !std::isfinite(c.pan) || std::abs(c.pan) > 1 ||
            !std::isfinite(c.x) || std::abs(c.x) > 2 || !std::isfinite(c.y) || std::abs(c.y) > 2 ||
            !std::isfinite(c.scale) || c.scale < .01 || c.scale > 8 || !std::isfinite(c.opacity) || c.opacity < 0 || c.opacity > 1)
            fail("Invalid clip transformation");
        for (int property = 0; property < 6; ++property) { const auto [min, max] = propertyRange(property); curve(*envelope(c, property), min, max); }
    }
    // An async picture's linked sound must keep playing with it, or the two drift apart at the first hold.
    std::set<std::string> asyncPictures;
    for (const auto& clip : p.show.clips) if (!clip.link.empty() && p.show.tracks[clip.track].visual && p.show.tracks[clip.track].async) asyncPictures.insert(clip.link);
    for (const auto& clip : p.show.clips)
        if (!p.show.tracks[clip.track].visual && !p.show.tracks[clip.track].async && asyncPictures.contains(clip.link))
            fail("A video on an async picture layer needs its linked sound on an async audio track");
    // Check each layer in timeline order, rather than comparing every clip pair.
    std::vector<const Clip*> pictures;
    for (const auto& clip : p.show.clips) if (p.show.tracks[clip.track].visual) pictures.push_back(&clip);
    std::sort(pictures.begin(), pictures.end(), [](const Clip* a, const Clip* b) {
        return a->track != b->track ? a->track < b->track : a->start < b->start;
    });
    for (std::size_t i = 1; i < pictures.size(); ++i)
        if (pictures[i - 1]->track == pictures[i]->track && pictures[i - 1]->end() > pictures[i]->start)
            fail("Picture clips overlap on one track; use a separate layer for a crossfade");
    ids.clear();
    for (const auto& m : p.show.markers) {
        if (m.id.empty() || !ids.insert(m.id).second) fail("Duplicate or missing marker ID");
        if (m.time < 0 || m.time > p.show.duration || !validMidi(m.message)) fail("Invalid marker time or MIDI message");
        for (const auto& request : m.http)
            if (const auto error = httpRequestError(request); !error.isEmpty()) throw std::runtime_error(error.toStdString());
        if (m.hasOsc()) {
            const auto packet = osc::prepare(m.osc);
            if (!packet.error.isEmpty()) throw std::runtime_error(packet.error.toStdString());
        }
    }
}
namespace {
QJsonArray curveJson(const Envelope& e) {
    // Straight segments keep the original [time, value] pair; shaped ones add [shape, bend].
    QJsonArray a;
    for (const auto& p : e.points) {
        QJsonArray point{static_cast<double>(p.time), p.value};
        if (p.shape != CurveShape::Linear || p.bend != 0) { point.append(shapeName(p.shape)); point.append(p.bend); }
        a.append(point);
    }
    return a;
}
Envelope readCurve(const QJsonValue& value) {
    Envelope e;
    if (!value.isArray()) throw std::runtime_error("Automation must be an array");
    for (auto point : value.toArray()) {
        const auto a = point.toArray();
        if ((a.size() != 2 && a.size() != 4) || !a[0].isDouble() || !a[1].isDouble() || (a.size() == 4 && (!a[2].isString() || !a[3].isDouble())))
            throw std::runtime_error("Invalid automation data");
        const double t = a[0].toDouble();
        if (!std::isfinite(t) || t < 0 || t > maxFrame || std::floor(t) != t) throw std::runtime_error("Invalid keyframe time");
        Keyframe k{static_cast<Frame>(t), a[1].toDouble()};
        if (a.size() == 4) {
            const auto name = a[2].toString(); bool known = false;
            for (auto shape : {CurveShape::Linear, CurveShape::Hold, CurveShape::Curve, CurveShape::SCurve}) if (shapeName(shape) == name) { k.shape = shape; known = true; }
            if (!known) throw std::runtime_error("Invalid automation shape");
            k.bend = a[3].toDouble();
        }
        e.points.push_back(k);
    }
    return e;
}
Frame readFrame(const QJsonObject& o, const char* key) {
    const auto v = o.value(key); const double n = v.toDouble(-1);
    if (!v.isDouble() || !std::isfinite(n) || n < 0 || n > maxFrame || std::floor(n) != n)
        throw std::runtime_error(std::string("Invalid frame field: ") + key);
    return static_cast<Frame>(n);
}
// Optional fields keep their version-1 defaults when absent, but a present value must have the written type.
[[noreturn]] void invalidField(const char* key) { throw std::runtime_error(std::string("Invalid project field: ") + key); }
QJsonObject readObject(const QJsonValue& v) {
    if (!v.isObject()) throw std::runtime_error("Invalid project entry");
    return v.toObject();
}
QString readString(const QJsonObject& o, const char* key) {
    const auto v = o.value(key); if (v.isUndefined()) return {};
    if (!v.isString()) invalidField(key);
    return v.toString();
}
bool readBool(const QJsonObject& o, const char* key) {
    const auto v = o.value(key); if (v.isUndefined()) return false;
    if (!v.isBool()) invalidField(key);
    return v.toBool();
}
double readNumber(const QJsonObject& o, const char* key, double fallback) {
    const auto v = o.value(key); if (v.isUndefined()) return fallback;
    if (!v.isDouble() || !std::isfinite(v.toDouble())) invalidField(key);
    return v.toDouble();
}
int readInt(const QJsonObject& o, const char* key, int fallback) {
    const double n = readNumber(o, key, fallback);
    if (std::floor(n) != n || n < std::numeric_limits<int>::min() || n > std::numeric_limits<int>::max()) invalidField(key);
    return static_cast<int>(n);
}
MediaAsset loadAsset(const MediaAsset& entry, const std::function<bool()>& isCancelled = {}) {
    if (isCancelled && isCancelled()) throw std::runtime_error("Project load cancelled");
    try {
        auto a = loadMedia(entry.path, isCancelled);
        a.id = entry.id; a.binId = entry.binId; if (!entry.name.isEmpty()) a.name = entry.name;
        return a;
    } catch (const std::exception& e) {
        if (isCancelled && isCancelled()) throw;
        // One missing or damaged file must not prevent opening the show.
        MediaAsset a = entry; a.offline = true; a.problem = QString::fromUtf8(e.what());
        if (a.name.isEmpty()) a.name = QFileInfo(a.path).fileName();
        return a;
    }
}
QString canonicalizeDirectoryPath(const QString& dirPath) {
    if (dirPath.isEmpty()) return dirPath;
    QDir dir(dirPath);
    QStringList trailing;
    QString canonicalAncestor = dir.canonicalPath();
    while (canonicalAncestor.isEmpty()) {
        const QString current = dir.absolutePath();
        const QString leaf = dir.dirName();
        if (leaf.isEmpty() || !dir.cdUp() || dir.absolutePath() == current) break;
        trailing.prepend(leaf);
        canonicalAncestor = dir.canonicalPath();
    }
    if (canonicalAncestor.isEmpty()) return QDir::cleanPath(QDir(dirPath).absolutePath());
    QDir rebuilt(canonicalAncestor);
    for (const QString& segment : trailing) rebuilt.setPath(rebuilt.filePath(segment));
    return rebuilt.path();
}
}
QJsonObject projectJson(const Project& p, const QString& directory) {
    QJsonArray tracks, clips, markers, assets;
    const QString canonicalBase = canonicalizeDirectoryPath(directory);
    const QDir dir(canonicalBase);
    for (const auto& t : p.show.tracks) tracks.append(QJsonObject{
        {"id", QString::fromStdString(t.id)}, {"name", QString::fromStdString(t.name)}, {"visual", t.visual}, {"async", t.async},
        {"muted", t.muted}, {"gain", t.gain}, {"pan", t.pan}, {"left", t.left}, {"right", t.right}});
    for (const auto& c : p.show.clips) {
        QJsonObject clip{
            {"id", QString::fromStdString(c.id)}, {"asset", QString::fromStdString(c.assetId)}, {"text", QString::fromStdString(c.text)}, {"track", c.track},
            {"start", static_cast<double>(c.start)}, {"duration", static_cast<double>(c.duration)}, {"offset", static_cast<double>(c.offset)},
            {"loop", c.loop}, {"crossfade", c.crossfade}, {"crossfadeLength", static_cast<double>(c.crossfadeLength)},
            {"gain", c.gain}, {"pan", c.pan}, {"x", c.x}, {"y", c.y}, {"scale", c.scale}, {"opacity", c.opacity},
            {"volume", curveJson(c.volume)}, {"balance", curveJson(c.balance)}, {"positionX", curveJson(c.positionX)},
            {"positionY", curveJson(c.positionY)}, {"size", curveJson(c.size)}, {"alpha", curveJson(c.alpha)}};
        if (!c.link.empty()) clip.insert("link", QString::fromStdString(c.link));
        clips.append(clip);
    }
    for (const auto& m : p.show.markers) {
        QJsonArray bytes; for (auto b : m.message) bytes.append(b);
        QJsonObject marker{{"id", QString::fromStdString(m.id)}, {"name", QString::fromStdString(m.name)},
            {"time", static_cast<double>(m.time)}, {"hold", m.hold}, {"timing", m.timing == CueTiming::Arrival ? "arrival" : "resume"}, {"message", bytes}};
        if (!m.http.empty()) {
            QJsonArray requests;
            for (const auto& r : m.http) {
                QJsonObject request{{"method", QString::fromStdString(r.method)}, {"url", QString::fromStdString(r.url)},
                                    {"body", QString::fromStdString(r.body)}};
                // Preserve even a literal custom POST that happens to match a legacy preset.
                if (r.simpleAUHost || tune::isCanonicalAction(r)) request.insert("simpleAUHost", r.simpleAUHost);
                requests.append(request);
            }
            marker.insert("http", requests);
        }
        if (const auto* go = std::get_if<GrandMA3Goto>(&m.osc)) {
            marker.insert("osc", QJsonObject{{"type", "grandMA3"}, {"cue", QString::fromStdString(go->cue)}, {"sequence", go->sequence}});
        } else if (const auto* msg = std::get_if<OscMessage>(&m.osc)) {
            marker.insert("osc", QJsonObject{{"type", "custom"}, {"host", QString::fromStdString(msg->host)}, {"port", msg->port},
                {"address", QString::fromStdString(msg->address)}, {"arguments", QString::fromStdString(msg->arguments)}});
        }
        markers.append(marker);
    }
    auto isCanonicalAncestor = [](const QString& ancestor, const QString& target) {
        if (ancestor.isEmpty() || target.isEmpty()) return false;
        if (ancestor == target) return true;
        const QString prefix = ancestor.endsWith('/') ? ancestor : (ancestor + '/');
        return target.startsWith(prefix);
    };
    const QString cleanBase = directory.isEmpty() ? QString() : QDir::cleanPath(QDir(directory).absolutePath());
    for (const auto& a : p.assets) {
        QString assetPath = a.path;
        if (!directory.isEmpty() && !assetPath.isEmpty()) {
            // If the asset path is already lexically inside the manifest directory (e.g.
            // root/show/media/title.png with media -> root), compute the relative path directly
            // without dereferencing any media directory or file symlinks.
            const QString cleanAsset = QDir::cleanPath(QFileInfo(assetPath).absoluteFilePath());
            if (isCanonicalAncestor(cleanBase, cleanAsset)) {
                assetPath = QDir(cleanBase).relativeFilePath(cleanAsset);
            } else {
                // Walk top-down through the asset's parent directory segments, advancing only while
                // each prefix's canonical path is an ancestor of canonicalBase (and stopping as
                // soon as it equals canonicalBase or diverges). This reconciles shared OS symlink
                // aliases (/var -> /private/var, /tmp -> /private/tmp) without ever stepping into
                // or dereferencing a media directory symlink in a divergent branch or below base
                // (e.g. show/media -> volume-a saved into volume-a/pictures).
                const QFileInfo assetInfo(assetPath);
                const QString absDir = QDir::cleanPath(assetInfo.absolutePath());
                QString matchedCanonical;
                qsizetype matchedLen = 0;
                qsizetype pos = 0;
                if (absDir.startsWith("//")) {
                    const qsizetype s1 = absDir.indexOf('/', 2);
                    const qsizetype s2 = s1 >= 0 ? absDir.indexOf('/', s1 + 1) : -1;
                    pos = s2 >= 0 ? s2 + 1 : absDir.size();
                } else if (absDir.size() >= 3 && absDir[1] == ':' && absDir[2] == '/') {
                    pos = 3;
                } else if (absDir.startsWith('/')) {
                    pos = 1;
                }
                auto checkPrefix = [&](qsizetype endPos) -> int {
                    const QString sub = absDir.left(endPos);
                    // Only follow root-level OS directory aliases (e.g. /var -> /private/var,
                    // /tmp -> /private/tmp); never dereference user-created directory symlinks
                    // (e.g. sibling media -> vol-a) into their current target.
                    const bool isRootChild = sub.lastIndexOf('/') == 0 && sub.size() > 1;
                    if (QFileInfo(sub).isSymLink() && !isRootChild) return 0;
                    const QString can = QDir(sub).canonicalPath();
                    if (!isCanonicalAncestor(can, canonicalBase)) return 0;
                    matchedCanonical = can;
                    matchedLen = endPos;
                    return can == canonicalBase ? 2 : 1;
                };
                if (pos > 0 && checkPrefix(pos) == 1) {
                    while (pos < absDir.size()) {
                        const qsizetype slash = absDir.indexOf('/', pos);
                        const qsizetype endPos = slash >= 0 ? slash : absDir.size();
                        if (checkPrefix(endPos) != 1) break;
                        pos = slash >= 0 ? slash + 1 : absDir.size();
                    }
                }
                if (!matchedCanonical.isEmpty()) {
                    QString remainder = absDir.mid(matchedLen);
                    while (remainder.startsWith('/')) remainder.remove(0, 1);
                    QDir rebuilt(matchedCanonical);
                    if (!remainder.isEmpty()) rebuilt.setPath(rebuilt.filePath(remainder));
                    assetPath = dir.relativeFilePath(rebuilt.filePath(assetInfo.fileName()));
                } else {
                    assetPath = QDir(directory).relativeFilePath(assetPath);
                }
            }
        }
        QJsonObject entry{{"id", a.id}, {"name", a.name}, {"path", assetPath}};
        if (!a.binId.isEmpty()) entry.insert("bin", a.binId);
        assets.append(entry);
    }
    QJsonObject root{{"format", "simpleavshow"}, {"version", 1}, {"layerOrder", "topFirst"}, {"width", p.width}, {"height", p.height}, {"fps", p.fps},
        {"duration", static_cast<double>(p.show.duration)}, {"tracks", tracks}, {"clips", clips}, {"markers", markers}, {"assets", assets}};
    if (!p.bins.isEmpty()) {
        QJsonArray bins;
        for (auto it = p.bins.cbegin(); it != p.bins.cend(); ++it)
            bins.append(QJsonObject{{"id", it.key()}, {"name", it->name}, {"parent", it->parentId}});
        root.insert("bins", bins);
    }
    return root;
}
namespace {
QString canonicalManifestDirectory(const QString& filePath) {
    const QFileInfo fi(filePath);
    // Only follow the manifest file's symlink target when the manifest itself is a symlink;
    // regular files keep their literal parent path spelling (e.g. /var/folders/... on macOS).
    if (fi.isSymLink()) {
        if (const QString canonicalFile = fi.canonicalFilePath(); !canonicalFile.isEmpty())
            return QFileInfo(canonicalFile).absolutePath();
    }
    return fi.absolutePath();
}
}
QString showName(const QString& path) {
    const QString file = QFileInfo(path).fileName(); QString name = file;
    if (name.endsWith(".autosave", Qt::CaseInsensitive)) name.chop(9);
    if (name.endsWith(".savshow", Qt::CaseInsensitive) || name.endsWith(".savpack", Qt::CaseInsensitive)) name.chop(8);
    return name.isEmpty() ? file : name;
}
void writeProject(const Project& p, const QString& path, bool allowOverwrite, const QString& name) {
    constexpr qint64 compactThresholdBytes = 32 * 1024 * 1024;
    validate(p);
    for (const auto& a : p.assets)
        if (a.path.isEmpty()) throw std::runtime_error("Use Export demo first to save generated media");
    const QFileInfo targetInfo(path);
    if (allowOverwrite && targetInfo.isSymLink()) {
        const QString canonical = targetInfo.canonicalFilePath();
        if (!canonical.isEmpty() && !canonical.endsWith(".savshow", Qt::CaseInsensitive))
            throw std::runtime_error("Refusing to overwrite symlink target that is not a .savshow file");
    }
    const QString resolvedPath = (allowOverwrite && targetInfo.isSymLink() && !targetInfo.canonicalFilePath().isEmpty())
        ? targetInfo.canonicalFilePath()
        : path;
    const auto normalizedPath = [](const QString& pth) {
        const QFileInfo fi(pth);
        const QString can = fi.canonicalFilePath();
        return can.isEmpty() ? QDir::cleanPath(fi.absoluteFilePath()) : can;
    };
    const QString resolvedNorm = normalizedPath(resolvedPath);
    for (const auto& a : p.assets) {
        if (!a.path.isEmpty() && normalizedPath(a.path) == resolvedNorm)
            throw std::runtime_error("Cannot overwrite a media file referenced by this show");
    }
    auto root = projectJson(p, canonicalManifestDirectory(resolvedPath));
    root.insert("pathBase", "canonical");
    root.insert("title", name.isEmpty() ? showName(path) : name);
    QByteArray bytes = QJsonDocument(root).toJson(QJsonDocument::Indented);
    if (bytes.size() > compactThresholdBytes) bytes = QJsonDocument(root).toJson(QJsonDocument::Compact);
    if (!allowOverwrite && (QFileInfo::exists(path) || QFileInfo(path).isSymLink()))
        throw std::runtime_error("Destination file already exists; pass overwrite: true to replace it");
    const QFileInfo existingTarget(resolvedPath);
    const bool hadExistingTarget = allowOverwrite && existingTarget.exists();
    if (hadExistingTarget && !existingTarget.isWritable())
        throw std::runtime_error("Destination file is read-only");
    // The manifest is written to a sibling file that is closed before it is renamed into place: Windows
    // refuses to rename a file that is still open, and an unrenamed temporary is removed on any failure.
    struct TemporaryName {
        QString path;
        bool keep = false;
        ~TemporaryName() { if (!keep && !path.isEmpty()) QFile::remove(path); }
    } temp{QFileInfo(resolvedPath).absolutePath() + "/.simpleavshow-save-" + QUuid::createUuid().toString(QUuid::Id128) + ".tmp"};
    {
        QFile file(temp.path);
        if (!file.open(QIODevice::WriteOnly | QIODevice::NewOnly)) { temp.path.clear(); throw std::runtime_error(file.errorString().toStdString()); }
        if (file.write(bytes) != bytes.size() || !file.flush()) throw std::runtime_error(file.errorString().toStdString());
        // Sync file data to durable storage before the rename so a power cut cannot leave an empty manifest.
        if (const int fd = file.handle(); fd >= 0) {
#ifdef Q_OS_WIN
            if (HANDLE h = reinterpret_cast<HANDLE>(_get_osfhandle(fd)); h != INVALID_HANDLE_VALUE) {
                if (!FlushFileBuffers(h))
                    throw std::runtime_error("Cannot sync project file to disk (Win32 error " + std::to_string(GetLastError()) + ")");
            }
#elif defined(Q_OS_MACOS)
            if (::fcntl(fd, F_FULLFSYNC) != 0 && ::fsync(fd) != 0)
                throw std::runtime_error(std::string("Cannot sync project file to disk: ") + std::strerror(errno));
#else
            if (::fsync(fd) != 0)
                throw std::runtime_error(std::string("Cannot sync project file to disk: ") + std::strerror(errno));
#endif
        }
        file.close();
        if (file.error() != QFileDevice::NoError) throw std::runtime_error(file.errorString().toStdString());
    }
    const QString& tempPath = temp.path;
    if (hadExistingTarget) {
        // Preserve existing file permissions rather than widening private manifests (e.g. 0600 -> 0644).
        QFile::setPermissions(tempPath, existingTarget.permissions());
    }
#ifdef Q_OS_WIN
    // A scanner or indexer briefly opening the new file makes the rename fail with a sharing violation; retry.
    const auto move = [&](const QString& to, DWORD flags) -> DWORD {
        const std::wstring srcW = QDir::toNativeSeparators(tempPath).toStdWString();
        const std::wstring dstW = QDir::toNativeSeparators(to).toStdWString();
        for (int attempt = 0;; ++attempt) {
            if (MoveFileExW(srcW.c_str(), dstW.c_str(), flags)) return ERROR_SUCCESS;
            const DWORD err = GetLastError();
            if ((err != ERROR_SHARING_VIOLATION && err != ERROR_LOCK_VIOLATION && err != ERROR_ACCESS_DENIED) || attempt >= 40) return err;
            Sleep(50);
        }
    };
#endif
    if (allowOverwrite) {
        // Atomic rename replaces the target entry directly and never follows a symlink created after pre-checks.
#ifdef Q_OS_WIN
        if (const DWORD err = move(resolvedPath, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH); err != ERROR_SUCCESS)
            throw std::runtime_error("Cannot save project file (Win32 error " + std::to_string(err) + ")");
#else
        if (::rename(QFile::encodeName(tempPath).constData(), QFile::encodeName(resolvedPath).constData()) != 0) {
            throw std::runtime_error(std::string("Cannot save project file: ") + std::strerror(errno));
        }
#endif
        temp.keep = true;
        return;
    }
#ifdef Q_OS_WIN
    if (const DWORD err = move(path, MOVEFILE_WRITE_THROUGH); err != ERROR_SUCCESS) {
        if (err == ERROR_ALREADY_EXISTS || err == ERROR_FILE_EXISTS)
            throw std::runtime_error("Destination file already exists; pass overwrite: true to replace it");
        throw std::runtime_error("Cannot save project file (Win32 error " + std::to_string(err) + ")");
    }
    temp.keep = true;
#else
    const QByteArray src = QFile::encodeName(tempPath);
    const QByteArray dst = QFile::encodeName(path);
#ifdef Q_OS_MACOS
    if (::renamex_np(src.constData(), dst.constData(), RENAME_EXCL) == 0) {
        temp.keep = true;
        return;
    }
    if (errno == EEXIST)
        throw std::runtime_error("Destination file already exists; pass overwrite: true to replace it");
#elif defined(Q_OS_LINUX) && defined(SYS_renameat2) && defined(RENAME_NOREPLACE)
    if (::syscall(SYS_renameat2, AT_FDCWD, src.constData(), AT_FDCWD, dst.constData(), RENAME_NOREPLACE) == 0) {
        temp.keep = true;
        return;
    }
    if (errno == EEXIST)
        throw std::runtime_error("Destination file already exists; pass overwrite: true to replace it");
#endif
    if (::link(src.constData(), dst.constData()) == 0) {
        return; // The temporary name is removed while dst keeps the linked inode.
    }
    if (errno == EEXIST)
        throw std::runtime_error("Destination file already exists; pass overwrite: true to replace it");
    if (errno == EPERM || errno == EOPNOTSUPP || errno == ENOTSUP || errno == EXDEV || errno == ENOSYS || errno == EINVAL)
        throw std::runtime_error("This filesystem does not support atomic no-overwrite save; choose another location or pass overwrite: true");
    throw std::runtime_error(std::string("Cannot save project file: ") + std::strerror(errno));
#endif
}
Project parseProject(const QByteArray& json, const QString& directory, const QString& aliasDirectory) {
    QJsonParseError parseError; const auto doc = QJsonDocument::fromJson(json, &parseError);
    if (parseError.error != QJsonParseError::NoError || !doc.isObject()) throw std::runtime_error("Invalid project JSON");
    const auto root = doc.object();
    if (root["format"] != "simpleavshow" || root["version"].toInt() != 1) throw std::runtime_error("Unsupported project version");
    for (const char* name : {"tracks", "clips", "markers", "assets"}) if (!root[name].isArray()) throw std::runtime_error("Missing project array");
    Project p; p.width = readInt(root, "width", 0); p.height = readInt(root, "height", 0); p.fps = readNumber(root, "fps", 0);
    p.show.duration = readFrame(root, "duration");
    if (root.contains("bins") && !root["bins"].isArray()) invalidField("bins");
    for (const auto value : root["bins"].toArray()) {
        const auto o = readObject(value);
        const auto id = readString(o, "id");
        if (id.isEmpty() || p.bins.contains(id)) throw std::runtime_error("Duplicate or missing media bin ID");
        p.bins.insert(id, MediaBin{readString(o, "name").trimmed(), readString(o, "parent")});
    }
    const QDir canonicalDir(directory);
    const QDir aliasDir(aliasDirectory);
    // Manifests saved with pathBase == "canonical" always resolve against their canonical manifest
    // directory; legacy manifests without pathBase opened through a symlink preserve origin/main
    // alias-directory resolution first and fall back to the canonical directory if absent.
    const bool useLegacyAliasFirst = !aliasDirectory.isEmpty() && root["pathBase"].toString() != "canonical";
    for (auto value : root["assets"].toArray()) {
        const auto o = readObject(value); MediaAsset a; a.id = readString(o, "id"); a.name = readString(o, "name");
        a.binId = readString(o, "bin");
        if (a.id.isEmpty() || p.assets.contains(a.id)) throw std::runtime_error("Duplicate or missing asset ID");
        const auto source = readString(o, "path"); if (source.isEmpty()) invalidField("path");
        QString resolved;
        if (useLegacyAliasFirst && !QDir::isAbsolutePath(source)) {
            resolved = aliasDir.absoluteFilePath(source);
            if (!QFileInfo::exists(resolved)) {
                const QString canonicalCandidate = canonicalDir.absoluteFilePath(source);
                if (QFileInfo::exists(canonicalCandidate)) resolved = canonicalCandidate;
            }
        } else {
            resolved = canonicalDir.absoluteFilePath(source);
        }
        a.path = resolved; p.assets.insert(a.id, std::move(a));
    }
    validateBins(p);
    for (auto value : root["tracks"].toArray()) {
        const auto o = readObject(value);
        p.show.tracks.push_back({readString(o, "id").toStdString(), readString(o, "name").toStdString(), readBool(o, "visual"), readBool(o, "async"),
            readBool(o, "muted"), readNumber(o, "gain", 1), readNumber(o, "pan", 0), readInt(o, "left", -1), readInt(o, "right", -1)});
    }
    for (auto value : root["clips"].toArray()) {
        const auto o = readObject(value); Clip c;
        c.id = readString(o, "id").toStdString(); c.assetId = readString(o, "asset").toStdString(); c.text = readString(o, "text").toStdString(); c.track = readInt(o, "track", -1);
        c.link = readString(o, "link").toStdString();
        c.start = readFrame(o, "start"); c.duration = readFrame(o, "duration"); c.offset = readFrame(o, "offset"); c.loop = readBool(o, "loop");
        c.crossfade = readBool(o, "crossfade");
        if (o.contains("crossfadeLength")) c.crossfadeLength = readFrame(o, "crossfadeLength");
        c.gain = readNumber(o, "gain", 1); c.pan = readNumber(o, "pan", 0); c.x = readNumber(o, "x", 0); c.y = readNumber(o, "y", 0);
        c.scale = readNumber(o, "scale", 1); c.opacity = readNumber(o, "opacity", 1);
        c.volume = readCurve(o["volume"]); c.balance = readCurve(o["balance"]); c.positionX = readCurve(o["positionX"]);
        c.positionY = readCurve(o["positionY"]); c.size = readCurve(o["size"]); c.alpha = readCurve(o["alpha"]);
        p.show.clips.push_back(std::move(c));
    }
    // Shows saved before "layerOrder" drew track 0 at the back. Flip the order of their picture tracks
    // (keeping audio tracks in place) so they still look the same with the topmost track in front.
    if (!root.contains("layerOrder")) {
        std::vector<int> visual;
        for (std::size_t i = 0; i < p.show.tracks.size(); ++i) if (p.show.tracks[i].visual) visual.push_back(static_cast<int>(i));
        std::vector<int> remap(p.show.tracks.size()); for (std::size_t i = 0; i < remap.size(); ++i) remap[i] = static_cast<int>(i);
        for (std::size_t i = 0; i < visual.size(); ++i) remap[visual[i]] = visual[visual.size() - 1 - i];
        auto tracks = p.show.tracks;
        for (std::size_t i = 0; i < tracks.size(); ++i) p.show.tracks[remap[i]] = tracks[i];
        for (auto& c : p.show.clips) if (c.track >= 0 && c.track < static_cast<int>(remap.size())) c.track = remap[c.track];
    } else if (root["layerOrder"] != "topFirst") throw std::runtime_error("Unsupported layer order");
    for (auto value : root["markers"].toArray()) {
        const auto o = readObject(value); Marker m;
        m.id = readString(o, "id").toStdString(); m.name = readString(o, "name").toStdString(); m.time = readFrame(o, "time"); m.hold = readBool(o, "hold");
        const QString timing = readString(o, "timing");
        if (timing != "arrival" && timing != "resume") throw std::runtime_error("Invalid cue timing");
        m.timing = timing == "resume" ? CueTiming::Resume : CueTiming::Arrival;
        if (!o["message"].isArray()) throw std::runtime_error("Invalid MIDI bytes");
        for (auto byte : o["message"].toArray()) {
            const double number = byte.toDouble(-1);
            if (!byte.isDouble() || number < 0 || number > 255 || std::floor(number) != number) throw std::runtime_error("Invalid MIDI byte");
            m.message.push_back(static_cast<unsigned char>(number));
        }
        if (o.contains("http")) {
            if (!o["http"].isArray()) invalidField("http");
            for (const auto& value : o["http"].toArray()) {
                const auto r = readObject(value);
                const bool explicitTarget = r.contains("simpleAUHost");
                if (r.size() != (explicitTarget ? 4 : 3) || !r.contains("method") || !r.contains("url") || !r.contains("body")) invalidField("http");
                m.http.push_back({readString(r, "method").toStdString(), readString(r, "url").toStdString(), readString(r, "body").toStdString()});
                // Before LAN support, the editor recognized exact localhost presets by their bytes.
                m.http.back().simpleAUHost = explicitTarget ? readBool(r, "simpleAUHost") : tune::isCanonicalAction(m.http.back());
                if (const auto error = httpRequestError(m.http.back()); !error.isEmpty()) throw std::runtime_error(error.toStdString());
            }
        }
        if (o.contains("osc") && !o["osc"].isNull()) {
            const auto action = readObject(o["osc"]);
            const auto type = readString(action, "type");
            if (type == "grandMA3" && action.size() == 3) {
                m.osc = GrandMA3Goto{readString(action, "cue").toStdString(), readInt(action, "sequence", 0)};
            } else if (type == "custom" && action.size() == 5 && action.contains("arguments")) {
                m.osc = OscMessage{readString(action, "host").toStdString(), readInt(action, "port", 0),
                    readString(action, "address").toStdString(), readString(action, "arguments").toStdString()};
            } else invalidField("osc");
            if (const auto packet = osc::prepare(m.osc); !packet.error.isEmpty()) throw std::runtime_error(packet.error.toStdString());
        }
        p.show.markers.push_back(std::move(m));
    }
    return p;
}
void loadProjectMedia(Project& p, const std::function<bool()>& isCancelled) {
    for (auto& a : p.assets) {
        if (isCancelled && isCancelled()) throw std::runtime_error("Project load cancelled");
        a = loadAsset(a, isCancelled);
    }
    if (isCancelled && isCancelled()) throw std::runtime_error("Project load cancelled");
    bindAudio(p); validate(p);
}
Project readProject(const QString& path, const std::function<bool()>& isCancelled) {
    if (isCancelled && isCancelled()) throw std::runtime_error("Project load cancelled");
    if (isProjectPackage(path)) return readProjectPackage(path, isCancelled);
    constexpr qint64 maxLeadingWhitespaceBytes = 1024 * 1024;
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) throw std::runtime_error(file.errorString().toStdString());
    // Reject non-JSON binary files immediately before allocating a manifest buffer,
    // while allowing an optional UTF-8 BOM and leading JSON whitespace.
    qint64 contentStart = 0;
    {
        char bom[3]{};
        const qint64 nBom = file.peek(bom, 3);
        if (nBom == 3 && static_cast<unsigned char>(bom[0]) == 0xef &&
            static_cast<unsigned char>(bom[1]) == 0xbb && static_cast<unsigned char>(bom[2]) == 0xbf) {
            contentStart = 3;
            file.seek(3);
        }
        bool foundObject = false;
        QByteArray chunk(4096, '\0');
        qint64 scanned = 0;
        while (!file.atEnd() && scanned < maxLeadingWhitespaceBytes) {
            const qint64 n = file.read(chunk.data(), chunk.size());
            if (n <= 0) break;
            scanned += n;
            for (qint64 i = 0; i < n; ++i) {
                const char ch = chunk[static_cast<qsizetype>(i)];
                if (ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n') continue;
                if (ch == '{') { foundObject = true; break; }
                throw std::runtime_error("Invalid project JSON");
            }
            if (foundObject) break;
        }
        if (!foundObject) throw std::runtime_error("Invalid project JSON");
        if (!file.seek(contentStart)) throw std::runtime_error(file.errorString().toStdString());
    }
    const QByteArray bytes = file.readAll();
    const QString canonicalDir = canonicalManifestDirectory(path);
    const QFileInfo openInfo(path);
    const QString aliasDir = openInfo.absolutePath();
    const QString aliasBase = (openInfo.isSymLink() && !aliasDir.isEmpty() && aliasDir != canonicalDir)
        ? aliasDir
        : QString();
    Project p = parseProject(bytes, canonicalDir, aliasBase);
    loadProjectMedia(p, isCancelled); return p;
}
namespace {
void copyFileCancellable(const QString& source, const QString& target, const std::function<bool()>& isCancelled) {
    QFile in(source);
    if (!in.open(QIODevice::ReadOnly)) throw std::runtime_error("Cannot read packaged media: " + source.toStdString());
    QSaveFile out(target);
    if (!out.open(QIODevice::WriteOnly)) throw std::runtime_error("Cannot copy packaged media: " + target.toStdString());
    QByteArray buffer(1024 * 1024, '\0');
    while (!in.atEnd()) {
        if (isCancelled && isCancelled()) throw std::runtime_error("Save cancelled");
        const qint64 n = in.read(buffer.data(), buffer.size());
        if (n < 0) throw std::runtime_error("Cannot read packaged media: " + source.toStdString());
        if (n == 0) break;
        if (out.write(buffer.constData(), n) != n) throw std::runtime_error("Cannot write packaged media: " + target.toStdString());
    }
    if (isCancelled && isCancelled()) throw std::runtime_error("Save cancelled");
    if (!out.commit()) throw std::runtime_error("Cannot finalize packaged media: " + target.toStdString());
}

void writeGeneratedAsset(const MediaAsset& a, const QString& target, const std::function<bool()>& isCancelled) {
    QSaveFile file(target);
    if (!file.open(QIODevice::WriteOnly)) throw std::runtime_error(file.errorString().toStdString());
    if (a.image) {
        if (isCancelled && isCancelled()) throw std::runtime_error("Save cancelled");
        if (!a.still.save(&file, "PNG")) throw std::runtime_error("Cannot save generated image");
    } else if (a.audio && !a.audio->storage) {
        QDataStream out(&file); out.setByteOrder(QDataStream::LittleEndian);
        const quint16 channels = a.audio->mono ? 1 : 2;
        const auto size = static_cast<quint64>(a.audio->length()) * channels * 2;
        if (size > std::numeric_limits<quint32>::max() - 36) throw std::runtime_error("Generated audio is too large for WAV export");
        const auto bytes = static_cast<quint32>(size);
        out.writeRawData("RIFF", 4); out << quint32(bytes + 36); out.writeRawData("WAVEfmt ", 8);
        out << quint32(16) << quint16(1) << channels << quint32(sampleRate) << quint32(sampleRate * channels * 2) << quint16(channels * 2) << quint16(16);
        out.writeRawData("data", 4); out << bytes;
        const std::size_t step = a.audio->mono ? 2 : 1;
        for (std::size_t i = 0; i < a.audio->samples.size(); i += step) {
            if (((i / step) & 0xffff) == 0 && isCancelled && isCancelled()) throw std::runtime_error("Save cancelled");
            out << static_cast<qint16>(std::clamp(a.audio->samples[i], -1.f, 1.f) * 32767);
        }
        if (out.status() != QDataStream::Ok) throw std::runtime_error("Cannot write generated audio");
    } else {
        throw std::runtime_error("Asset has no source file");
    }
    if (isCancelled && isCancelled()) throw std::runtime_error("Save cancelled");
    if (!file.commit()) throw std::runtime_error(file.errorString().toStdString());
}
}

void materializeProjectMedia(Project& p, const QString& directory, const std::function<bool()>& isCancelled) {
    QDir dir(directory);
    const bool existed = dir.exists();
    QMap<QString, QString> copied;
    QStringList created;
    try {
        for (auto& a : p.assets) {
            if (isCancelled && isCancelled()) throw std::runtime_error("Save cancelled");
            const bool extracted = p.packageDirectory && !a.path.isEmpty() &&
                QFileInfo(a.path).absoluteFilePath().startsWith(p.packageDirectory->path() + "/");
            if (!a.path.isEmpty() && !extracted) continue;
            if (!QDir().mkpath(dir.absolutePath())) throw std::runtime_error("Cannot create media directory");
            if (extracted) {
                if (!copied.contains(a.path)) {
                    const QString target = dir.filePath(newId() + "." + QFileInfo(a.path).suffix());
                    copyFileCancellable(a.path, target, isCancelled);
                    created.append(target); copied.insert(a.path, target);
                }
                a.path = copied.value(a.path);
                // Direct and streamed storage must follow the saved copy before package
                // extraction is released. Prepared sources reuse their disk cache.
                if (a.audio) a.audio = loadMedia(a.path).audio;
                continue;
            }
            const QString target = dir.filePath(newId() + (a.image ? ".png" : ".wav"));
            writeGeneratedAsset(a, target, isCancelled);
            created.append(target); a.path = target;
        }
    } catch (...) {
        for (const auto& file : created) QFile::remove(file);
        if (!existed) QDir().rmdir(dir.absolutePath());
        throw;
    }
    p.packageDirectory.reset();
    bindAudio(p);
}

StagedProjectMedia stageProjectMedia(const Project& p, const QString& stagingDirectory,
                                     const QString& finalTargetDirectory,
                                     const std::function<bool()>& isCancelled) {
    if (isCancelled && isCancelled()) throw std::runtime_error("Save cancelled");
    QDir dir(stagingDirectory);
    QDir finalDir(finalTargetDirectory);
    if (!QDir().mkpath(dir.absolutePath())) throw std::runtime_error("Cannot create media staging directory");
    StagedProjectMedia staged;
    QMap<QString, QString> copiedNames;
    for (auto it = p.assets.cbegin(); it != p.assets.cend(); ++it) {
        if (isCancelled && isCancelled()) throw std::runtime_error("Save cancelled");
        const auto& a = it.value();
        const bool extracted = p.packageDirectory && !a.path.isEmpty() &&
            QFileInfo(a.path).absoluteFilePath().startsWith(p.packageDirectory->path() + "/");
        if (!a.path.isEmpty() && !extracted) continue;
        if (extracted) {
            if (!copiedNames.contains(a.path)) {
                const QString fileName = newId() + "." + QFileInfo(a.path).suffix();
                const QString stagedPath = dir.filePath(fileName);
                copyFileCancellable(a.path, stagedPath, isCancelled);
                copiedNames.insert(a.path, fileName);
            }
            const QString fileName = copiedNames.value(a.path);
            staged.assetFileNames.insert(it.key(), fileName);
            // Pre-build rebound source storage + peaks on the worker thread so GUI publish is pointer-swap only.
            if (a.audio) {
                if (auto rebound = rebindAudioSource(a.audio, dir.filePath(fileName), finalDir.filePath(fileName)))
                    staged.reboundAudio.insert(it.key(), std::move(rebound));
            }
        } else {
            const QString fileName = newId() + (a.image ? ".png" : ".wav");
            writeGeneratedAsset(a, dir.filePath(fileName), isCancelled);
            staged.assetFileNames.insert(it.key(), fileName);
        }
    }
    return staged;
}

void PublishedMediaRollback::rollback() const {
    for (const auto& file : movedFiles) QFile::remove(file);
    if (directoryCreated && !targetDirectory.isEmpty()) QDir().rmdir(targetDirectory);
}

PublishedMediaRollback publishStagedProjectMedia(Project& p, const QString& stagingDirectory, const QString& targetDirectory, const StagedProjectMedia& staged) {
    PublishedMediaRollback rollback;
    if (staged.assetFileNames.isEmpty()) {
        p.packageDirectory.reset();
        bindAudio(p);
        return rollback;
    }
    QDir stageDir(stagingDirectory);
    QDir targetDir(targetDirectory);
    rollback.targetDirectory = targetDir.absolutePath();
    rollback.directoryCreated = !targetDir.exists();
    QMap<QString, QString> publishedNames;
    try {
        if (!QDir().mkpath(targetDir.absolutePath())) throw std::runtime_error("Cannot create media directory");
        for (auto it = staged.assetFileNames.cbegin(); it != staged.assetFileNames.cend(); ++it) {
            const QString& fileName = it.value();
            if (!publishedNames.contains(fileName)) {
                const QString src = stageDir.filePath(fileName);
                const QString dst = targetDir.filePath(fileName);
                QString renameErr;
                if (!nativeSameFsRename(src, dst, renameErr))
                    throw std::runtime_error("Cannot publish staged media atomically: " + dst.toStdString() + " (" + renameErr.toStdString() + ")");
                rollback.movedFiles.append(dst);
                publishedNames.insert(fileName, dst);
            }
        }
        for (auto it = staged.assetFileNames.cbegin(); it != staged.assetFileNames.cend(); ++it) {
            auto assetIt = p.assets.find(it.key());
            if (assetIt == p.assets.end()) continue;
            assetIt->path = publishedNames.value(it.value());
            if (const auto rebound = staged.reboundAudio.constFind(it.key()); rebound != staged.reboundAudio.cend()) {
                assetIt->audio = rebound.value();
            }
        }
    } catch (...) {
        rollback.rollback();
        throw;
    }
    p.packageDirectory.reset();
    bindAudio(p);
    return rollback;
}
}
