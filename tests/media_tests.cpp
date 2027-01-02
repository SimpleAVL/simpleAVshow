#include "app/Project.h"
#include "media/AudioSources.h"
#include "media/Media.h"
#include "media_fixtures.h"
#include <QFile>
#include <QLockFile>
#include <QProcess>
#include <QUuid>
#include <QtEndian>
#include <limits>
#include <future>
#ifndef Q_OS_WIN
#include <unistd.h>
#endif

using namespace sav;
using namespace sav::test;
class MediaTests : public QObject {
    Q_OBJECT
    Home home_;
private slots:
    void initTestCase() { home_.setUp("MediaTests"); }
    void cleanupTestCase() { home_.removeCaches(); }
    void init() { resetSettings(); }
    void loopCrossfadeInterpolatesVideoAlpha() {
        QImage solid(4, 3, QImage::Format_RGBA8888); solid.fill(Qt::red);
        QImage blank(1, 1, QImage::Format_RGBA8888); blank.fill(Qt::transparent);
        const VideoSample quarter{0, 0, .25};
        const auto out = quarter.blend(solid, blank), in = quarter.blend(blank, solid);
        QCOMPARE(out.size(), solid.size()); QCOMPARE(in.size(), solid.size());
        QVERIFY(std::abs(out.pixelColor(2, 1).alpha() - 191) <= 1);
        QVERIFY(std::abs(in.pixelColor(2, 1).alpha() - 64) <= 1);
        QCOMPARE(out.pixelColor(2, 1).red(), 255); QCOMPARE(in.pixelColor(2, 1).red(), 255);
        QCOMPARE(quarter.blend(solid, solid).pixelColor(2, 1), QColor(Qt::red));
    }
    void loopCrossfadeBlendsVideoInProgramAndPreview() {
        const QString ffmpeg = QStandardPaths::findExecutable("ffmpeg"); if (ffmpeg.isEmpty()) QSKIP("ffmpeg fixture generation unavailable");
        QTemporaryDir dir; const auto path = dir.filePath("dissolve.mkv");
        QProcess process; process.start(ffmpeg, {"-hide_banner", "-loglevel", "error", "-y", "-f", "lavfi", "-i", "color=red:s=160x90:r=24:d=3",
            "-vf", "drawbox=color=yellow:t=fill:enable='gte(t,1.5)',drawbox=color=blue:t=fill:enable='gte(t,2)'", "-c:v", "ffv1", path});
        QVERIFY(process.waitForFinished(15000)); QCOMPARE(process.exitCode(), 0);
        Project p = newProject(); p.width = 320; p.height = 240;
        const auto asset = loadMedia(path); p.assets.insert(asset.id, asset);
        Clip clip; clip.id = "picture"; clip.assetId = asset.id.toStdString(); clip.offset = frames(.5);
        clip.loop = clip.crossfade = true; clip.crossfadeLength = frames(1); clip.opacity = .75;
        p.show.clips.push_back(clip);
        MediaAsset background; background.id = "background"; background.image = true;
        background.still = QImage(16, 9, QImage::Format_RGB32); background.still.fill(Qt::green);
        p.assets.insert(background.id, background);
        Clip layer; layer.id = layer.assetId = "background"; layer.track = 1; p.show.clips.push_back(layer);
        Controller c; c.replace(p);
        const auto matches = [](const QImage& image, QColor target) {
            const auto pixel = image.pixelColor(160, 120);
            return std::abs(pixel.red() - target.red()) <= 5 && std::abs(pixel.green() - target.green()) <= 5 && std::abs(pixel.blue() - target.blue()) <= 5;
        };
        // The blue tail dissolves into red. At the wrap the next pass has
        // already used its first second, so it continues on yellow.
        const QColor purple(95, 64, 95), yellow(190, 254, 0);
        for (const auto& [time, color] : std::vector<std::pair<double, QColor>>{
                 {0, {190, 64, 0}}, {1.5, {0, 64, 190}}, {2, purple}, {2.5, yellow}, {3.5, purple}, {4, yellow}}) {
            const auto still = Controller::composeProjectAt(c.project, frames(time));
            QVERIFY2(matches(still, color), qPrintable(QString("At %1 s, expected %2, got %3")
                .arg(time).arg(color.name(), still.pixelColor(160, 120).name())));
            QVERIFY(c.seek(frames(time)));
            QTRY_VERIFY_WITH_TIMEOUT(matches(c.compose(), color), 3000);
        }
        // Even a very short async clip needs both readers during a long hold.
        p.show.clips[0].duration = frames(.25);
        p.fps = 25; p.show.tracks[0].async = true; p.show.markers.push_back({"hold", "Hold", 0, true});
        c.replace(p); QVERIFY(c.transport.command({Action::Play}));
        c.transport.render(nullptr, static_cast<unsigned>(frames(1.74)), 0);
        QCOMPARE(c.transport.state(), State::Held); QCOMPARE(c.position(), Frame{0});
        QTRY_VERIFY_WITH_TIMEOUT(matches(c.compose(), QColor(46, 64, 145)), 3000);
        // The next async frame is exactly 2.28 s into the source. It must not
        // reuse the cached frame at 2.24 s due to floating-point rounding.
        c.transport.render(nullptr, static_cast<unsigned>(frames(.04)), 0);
        QTRY_VERIFY_WITH_TIMEOUT(matches(c.compose(), QColor(53, 64, 137)), 3000);
        c.transport.render(nullptr, static_cast<unsigned>(frames(.22)), 0);
        QTRY_VERIFY_WITH_TIMEOUT(matches(c.compose(), purple), 3000);
        c.transport.render(nullptr, static_cast<unsigned>(frames(.5)), 0);
        QCOMPARE(c.transport.asyncSource(0), frames(1.5));
        QTRY_VERIFY_WITH_TIMEOUT(matches(c.compose(), yellow), 3000);
    }
    void longGopVideoContinuesFromTheIncomingReader() {
        const QString ffmpeg = QStandardPaths::findExecutable("ffmpeg"); if (ffmpeg.isEmpty()) QSKIP("ffmpeg fixture generation unavailable");
        QTemporaryDir dir; const auto path = dir.filePath("long-gop.mp4");
        // Only the first frame is a keyframe. The first frame after each
        // dissolve changes color so a stale composition cannot pass.
        QProcess process; process.start(ffmpeg, {"-hide_banner", "-loglevel", "error", "-f", "lavfi", "-i", "color=red:s=320x180:r=30:d=8",
            "-vf", "drawbox=color=yellow:t=fill:enable='gte(t,2)',drawbox=color=blue:t=fill:enable='gte(t,4)',drawbox=color=lime:t=fill:enable='gte(t,6)'",
            "-c:v", "libx264", "-preset", "ultrafast", "-g", "300", "-sc_threshold", "0", path});
        QVERIFY(process.waitForFinished(15000));
        const auto errors = process.readAllStandardError();
        if (errors.contains("Unknown encoder")) QSKIP("libx264 unavailable");
        QVERIFY2(process.exitCode() == 0, errors.constData());
        Project p = newProject(); p.width = 320; p.height = 240; p.fps = 30;
        const auto asset = loadMedia(path); p.assets.insert(asset.id, asset);
        Clip clip; clip.id = "pic"; clip.assetId = asset.id.toStdString(); clip.start = frames(5); clip.duration = frames(20);
        clip.loop = clip.crossfade = true;
        const auto closeTo = [](QColor actual, QColor expected) {
            return std::abs(actual.red() - expected.red()) < 25 && std::abs(actual.green() - expected.green()) < 25 &&
                std::abs(actual.blue() - expected.blue()) < 25;
        };
        const struct { int offset, overlap; QColor before, after; } cases[] = {
            {0, 2, Qt::red, Qt::yellow}, {0, 4, Qt::yellow, Qt::blue}, {4, 2, Qt::blue, Qt::green}};
        for (const auto& test : cases) {
            clip.offset = frames(test.offset); clip.crossfadeLength = frames(test.overlap); p.show.clips = {clip};
            Controller c; c.replace(p);
            QVERIFY(c.transport.command({Action::Play}));
            c.transport.render(nullptr, sampleRate, 0); c.compose(); // Play before the clip's preroll window.
            for (int pass = 0; pass < 2; ++pass) {
                const Frame span = frames(8) - clip.offset;
                const Frame wrap = clip.start + span + pass * (span - clip.crossfadeLength);
                QVERIFY(c.seek(wrap - frames(.085)));
                if (pass == 0 && test.offset > 0) {
                    // A live seek into an overlap must start preparing the
                    // next pass on the first request, even with cold readers.
                    c.compose();
#ifndef Q_OS_WIN
                    QTRY_COMPARE_WITH_TIMEOUT(descriptorsOn(QFileInfo(path).canonicalFilePath()), 3, 3000);
#endif
                }
                const auto beforeWrap = [&] { return closeTo(c.compose().pixelColor(160, 120), test.before); };
                QTRY_VERIFY_WITH_TIMEOUT(beforeWrap(), 3000);
                QTest::qWait(100); // Let the incoming reader finish its lookahead.
                const unsigned late = c.lateFrames;
                // A tiny backwards scrub within the same frame is not a wrap.
                QVERIFY(c.seek(wrap - frames(.09))); QVERIFY(beforeWrap()); QCOMPARE(c.lateFrames, late);
                QVERIFY(c.transport.command({Action::Play}));
                c.transport.render(nullptr, static_cast<unsigned>(frames(.09)), 0);
                QCOMPARE(c.position(), wrap);
                QVERIFY(closeTo(c.compose().pixelColor(160, 120), test.after));
                QCOMPARE(c.lateFrames, late);
            }
        }
        // A mid-show entry prioritizes the first picture. A short first
        // pass also needs the incoming reader early, but never the standby.
        for (const int offset : {2, 4}) {
            clip.offset = frames(offset); clip.crossfadeLength = frames((8 - offset) / 2);
            p.show.clips = {clip};
            Controller c; c.replace(p); QVERIFY(c.seek(frames(2)));
            QVERIFY(c.transport.command({Action::Play}));
            c.transport.render(nullptr, sampleRate, 0); QCOMPARE(c.position(), frames(3));
            c.compose(); // The trimmed loop gets two seconds of entry preroll.
            QTest::qWait(300);
#ifndef Q_OS_WIN
            const auto canonical = QFileInfo(path).canonicalFilePath();
            QCOMPARE(descriptorsOn(canonical), offset == 2 ? 1 : 2);
#endif
            c.transport.render(nullptr, 2 * sampleRate, 0); QCOMPARE(c.position(), frames(5));
            QVERIFY(closeTo(c.compose().pixelColor(160, 120), offset == 2 ? Qt::yellow : Qt::blue));
            QCOMPARE(c.lateFrames, 0u);
#ifndef Q_OS_WIN
            // Advance playback while the remaining readers start.
            QTRY_VERIFY_WITH_TIMEOUT(([&] {
                c.transport.render(nullptr, sampleRate / 30, 0); c.compose();
                return descriptorsOn(canonical) == 3;
            }()), 3000);
#endif
        }
    }
    void videoDecodeSeekAndAudioResample() {
        const QString ffmpeg = QStandardPaths::findExecutable("ffmpeg"); if (ffmpeg.isEmpty()) QSKIP("ffmpeg CLI is unavailable for fixture generation");
        QTemporaryDir dir; const QString file = dir.filePath("two-colors.mkv");
        QProcess process; process.start(ffmpeg, {"-hide_banner", "-loglevel", "error", "-y", "-f", "lavfi", "-i", "color=red:s=320x180:r=24:d=1", "-f", "lavfi", "-i", "color=blue:s=320x180:r=24:d=1", "-f", "lavfi", "-i", "sine=frequency=440:sample_rate=44100:duration=2", "-filter_complex", "[0:v][1:v]concat=n=2:v=1:a=0[v]", "-map", "[v]", "-map", "2:a", "-c:v", "ffv1", "-c:a", "pcm_s16le", file});
        QVERIFY(process.waitForFinished(15000)); QCOMPARE(process.exitCode(), 0);
        const auto asset = loadMedia(file); QVERIFY(asset.video); QVERIFY(asset.audio); QCOMPARE(asset.width, 320); QCOMPARE(asset.audio->length(), frames(2));
        QVERIFY(asset.audio->samples.empty()); QVERIFY(asset.audio->storage);
        VideoReader reader(file); QImage image;
        QTRY_VERIFY_WITH_TIMEOUT(!(image = reader.imageAt(.5)).isNull(), 3000);
        QVERIFY(image.pixelColor(100, 100).red() > 200); QVERIFY(image.pixelColor(100, 100).blue() < 30);
        QTRY_VERIFY_WITH_TIMEOUT(!(image = reader.imageAt(1.5)).isNull(), 3000);
        QVERIFY(image.pixelColor(100, 100).blue() > 200); QVERIFY(image.pixelColor(100, 100).red() < 30);
        QTRY_VERIFY_WITH_TIMEOUT(!(image = reader.imageAt(.2)).isNull(), 3000);
        QVERIFY(image.pixelColor(100, 100).red() > 200); QVERIFY(reader.error().isEmpty());
    }
    void videoSkipsCorruptPackets() {
        const QString ffmpeg = QStandardPaths::findExecutable("ffmpeg"); if (ffmpeg.isEmpty()) QSKIP("ffmpeg CLI is unavailable for fixture generation");
        QTemporaryDir dir; const QString file = dir.filePath("corrupt.mkv");
        QProcess process; process.start(ffmpeg, {"-hide_banner", "-loglevel", "error", "-y", "-f", "lavfi", "-i", "color=red:s=160x90:r=24:d=1", "-f", "lavfi", "-i", "color=blue:s=160x90:r=24:d=3", "-filter_complex", "[0:v][1:v]concat=n=2:v=1:a=0[v]", "-map", "[v]", "-c:v", "png", file});
        QVERIFY(process.waitForFinished(15000)); QCOMPARE(process.exitCode(), 0);
        QFile source(file); QVERIFY(source.open(QIODevice::ReadOnly)); const auto original = source.readAll(); source.close();
        // Damage the zlib streams of chosen frames; the container stays intact.
        auto damage = [&](const QString& path, int first, int end) {
            auto bytes = original; qsizetype at = 0; int damaged = 0;
            for (int frame = 0; (at = bytes.indexOf("IDAT", at)) >= 0; ++frame, at += 4)
                if (frame >= first && frame < end) { for (int i = 8; i < 16; ++i) bytes[at + i] = static_cast<char>(bytes[at + i] ^ 0x5a); ++damaged; }
            writeBytes(path, bytes); return damaged;
        };
        QCOMPARE(damage(dir.filePath("middle.mkv"), 20, 30), 10); // Spans the colour change.
        VideoReader reader(dir.filePath("middle.mkv")); QImage image;
        for (int frame = 0; frame < 46; ++frame)
            QTRY_VERIFY_WITH_TIMEOUT(!(image = reader.imageAt(frame / 24.)).isNull(), 3000);
        QVERIFY(image.pixelColor(80, 45).blue() > 200); QVERIFY(image.pixelColor(80, 45).red() < 30);
        QVERIFY(reader.error().isEmpty()); QVERIFY(reader.skipped() >= 10);
        // More than 50 consecutive failures are fatal, but the picture freezes on the last good frame.
        QCOMPARE(damage(dir.filePath("tail.mkv"), 30, 96), 66);
        VideoReader broken(dir.filePath("tail.mkv"));
        for (int frame = 0; frame < 29; ++frame)
            QTRY_VERIFY_WITH_TIMEOUT(!(image = broken.imageAt(frame / 24.)).isNull(), 3000);
        QTRY_VERIFY_WITH_TIMEOUT(!broken.error().isEmpty(), 3000); QVERIFY(broken.skipped() > 50);
        const QImage frozen = broken.imageAt(3.5); QVERIFY(!frozen.isNull()); QCOMPARE(frozen, image);
        VideoReader missing(dir.filePath("missing.mkv"));
        QTRY_VERIFY_WITH_TIMEOUT(!missing.error().isEmpty(), 3000); QVERIFY(missing.imageAt(0).isNull());
    }
    void loopingVideoPrerollsTheLoopHead() {
        const QString ffmpeg = QStandardPaths::findExecutable("ffmpeg"); if (ffmpeg.isEmpty()) QSKIP("ffmpeg CLI is unavailable for fixture generation");
        QTemporaryDir dir; const QString file = dir.filePath("loop.mkv");
        QProcess process; process.start(ffmpeg, {"-hide_banner", "-loglevel", "error", "-y", "-f", "lavfi", "-i", "color=red:s=160x90:r=24:d=1", "-f", "lavfi", "-i", "color=blue:s=160x90:r=24:d=1", "-filter_complex", "[0:v][1:v]concat=n=2:v=1:a=0[v]", "-map", "[v]", "-c:v", "ffv1", file});
        QVERIFY(process.waitForFinished(15000)); QCOMPARE(process.exitCode(), 0);
        const auto asset = loadMedia(file); const double loopStart = .5;
        VideoReader reader(file); reader.setLoop(loopStart, asset.duration); QImage image;
        for (int cycle = 0; cycle < 2; ++cycle) {
            // Play the tail of the loop as Controller::compose would, then wrap.
            for (int frame = 36; frame < 48; ++frame)
                QTRY_VERIFY_WITH_TIMEOUT(!(image = reader.imageAt(frame / 24.)).isNull(), 3000);
            QVERIFY(image.pixelColor(80, 45).blue() > 200);
            QTest::qWait(300);
            image = reader.imageAt(loopStart + std::fmod(48 / 24. - loopStart, asset.duration - loopStart));
            QVERIFY(!image.isNull()); QVERIFY(image.pixelColor(80, 45).red() > 200);
            for (int frame = 13; frame < 30; ++frame)
                QTRY_VERIFY_WITH_TIMEOUT(!(image = reader.imageAt(frame / 24.)).isNull(), 3000);
            QVERIFY(image.pixelColor(80, 45).blue() > 200);
        }
        QVERIFY(reader.error().isEmpty()); QCOMPARE(reader.skipped(), 0u);
    }
    void monoFrontLeftDecodesAsCentre() {
        // WAVE_FORMAT_EXTENSIBLE mono with a front-left mask bypasses direct PCM and decodes through FFmpeg.
        QTemporaryDir dir; const auto path = dir.filePath("front-left.wav");
        auto bytes = waveBytes(16, 1, 1, sampleRate, true); qToLittleEndian<quint32>(1, bytes.data() + 50); writeBytes(path, bytes);
        const auto asset = loadMedia(path); QVERIFY(asset.audio); QVERIFY(asset.audio->mono); QCOMPARE(asset.audio->length(), 17003);
        float samples[200]; asset.audio->storage->read(1000, samples, 100);
        for (int i = 0; i < 100; ++i) {
            QVERIFY(std::abs(samples[i * 2] - waveValue(1000 + i, 0)) < 1e-4f); QCOMPARE(samples[i * 2 + 1], samples[i * 2]);
        }
    }
    void compatiblePcmUsesSourceFile_data() {
        QTest::addColumn<int>("bits"); QTest::addColumn<int>("type");
        QTest::addColumn<int>("channels"); QTest::addColumn<bool>("extensible");
        for (int channels : {1, 2}) for (int bits : {8, 16, 24, 32}) for (bool extensible : {false, true}) {
            const auto name = QString("pcm%1-%2-%3").arg(bits).arg(channels).arg(extensible);
            QTest::newRow(qPrintable(name)) << bits << 1 << channels << extensible;
        }
        for (int channels : {1, 2}) for (bool extensible : {false, true}) {
            const auto name = QString("float32-%1-%2").arg(channels).arg(extensible);
            QTest::newRow(qPrintable(name)) << 32 << 3 << channels << extensible;
        }
    }
    void compatiblePcmUsesSourceFile() {
        QFETCH(int, bits); QFETCH(int, type); QFETCH(int, channels); QFETCH(bool, extensible);
        QTemporaryDir dir; const auto path = dir.filePath("source.wav");
        const auto bytes = waveBytes(bits, type, channels, sampleRate, extensible); writeBytes(path, bytes);
        QDir caches(detail::audioCacheDirectory()); const auto before = caches.entryList(QDir::Files);
        const auto asset = loadMedia(path);
        QVERIFY(asset.audio); QVERIFY(asset.audio->storage); QVERIFY(asset.audio->samples.empty());
        QCOMPARE(asset.audio->length(), 17003); QCOMPARE(asset.audio->mono, channels == 1);
        QCOMPARE(caches.entryList(QDir::Files), before);
        float samples[8]; asset.audio->storage->read(8191, samples, 4);
        for (int i = 0; i < 4; ++i) {
            QCOMPARE(samples[i * 2], waveValue(8191 + i, 0));
            QCOMPARE(samples[i * 2 + 1], waveValue(8191 + i, channels == 1 ? 0 : 1));
        }
        QCOMPARE(asset.audio->peakAt(0), 1.f);
        // A short loop straddles a block boundary and wraps to a nonzero offset.
        auto show = std::make_shared<Show>(); show->duration = frames(1);
        show->tracks.push_back({"audio", "Audio", false, false, false, 1, channels == 1 ? -1. : 0., 0, 1});
        Clip clip; clip.audio = asset.audio; clip.duration = show->duration; clip.offset = 16379; clip.loop = true;
        show->clips.push_back(clip);
        Transport transport; transport.configure(show); QVERIFY(!transport.audioReadFailed()); transport.command({Action::Play});
        std::vector<float> output(4000); transport.render(output.data(), 2000, 2);
        QCOMPARE(transport.bufferWaits(), 0u);
        for (Frame i = 0; i < 2000; ++i) {
            const auto source = clip.offset + i % (17003 - clip.offset);
            QCOMPARE(output[i * 2], waveValue(source, 0));
            QCOMPARE(output[i * 2 + 1], channels == 1 ? 0.f : waveValue(source, 1));
        }
        // A seek during playback fades the new position in; it reaches full level after the fade.
        output.resize(Transport::fadeFrames * 2);
        transport.command({Action::Seek, 7}); transport.render(output.data(), Transport::fadeFrames, 2);
        QCOMPARE(output[(Transport::fadeFrames - 1) * 2], waveValue(clip.offset + 6 + Transport::fadeFrames, 0));
        QVERIFY(QFile::remove(path));
        QVERIFY_THROWS_EXCEPTION(std::runtime_error, asset.audio->storage->read(0, samples, 1));
        // Direct storage must leave original bytes untouched.
        writeBytes(path, bytes); QFile source(path); QVERIFY(source.open(QIODevice::ReadOnly)); QCOMPARE(source.readAll(), bytes);
    }
    void changedPcmSourceStopsPlayback_data() {
        QTest::addColumn<bool>("preserveTimestamp");
        QTest::newRow("changed-timestamp") << false;
        QTest::newRow("preserved-timestamp") << true;
    }
    void changedPcmSourceStopsPlayback() {
        QFETCH(bool, preserveTimestamp);
        QTemporaryDir dir; const auto path = dir.filePath("source.wav");
        auto bytes = waveBytes(16, 1, 1, sampleRate); writeBytes(path, bytes);
        const auto asset = loadMedia(path);
        QFile source(path); QVERIFY(source.open(QIODevice::ReadWrite));
        const auto changedTime = QFileInfo(path).lastModified().addSecs(preserveTimestamp ? 0 : 2);
        QVERIFY(source.seek(bytes.size() - 2)); QCOMPARE(source.write("\0\0", 2), 2);
        QVERIFY(source.flush()); QVERIFY(source.setFileTime(changedTime, QFileDevice::FileModificationTime)); source.close();
        QCOMPARE(QFileInfo(path).lastModified(), changedTime);
        float sample[2]; QVERIFY_THROWS_EXCEPTION(std::runtime_error, asset.audio->storage->read(asset.audio->length() - 1, sample, 1));
        auto show = std::make_shared<Show>(); show->duration = frames(1); show->tracks.push_back({"audio", "Audio"});
        Clip clip; clip.audio = asset.audio; clip.duration = show->duration; show->clips.push_back(clip);
        Transport transport; transport.configure(show); QVERIFY(transport.audioReadFailed());
        transport.command({Action::Seek, asset.audio->length() - 1}); transport.command({Action::Play}); transport.render(sample, 1, 2);
        QCOMPARE(transport.position(), asset.audio->length() - 1); QCOMPARE(sample[0], 0.f);
        QVERIFY(loadMedia(path).audio->samples.empty()); // Reopening binds the changed source.
    }
    void persistentAudioCacheReuseInvalidationAndRecovery() {
        QTemporaryDir dir; const auto source = dir.filePath("resample.wav");
        const auto original = waveBytes(16, 1, 2, 44100, false, 44100); writeBytes(source, original);
        QDir caches(detail::audioCacheDirectory()); const auto before = caches.entryList({"*.pcm"}, QDir::Files);
        auto first = loadMedia(source); QVERIFY(first.audio); QCOMPARE(first.audio->length(), frames(1));
        auto created = caches.entryList({"*.pcm"}, QDir::Files);
        for (const auto& name : before) created.removeAll(name);
        QCOMPARE(created.size(), 1);
        const auto pcm = caches.filePath(created.front());
        const auto metadata = pcm.left(pcm.size() - 4) + ".meta";
        std::vector<float> expected(static_cast<std::size_t>(first.audio->length()) * 2);
        first.audio->storage->read(0, expected.data(), static_cast<std::size_t>(first.audio->length()));
        const auto peaks = first.audio->peaks; first.audio.reset();
        QVERIFY(QFileInfo::exists(pcm)); // Cache survives the last in-memory owner.
        const auto sentinel = QDateTime::fromMSecsSinceEpoch(946684800000ll).toUTC();
        QFile cacheFile(pcm); QVERIFY(cacheFile.open(QIODevice::ReadWrite));
        QVERIFY(cacheFile.setFileTime(sentinel, QFileDevice::FileModificationTime)); cacheFile.close();
        QFile metaFile(metadata); QVERIFY(metaFile.open(QIODevice::ReadWrite));
        QVERIFY(metaFile.setFileTime(sentinel, QFileDevice::FileModificationTime)); metaFile.close();
        // Same content at another path shares the artifact without rewriting it;
        // reuse only touches the metadata timestamp for least-recently-used trimming.
        QVERIFY(metaFile.open(QIODevice::ReadOnly)); const auto metaBytes = metaFile.readAll(); metaFile.close();
        const auto moved = dir.filePath("moved.wav"); QVERIFY(QFile::copy(source, moved));
        auto reused = loadMedia(moved);
        QCOMPARE(QFileInfo(pcm).lastModified(), sentinel); QVERIFY(QFileInfo(metadata).lastModified() > sentinel);
        QVERIFY(metaFile.open(QIODevice::ReadOnly)); QCOMPARE(metaFile.readAll(), metaBytes); metaFile.close();
        QCOMPARE(reused.audio->peaks, peaks);
        float sample[2]; reused.audio->storage->read(1234, sample, 1); QCOMPARE(sample[0], expected[2468]);
        reused.audio.reset();
        // Same-size cache corruption with a preserved timestamp must rebuild.
        QVERIFY(cacheFile.open(QIODevice::ReadWrite)); QVERIFY(cacheFile.seek(2468 * sizeof(float)));
        QCOMPARE(cacheFile.write("\0\0\0\0", 4), 4); QVERIFY(cacheFile.flush());
        QVERIFY(cacheFile.setFileTime(sentinel, QFileDevice::FileModificationTime)); cacheFile.close();
        QCOMPARE(QFileInfo(pcm).lastModified(), sentinel);
        auto repaired = loadMedia(source); repaired.audio->storage->read(1234, sample, 1); QCOMPARE(sample[0], expected[2468]);
        QCOMPARE(repaired.audio->peaks, peaks);
        // Waveform metadata damage is rejected, including a same-length mutation.
        QVERIFY(metaFile.open(QIODevice::ReadWrite)); QVERIFY(metaFile.seek(metaFile.size() - 1));
        QCOMPARE(metaFile.write("\xff", 1), 1); metaFile.close();
        QCOMPARE(loadMedia(source).audio->peaks, peaks);
        // A truncated artifact is also rebuilt rather than reused.
        QVERIFY(cacheFile.open(QIODevice::ReadWrite)); QVERIFY(cacheFile.resize(32)); cacheFile.close();
        QCOMPARE(loadMedia(source).audio->length(), frames(1)); QCOMPARE(QFileInfo(pcm).size(), frames(1) * 8);
        // Source identity uses all bytes; a same-size rewrite with a new timestamp is rehashed.
        const auto sourceTime = QFileInfo(source).lastModified();
        auto changed = original; changed[changed.size() - 8] ^= 0x40; writeBytes(source, changed);
        QFile sourceFile(source); QVERIFY(sourceFile.open(QIODevice::ReadWrite));
        QVERIFY(sourceFile.setFileTime(sourceTime.addSecs(-10), QFileDevice::FileModificationTime)); sourceFile.close();
        const auto count = caches.entryList({"*.pcm"}, QDir::Files).size();
        QVERIFY(loadMedia(source).audio); QCOMPARE(caches.entryList({"*.pcm"}, QDir::Files).size(), count + 1);
        QCOMPARE(caches.entryList({"preparing-*", "*.lock"}, QDir::Files).size(), 0);
    }
    void concurrentImportsSharePreparedAudio() {
        QTemporaryDir dir; const auto source = dir.filePath("parallel.wav");
        writeBytes(source, waveBytes(24, 1, 2, 32000, false, 32000));
        QDir caches(detail::audioCacheDirectory()); const auto before = caches.entryList({"*.pcm"}, QDir::Files);
        auto first = std::async(std::launch::async, [source] { return loadMedia(source); });
        auto second = std::async(std::launch::async, [source] { return loadMedia(source); });
        const auto a = first.get(), b = second.get();
        QCOMPARE(a.audio->length(), frames(1)); QCOMPARE(a.audio->peaks, b.audio->peaks);
        QCOMPARE(sampleAt(*a.audio, 100), sampleAt(*b.audio, 100));
        QCOMPARE(caches.entryList({"*.pcm"}, QDir::Files).size(), before.size() + 1);
        QCOMPARE(caches.entryList({"preparing-*", "*.lock"}, QDir::Files).size(), 0);
    }
    void audioCacheTrimRemovesLeastRecentlyUsedUnlockedCaches() {
        QTemporaryDir dir; QDir caches(detail::audioCacheDirectory());
        std::shared_ptr<const AudioData> held;
        const auto oldest = importCacheKey(dir.filePath("a.wav"), 4410), older = importCacheKey(dir.filePath("b.wav"), 4420);
        const auto newer = importCacheKey(dir.filePath("c.wav"), 4430), inUse = importCacheKey(dir.filePath("d.wav"), 4440, &held);
        const auto locked = importCacheKey(dir.filePath("e.wav"), 4450);
        const auto now = QDateTime::currentDateTimeUtc();
        // Every other cache is older than these; the held and locked ones are the least recently used.
        setModified(caches.filePath(oldest + ".meta"), now.addSecs(3600)); setModified(caches.filePath(older + ".meta"), now.addSecs(7200));
        setModified(caches.filePath(newer + ".meta"), now.addSecs(10800));
        for (const auto& key : {inUse, locked}) setModified(caches.filePath(key + ".meta"), now.addDays(-1));
        QCOMPARE(caches.entryList({inUse + ".*.use"}, QDir::Files).size(), 1);
        QLockFile preparing(caches.filePath(locked + ".lock")); QVERIFY(preparing.tryLock(0));
        qint64 budget = 0;
        for (const auto& key : {older, newer, inUse, locked})
            budget += QFileInfo(caches.filePath(key + ".pcm")).size() + QFileInfo(caches.filePath(key + ".meta")).size();
        detail::trimAudioCache(budget);
        QVERIFY(!QFileInfo::exists(caches.filePath(oldest + ".pcm"))); QVERIFY(!QFileInfo::exists(caches.filePath(oldest + ".meta")));
        for (const auto& key : {older, newer, inUse, locked}) {
            QVERIFY(QFileInfo::exists(caches.filePath(key + ".pcm"))); QVERIFY(QFileInfo::exists(caches.filePath(key + ".meta")));
        }
        QVERIFY(std::isfinite(sampleAt(*held, 100)));
        // Released and unlocked caches become removable again; markers disappear with their owners.
        held.reset(); preparing.unlock();
        QCOMPARE(caches.entryList({inUse + ".*.use"}, QDir::Files).size(), 0);
        detail::trimAudioCache(0);
        QCOMPARE(caches.entryList({"*.pcm", "*.meta", "*.lock", "*.use"}, QDir::Files).size(), 0);
    }
    void audioCacheTrimExpiresStaleRevisions() {
        QTemporaryDir dir; QDir caches(detail::audioCacheDirectory());
        const auto expired = importCacheKey(dir.filePath("a.wav"), 4410), recent = importCacheKey(dir.filePath("b.wav"), 4420);
        const auto current = importCacheKey(dir.filePath("c.wav"), 4430), legacy = importCacheKey(dir.filePath("d.wav"), 4440);
        const auto now = QDateTime::currentDateTimeUtc();
        // Another decoder revision or FFmpeg build is stale; only a week without use expires it.
        for (const auto& key : {expired, recent}) {
            QFile meta(caches.filePath(key + ".meta")); QVERIFY(meta.open(QIODevice::ReadWrite));
            QVERIFY(meta.seek(8)); QCOMPARE(meta.write("\xff", 1), 1); meta.close();
        }
        setModified(caches.filePath(expired + ".meta"), now.addDays(-8)); setModified(caches.filePath(recent + ".meta"), now.addDays(-6));
        setModified(caches.filePath(current + ".meta"), now.addDays(-30));
        // Metadata from before revisions were recorded counts as stale once unused for a week.
        QFile meta(caches.filePath(legacy + ".meta")); QVERIFY(meta.open(QIODevice::ReadOnly));
        auto bytes = meta.readAll(); meta.close(); bytes.remove(8, 32); bytes.replace(0, 8, "SAVPCM01");
        const auto orphan = QString(64, u'f'); writeBytes(caches.filePath(orphan + ".meta"), bytes);
        writeBytes(caches.filePath(orphan + ".pcm"), QByteArray(16, '\0'));
        for (const auto& name : {orphan + ".meta", orphan + ".pcm"}) setModified(caches.filePath(name), now.addDays(-8));
        writeBytes(caches.filePath("preparing-crashed"), "x"); setModified(caches.filePath("preparing-crashed"), now.addDays(-2));
        detail::trimAudioCache(std::numeric_limits<qint64>::max());
        QVERIFY(!QFileInfo::exists(caches.filePath(expired + ".meta"))); QVERIFY(!QFileInfo::exists(caches.filePath(expired + ".pcm")));
        QVERIFY(!QFileInfo::exists(caches.filePath(orphan + ".meta"))); QVERIFY(!QFileInfo::exists(caches.filePath("preparing-crashed")));
        for (const auto& key : {recent, current}) QVERIFY(QFileInfo::exists(caches.filePath(key + ".pcm")));
        // Legacy metadata at a current key is still valid and upgraded in place when reused.
        writeBytes(caches.filePath(legacy + ".meta"), bytes);
        const auto pcmTime = QFileInfo(caches.filePath(legacy + ".pcm")).lastModified();
        QVERIFY(loadMedia(dir.filePath("d.wav")).audio);
        QCOMPARE(QFileInfo(caches.filePath(legacy + ".pcm")).lastModified(), pcmTime);
        QVERIFY(meta.open(QIODevice::ReadOnly)); QCOMPARE(meta.read(8), QByteArray("SAVMETA2")); meta.close();
    }
    void unchangedSourceStampSkipsRehashing() {
        QTemporaryDir dir; QDir caches(detail::audioCacheDirectory()); const auto source = dir.filePath("indexed.wav");
        importCacheKey(source, 4410);
        const auto original = QDateTime::currentDateTimeUtc().addDays(-1); setModified(source, original);
        auto first = loadMedia(source); const auto value = sampleAt(*first.audio, 2000); first.audio.reset();
        QVERIFY(QFileInfo::exists(caches.filePath("source-index")));
        auto rewrite = [&](const QDateTime& time) {
            QFile file(source); QVERIFY(file.open(QIODevice::ReadWrite)); QVERIFY(file.seek(file.size() - 4410 * 4));
            const auto bytes = file.read(4410 * 4); QVERIFY(file.seek(file.size() - 4410 * 4));
            auto changed = bytes; for (auto& byte : changed) byte = static_cast<char>(~byte);
            QCOMPARE(file.write(changed), changed.size()); file.close(); setModified(source, time);
        };
        // Tradeoff: a same-size rewrite that keeps the timestamp is not rehashed and reuses the old cache.
        const auto count = caches.entryList({"*.pcm"}, QDir::Files).size();
        rewrite(original);
        auto stale = loadMedia(source); QCOMPARE(caches.entryList({"*.pcm"}, QDir::Files).size(), count);
        QCOMPARE(sampleAt(*stale.audio, 2000), value); stale.audio.reset();
        // Any timestamp (or size) change hashes the whole file again.
        setModified(source, original.addSecs(4)); // More than FAT's 2 s step.
        auto fresh = loadMedia(source); QCOMPARE(caches.entryList({"*.pcm"}, QDir::Files).size(), count + 1);
        QVERIFY(sampleAt(*fresh.audio, 2000) != value);
        // Files modified within the timestamp granularity are never indexed, so they are always rehashed.
        // Ahead of the clock, so the file stays recent however long the test takes (FAT: 2 s steps).
        const auto recent = dir.filePath("recent.wav");
        auto recentBytes = waveBytes(16, 1, 2, 44100, false, 4420); recentBytes.replace(recentBytes.size() - 4, 4, QUuid::createUuid().toRfc4122().first(4));
        writeBytes(recent, recentBytes); setModified(recent, QDateTime::currentDateTime().addSecs(60));
        const auto recentTime = QFileInfo(recent).lastModified();
        QVERIFY(loadMedia(recent).audio); QCOMPARE(caches.entryList({"*.pcm"}, QDir::Files).size(), count + 2);
        QFile file(recent); QVERIFY(file.open(QIODevice::ReadWrite));
        QVERIFY(file.seek(file.size() - 2)); QCOMPARE(file.write("\x01\x02", 2), 2); file.close(); setModified(recent, recentTime);
        QVERIFY(loadMedia(recent).audio); QCOMPARE(caches.entryList({"*.pcm"}, QDir::Files).size(), count + 3);
    }
    void directPcmSidecarSkipsHashingAndKeepsChangeDetection() {
        QTemporaryDir dir; QDir caches(detail::audioCacheDirectory()); const auto source = dir.filePath("direct.wav");
        writeBytes(source, waveBytes(16, 1, 2, sampleRate));
        const auto time = QDateTime::currentDateTimeUtc().addDays(-1); setModified(source, time);
        const auto before = caches.entryList({"*.wave"}, QDir::Files).size();
        const auto first = loadMedia(source); QCOMPARE(caches.entryList({"*.wave"}, QDir::Files).size(), before + 1);
        const auto reopened = loadMedia(source); QCOMPARE(reopened.audio->peaks, first.audio->peaks);
        QCOMPARE(sampleAt(*reopened.audio, 9000), waveValue(9000, 0));
        // A same-stamp rewrite reuses the recorded hashes, so reads still detect it and drop the sidecar.
        QFile file(source); QVERIFY(file.open(QIODevice::ReadWrite)); QVERIFY(file.seek(file.size() - 4));
        QCOMPARE(file.write("\x00\x40\x00\x40", 4), 4); file.close(); setModified(source, time);
        const auto stale = loadMedia(source); QCOMPARE(stale.audio->peaks, first.audio->peaks);
        QVERIFY_THROWS_EXCEPTION(AudioSourceChanged, sampleAt(*stale.audio, stale.audio->length() - 1));
        QCOMPARE(caches.entryList({"*.wave"}, QDir::Files).size(), before);
        const auto fresh = loadMedia(source); QCOMPARE(sampleAt(*fresh.audio, fresh.audio->length() - 1), .5f);
        QCOMPARE(caches.entryList({"*.wave"}, QDir::Files).size(), before + 1);
    }
    void cancellingAnImportAtAnyPointReportsCancellation() {
        const QString ffmpeg = QStandardPaths::findExecutable("ffmpeg"); if (ffmpeg.isEmpty()) QSKIP("ffmpeg fixture generation unavailable");
        QTemporaryDir dir; const QString file = dir.filePath("tone.m4a"); QProcess process;
        process.start(ffmpeg, QStringList{"-hide_banner", "-loglevel", "error", "-y", "-f", "lavfi", "-i", "sine=frequency=440:sample_rate=44100:duration=4", "-c:a", "aac", file});
        QVERIFY(process.waitForFinished(30000)); if (process.exitCode() != 0) QSKIP("aac encoder unavailable");
        // Cancel after the n-th poll: wherever that lands (probing, opening the decoder, any read), the import
        // fails as cancelled rather than with whatever FFmpeg makes of the interrupted read.
        // Every attempt decodes from scratch: this file's summaries and caches are removed after each one.
        QDir caches(detail::audioCacheDirectory()); const auto kept = caches.entryList(QDir::Files);
        const auto forget = [&] { for (const auto& name : caches.entryList(QDir::Files)) if (!kept.contains(name)) caches.remove(name); };
        for (const auto preparation : {AudioPreparation::Stream, AudioPreparation::Prepared}) {
            int total = 0; const auto whole = loadMedia(file, preparation, [&] { ++total; return false; }); forget();
            QVERIFY2(total > 8, "reads poll for cancellation");
            for (int n = 0; n < total; n += std::max(1, total / 25)) {
                int polls = 0;
                try { (void)loadMedia(file, preparation, [&] { return ++polls > n; }); QFAIL("cancelled import succeeded"); }
                catch (const std::exception& e) { QVERIFY2(QString::fromUtf8(e.what()).contains("cancelled", Qt::CaseInsensitive), e.what()); }
                forget();
            }
            // Nothing a cancelled import left behind is reused: the next import is whole.
            QCOMPARE(loadMedia(file, preparation).audio->length(), whole.audio->length()); forget();
        }
        setAudioPreparation(AudioPreparation::Stream);
    }
    void identicalBytesInDifferentRawFormatsDoNotShareCaches() {
        // Raw formats are chosen by extension: these 44,100 16-bit samples last 1 s as .sw and 5.5 s as .sln (8 kHz).
        QTemporaryDir dir; QByteArray bytes(88200, '\0');
        for (qsizetype i = 0; i + 1 < bytes.size(); i += 2) qToLittleEndian<qint16>(static_cast<qint16>((i * 37) % 20000 - 10000), bytes.data() + i);
        const auto sln = dir.filePath("cue.sln"), sw = dir.filePath("cue.sw"); writeBytes(sln, bytes); writeBytes(sw, bytes);
        for (const auto preparation : {AudioPreparation::Stream, AudioPreparation::Prepared}) {
            const auto first = loadMedia(sln, preparation).audio, second = loadMedia(sw, preparation).audio;
            QCOMPARE(first->length(), Frame{264600}); QCOMPARE(second->length(), Frame{48000});
            float sample[2]; second->storage->read(second->length() - 1, sample, 1);
        }
    }
    void fileIdentityComparesWhatBothSidesKnow() {
        // Unknown parts (a share not reporting them this time) match anything; known parts must agree.
        using detail::FileIdentity;
        QVERIFY(detail::sameIdentity(FileIdentity{}, FileIdentity{7, 5}));
        QVERIFY(detail::sameIdentity(FileIdentity{0, 5}, FileIdentity{7, 5}));
        QVERIFY(!detail::sameIdentity(FileIdentity{7, 5}, FileIdentity{8, 5})); // Another stick, same file number.
        QVERIFY(!detail::sameIdentity(FileIdentity{7, 5}, FileIdentity{7, 6}));
        QVERIFY(detail::identityUncertain(FileIdentity{}, FileIdentity{7, 5}));
        QVERIFY(detail::identityUncertain(FileIdentity{0, 5}, FileIdentity{7, 5}));
        QVERIFY(!detail::identityUncertain(FileIdentity{7, 5}, FileIdentity{7, 5}));
        QVERIFY(!detail::identityUncertain(FileIdentity{0, 5}, FileIdentity{0, 5}));
        QVERIFY(detail::sameIdentity(FileIdentity{7, 0}, FileIdentity{7, 5})); // A share that left out the file number.
        QVERIFY(detail::identityUncertain(FileIdentity{7, 0}, FileIdentity{7, 5}));
        // A lookup that succeeds or finds the file gone is certain either way.
        QTemporaryDir known; const auto here = known.filePath("here.wav"); writeBytes(here, "x");
        QCOMPARE(detail::presentIfKnown(here), std::optional<bool>(true));
        QCOMPARE(detail::presentIfKnown(known.filePath("gone.wav")), std::optional<bool>(false));
#ifdef Q_OS_MACOS
        // Local volumes report a stable identifier, which tells two sticks mounted at one path apart.
        QTemporaryDir dir; const auto path = dir.filePath("id.wav"); writeBytes(path, "x");
        QVERIFY(detail::fileIdentity(path).first != 0);
#endif
    }
    void manifestsThatReferToOtherFilesAreRejected() {
        // Two identical manifests can name different files, so their bytes cannot identify the audio.
        const QString ffmpeg = QStandardPaths::findExecutable("ffmpeg"); if (ffmpeg.isEmpty()) QSKIP("ffmpeg fixture generation unavailable");
        QTemporaryDir dir; QProcess process;
        process.start(ffmpeg, {"-hide_banner", "-loglevel", "error", "-y", "-f", "lavfi", "-i", "sine=frequency=440:sample_rate=44100:duration=1", dir.filePath("cue.flac")});
        QVERIFY(process.waitForFinished(30000)); QCOMPARE(process.exitCode(), 0);
        const auto manifest = dir.filePath("show.ffconcat"); writeBytes(manifest, "ffconcat version 1.0\nfile cue.flac\n");
        for (const auto preparation : {AudioPreparation::Prepared, AudioPreparation::Stream})
            QVERIFY_THROWS_EXCEPTION(std::runtime_error, loadMedia(manifest, preparation));
        // Refused from its bytes, before FFmpeg would open the playlist and fetch its (missing) segment.
        const auto playlist = dir.filePath("show.m3u8");
        writeBytes(playlist, "#EXTM3U\n#EXT-X-TARGETDURATION:4\n#EXTINF:4.0,\nmissing-segment.ts\n#EXT-X-ENDLIST\n");
        try { loadMedia(playlist); QFAIL("playlist imported"); }
        catch (const std::runtime_error& e) { QVERIFY2(QString::fromUtf8(e.what()).startsWith("Playlists"), e.what()); }
    }
    void audioFormatChangePartwayIsRejected() {
        // Stereo ADTS followed by 5.1 ADTS: the decoder changes layout mid-stream.
        const QString ffmpeg = QStandardPaths::findExecutable("ffmpeg"); if (ffmpeg.isEmpty()) QSKIP("ffmpeg fixture generation unavailable");
        QTemporaryDir dir; QByteArray joined;
        for (const auto& [name, layout] : {std::pair{"a.aac", "stereo"}, std::pair{"b.aac", "5.1"}}) {
            QProcess process;
            process.start(ffmpeg, {"-hide_banner", "-loglevel", "error", "-y", "-f", "lavfi", "-i", QString("sine=frequency=440:sample_rate=48000:duration=1"),
                "-af", QString("aformat=channel_layouts=") + layout, "-c:a", "aac", dir.filePath(name)});
            QVERIFY(process.waitForFinished(30000)); QCOMPARE(process.exitCode(), 0);
            QFile part(dir.filePath(name)); QVERIFY(part.open(QIODevice::ReadOnly)); joined += part.readAll();
        }
        const auto file = dir.filePath("changing.aac"); writeBytes(file, joined);
        for (const auto preparation : {AudioPreparation::Prepared, AudioPreparation::Stream}) {
            setAudioPreparation(preparation);
            QVERIFY_THROWS_EXCEPTION(std::runtime_error, loadMedia(file));
        }
    }
    void diskAudioCacheHasBoundedMemoryAndPersists() {
        const QString ffmpeg = QStandardPaths::findExecutable("ffmpeg"); if (ffmpeg.isEmpty()) QSKIP("ffmpeg fixture generation unavailable");
        QTemporaryDir dir; const QString file = dir.filePath("long-silence.flac"); QProcess process;
        process.start(ffmpeg, {"-hide_banner", "-loglevel", "error", "-y", "-f", "lavfi", "-i", "anullsrc=r=8000:cl=mono", "-t", "2800", "-c:a", "flac", file});
        QVERIFY(process.waitForFinished(15000)); QCOMPARE(process.exitCode(), 0);
        QDir caches(detail::audioCacheDirectory()); const auto before = caches.entryList({"*.pcm"}, QDir::Files);
        std::shared_ptr<const AudioData> retained;
        QString cache;
        {
            const auto asset = loadMedia(file); retained = asset.audio;
            QVERIFY(retained); QVERIFY(retained->storage); QVERIFY(retained->samples.empty());
            QCOMPARE(retained->length(), frames(2800));
            QVERIFY(retained->peaks.size() * sizeof(float) < 2 * 1024 * 1024);
            auto created = caches.entryList({"*.pcm"}, QDir::Files);
            for (const auto& name : before) created.removeAll(name);
            QCOMPARE(created.size(), 1); cache = caches.filePath(created.front());
            QVERIFY(QFileInfo(cache).size() > 1024ll * 1024 * 1024);
            // The immutable prepared source survives moves/deletion of the original,
            // and snapshots keep it alive after releasing the importing asset.
            QVERIFY(QFile::remove(file)); QCOMPARE(sampleAt(*retained, retained->length() - 1), 0.f);
        }
        QVERIFY(QFileInfo::exists(cache)); retained.reset(); QVERIFY(QFileInfo::exists(cache));
        const auto complete = caches.entryList(QDir::Files);
        // Failed imports must release partial caches as well.
        QFile broken(dir.filePath("broken.wav")); QVERIFY(broken.open(QIODevice::WriteOnly)); broken.write("broken"); broken.close();
        QVERIFY_THROWS_EXCEPTION(std::runtime_error, loadMedia(broken.fileName()));
        QCOMPARE(caches.entryList(QDir::Files), complete);
    }
    void videoScalingKeepsTheEntireFrame_data() {
        QTest::addColumn<QSize>("sourceSize");
        QTest::addColumn<QSize>("maximum");
        QTest::addColumn<QSize>("expectedSize");
        QTest::newRow("4K to 1080p") << QSize(3840, 2160) << QSize(1920, 1080) << QSize(1920, 1080);
        QTest::newRow("width limited") << QSize(640, 360) << QSize(320, 360) << QSize(320, 180);
        QTest::newRow("height limited") << QSize(640, 360) << QSize(640, 180) << QSize(320, 180);
        QTest::newRow("native size") << QSize(320, 180) << QSize(1920, 1080) << QSize(320, 180);
    }
    void videoScalingKeepsTheEntireFrame() {
        QFETCH(QSize, sourceSize); QFETCH(QSize, maximum); QFETCH(QSize, expectedSize);
        const QString ffmpeg = QStandardPaths::findExecutable("ffmpeg"); if (ffmpeg.isEmpty()) QSKIP("ffmpeg CLI is unavailable for fixture generation");
        QTemporaryDir dir; QVERIFY(dir.isValid()); const QString file = dir.filePath("top-red-bottom-blue.mkv");
        QProcess process;
        process.start(ffmpeg, {"-hide_banner", "-loglevel", "error", "-y", "-f", "lavfi", "-i",
            QString("color=red:s=%1x%2:r=2:d=1,drawbox=x=0:y=ih/2:w=iw:h=ih/2:color=blue:t=fill").arg(sourceSize.width()).arg(sourceSize.height()),
            "-c:v", "ffv1", file});
        QVERIFY(process.waitForFinished(15000)); QCOMPARE(process.exitCode(), 0);
        VideoReader reader(file, maximum); QImage image;
        for (double time : {0., .5, 0.}) {
            QTRY_VERIFY_WITH_TIMEOUT(!(image = reader.imageAt(time)).isNull(), 3000);
            QCOMPARE(image.size(), expectedSize);
            for (int x : {image.width() / 4, 3 * image.width() / 4}) {
                const QColor top = image.pixelColor(x, image.height() / 4);
                const QColor bottom = image.pixelColor(x, 3 * image.height() / 4);
                QVERIFY(top.red() > 200 && top.blue() < 30); QCOMPARE(top.alpha(), 255);
                QVERIFY(bottom.blue() > 200 && bottom.red() < 30); QCOMPARE(bottom.alpha(), 255);
            }
        }
        QVERIFY(reader.error().isEmpty());
    }
    void embeddedAudioKeepsItsContainerOffset() {
        const QString ffmpeg = QStandardPaths::findExecutable("ffmpeg"); if (ffmpeg.isEmpty()) QSKIP("ffmpeg fixture generation unavailable");
        QTemporaryDir dir; const QString file = dir.filePath("offset.mkv"); QProcess process;
        process.start(ffmpeg, {"-hide_banner", "-loglevel", "error", "-y", "-f", "lavfi", "-i", "color=red:s=160x90:r=24:d=2", "-itsoffset", "0.5", "-f", "lavfi", "-i", "sine=frequency=440:sample_rate=48000:duration=1", "-map", "0:v", "-map", "1:a", "-c:v", "ffv1", "-c:a", "pcm_s16le", file});
        QVERIFY(process.waitForFinished(15000)); QCOMPARE(process.exitCode(), 0);
        for (const auto preparation : {AudioPreparation::Prepared, AudioPreparation::Stream}) {
        setAudioPreparation(preparation);
        const auto asset = loadMedia(file); QVERIFY(asset.audio); QCOMPARE(asset.audio->length(), frames(1.5));
        for (Frame i = 0; i < frames(.5); ++i) QCOMPARE(sampleAt(*asset.audio, i), 0.f);
        float peak = 0; for (Frame i = frames(.5); i < frames(.6); ++i) peak = std::max(peak, std::abs(sampleAt(*asset.audio, i))); QVERIFY(peak > .1);
        auto show = std::make_shared<Show>(); show->duration = asset.audio->length();
        show->tracks.push_back({"audio", "Audio", false, false, false, 1, -1, 0, -1});
        Clip clip; clip.audio = asset.audio; clip.duration = show->duration; show->clips.push_back(clip);
        Transport transport; transport.configure(show); QVERIFY(transport.command({Action::Play}));
        std::vector<float> out(static_cast<std::size_t>(frames(.6)) * 2); transport.render(out.data(), static_cast<unsigned>(frames(.6)), 2);
        QCOMPARE(transport.bufferWaits(), 0u);
        for (Frame i = 0; i < frames(.6); ++i) {
            QCOMPARE(out[i * 2], sampleAt(*asset.audio, i)); QCOMPARE(out[i * 2 + 1], 0.f);
        }
        }
    }
};
QTEST_MAIN(MediaTests)
#include "media_tests.moc"
