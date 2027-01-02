#pragma once
// Audio fixtures and dialog helpers for the tests of the app and its media.
#include "app/Project.h"
#include "media/AudioSources.h"
#include "media/Media.h"
#include "support.h"
#include <QDialog>
#include <QElapsedTimer>
#include <QFile>
#include <QTimer>
#include <QUuid>
#include <QtEndian>
#include <functional>
#ifndef Q_OS_WIN
#include <fcntl.h>
#include <unistd.h>
#endif

namespace sav::test {
// Most media tests cover the prepared cache; streaming tests opt in.
inline void resetSettings() {
    QSettings().clear(); QSettings().setValue("audio/sources", "prepared"); setAudioPreparation(AudioPreparation::Prepared);
}
// Exact binary fractions make PCM conversion, stereo ordering and mono gain
// independently checkable without relying on FFmpeg to generate expectations.
inline float waveValue(Frame frame, int channel) {
    static constexpr float values[] = {-1.f, -.5f, -.25f, 0.f, .25f, .5f, .75f};
    return values[(frame + channel * 3) % 7];
}
inline QByteArray waveBytes(int bits, int type, int channels, int rate, bool extensible = false, Frame count = 17003) {
    QByteArray bytes; QDataStream out(&bytes, QIODevice::WriteOnly); out.setByteOrder(QDataStream::LittleEndian);
    out.setFloatingPointPrecision(QDataStream::SinglePrecision);
    const quint32 payload = static_cast<quint32>(count * channels * (bits / 8));
    out.writeRawData("RIFF", 4); out << quint32(0); out.writeRawData("WAVEJUNK", 8);
    out << quint32(1); out.writeRawData("x\0", 2); // Exercise odd-sized chunk padding.
    out.writeRawData("fmt ", 4); out << quint32(extensible ? 40 : 16) << quint16(extensible ? 0xfffe : type) << quint16(channels);
    out << quint32(rate) << quint32(rate * channels * (bits / 8)) << quint16(channels * (bits / 8)) << quint16(bits);
    if (extensible) {
        out << quint16(22) << quint16(bits) << quint32(channels == 1 ? 4 : 3) << quint32(type) << quint16(0) << quint16(0x10);
        const char tail[] = {char(0x80), 0, 0, char(0xaa), 0, 0x38, char(0x9b), 0x71}; out.writeRawData(tail, 8);
    }
    out.writeRawData("data", 4); out << payload;
    for (Frame i = 0; i < count; ++i) for (int channel = 0; channel < channels; ++channel) {
        const auto value = waveValue(i, channel);
        if (type == 3) out << value;
        else if (bits == 8) out << quint8(value * 128 + 128);
        else if (bits == 16) out << qint16(value * 32768);
        else if (bits == 24) {
            const auto sample = static_cast<quint32>(static_cast<qint32>(value * 8388608));
            out << quint8(sample) << quint8(sample >> 8) << quint8(sample >> 16);
        } else out << static_cast<qint32>(static_cast<double>(value) * 2147483648.);
    }
    if (payload & 1) out << quint8(0);
    qToLittleEndian<quint32>(static_cast<quint32>(bytes.size() - 8), bytes.data() + 4);
    return bytes;
}
inline void writeBytes(const QString& path, const QByteArray& bytes) {
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size()) throw std::runtime_error("Cannot write audio fixture");
}
inline float sampleAt(const AudioData& audio, Frame frame) {
    if (!audio.storage) return audio.samples[frame * 2];
    float stereo[2]; audio.storage->read(frame, stereo, 1); return stereo[0];
}
#ifndef Q_OS_WIN
// How many of this process's descriptors are open on files under prefix (a canonical path: a file, or a
// folder ending in '/'). Counting every descriptor would also count ones Qt or the system open lazily (an event loop,
// font or audio services), which differ between machines and runs.
inline int descriptorsOn(const QString& prefix) {
    if (prefix.isEmpty()) return -1; // Would match everything.
    int count = 0;
    for (const auto& name : QDir("/dev/fd").entryList(QDir::AllEntries | QDir::System | QDir::NoDotAndDotDot)) {
        bool ok = false; const int fd = name.toInt(&ok); if (!ok) continue;
#ifdef Q_OS_MACOS
        char target[PATH_MAX] = {};
        if (fcntl(fd, F_GETPATH, target) == -1) continue;
        const QString path = QFile::decodeName(target);
#else
        const QString path = QFile::symLinkTarget(QString("/proc/self/fd/%1").arg(fd));
#endif
        if (path.startsWith(prefix)) ++count;
    }
    return count;
}
#endif
// Runs action once the named dialog is showing. Setup code can run the event loop before the dialog's
// exec (CoreMIDI and some audio drivers do), so a zero-delay timer may fire before it is open. Gives up
// after timeout by closing whatever modal window is open, so a test fails instead of hanging.
inline void whenShown(QWidget& parent, const char* name, std::function<void(QDialog*)> action, int timeout = 10000) {
    auto* timer = new QTimer(&parent); auto started = std::make_shared<QElapsedTimer>(); started->start();
    QObject::connect(timer, &QTimer::timeout, &parent, [timer, started, name, action, timeout, &parent] {
        auto* dialog = parent.findChild<QDialog*>(name);
        const bool shown = dialog && dialog->isVisible();
        if (!shown && !started->hasExpired(timeout)) return;
        timer->stop(); timer->deleteLater();
        if (shown) action(dialog);
        else if (auto* modal = QApplication::activeModalWidget()) modal->close();
    });
    timer->start(5);
}
// Imports a resampled source with a unique last frame and returns its new cache key.
inline QString importCacheKey(const QString& path, Frame count, std::shared_ptr<const AudioData>* retained = nullptr) {
    auto bytes = waveBytes(16, 1, 2, 44100, false, count); bytes.replace(bytes.size() - 4, 4, QUuid::createUuid().toRfc4122().first(4));
    writeBytes(path, bytes);
    QDir caches(detail::audioCacheDirectory()); const auto before = caches.entryList({"*.pcm"}, QDir::Files);
    auto asset = loadMedia(path); if (retained) *retained = asset.audio;
    auto created = caches.entryList({"*.pcm"}, QDir::Files);
    for (const auto& name : before) created.removeAll(name);
    if (created.size() != 1) throw std::runtime_error("Expected one new audio cache");
    return created.front().chopped(4);
}
inline void setModified(const QString& path, const QDateTime& time) {
    QFile file(path);
    if (!file.open(QIODevice::ReadWrite) || !file.setFileTime(time, QFileDevice::FileModificationTime)) throw std::runtime_error("Cannot set fixture time");
}
inline QString openFailure(const QString& path, const QByteArray& bytes) {
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size()) return "Cannot write fixture";
    file.close();
    try { readProject(path); } catch (const std::runtime_error& e) { return QString::fromUtf8(e.what()); }
    return {};
}
}
