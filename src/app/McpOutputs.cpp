#include "app/McpTools.h"
#include "app/MidiMessageEditor.h"
#include "app/Settings.h"
#include <QCoreApplication>
#include <QGuiApplication>
#include <QScreen>
#include <QSysInfo>
#include <algorithm>
#include <set>
#include <optional>

namespace sav {
using namespace mcp;
void McpServer::getEnvironment(const Call& call) { call.finish(toolResult(environmentReport())); }

QJsonObject McpServer::environmentReport() const {
    const auto saved = settings::audio();
    const bool safeToProbe = c_.canEdit(false);

    // Audio
    QJsonObject audio{
        {"running", c_.device.running()},
        {"active_device", c_.audioName},
        {"active_channels", static_cast<int>(c_.device.channels())},
        {"active_buffer", static_cast<int>(c_.device.bufferFrames())},
        {"routes_valid", c_.routesValid()},
        {"remembered_api_id", static_cast<int>(saved.api)},
        {"remembered_device", saved.device},
        {"remembered_channels", static_cast<int>(saved.channels)},
        {"remembered_buffer", static_cast<int>(saved.buffer)},
        {"underruns", static_cast<int>(c_.device.underruns())},
        {"clipped", c_.transport.clipped()},
        {"buffer_waits", static_cast<int>(c_.transport.bufferWaits())},
        {"read_retries", static_cast<int>(c_.transport.readRetries())},
        // Late-audio policy and source preparation are operator choices in Outputs (read-only here).
        {"late_audio", c_.transport.lateAudio() == LateAudio::Gap ? "gap" : "freeze"},
        {"audio_gaps", static_cast<int>(c_.transport.audioGaps())},
        {"audio_sources", audioPreparation() == AudioPreparation::Prepared ? "prepared" : "stream"},
        {"armed", c_.transport.armed() && !c_.armFailed()},
        {"late_video_frames", static_cast<int>(c_.lateFrames)},
        {"playback_problem", c_.playbackProblem},
        {"probed", safeToProbe}
    };
    QJsonArray apiList;
    for (const auto& [id, name] : c_.device.apis()) {
        apiList.append(QJsonObject{{"id", static_cast<int>(id)}, {"name", name}});
        if (id == saved.api) audio.insert("remembered_api", name);
    }
    audio.insert("apis", apiList);
    if (safeToProbe) {
        QJsonArray devList;
        try {
            for (const auto& d : c_.device.devices(saved.lookupApi()))
                devList.append(QJsonObject{{"id", static_cast<int>(d.id)}, {"name", d.name}, {"channels", static_cast<int>(d.channels)}, {"is_default", d.isDefault}});
        } catch (const std::exception& e) {
            audio.insert("probe_error", QString::fromUtf8(e.what()));
        }
        audio.insert("devices", devList);
    }

    // MIDI
    QJsonObject midi{
        {"needs_midi", c_.needsMidi()},
        {"connected", c_.midi.connected()},
        {"active_port", c_.midi.name()},
        {"remembered_port", settings::midiPort()},
        {"probed", safeToProbe}
    };
    if (safeToProbe) {
        QJsonArray ports;
        for (const auto& p : c_.midi.ports()) if (!p.isEmpty()) ports.append(p);
        midi.insert("ports", ports);
    }

    // Displays
    QJsonObject displays;
    if (host_.displayStatus) {
        displays = host_.displayStatus();
    } else {
        QJsonArray screens;
        const auto list = QGuiApplication::screens();
        for (int i = 0; i < list.size(); ++i)
            screens.append(QJsonObject{{"index", i}, {"name", list[i]->name()},
                {"width", list[i]->size().width()}, {"height", list[i]->size().height()}});
        displays = {{"screens", screens}, {"remembered_screen", settings::outputScreen()}, {"output_open", false}};
    }

    // Phone remote: never expose persistent keyed remote URLs over MCP.
    QJsonObject remote = host_.remoteStatus ? host_.remoteStatus() : QJsonObject{{"available", false}};
    remote.remove("links");

    return {
        {"revision", static_cast<double>(revision_)},
        {"app", QJsonObject{
            {"name", "SimpleAVShow"},
            {"version", QCoreApplication::applicationVersion()},
            {"os", QSysInfo::prettyProductName()},
            {"qt", QString::fromLatin1(QT_VERSION_STR)}
        }},
        {"project", QJsonObject{
            {"path", c_.path}, {"dirty", c_.dirty}, {"show_mode", c_.showMode}, {"busy", c_.busy},
            {"editing_enabled", editing_}, {"can_edit", editing_ && c_.canEdit(false)},
            {"undo_steps", static_cast<int>(c_.undoCount())}, {"redo_steps", static_cast<int>(c_.redoCount())},
            {"autosave_path", c_.autosavePath()}
        }},
        {"audio", audio},
        {"midi", midi},
        {"displays", displays},
        {"remote", remote},
        {"selection", host_.currentSelection ? host_.currentSelection() : QJsonObject{}}
    };
}
void McpServer::getPreflight(const Call& call) { call.finish(toolResult(preflightReport())); }

QJsonObject McpServer::preflightReport() const {
    const bool safeToProbe = c_.canEdit(false);
    auto problems = c_.preflight(safeToProbe);
    const bool hasPicture = std::any_of(c_.project.show.clips.begin(), c_.project.show.clips.end(),
        [this](const Clip& clip) { return c_.project.show.tracks[clip.track].visual; });
    if (hasPicture && host_.displayStatus && !host_.displayStatus()["output_open"].toBool(false))
        problems << "The program output is not open. Click Open show output above the program preview.";
    const auto missing = c_.missingMedia(safeToProbe);
    QJsonArray problemList, missingList, disconnectedTracks, unusedAssets;
    for (const auto& item : problems) problemList.append(item);
    for (const auto& item : missing) missingList.append(item);
    std::set<std::string> usedAssets;
    std::vector<int> clipsPerTrack(c_.project.show.tracks.size(), 0);
    for (const auto& clip : c_.project.show.clips) {
        if (!clip.assetId.empty()) usedAssets.insert(clip.assetId);
        if (clip.track >= 0 && static_cast<std::size_t>(clip.track) < clipsPerTrack.size())
            ++clipsPerTrack[static_cast<std::size_t>(clip.track)];
    }
    for (const auto& asset : c_.project.assets) {
        if (!usedAssets.contains(asset.id.toStdString()))
            unusedAssets.append(QJsonObject{{"id", asset.id}, {"name", asset.name}});
    }
    for (std::size_t i = 0; i < c_.project.show.tracks.size(); ++i) {
        const auto& track = c_.project.show.tracks[i];
        if (track.visual || track.muted || track.left >= 0 || track.right >= 0) continue;
        const int clipCount = clipsPerTrack[i];
        if (clipCount > 0) {
            disconnectedTracks.append(QJsonObject{{"index", static_cast<int>(i)}, {"id", QString::fromStdString(track.id)},
                {"name", QString::fromStdString(track.name)}, {"clip_count", clipCount}});
        }
    }
    QJsonValue nextCueValue(QJsonValue::Null);
    if (const auto* cue = c_.nextCue()) {
        nextCueValue = QJsonObject{{"id", QString::fromStdString(cue->id)}, {"name", QString::fromStdString(cue->name)},
            {"time", static_cast<double>(cue->time)}, {"seconds", seconds(cue->time)},
            {"timecode", timecode(cue->time, c_.project.fps)}, {"hold", cue->hold}};
    }
    return {{"revision", static_cast<double>(revision_)}, {"ready", problems.isEmpty()},
        {"hardware_probed", safeToProbe},
        {"problems", problemList}, {"missing_media", missingList},
        {"disconnected_audio_tracks", disconnectedTracks}, {"unused_assets", unusedAssets},
        {"needs_midi", c_.needsMidi()}, {"next_cue", nextCueValue},
        {"summary", QJsonObject{{"title", c_.showName()}, {"duration", static_cast<double>(c_.project.show.duration)},
            {"duration_seconds", seconds(c_.project.show.duration)}, {"duration_timecode", timecode(c_.project.show.duration, c_.project.fps)},
            {"tracks", static_cast<int>(c_.project.show.tracks.size())}, {"clips", static_cast<int>(c_.project.show.clips.size())},
            {"markers", static_cast<int>(c_.project.show.markers.size())}, {"assets", c_.project.assets.size()}}}};
}

// configure_outputs checks every nested setting with these before it changes any real output.
namespace {
struct PlannedAudio { RtAudio::Api api; QString name; unsigned channels, buffer; };
struct PlannedDisplay { bool open = false; QString screenName; bool allowCover = false; };
PlannedAudio planAudio(Controller& c, const QJsonObject& a) {
    const auto config = objectArg(a, "audio", {"api", "device", "channels", "buffer"});
    if (config.isEmpty()) fail("audio must specify at least one setting");
    const auto saved = settings::audio();
    const auto currentApi = c.audioConfigured() ? c.activeAudioApi() : saved.api;
    auto api = currentApi;
    if (config.contains("api")) {
        const QString wanted = stringArg(config, "api", "audio.").trimmed();
        const auto apis = c.device.apis();
        const auto match = std::find_if(apis.begin(), apis.end(), [&](const auto& item) {
            return item.second.compare(wanted, Qt::CaseInsensitive) == 0 || QString::number(static_cast<int>(item.first)) == wanted;
        });
        if (match == apis.end()) fail("Unknown audio driver/API: " + wanted);
        api = match->first;
    }
    // Without a device, keep the current one, or the remembered one if it belongs to this driver.
    const QString wanted = stringArg(config, "device", "audio.").trimmed();
    QString name = wanted;
    if (name.isEmpty() && api == currentApi) {
        if (c.audioConfigured() && !c.audioName.isEmpty()) name = c.audioName;
        else if (saved.api == RtAudio::UNSPECIFIED || api == saved.api) name = saved.device;
    }
    const auto devices = c.device.devices(api);
    const auto chosen = name.isEmpty() ? playbackDevice(devices, {}) : deviceNamed(devices, name);
    if (!chosen) fail(wanted.isEmpty() ? QString("No available audio output device found") : "Audio device not found: " + wanted);
    PlannedAudio plan{api, chosen->name, saved.channels, saved.buffer};
    if (config.contains("channels")) plan.channels = static_cast<unsigned>(integerIn(config["channels"], 1, 256, "audio.channels must be an integer between 1 and 256"));
    if (config.contains("buffer")) plan.buffer = static_cast<unsigned>(integerIn(config["buffer"], 32, 8192, "audio.buffer must be an integer between 32 and 8192 samples"));
    if (plan.channels < 1 || plan.channels > chosen->channels)
        fail(QString("Requested %1 channels, but %2 provides %3 outputs").arg(plan.channels).arg(chosen->name).arg(chosen->channels));
    return plan;
}
// The port to connect, or an empty name to disconnect.
QString planMidi(Controller& c, const QJsonObject& a) {
    const auto config = objectArg(a, "midi", {"port"});
    if (!config.contains("port")) fail("midi.port must be a string");
    const QString name = stringArg(config, "port", "midi.").trimmed();
    if (name.isEmpty() || name.compare("none", Qt::CaseInsensitive) == 0 || name.compare("off", Qt::CaseInsensitive) == 0) return {};
    QStringList exact, similar;
    for (const auto& port : c.midi.ports()) {
        if (port == name) exact << port;
        else if (port.compare(name, Qt::CaseInsensitive) == 0) similar << port;
    }
    const auto& matches = exact.isEmpty() ? similar : exact;
    if (matches.isEmpty()) fail("MIDI port not found: " + name);
    if (matches.size() > 1 && !(c.midi.connected() && matches.contains(c.midi.name())))
        fail(QString("Multiple MIDI ports match “%1”; choose the destination manually in Outputs").arg(name));
    return name;
}
PlannedDisplay planDisplay(const McpHost& host, const QJsonObject& a) {
    const auto config = objectArg(a, "display", {"open", "screen_name", "allow_cover_editor"});
    if (!config.contains("open")) fail("display.open must be a boolean");
    const PlannedDisplay plan{boolArg(config, "open", "display."), stringArg(config, "screen_name", "display.").trimmed(), boolArg(config, "allow_cover_editor", "display.")};
    if (!plan.open) return plan;
    if (!host.openDisplay || !host.displayStatus) fail("Audience display control is unavailable without a main window");
    if (plan.screenName.isEmpty()) fail("Pass display.screen_name from get_environment so a disconnected monitor cannot redirect output");
    std::vector<QJsonObject> matches;
    for (const auto& screen : host.displayStatus()["screens"].toArray())
        if (screen.toObject()["name"] == plan.screenName) matches.push_back(screen.toObject());
    if (matches.empty()) fail("Display not found: " + plan.screenName);
    if (matches.size() > 1)
        fail(QString("Multiple displays share the name “%1”; choose the display from the arrow beside Open show output").arg(plan.screenName));
    if (matches.front()["is_editor"].toBool() && !plan.allowCover)
        fail("That screen currently shows the editor. Choose another display or pass allow_cover_editor: true.");
    return plan;
}
std::vector<unsigned char> planTestMidi(const QJsonObject& a) {
    const auto values = objectArg(a, "test_midi", {"message"})["message"].toArray();
    if (values.isEmpty()) fail("test_midi.message must be a non-empty byte array");
    if (values.size() > 64) fail("test_midi.message cannot exceed 64 bytes");
    std::vector<unsigned char> bytes;
    for (const auto& value : values) bytes.push_back(static_cast<unsigned char>(integerIn(value, 0, 255, "Invalid MIDI byte")));
    if (!validMidi(bytes)) fail("Complete the MIDI message before testing it");
    return bytes;
}
}

void McpServer::configureOutputs(const Call& call) {
    checkEnabledAndUnlocked();
    const auto& a = call.arguments;
    if (a.isEmpty()) fail("Provide at least one of audio, midi, display, or test_midi");
    std::optional<PlannedAudio> audio;
    std::optional<QString> midi;
    std::optional<PlannedDisplay> display;
    std::optional<std::vector<unsigned char>> testMidi;
    if (a.contains("audio")) audio = planAudio(c_, a);
    if (a.contains("midi")) midi = planMidi(c_, a);
    if (a.contains("display")) display = planDisplay(host_, a);
    if (a.contains("test_midi")) {
        testMidi = planTestMidi(a);
        if (midi && midi->isEmpty()) fail("Cannot send test_midi while disconnecting MIDI output");
        if (!midi && !c_.midi.connected()) fail("Cannot send test_midi without a connected MIDI output");
    }

    // A hardware step can still fail; say what was already changed.
    QStringList applied;
    const auto failPartial = [&](const QString& reason) { fail(applied.isEmpty() ? reason : reason + " (already applied: " + applied.join(", ") + ")"); };
    if (audio) {
        if (!c_.configureAudioByName(audio->api, audio->name, audio->channels, audio->buffer)) failPartial(c_.status);
        applied << "audio";
    }
    if (midi) {
        if (!c_.configureMidiByName(*midi)) failPartial(c_.status);
        applied << "midi";
    }
    if (display) {
        QString error;
        if (!display->open) { if (host_.closeDisplay) host_.closeDisplay(); }
        else if (!host_.openDisplay(display->screenName, display->allowCover, error)) failPartial(error.isEmpty() ? "Could not open audience display" : error);
        applied << "display";
    }
    if (testMidi && !c_.testMidi(*testMidi, call.bearerToken, chatTokenCancelled_.value(call.bearerToken))) failPartial(c_.status);
    call.finish(toolResult(environmentReport()));
}

void McpServer::configureRemote(const Call& call) {
    checkEnabledAndUnlocked(false);
    const auto& a = call.arguments;
    if (!host_.configureRemote) fail("Phone remote control is unavailable without a main window");
    const bool enabled = boolArg(a, "enabled"), changeKey = boolArg(a, "change_key");
    const int port = a.contains("port") ? static_cast<int>(integerIn(a["port"], 1024, 65535, "port must be an integer between 1024 and 65535")) : -1;
    QString error;
    if (!host_.configureRemote(enabled, port, changeKey, error)) fail(error.isEmpty() ? "Could not configure phone remote" : error);
    QJsonObject status = host_.remoteStatus ? host_.remoteStatus() : QJsonObject{{"running", enabled}};
    status.remove("links");
    call.finish(toolResult(status));
}

void McpServer::encodeMidi(const Call& call) {
    const auto& a = call.arguments;
    const QString type = a["type"].toString();
    const auto optional = [&](const char* key, int min, int max, int fallback) {
        return !a.contains(key) ? fallback
            : static_cast<int>(integerIn(a[key], min, max, QString("Invalid MIDI field %1 (expected %2..%3)").arg(key).arg(min).arg(max)));
    };
    const auto required = [&](const char* key, int min, int max) {
        if (!a.contains(key)) fail(QString("Missing required MIDI field: %1").arg(key));
        return optional(key, min, max, 0);
    };
    const auto message = [](auto... values) { return std::vector<unsigned char>{static_cast<unsigned char>(values)...}; };
    std::vector<unsigned char> bytes;
    const int channel = optional("channel", 1, 16, 1) - 1;
    if (type == "note_on") bytes = message(0x90 | channel, required("note", 0, 127), optional("velocity", 0, 127, 100));
    else if (type == "note_off") bytes = message(0x80 | channel, required("note", 0, 127), optional("velocity", 0, 127, 0));
    else if (type == "cc") bytes = message(0xb0 | channel, required("control", 0, 127), required("value", 0, 127));
    else if (type == "program") bytes = message(0xc0 | channel, required("program", 1, 128) - 1);
    else if (type == "note_pressure") bytes = message(0xa0 | channel, required("note", 0, 127), required("pressure", 0, 127));
    else if (type == "channel_pressure") bytes = message(0xd0 | channel, required("pressure", 0, 127));
    else if (type == "pitch_bend") {
        const int bend = required("bend", -8192, 8191) + 8192;
        bytes = message(0xe0 | channel, bend & 127, (bend >> 7) & 127);
    } else if (type == "raw_hex") {
        const auto tokens = a["hex"].toString().simplified().split(' ', Qt::SkipEmptyParts);
        if (tokens.isEmpty()) fail("Provide hex bytes separated by spaces, e.g. 'F0 7D 01 F7'");
        for (const auto& token : tokens) {
            bool ok = false;
            const auto value = token.toUInt(&ok, 16);
            if (!ok || token.size() > 2) fail("Invalid hex byte: " + token);
            bytes.push_back(static_cast<unsigned char>(value));
        }
    } else fail("Unsupported MIDI type: " + type);
    if (!validMidi(bytes)) fail("Encoded MIDI message is invalid or incomplete (SysEx must start with F0 and end with F7)");
    QJsonArray jsonBytes;
    for (auto b : bytes) jsonBytes.append(static_cast<int>(b));
    call.finish(toolResult({{"bytes", jsonBytes}, {"hex", midiHex(bytes)}, {"summary", midiSummary(bytes)}}));
}
}
