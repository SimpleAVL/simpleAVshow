#pragma once
#include "core/Model.h"
#include <QImage>
#include <QString>
#include <QStringList>
#include <condition_variable>
#include <deque>
#include <functional>
#include <mutex>
#include <stdexcept>
#include <thread>

namespace sav {
struct MediaAsset {
    QString id, path, name;
    QString binId; // Empty at the root of the show's Media tab. Independent of the source path.
    bool image = false, video = false;
    // Missing or unreadable when the show opened; clips keep their place until the source is relinked.
    bool offline = false;
    QString problem;
    double duration = 0, fps = 24;
    int width = 0, height = 0;
    QImage still;
    std::shared_ptr<const AudioData> audio;
};
enum class MediaKind { Audio, Image, Video, Unknown }; // In the order the Media tab sorts by type.
// What a file holds, judged by its extension alone. Opening it may still fail.
MediaKind mediaKindOf(const QString& path);
// Extensions of the media this build imports, in lower case. Some image formats depend on installed Qt plugins.
QStringList importableSuffixes();
// How compressed audio (anything but direct 48 kHz PCM WAV) is made playable. Stream imports
// quickly and decodes the original file during playback; Prepared decodes once into a PCM disk
// cache, so playback only reads samples. Both place every sample at the same show frame.
enum class AudioPreparation { Stream, Prepared };
void setAudioPreparation(AudioPreparation preparation) noexcept;
AudioPreparation audioPreparation() noexcept;
// For long work another thread may cancel: throws message once isCancelled says so. An empty check never cancels.
inline void throwIfCancelled(const std::function<bool()>& isCancelled, const char* message) {
    if (isCancelled && isCancelled()) throw std::runtime_error(message);
}
// Prepares audio for the current preference, or for one captured when a batch began.
// isCancelled is polled while probing and decoding; a cancelled load throws.
MediaAsset loadMedia(const QString& path, const std::function<bool()>& isCancelled = {});
MediaAsset loadMedia(const QString& path, AudioPreparation preparation, const std::function<bool()>& isCancelled = {});
// Closes streamed-audio decoders unused for a few seconds, wherever their sources are held (an armed
// show, undo history), so files are not kept open indefinitely; a later read reopens and seeks.
// Decoders of files that are gone close too, after a check that runs in the background unless wait.
void closeIdleStreams(bool wait = false);
// Audio that reads its source file (direct WAV or streamed), rebound to a byte-identical copy of that
// file: copy is where it is now, target where it will be renamed to unchanged. Null for audio that does
// not read its source (prepared caches, generated audio), which stays valid as it is.
std::shared_ptr<const AudioData> rebindAudioSource(const std::shared_ptr<const AudioData>& audio, const QString& copy, const QString& target);
// Decodes a single video frame at time (seconds) for offline previews without disturbing active readers.
// Returns a null image (and populates optional error) if the target timestamp cannot be reached.
QImage videoFrameAt(const QString& path, double time, QSize maximum = QSize(1920, 1080), QString* error = nullptr,
                    const std::function<bool()>& isCancelled = {});

// One worker per reader. No decoding or disk access on the audio thread.
// Corrupt packets and transient read/seek failures are skipped and counted; only
// unopenable media or a long run of consecutive failures sets error(). After an
// error, imageAt keeps returning the last good frame.
class VideoReader {
public:
    explicit VideoReader(QString path, QSize maximum = QSize(1920, 1080));
    ~VideoReader();
    QImage imageAt(double time);
    // Looping clips wrap from end back to start; the worker prerolls the frames
    // after start before the wrap. A negative start disables looping. Idempotent.
    void setLoop(double start, double end);
    static double prerollSeconds(double fps) noexcept { return 15. / (fps > 0 ? fps : 24.); }
    QString error() const;
    unsigned skipped() const;
private:
    struct FrameImage { double time; QImage image; };
    QString path_, error_;
    QSize maximum_;
    mutable std::mutex mutex_;
    std::condition_variable wake_;
    std::deque<FrameImage> cache_, head_;
    QImage shown_;
    double target_ = -1;
    double firstTime_ = 0;
    double loopStart_ = -1, loopEnd_ = 0;
    unsigned skipped_ = 0;
    bool stop_ = false;
    bool eof_ = false, headEof_ = false;
    std::thread worker_;
    void run();
};
}
