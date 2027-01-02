#pragma once
#include "app/Project.h"
#include "core/Transport.h"
#include <QImage>
#include <memory>

namespace sav {
// A clip can need two decoded frames at once. Live output and offline previews
// blend them before applying the clip's opacity and picture transforms.
struct VideoSample {
    double time = 0, headTime = 0, mix = 0;
    QImage blend(const QImage& outgoing, const QImage& incoming) const;
};
VideoSample videoSampleAt(const Clip& clip, const MediaAsset& asset, Frame local, Frame asyncSource = Transport::dormantSource);

// Decodes one clip for live output.
// The incoming reader is already decoding past the overlap. Let it carry
// on at the wrap instead of seeking back into a potentially long GOP.
class ClipVideoReader {
public:
    ClipVideoReader(const Clip& clip, const MediaAsset& asset, QSize bounds, bool async);
    QImage imageAt(const VideoSample& sample);
    QString error() const;
private:
    std::unique_ptr<VideoReader> open() const;
    std::unique_ptr<VideoReader> main, head, standby;
    VideoSample previous;
    const QString path;
    const QSize maximum;
    const SourceRange range;
    bool needsHead = false, needsStandby = false;
};
}
