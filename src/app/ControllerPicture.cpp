#include "app/Controller.h"
#include <QPainter>
#include <algorithm>
#include <cmath>
#include <set>
#include <thread>

namespace sav {
namespace {
// What a failed video layer shows: its last picture if it ever drew one, otherwise nothing.
QString videoFallback(bool hadPicture) {
    return hadPicture ? QStringLiteral(" The picture holds its last frame; audio continues.")
                      : QStringLiteral(" This clip shows nothing until its file can be read again; audio continues.");
}
// Draws the picture clips at position over what painter holds, back to front: like other timeline editors,
// the topmost track is the front layer. image supplies a media clip's picture; null draws nothing.
void drawClips(QPainter& painter, const Project& project, Frame position,
               const std::function<QImage(std::size_t clip, const MediaAsset& asset, Frame local)>& image) {
    painter.setRenderHint(QPainter::SmoothPixmapTransform); painter.setRenderHint(QPainter::TextAntialiasing);
    const auto& show = project.show;
    const QRectF bounds(-project.width * .5, -project.height * .5, project.width, project.height);
    for (std::size_t track = show.tracks.size(); track-- > 0;) {
        if (!show.tracks[track].visual || show.tracks[track].muted) continue;
        for (std::size_t index = 0; index < show.clips.size(); ++index) {
            const auto& c = show.clips[index];
            if (c.track != static_cast<int>(track) || !c.contains(position)) continue;
            const Frame local = position - c.start;
            const double opacity = c.alpha.at(local, c.opacity);
            if (opacity <= 0) continue;
            painter.save(); painter.setOpacity(opacity);
            painter.translate(project.width * (.5 + c.positionX.at(local, c.x)), project.height * (.5 + c.positionY.at(local, c.y)));
            const double scale = c.size.at(local, c.scale); painter.scale(scale, scale);
            if (!c.text.empty()) {
                QFont font("Arial"); font.setPixelSize(project.height / 22); font.setWeight(QFont::Medium);
                painter.setFont(font); painter.setPen(Qt::white);
                painter.drawText(bounds.adjusted(project.width * .08, project.height * .08, -project.width * .08, -project.height * .08),
                    Qt::AlignCenter | Qt::TextWordWrap, QString::fromStdString(c.text));
            } else if (const auto* asset = clipAsset(project, c)) {
                if (const QImage source = image(index, *asset, local); !source.isNull()) {
                    const QSizeF fitted = QSizeF(source.size()).scaled(bounds.size(), Qt::KeepAspectRatio);
                    painter.drawImage(QRectF(-fitted.width() / 2, -fitted.height() / 2, fitted.width(), fitted.height()), source);
                }
            }
            painter.restore();
        }
    }
}
}

void Controller::closeVideo(std::unique_ptr<ClipVideoReader> reader) {
    if (!reader) return;
    auto holder = std::make_shared<std::unique_ptr<ClipVideoReader>>(std::move(reader));
    try { std::thread([holder] { holder->reset(); }).detach(); } catch (...) {} // Otherwise it closes here.
}

void Controller::retireVideo(const std::string& clip) {
    videoErrors_.erase(clip); recovering_.insert(clip); // Its last frame stands in until the new reader has one.
    const auto it = videos_.find(clip); if (it == videos_.end()) return;
    // Its worker may still be blocked reading a share; joining it here would freeze the controls.
    closeVideo(std::move(it->second)); videos_.erase(it);
}

void Controller::forgetVideos() {
    videos_.clear(); videoErrors_.clear(); clipFrames_.clear(); recovering_.clear(); videoProblems_.clear(); lastPicture_ = {}; lastComposed_ = -1;
}

void Controller::promoteVideoWarning() {
    // Another picture still frozen keeps the banner's warning once the one shown is resolved.
    if (!playbackProblem.isEmpty()) return;
    for (const auto& [clip, problem] : videoProblems_) if (!recovering_.contains(clip)) { playbackProblem = problem; return; } // Not one reopening.
}

QImage Controller::compose() {
    const Frame position = this->position();
    // Pre-roll the next clip on each layer. Keep readers only for active/upcoming clips.
    std::set<std::string> needed;
    for (std::size_t track = 0; track < project.show.tracks.size(); ++track) {
        if (!project.show.tracks[track].visual || project.show.tracks[track].muted) continue;
        const Clip* upcoming = nullptr;
        for (const auto& clip : project.show.clips) {
            if (clip.track != static_cast<int>(track)) continue;
            const auto* asset = clipAsset(project, clip);
            if (!asset || !asset->video) continue;
            if (clip.contains(position)) needed.insert(clip.id);
            else if (clip.start > position && (!upcoming || clip.start < upcoming->start)) upcoming = &clip;
        }
        if (upcoming) {
            // Seeking to a trimmed loop may require decoding a long GOP.
            // Give only the closest clip on the layer up to one extra second.
            const Frame lead = upcoming->loop && upcoming->crossfade
                ? std::clamp(upcoming->offset, Frame{sampleRate}, Frame{2 * sampleRate}) : sampleRate;
            if (upcoming->start - position <= lead) needed.insert(upcoming->id);
        }
    }
    for (auto it = videos_.begin(); it != videos_.end();) {
        if (!needed.contains(it->first)) { videoErrors_.erase(it->first); closeVideo(std::move(it->second)); it = videos_.erase(it); }
        else ++it;
    }
    // A clip leaving the picture takes its video warning with it, unless a newer problem replaced it.
    bool cleared = false;
    for (auto it = videoProblems_.begin(); it != videoProblems_.end();) {
        if (needed.contains(it->first)) { ++it; continue; }
        if (playbackProblem == it->second) { playbackProblem.clear(); cleared = true; }
        if (status == it->second) report(QString()); // Not left in the status bar either.
        it = videoProblems_.erase(it);
    }
    if (cleared) promoteVideoWarning();
    std::erase_if(clipFrames_, [&](const auto& entry) { return !needed.contains(entry.first); });
    std::erase_if(recovering_, [&](const std::string& clip) { return !needed.contains(clip); });
    for (const auto& clip : project.show.clips) {
        if (!needed.contains(clip.id)) continue;
        const auto* asset = clipAsset(project, clip);
        if (asset && asset->video && !videos_.contains(clip.id)) {
            videos_[clip.id] = std::make_unique<ClipVideoReader>(clip, *asset, QSize(project.width, project.height), project.show.tracks[clip.track].async);
        }
    }
    // Async videos keep their own clock through pauses and holds; their pictures change while show time stands still.
    // Multiply first so exact picture boundaries (e.g. 2.28 s at 25 fps)
    // don't round back into the previous cached frame during a dissolve.
    const auto pictureFrame = [this](Frame at) { return static_cast<Frame>(std::floor(at * project.fps / sampleRate)); };
    std::vector<Frame> clocks;
    for (std::size_t i = 0; i < project.show.clips.size(); ++i) {
        const auto& clip = project.show.clips[i]; const auto& track = project.show.tracks[clip.track];
        if (!track.visual || !track.async || track.muted || !clip.contains(position)) continue;
        const Frame source = transport.asyncSource(i);
        clocks.push_back(source < 0 ? source : pictureFrame(source));
    }
    const Frame frame = pictureFrame(position);
    // A reopened video that is drawn is polled until it has a picture, even while show time stands still (a hold).
    // recoveringDrawn_: the last pass polled a recovering clip's reader (it is visible, not skipped).
    // A reader that failed since the last pass (decoding ahead during a hold) is reported, not hidden by the cache.
    const bool newError = std::any_of(videos_.begin(), videos_.end(), [&](const auto& entry) { return !videoErrors_.contains(entry.first) && !entry.second->error().isEmpty(); });
    if (frame == lastComposed_ && clocks == lastClocks_ && !lastPicture_.isNull() && !recoveringDrawn_ && !newError) return lastPicture_;
    recoveringDrawn_ = false;
    QImage picture(project.width, project.height, QImage::Format_RGB32); picture.fill(Qt::black);
    QPainter painter(&picture);
    bool waiting = false;
    drawClips(painter, project, position, [&](std::size_t index, const MediaAsset& a, Frame local) {
        if (!a.video) return a.still;
        const auto& c = project.show.clips[index];
        const auto it = videos_.find(c.id);
        if (it == videos_.end()) { waiting = true; return QImage(); }
        const Frame cursor = project.show.tracks[c.track].async ? transport.asyncSource(index) : Transport::dormantSource;
        const QImage source = it->second->imageAt(videoSampleAt(c, a, local, cursor));
        const QString error = it->second->error(); // One reading: the reader's worker can fail at any moment.
        // A failed reader freezes its picture; audio and cues continue.
        if (!error.isEmpty() && !videoErrors_.contains(c.id)) {
            videoErrors_.insert(c.id);
            report("Video error in " + a.name + ": " + error + videoFallback(!source.isNull() || clipFrames_.contains(c.id)));
            playbackProblem = videoProblems_[c.id] = status;
        }
        if (!error.isEmpty()) recovering_.erase(c.id); // Failed again: no longer polled every frame.
        if (!source.isNull()) {
            clipFrames_[c.id] = source;
            // A reopened reader that delivers a picture resolves its own warning, not a newer problem.
            if (recovering_.erase(c.id) && error.isEmpty()) {
                const auto problem = videoProblems_.find(c.id);
                if (problem != videoProblems_.end()) {
                    const bool shown = playbackProblem == problem->second;
                    if (shown) playbackProblem.clear();
                    if (status == problem->second) report("Picture restored: " + a.name + ".");
                    videoProblems_.erase(problem);
                    if (shown) promoteVideoWarning();
                }
            }
            return source;
        }
        if (recovering_.contains(c.id) || !error.isEmpty() || missingNow_.contains(a.path)) {
            // A reopened reader starting, one that failed without a picture, or a file known to be
            // missing (its read may be stalled): this layer keeps its last frame (or none) and the
            // others go on.
            recoveringDrawn_ |= recovering_.contains(c.id);
            if (const auto held = clipFrames_.find(c.id); held != clipFrames_.end()) return held->second;
        } else waiting = true;
        return QImage();
    });
    painter.end();
    // Readers not drawn this pass (upcoming, or a layer at zero opacity) report their failures too, once.
    for (const auto& [clip, reader] : videos_) {
        if (videoErrors_.contains(clip)) continue;
        const QString error = reader->error(); if (error.isEmpty()) continue;
        const auto* found = project.show.clip(clip); const auto* asset = found ? clipAsset(project, *found) : nullptr;
        videoErrors_.insert(clip); recovering_.erase(clip);
        report("Video error in " + (asset ? asset->name : QString("a video")) + ": " + error + videoFallback(clipFrames_.contains(clip)));
        playbackProblem = videoProblems_[clip] = status;
    }
    if (waiting) {
        ++lateFrames; lastComposed_ = -1; // An unfinished picture is never reused for this frame.
        if (!lastPicture_.isNull()) return lastPicture_;
        return picture;
    }
    lastComposed_ = frame; lastClocks_ = std::move(clocks); lastPicture_ = picture; return picture;
}

QImage Controller::composeProjectAt(const Project& project, Frame position, QSize maximum, const QMap<std::string, QImage>* videoFrames) {
    QSize outSize(project.width, project.height);
    if (maximum.isValid() && (outSize.width() > maximum.width() || outSize.height() > maximum.height()))
        outSize = outSize.scaled(maximum, Qt::KeepAspectRatio);
    QImage picture(outSize, QImage::Format_RGB32); picture.fill(Qt::black);
    QPainter painter(&picture);
    painter.scale(static_cast<double>(outSize.width()) / std::max(1, project.width),
                  static_cast<double>(outSize.height()) / std::max(1, project.height));
    drawClips(painter, project, position, [&](std::size_t index, const MediaAsset& asset, Frame local) {
        if (asset.offline) return QImage();
        if (!asset.video) return asset.still;
        const auto& clip = project.show.clips[index];
        if (videoFrames) return videoFrames->value(clip.id);
        const auto sample = videoSampleAt(clip, asset, local);
        const QImage source = videoFrameAt(asset.path, sample.time, outSize);
        return sample.mix > 0 ? sample.blend(source, videoFrameAt(asset.path, sample.headTime, outSize)) : source;
    });
    painter.end();
    return picture;
}
}
