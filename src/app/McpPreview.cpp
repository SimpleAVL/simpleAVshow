#include "app/McpTools.h"
#include <QBuffer>
#include <QFileInfo>
#include <algorithm>
#include <cmath>
#include <set>

namespace sav {
using namespace mcp;
void McpServer::renderPreview(const Call& call) {
    if (c_.showMode) fail("Preview rendering is disabled during Show mode to protect live program output");
    if (!previewJob_.expired()) fail("A preview render is already in progress; wait for it to finish");
    checkJobSlot();
    const auto& a = call.arguments;
    const bool liveCursor = !a.contains("time");
    const Frame time = liveCursor ? c_.position() : showTime(a["time"], "preview");
    const int width = a.contains("width") ? static_cast<int>(integerIn(a["width"], 160, 1280, "Preview width must be an integer between 160 and 1280")) : 640;
    const double aspect = static_cast<double>(c_.project.height) / std::max(1, c_.project.width);
    const auto rounded = [](double size) { return std::max(1, static_cast<int>(std::llround(size))); };
    QSize size(width, rounded(width * aspect));
    if (size.height() > 1280) size = {rounded(1280 / aspect), 1280};
    const Project project = c_.project;

    using VideoKey = std::pair<QString, double>;
    struct VideoRequest { std::string clipId; QString path; VideoSample sample; };
    std::vector<VideoRequest> requests;
    std::set<VideoKey> keys;
    constexpr std::size_t maxVideoDecodes = 16;
    QJsonArray activeClips, activeMarkers;
    bool hasText = false;
    for (std::size_t index = 0; index < project.show.clips.size(); ++index) {
        const auto& clip = project.show.clips[index];
        if (!clip.contains(time)) continue;
        const auto& track = project.show.tracks[clip.track];
        activeClips.append(QJsonObject{{"id", QString::fromStdString(clip.id)}, {"track", clip.track},
            {"track_name", QString::fromStdString(track.name)}, {"visual", track.visual}, {"muted", track.muted},
            {"asset", QString::fromStdString(clip.assetId)}, {"text", QString::fromStdString(clip.text)},
            {"start", static_cast<double>(clip.start)}, {"duration", static_cast<double>(clip.duration)}});
        const Frame local = time - clip.start;
        if (!track.visual || track.muted || clip.alpha.at(local, clip.opacity) <= 0) continue;
        if (!clip.text.empty()) { hasText = true; continue; }
        const auto* asset = clipAsset(project, clip);
        if (!asset || !asset->video || asset->offline) continue;
        const Frame cursor = liveCursor && track.async ? c_.transport.asyncSource(index) : Transport::dormantSource;
        const auto sample = videoSampleAt(clip, *asset, local, cursor);
        keys.emplace(asset->path, sample.time);
        if (sample.mix > 0) keys.emplace(asset->path, sample.headTime);
        if (keys.size() > maxVideoDecodes) fail("Too many distinct video frames to decode for a single preview (maximum 16)");
        requests.push_back({clip.id, asset->path, sample});
    }
    for (const auto& marker : project.show.markers)
        if (marker.time == time) activeMarkers.append(QJsonObject{{"id", QString::fromStdString(marker.id)},
            {"name", QString::fromStdString(marker.name)}, {"hold", marker.hold}});

    const auto showStarted = previewCancelled_;
    const auto aborted = [cancelled = call.cancelled, showStarted] { return cancelled->load() || showStarted->load(); };
    // Decodes each distinct frame once, including loop heads.
    struct DecodedVideos { QMap<std::string, QImage> frames; QString error; };
    const auto decode = [requests, keys, size, aborted] {
        DecodedVideos result;
        QMap<VideoKey, QImage> cache;
        for (const auto& key : keys) {
            if (aborted()) return result;
            QImage frame = videoFrameAt(key.first, key.second, size, &result.error, aborted);
            if (frame.isNull()) {
                if (result.error.isEmpty()) result.error = QString("Failed to decode preview frame for %1").arg(QFileInfo(key.first).fileName());
                return result;
            }
            cache.insert(key, std::move(frame));
        }
        for (const auto& request : requests) {
            if (aborted()) return result;
            auto frame = cache.value({request.path, request.sample.time});
            if (request.sample.mix > 0) frame = request.sample.blend(frame, cache.value({request.path, request.sample.headTime}));
            result.frames.insert(request.clipId, std::move(frame));
        }
        return result;
    };
    const auto compose = [project, time, size](const DecodedVideos& videos) { return Controller::composeProjectAt(project, time, size, &videos.frames); };
    struct Encoded { QString base64Png, error; int width = 0, height = 0; };
    const auto encode = [aborted](const QImage& image) {
        Encoded result; result.width = image.width(); result.height = image.height();
        if (aborted()) return result;
        QByteArray png;
        QBuffer buffer(&png);
        buffer.open(QIODevice::WriteOnly);
        if (image.save(&buffer, "PNG")) result.base64Png = QString::fromLatin1(png.toBase64());
        else result.error = "Failed to encode preview PNG";
        return result;
    };

    // Each step below ends here if Show mode started meanwhile.
    const auto stopped = [this, showStarted, finish = call.finish] {
        if (!c_.showMode && !showStarted->load()) return false;
        finish(errorResult("Preview rendering was cancelled because Show mode became active"));
        return true;
    };
    const auto job = std::make_shared<int>();
    previewJob_ = job;
    const auto answer = [this, job, stopped, finish = call.finish, revision = revision_, time, fps = project.fps,
                            projectSize = QSize(project.width, project.height), activeClips, activeMarkers](const Encoded& encoded) {
        if (stopped()) return;
        if (!encoded.error.isEmpty()) { finish(errorResult(encoded.error, revision)); return; }
        const QJsonObject meta{{"revision", static_cast<double>(revision)}, {"time", static_cast<double>(time)},
            {"seconds", seconds(time)}, {"timecode", timecode(time, fps)}, {"width", encoded.width}, {"height", encoded.height},
            {"project_width", projectSize.width()}, {"project_height", projectSize.height()},
            {"active_clips", activeClips}, {"active_markers", activeMarkers}};
        auto result = toolResult(meta); auto content = result["content"].toArray();
        content.prepend(QJsonObject{{"type", "image"}, {"data", encoded.base64Png}, {"mimeType", "image/png"}});
        result.insert("content", content);
        finish(result);
    };
    if (!hasText) {
        runJob(call.cancelled, 0, [decode, compose, encode, aborted] {
            const auto videos = decode();
            if (aborted()) return Encoded{};
            if (!videos.error.isEmpty()) { Encoded failed; failed.error = videos.error; return failed; }
            return encode(compose(videos));
        }, answer);
        return;
    }
    // Text is drawn on this thread, like the program output's.
    const auto composeHere = [this, job, stopped, compose, encode, answer, finish = call.finish, cancelled = call.cancelled, revision = revision_](const DecodedVideos& videos) {
        if (stopped()) return;
        if (!videos.error.isEmpty()) { finish(errorResult(videos.error, revision)); return; }
        runJob(cancelled, 0, [encode, image = compose(videos)] { return encode(image); }, answer);
    };
    if (requests.empty()) composeHere({});
    else runJob(call.cancelled, 0, decode, composeHere);
}
}
