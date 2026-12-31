#include "app/MediaImages.h"
#include "app/Theme.h"
#include <QPainter>

namespace sav {
QImage audioWaveform(const AudioData& audio, QSize size) {
    QImage image(size, QImage::Format_RGB32);
    image.fill(QColor("#191722"));
    const auto& samples = audio.peaks.empty() ? audio.samples : audio.peaks;
    if (image.isNull() || samples.empty()) return image;
    // Keep brief peaks visible. The brighter mean level distinguishes a quiet
    // interval with a single loud transient from a sustained sound.
    struct Bar { float peak = 0, mean = 0; };
    const bool thumbnail = size.width() <= 128;
    const int stride = thumbnail ? 4 : 1;
    const auto columns = std::max(1, size.width() / stride);
    std::vector<Bar> bars(columns);
    float high = 0;
    for (int x = 0; x < columns; ++x) {
        const auto first = samples.size() * x / columns;
        const auto end = std::max(first + 1, samples.size() * (x + 1) / columns);
        double sum = 0;
        for (auto i = first; i < end; ++i) {
            if (!std::isfinite(samples[i])) continue;
            const auto peak = std::abs(samples[i]);
            bars[x].peak = std::max(bars[x].peak, peak);
            sum += peak;
        }
        bars[x].mean = static_cast<float>(sum / (end - first));
        high = std::max(high, bars[x].peak);
    }
    const int middle = size.height() / 2;
    QPainter painter(&image);
    painter.fillRect(0, middle, size.width(), 1, theme::audio);
    const auto peaks = theme::audio.darker(155);
    for (int x = 0; high > 0 && x < columns; ++x) {
        auto draw = [&](float level, const QColor& color) {
            const int half = qRound(level / high * middle * .78);
            painter.fillRect(x * stride, middle - half, thumbnail ? 2 : 1, 2 * half + 1, color);
        };
        draw(bars[x].peak, peaks);
        draw(bars[x].mean, theme::audio);
    }
    return image;
}

QImage mediaThumbnail(const MediaAsset& a, const std::function<bool()>& cancelled) {
    const QSize size(128, 72);
    if (a.image) return a.still.scaled(size, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    if (a.video) {
        // Skip a typical fade from black. Delayed video can still be transparent at this point.
        auto poster = videoFrameAt(a.path, a.duration * .1, size, nullptr, cancelled);
        if (poster.isNull() || poster.size() == QSize(1, 1))
            poster = videoFrameAt(a.path, a.duration * .5, size, nullptr, cancelled);
        return poster;
    }
    return a.audio ? audioWaveform(*a.audio, size) : QImage();
}
}
