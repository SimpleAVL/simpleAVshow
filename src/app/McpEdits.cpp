#include "app/McpTools.h"
#include <QJsonDocument>
#include <algorithm>
#include <optional>

namespace sav {
using namespace mcp;
namespace {
Project parseCandidate(QJsonObject root, const Project& original) {
    // Keep prepared/generated/offline sources, rather than reopening or trusting agent-supplied paths.
    root.insert("assets", QJsonArray{});
    auto next = parseProject(QJsonDocument(root).toJson(QJsonDocument::Compact), {});
    next.assets = original.assets; next.packageDirectory = original.packageDirectory; bindAudio(next);
    return next;
}
void applyOperations(Project& p, const QJsonArray& operations) {
    for (const auto& value : operations) {
        if (!value.isObject()) fail("Each operation must be an object");
        const auto op = value.toObject();
        knownFields(op, {"type", "id", "fields"});
        if (!op["type"].isString()) fail("Missing operation type");
        const auto kind = op["type"].toString();
        const auto id = op["id"].toString();
        if (kind != "project" && (!op["id"].isString() || id.isEmpty())) fail("Missing operation ID");
        if (kind == "delete_clip" || kind == "delete_marker" || kind == "delete_track" || kind == "delete_asset") {
            if (op.contains("fields")) fail("Delete operations do not accept fields");
            if (kind == "delete_clip") {
                if (!deleteLinked(p, id.toStdString())) fail("Unknown clip ID");
            } else if (kind == "delete_marker") {
                if (!std::erase_if(p.show.markers, [&](const Marker& m) { return m.id == id.toStdString(); })) fail("Unknown marker ID");
            } else if (kind == "delete_track") {
                const int index = trackIndex(p.show, id.toStdString());
                if (index < 0) fail("Unknown track ID");
                if (p.show.tracks.size() <= 1) fail("Cannot delete the last remaining track");
                deleteTrack(p.show, index);
            } else {
                if (!p.assets.contains(id)) fail("Unknown asset ID");
                if (std::any_of(p.show.clips.begin(), p.show.clips.end(), [&](const Clip& c) { return c.assetId == id.toStdString(); }))
                    fail("Asset is still used by a clip; delete or update its clips first");
                p.assets.remove(id);
            }
            continue;
        }
        if (!op["fields"].isObject()) fail("Missing operation fields");
        auto patch = op["fields"].toObject();
        if (kind == "split_clip") {
            knownFields(patch, splitFields().keys());
            const auto time = static_cast<Frame>(integerIn(patch["time"], 1, maxFrame, "Invalid split time"));
            if (patch.contains("new_id") && patch["new_id"].toString().isEmpty()) fail("Invalid new_id");
            splitLinked(p, id.toStdString(), time, patch["new_id"].toString().toStdString(), true);
            continue;
        }
        if (kind == "move_track") {
            knownFields(patch, moveTrackFields().keys());
            const int from = trackIndex(p.show, id.toStdString());
            if (from < 0) fail("Unknown track ID");
            moveTrack(p.show, from, static_cast<int>(integerIn(patch["index"], 0, static_cast<double>(p.show.tracks.size()) - 1, "Target track index is out of range")));
            continue;
        }
        QJsonObject allowed;
        if (kind == "project") allowed = projectFields();
        else if (kind == "track") allowed = trackFields();
        else if (kind == "clip") allowed = clipFields();
        else if (kind == "marker") allowed = markerFields();
        else fail("Unknown operation type: " + kind);
        knownFields(patch, allowed.keys());
        auto root = projectJson(p);
        int joiningClip = -1;
        if (kind == "project") {
            if (op.contains("id")) fail("Project operation does not accept an ID");
            for (auto it = patch.begin(); it != patch.end(); ++it) root.insert(it.key(), it.value());
        } else {
            const QString collection = kind == "track" ? "tracks" : kind == "clip" ? "clips" : "markers";
            auto entries = root[collection].toArray(); int index = -1;
            for (int i = 0; i < entries.size(); ++i) if (entries[i].toObject()["id"] == id) { index = i; break; }
            if (kind == "clip" && patch.value("link").isString()) {
                const QString link = patch.value("link").toString();
                if (index < 0 || p.show.clips[index].link != link.toStdString()) {
                    // A simultaneous edit must not retime or change the loop of the group being left.
                    if (index >= 0) p.show.clips[index].link.clear();
                    if (!link.isEmpty()) for (const auto& value : entries) {
                        const auto partner = value.toObject();
                        if (partner["link"] != link) continue;
                        for (const char* key : {"loop", "crossfade", "crossfadeLength"})
                            if (!patch.contains(key)) patch.insert(key, partner[key]);
                        joiningClip = index < 0 ? static_cast<int>(entries.size()) : index;
                        break;
                    }
                }
            }
            const bool looping = patch.contains("loop") || patch.contains("crossfade") || patch.contains("crossfadeLength");
            const bool retiming = patch.contains("start") || patch.contains("duration") || patch.contains("offset");
            if (kind == "clip" && index >= 0 && (looping || retiming)) {
                auto trial = entries[index].toObject();
                for (auto it = patch.begin(); it != patch.end(); ++it) trial.insert(it.key(), it.value());
                auto testRoot = root; auto testEntries = entries; testEntries[index] = trial; testRoot.insert(collection, testEntries);
                const auto parsed = parseCandidate(testRoot, p).show.clips[index];
                // Looping comes first: it decides how retiming treats automation.
                if (looping) setLinkedLoop(p, parsed);
                if (retiming) retimeLinked(p, id.toStdString(), parsed.start, parsed.duration, parsed.offset);
                root = projectJson(p); entries = root[collection].toArray();
            }
            QJsonObject entry;
            if (index >= 0) entry = entries[index].toObject();
            else if (kind == "track") entry = {{"id", id}, {"name", "Agent track"}, {"left", -1}, {"right", -1}};
            else if (kind == "marker") entry = {{"id", id}, {"name", "Agent cue"}, {"time", 0}, {"hold", true}, {"timing", "arrival"}, {"message", QJsonArray{}}};
            else {
                entry = {{"id", id}, {"start", 0}, {"offset", 0}};
                for (const auto& key : curveKeys) entry.insert(key, QJsonArray{});
            }
            for (auto it = patch.begin(); it != patch.end(); ++it) entry.insert(it.key(), it.value());
            if (index < 0) entries.append(entry); else entries[index] = entry;
            root.insert(collection, entries);
        }
        p = parseCandidate(root, p);
        // After joining, explicit overrides also apply to the destination group.
        if (joiningClip >= 0) setLinkedLoop(p, p.show.clips[joiningClip]);
    }
}
}

void McpServer::applyEdits(const Call& call) {
    checkWrite(call.arguments);
    const auto operations = call.arguments["operations"].toArray();
    if (operations.isEmpty() || operations.size() > 256) fail("Supply between 1 and 256 operations");
    if (!c_.edit([&](Project& p) { applyOperations(p, operations); })) fail(c_.status);
    const QString summary = "Agent applied " + counted(operations.size(), "edit") + ".";
    c_.report(summary + " Undo restores the previous show.");
    emit showModified(summary);
    call.finish(toolResult(snapshot()));
}
void McpServer::getShow(const Call& call) { call.finish(toolResult(snapshot())); }

QJsonObject McpServer::snapshot() const {
    auto project = projectJson(c_.project); QJsonArray assets;
    for (const auto& a : c_.project.assets) assets.append(assetInfo(a));
    project.insert("assets", assets); project.insert("title", c_.showName());
    return {{"revision", static_cast<double>(revision_)}, {"sample_rate", sampleRate}, {"project", project},
        {"operator", QJsonObject{{"show_mode", c_.showMode}, {"busy", c_.busy}, {"dirty", c_.dirty}, {"path", c_.path},
            {"position", static_cast<double>(c_.position())}, {"transport", stateName(c_.transport.state())},
            {"async_voices", static_cast<int>(c_.transport.asyncVoices())}, {"editing_enabled", editing_},
            {"can_edit", editing_ && c_.canEdit(false)}, {"undo_steps", static_cast<int>(c_.undoCount())},
            {"redo_steps", static_cast<int>(c_.redoCount())}, {"status", c_.status}}}};
}

void McpServer::history(const Call& call) {
    const auto& a = call.arguments;
    checkWrite(a);
    const QString action = a["action"].toString();
    const bool redo = action == "redo";
    if (!redo && action != "undo") fail("Unknown history action: " + action);
    const auto steps = a.contains("steps") ? integerIn(a["steps"], 1, 32, "steps must be an integer between 1 and 32") : 1;
    const auto available = [&] { return redo ? c_.redoCount() : c_.undoCount(); };
    if (available() == 0) fail("Nothing to " + action);
    int applied = 0;
    for (; applied < steps && available() > 0; ++applied) redo ? c_.redo() : c_.undo();
    const QString summary = QString("Agent performed %1 (%2).").arg(action, counted(applied, "step"));
    c_.report(summary);
    emit showModified(summary, redo ? applied : -applied);
    auto result = snapshot();
    result.insert("applied_steps", applied);
    call.finish(toolResult(result));
}

void McpServer::seekAndSelect(const Call& call) {
    checkEnabledAndUnlocked();
    const auto& a = call.arguments; const auto& show = c_.project.show;
    std::optional<Frame> time;
    if (a.contains("time")) time = showTime(a["time"], "timeline");
    const int track = a.contains("track") ? static_cast<int>(integerIn(a["track"], 0, static_cast<double>(show.tracks.size()) - 1, "Track index out of range")) : -1;
    const QString clipId = stringArg(a, "clip_id"), markerId = stringArg(a, "marker_id");
    if (!clipId.isEmpty() && !show.clip(clipId.toStdString())) fail("Unknown clip ID");
    if (!markerId.isEmpty() && !show.marker(markerId.toStdString())) fail("Unknown marker ID");
    if (time && !c_.seek(*time, commandSource(call.bearerToken))) fail(c_.status);
    if (host_.selectItem && (track >= 0 || !clipId.isEmpty() || !markerId.isEmpty())) host_.selectItem(track, clipId, markerId);
    const Frame position = c_.effectivePosition();
    call.finish(toolResult({{"position", static_cast<double>(position)}, {"seconds", seconds(position)},
        {"timecode", timecode(position, c_.project.fps)},
        {"selection", host_.currentSelection ? host_.currentSelection() : QJsonObject{}}}));
}

void McpServer::transportControl(const Call& call) {
    checkEnabledAndUnlocked(false);
    const QString action = stringArg(call.arguments, "action");
    const auto source = commandSource(call.bearerToken);
    bool accepted = false;
    if (action == "play" || action == "continue") {
        // Explicit play never toggles a Playing show into Pause. Continue only resumes a hold and must never
        // restart a stopped or paused rehearsal.
        if (action == "continue" && c_.effectiveState() != State::Held)
            fail(QString("Cannot continue: transport is not at a hold (current state: %1)").arg(stateName(c_.effectiveState())));
        accepted = c_.play(source);
        if (!accepted && !c_.playbackProblem.isEmpty()) fail(c_.playbackProblem);
    } else if (action == "pause") accepted = c_.pause(source); // Never queues Play, even if the audio callback just entered Held.
    else if (action == "stop_all") accepted = c_.stopAll(source);
    else if (action == "seek") accepted = c_.seek(showTime(call.arguments["time"], "seek"), source);
    else fail("Unknown transport action: " + action);
    if (!accepted) fail(c_.status);
    const Frame position = c_.effectivePosition();
    call.finish(toolResult({{"action", action}, {"accepted", accepted}, {"transport", stateName(c_.effectiveState())},
        {"position", static_cast<double>(position)}, {"seconds", seconds(position)},
        {"timecode", timecode(position, c_.project.fps)},
        {"async_voices", static_cast<int>(c_.transport.asyncVoices())},
        {"warning", c_.playbackProblem},
        {"playback_problem", c_.playbackProblem}}));
}
}
