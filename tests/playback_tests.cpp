#include "app/Project.h"
#include "media/AudioSources.h"
#include "media/Media.h"
#include "media_fixtures.h"
#include <QProcess>
#include <QUuid>
#include <RtMidi.h>
#ifndef Q_OS_WIN
#include <unistd.h>
#endif

using namespace sav;
using namespace sav::test;
namespace {
class UnreadableStorage : public AudioStorage {
public:
    Frame length() const noexcept override { return frames(2); }
    void read(Frame, float*, std::size_t) const override { throw std::runtime_error("Cache is unavailable"); }
};
}
class PlaybackTests : public QObject {
    Q_OBJECT
    Home home_;
private slots:
    void initTestCase() { home_.setUp("PlaybackTests"); }
    void cleanupTestCase() { home_.removeCaches(); }
    void init() { resetSettings(); }
    void audioSelectionRestoresByNameWithoutFallback() {
        const std::vector<DeviceDescription> devices = {{17, "Show interface", 8, false}, {42, "Speakers", 2, true}};
        auto selected = playbackDevice(devices, {}); QVERIFY(selected); QCOMPARE(selected->id, 42u);
        selected = playbackDevice(devices, "Show interface"); QVERIFY(selected); QCOMPARE(selected->id, 17u);
        QVERIFY(!playbackDevice(devices, "Unplugged interface")); QVERIFY(!playbackDevice({}, {}));
        selected = playbackDevice({{99, "Only output", 2, false}}, {}); QVERIFY(selected); QCOMPARE(selected->id, 99u);
    }
    void realDeviceHeartbeatAdvances() {
        if (qEnvironmentVariable("SAV_TEST_AUDIO_DEVICE") != "1") QSKIP("Set SAV_TEST_AUDIO_DEVICE=1 to open the default output (plays silence)");
        Transport transport; transport.configure(std::make_shared<Show>()); AudioDevice device(transport);
        const auto selected = playbackDevice(device.devices(RtAudio::UNSPECIFIED), {}); QVERIFY(selected);
        QString error; QVERIFY2(device.open(RtAudio::UNSPECIFIED, selected->id, 2, 512, error), qPrintable(error));
        const auto before = device.callbacks(); QTest::qWait(300);
        QVERIFY(device.running()); QVERIFY(device.callbacks() > before); QVERIFY(device.lastError().isEmpty());
        // Re-arming pauses and resumes the open stream instead of reopening the driver.
        device.pause(); QVERIFY(!device.running()); transport.configure(std::make_shared<Show>());
        const auto paused = device.callbacks(); QVERIFY(device.resume()); QTest::qWait(200);
        QVERIFY(device.running()); QVERIFY(device.callbacks() > paused);
        device.close(); QVERIFY(!device.running()); QVERIFY(!device.resume());
    }
    void connectedAsioDeviceRemainsAvailableWhileStreamIsOpen() {
        const QString name = qEnvironmentVariable("SAV_TEST_ASIO_DEVICE");
        if (name.isEmpty()) QSKIP("Set SAV_TEST_ASIO_DEVICE to a Windows ASIO output name");
#ifndef Q_OS_WIN
        QSKIP("Requires Windows ASIO");
#else
        if (QGuiApplication::platformName() != "windows") QSKIP("ASIO requires the native Windows desktop platform");
        Transport transport; transport.configure(std::make_shared<Show>()); AudioDevice device(transport);
        const auto selected = playbackDevice(device.devices(RtAudio::WINDOWS_ASIO), name); QVERIFY(selected);
        QString error; QVERIFY2(device.open(RtAudio::WINDOWS_ASIO, selected->id, std::min(16u, selected->channels), 512, error), qPrintable(error));
        QTRY_VERIFY_WITH_TIMEOUT(device.callbacks() > 0, 3000);
        const auto before = device.callbacks();
        // Outputs must still offer the connected device while its ASIO stream is open.
        const auto live = playbackDevice(device.devices(RtAudio::WINDOWS_ASIO), name);
        QVERIFY(live); QCOMPARE(live->id, selected->id); QCOMPARE(live->channels, selected->channels);
        QVERIFY(playbackDevice(device.devices(RtAudio::UNSPECIFIED), name));
        QVERIFY(device.running()); QTRY_VERIFY_WITH_TIMEOUT(device.callbacks() > before, 3000);
        device.pause(); QVERIFY(!device.running());
        QVERIFY(playbackDevice(device.devices(RtAudio::WINDOWS_ASIO), name));
        const auto paused = device.callbacks(); QVERIFY(device.resume());
        QTRY_VERIFY_WITH_TIMEOUT(device.callbacks() > paused, 3000);
        QVERIFY(device.lastError().isEmpty()); device.close();
#endif
    }
    void videoErrorsNeverStopPlayback() {
        Controller c; auto project = newProject();
        MediaAsset video; video.id = "broken"; video.name = "Broken.mov"; video.video = true; video.duration = 10; video.path = "/nonexistent/broken.mov";
        project.assets.insert(video.id, video);
        Clip clip; clip.id = "v"; clip.assetId = "broken"; clip.track = 0; clip.duration = frames(10); project.show.clips.push_back(clip);
        c.replace(project); QVERIFY(c.transport.command({Action::Play})); c.transport.render(nullptr, 1, 0);
        QTRY_VERIFY_WITH_TIMEOUT((c.compose(), c.status.contains("Video error in Broken.mov")), 5000);
        c.transport.render(nullptr, 1, 0); QCOMPARE(c.transport.state(), State::Playing); QCOMPARE(c.playbackProblem, c.status);
        c.report("Later message"); c.compose(); QCOMPARE(c.status, QString("Later message"));
        c.stopAll();
    }
    void onlyTimelineVideosCanBlockPlayback() {
        Controller c; auto project = newProject();
        MediaAsset unused; unused.id = "unused"; unused.name = "Unused"; unused.video = true; unused.duration = 1; unused.path = "/nonexistent/unused.mov";
        project.assets.insert(unused.id, unused); c.replace(project);
        QVERIFY(c.missingMedia().isEmpty());
        QVERIFY(c.edit([](Project& p) { Clip clip; clip.id = "v"; clip.assetId = "unused"; clip.track = 0; clip.duration = frames(1); p.show.clips.push_back(clip); }));
        QCOMPARE(c.missingMedia(), QStringList{"/nonexistent/unused.mov"});
    }
    void unprobedMissingMediaIncludesConfirmedBackgroundResults() {
        // Show mode never probes the filesystem; it must still report what the background check confirmed.
        Controller c; auto project = newProject();
        MediaAsset gone; gone.id = "gone"; gone.name = "Gone"; gone.video = true; gone.duration = 1; gone.path = "/nonexistent/gone.mov";
        project.assets.insert(gone.id, gone);
        Clip clip; clip.id = "v"; clip.assetId = "gone"; clip.track = 0; clip.duration = frames(1); project.show.clips.push_back(clip);
        c.replace(project);
        QVERIFY(c.missingMedia(false).isEmpty()); // Nothing confirmed yet, and nothing marked offline.
        c.checkMediaInBackground(true);
        QCOMPARE(c.missingMedia(false), QStringList{"/nonexistent/gone.mov"});
        QCOMPARE(c.missingMedia(true), QStringList{"/nonexistent/gone.mov"});
    }
    void missingMidiExplainsSetupAndDoesNotStartPlayback() {
        Controller c; auto project = newProject();
        project.show.markers = {{"midi", "Lighting cue", frames(1), false, CueTiming::Arrival, {0xc0, 0}}};
        c.replace(project); QVERIFY(c.needsMidi()); c.toggle();
        QCOMPARE(c.transport.state(), State::Stopped); QVERIFY(!c.device.running());
        QVERIFY(c.status.contains("Choose a MIDI destination")); QCOMPARE(c.playbackProblem, c.status);
        QSettings().setValue("midi/port", "SimpleAVShow absent MIDI test destination");
        c.setShowMode(true); c.toggle(); QCOMPARE(c.transport.state(), State::Stopped);
        QVERIFY(c.status.contains("missing")); QVERIFY(c.status.contains("SimpleAVShow absent MIDI test destination"));
        c.setShowMode(false); QVERIFY(c.configureMidi(-1)); QVERIFY(QSettings().value("midi/port").toString().isEmpty()); QVERIFY(c.playbackProblem.isEmpty());
        // Configuring MIDI clears only the problem MIDI reported, even when another one mentions "MIDI".
        Controller other; auto missing = newProject();
        MediaAsset video; video.id = "cue"; video.name = "Cue"; video.video = true; video.duration = 1; video.path = "/MIDI/cue.mov";
        missing.assets.insert(video.id, video); missing.show.clips.clear(); missing.show.markers.clear();
        Clip clip; clip.id = "v"; clip.assetId = "cue"; clip.track = 0; clip.duration = frames(1); missing.show.clips.push_back(clip);
        other.replace(missing); other.toggle(); QVERIFY(other.playbackProblem.contains("/MIDI/cue.mov"));
        QVERIFY(other.configureMidi(-1)); QVERIFY(other.playbackProblem.contains("/MIDI/cue.mov"));
    }
#ifdef Q_OS_MACOS
    void connectingMidiKeepsOtherWarnings() {
        const auto port = "SimpleAVShow test " + QUuid::createUuid().toString(QUuid::WithoutBraces);
        std::unique_ptr<RtMidiIn> input;
        try {
            input = std::make_unique<RtMidiIn>(RtMidi::MACOSX_CORE, "SimpleAVShow warning test");
            input->openVirtualPort(port.toStdString());
        } catch (const RtMidiError&) { QSKIP("CoreMIDI is unavailable on this machine"); }
        Controller c; QTRY_VERIFY(c.midi.hasPortByName(port));
        c.playbackProblem = "Something else is wrong";
        QVERIFY2(c.configureMidiByName(port), qPrintable(c.status)); QCOMPARE(c.playbackProblem, QString("Something else is wrong"));
        QVERIFY(c.configureMidi(-1)); QSettings().setValue("midi/port", port);
        QVERIFY2(c.testMidi({0xc0, 4}), qPrintable(c.status)); // Reconnects the remembered port, as a live show does.
        QCOMPARE(c.playbackProblem, QString("Something else is wrong"));
        QVERIFY(c.configureMidi(-1));
    }
#endif
    void midiTestingRespectsPlaybackAndShowLocks() {
        Controller c; c.setShowMode(true); QVERIFY(!c.testMidi({0x90, 60, 100}));
        c.setShowMode(false); QVERIFY(!c.testMidi({0x90, 60})); QVERIFY(c.status.contains("Complete"));
        QVERIFY(c.transport.command({Action::Play})); c.transport.render(nullptr, 1, 0);
        QVERIFY(!c.testMidi({0x90, 60, 100})); QVERIFY(c.status.contains("Stop All"));
        c.stopAll(); QVERIFY(!c.testMidi({0x90, 60, 100})); QVERIFY(c.status.contains("Choose a MIDI destination"));
    }
    void unreadableCacheBlocksAutomaticAudioPreparation() {
        Controller c; auto project = newProject();
        MediaAsset asset; asset.id = "broken-cache"; asset.name = "Broken cache"; asset.duration = 2;
        auto audio = std::make_shared<AudioData>(); audio->storage = std::make_shared<UnreadableStorage>(); asset.audio = audio;
        project.assets.insert(asset.id, asset);
        Clip clip; clip.id = "clip"; clip.assetId = asset.id.toStdString(); clip.track = 2; clip.duration = frames(2);
        project.show.clips.push_back(clip); bindAudio(project); c.replace(project);
        QVERIFY(c.transport.audioReadFailed());
        c.toggle(); QCOMPARE(c.transport.state(), State::Stopped); QVERIFY(!c.device.running());
        QVERIFY(c.status.contains("Audio source is unreadable")); QCOMPARE(c.playbackProblem, c.status);
        c.setShowMode(true); c.toggle(); QCOMPARE(c.transport.state(), State::Stopped); QVERIFY(!c.device.running());
    }
    void asyncVideoKeepsPlayingThroughHolds() {
        const QString ffmpeg = QStandardPaths::findExecutable("ffmpeg"); if (ffmpeg.isEmpty()) QSKIP("ffmpeg fixture generation unavailable");
        QTemporaryDir dir; const auto source = dir.filePath("change.mkv");
        QProcess process; process.start(ffmpeg, {"-hide_banner", "-loglevel", "error", "-y", "-f", "lavfi", "-i", "color=red:s=320x180:r=24:d=1",
            "-vf", "drawbox=x=0:y=0:w=iw:h=ih:color=blue:t=fill:enable='gte(t,0.5)'", "-c:v", "ffv1", source});
        QVERIFY(process.waitForFinished(15000)); QCOMPARE(process.exitCode(), 0);
        for (const bool async : {true, false}) {
            Project p = newProject(); p.width = 320; p.height = 240; p.show.tracks[1].async = async;
            auto asset = loadMedia(source); QVERIFY(asset.video); p.assets.insert(asset.id, asset);
            Clip picture; picture.id = newId().toStdString(); picture.assetId = asset.id.toStdString(); picture.track = 1; picture.duration = frames(1);
            p.show.clips.push_back(picture); p.show.markers.push_back({newId().toStdString(), "Hold", frames(.1), true});
            Controller c; c.replace(p);
            QVERIFY(c.transport.command({Action::Play})); c.transport.render(nullptr, static_cast<unsigned>(frames(.75)), 0);
            QCOMPARE(c.transport.state(), State::Held); QCOMPARE(c.position(), frames(.1));
            QCOMPARE(c.transport.asyncVoices(), async ? 1 : 0);
            if (async) QTRY_VERIFY_WITH_TIMEOUT(c.compose().pixelColor(160, 120).blue() > 200, 3000);
            else QTRY_VERIFY_WITH_TIMEOUT(c.compose().pixelColor(160, 120).red() > 200, 3000);
            c.transport.render(nullptr, static_cast<unsigned>(frames(1)), 0);
            QCOMPARE(c.transport.asyncSource(0), async ? Transport::finishedSource : Transport::dormantSource);
            if (async) QTRY_VERIFY_WITH_TIMEOUT(c.compose().pixelColor(160, 120).blue() > 200, 3000); // A finished one-shot keeps its last frame.
        }
    }
    void playbackCrossesSplitsUnchanged() {
        Project whole = newProject(); whole.show.clips.clear(); whole.show.markers.clear(); whole.assets.clear(); whole.show.duration = frames(2);
        whole.show.tracks = {{"a", "Audio", false, false, false, 1, 0, 0, 1}, {"b", "Ambience", false, true, false, 1, 0, 2, 3}};
        auto audio = std::make_shared<AudioData>();
        for (Frame i = 0; i < frames(3); ++i) for (double phase : {0., 1.}) audio->samples.push_back(static_cast<float>(.4 + .1 * std::sin(i * .05 + phase)));
        MediaAsset asset; asset.id = "tone"; asset.name = "Tone"; asset.audio = audio; asset.duration = 3; whole.assets.insert(asset.id, asset);
        for (int track : {0, 1}) {
            Clip clip; clip.id = track ? "b" : "a"; clip.assetId = "tone"; clip.track = track; clip.offset = 100; clip.duration = frames(2);
            clip.volume.points = {{0, .2}, {frames(1) + 50, 1}, {frames(1.5), .3}}; clip.balance.points = {{0, -1}, {frames(2), 1}};
            whole.show.clips.push_back(clip);
        }
        bindAudio(whole);
        const auto play = [](const Project& p) {
            Transport t; t.configure(std::make_shared<Show>(p.show)); t.command({Action::Play});
            std::vector<float> out(static_cast<std::size_t>(frames(2)) * 4);
            for (Frame at = 0; at < frames(2); at += 480) t.render(out.data() + at * 4, 480, 4);
            return out;
        };
        const auto expected = play(whole);
        const auto matches = [&](Project split) {
            bindAudio(split); const auto actual = play(split);
            for (std::size_t i = 0; i < actual.size(); ++i) if (std::abs(actual[i] - expected[i]) > 1e-5) {
                qWarning("frame %zu: unsplit %f, split %f", i / 4, expected[i], actual[i]); return false;
            }
            return true;
        };
        Project split = whole; splitLinked(split, "a", frames(1)); QCOMPARE(split.show.clips.size(), std::size_t{3}); QVERIFY(matches(split));
        splitAllClips(split, frames(1) + 60); QCOMPARE(split.show.clips.size(), std::size_t{5}); QVERIFY(matches(split));
    }
};
QTEST_MAIN(PlaybackTests)
#include "playback_tests.moc"
