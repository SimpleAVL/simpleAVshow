#include "app/ClipVideoReader.h"
#include <QPainter>
#include <algorithm>
#include <cmath>

namespace sav {
VideoSample videoSampleAt(const Clip& clip, const MediaAsset& asset, Frame local, Frame asyncSource) {
    const auto range = clip.sourceRange(frames(asset.duration));
    const double last = std::max(0., asset.duration - 1. / std::max(1., asset.fps));
    const Frame source = asyncSource == Transport::dormantSource ? range.wrap(clip.offset + local) : asyncSource;
    if (source < 0) return {last}; // A finished one-shot holds its last picture.
    VideoSample sample{std::min(seconds(source), last), seconds(clip.offset)};
    if (range.crossfade > 0 && source >= range.fadeStart()) {
        sample.headTime = std::min(seconds(range.head(source)), last);
        sample.mix = range.mix(source);
    }
    return sample;
}

QImage VideoSample::blend(const QImage& outgoing, const QImage& incoming) const {
    if (mix <= 0) return outgoing;
    if (outgoing.isNull() || incoming.isNull()) return {};
    // At fractional opacity, Source interpolates premultiplied colors and
    // alpha together. Expand a 1x1 blank (before the first video timestamp)
    // first: Qt treats drawing a single pixel as a solid fill instead.
    QImage result(outgoing.size().expandedTo(incoming.size()), QImage::Format_ARGB32_Premultiplied);
    QPainter painter(&result);
    painter.setCompositionMode(QPainter::CompositionMode_Source);
    painter.drawImage(result.rect(), outgoing);
    painter.setOpacity(mix);
    painter.drawImage(0, 0, incoming.size() == result.size() ? incoming : incoming.scaled(result.size()));
    painter.end();
    return result;
}

ClipVideoReader::ClipVideoReader(const Clip& clip, const MediaAsset& asset, QSize bounds, bool async)
    : path(asset.path), maximum(bounds), range(clip.sourceRange(frames(asset.duration))) {
    main = open();
    const Frame period = range.end - range.restart();
    needsHead = range.crossfade > 0 && (async || clip.duration > period);
    if (!needsHead) return;
    // A trimmed loop may need to decode from a keyframe as far back as
    // zero. Give the first picture priority when the first pass leaves
    // time to prepare the incoming reader after entry.
    const double start = seconds(range.start), preroll = VideoReader::prerollSeconds(asset.fps);
    if (start == 0 || seconds(period) <= start + preroll) head = open();
    // If the gap between dissolves is too short to prepare Source in,
    // give the retiring reader an extra pass.
    const double gap = seconds(period - range.crossfade);
    needsStandby = (async || clip.duration > 2 * period) && seconds(range.end - range.start) > preroll && start > gap + preroll;
}

std::unique_ptr<VideoReader> ClipVideoReader::open() const {
    auto reader = std::make_unique<VideoReader>(path, maximum);
    if (range.loop) reader->setLoop(seconds(range.start), seconds(range.end));
    reader->imageAt(seconds(range.start));
    return reader;
}

QImage ClipVideoReader::imageAt(const VideoSample& sample) {
    if (!needsHead) return main->imageAt(sample.time);
    // A wrap lands near the incoming cursor. A small backward scrub
    // stays near the outgoing one and should keep its cached frames.
    if (head && std::abs(sample.time - previous.headTime) < std::abs(sample.time - previous.time)) {
        main.swap(head);
        if (standby) { head.swap(standby); standby->imageAt(seconds(range.start)); }
    }
    previous = sample;
    const auto picture = main->imageAt(sample.time);
    // A seek straight into a dissolve needs both pictures immediately.
    if (!head && (!picture.isNull() || sample.mix > 0)) head = open();
    if (!head) return picture;
    const auto incoming = head->imageAt(sample.headTime);
    // On normal entry let the visible readers warm up first. After a
    // live seek into the overlap the next pass is already due.
    if (needsStandby && !standby && (sample.mix > 0 || (!picture.isNull() && !incoming.isNull())))
        standby = open();
    return sample.blend(picture, incoming);
}

QString ClipVideoReader::error() const {
    for (const auto* reader : {main.get(), head.get(), standby.get()}) {
        if (!reader) continue;
        if (const auto error = reader->error(); !error.isEmpty()) return error;
    }
    return {};
}
}
