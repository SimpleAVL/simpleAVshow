#include "app/McpTools.h"
#include <algorithm>

namespace sav {
using namespace mcp;
namespace mcp {
const QStringList curveKeys{"volume", "balance", "positionX", "positionY", "size", "alpha"};
namespace {
QJsonObject objectSchema(QJsonObject properties = {}, QJsonArray required = {}) {
    return {{"type", "object"}, {"properties", properties}, {"required", required}, {"additionalProperties", false}};
}
QJsonObject field(const char* type) { return {{"type", type}}; }
QJsonObject integer(double minimum = 0, double maximum = maxFrame) {
    return {{"type", "integer"}, {"minimum", minimum}, {"maximum", maximum}};
}
QJsonObject number(double minimum, double maximum) {
    return {{"type", "number"}, {"minimum", minimum}, {"maximum", maximum}};
}
}
QJsonObject trackFields() {
    return {{"name", field("string")}, {"visual", field("boolean")}, {"async", field("boolean")},
        {"muted", field("boolean")}, {"gain", number(0, 4)}, {"pan", number(-1, 1)},
        {"left", integer(-1, 2147483646)}, {"right", integer(-1, 2147483646)}};
}
QJsonObject clipFields() {
    QJsonObject fields{{"asset", field("string")}, {"text", field("string")}, {"link", field("string")},
        {"track", integer(0, 2147483646)}, {"start", integer()}, {"duration", integer(1)}, {"offset", integer()},
        {"loop", field("boolean")}, {"crossfade", field("boolean")}, {"crossfadeLength", integer(1)},
        {"gain", number(0, 4)}, {"pan", number(-1, 1)},
        {"x", number(-2, 2)}, {"y", number(-2, 2)}, {"scale", number(.01, 8)}, {"opacity", number(0, 1)}};
    for (const auto& key : curveKeys)
        fields.insert(key, QJsonObject{{"type", "array"}, {"description", "Ordered [time in 48000 Hz audio frames, value] keyframes, relative to clip start. "
            "Append [shape, bend] to shape the segment to the next keyframe: shape is linear, hold, curve or scurve; bend is -1 to 1 (0 = straight)."},
            {"items", QJsonObject{{"type", "array"}, {"minItems", 2}, {"maxItems", 4}}}});
    return fields;
}
QJsonObject markerFields() {
    const auto request = objectSchema({
        {"method", QJsonObject{{"type", "string"}, {"enum", QJsonArray{"POST", "PUT", "PATCH"}}}},
        {"simpleAUHost", QJsonObject{{"type", "boolean"}, {"description", "Use the operator's SimpleAUHost connection for a canonical Tune preset. Use false for literal URLs."}}},
        {"url", field("string")}, {"body", QJsonObject{{"type", "string"}, {"description", "One JSON value as UTF-8 text"}}}
    }, {"method", "url", "body"});
    const auto custom = objectSchema({
        {"type", QJsonObject{{"const", "custom"}}}, {"host", QJsonObject{{"type", "string"}, {"description", "Receiver IP address"}}},
        {"port", integer(1, 65535)}, {"address", field("string")},
        {"arguments", QJsonObject{{"type", "string"}, {"description", "Space-separated integers, decimal floats, double-quoted strings and booleans. Empty for no arguments."}}}
    }, {"type", "host", "port", "address", "arguments"});
    const auto go = objectSchema({
        {"type", QJsonObject{{"const", "grandMA3"}}}, {"cue", QJsonObject{{"type", "string"}, {"description", "Cue number from 0.001 to 999999.999"}}},
        {"sequence", integer(1, 2147483647)}
    }, {"type", "cue", "sequence"});
    return {{"name", field("string")}, {"time", integer()}, {"hold", field("boolean")},
        {"timing", QJsonObject{{"type", "string"}, {"enum", QJsonArray{"arrival", "resume"}}}},
        {"http", QJsonObject{{"type", "array"}, {"items", request},
            {"description", "Ordered HTTP(S) requests. Use [] to clear."}}},
        {"osc", QJsonObject{{"oneOf", QJsonArray{custom, go, field("null")}},
            {"description", "One OSC/UDP message or a Goto cue on the operator's grandMA3 console. Use null to clear."}}},
        {"message", QJsonObject{{"type", "array"}, {"items", integer(0, 255)}}}};
}
QJsonObject projectFields() {
    return {{"duration", integer(1)}, {"width", integer(320, 7680)},
        {"height", integer(240, 4320)}, {"fps", number(1, 120)}};
}
QJsonObject splitFields() {
    return {{"time", integer(1)}, {"new_id", QJsonObject{{"type", "string"}, {"minLength", 1}}}};
}
QJsonObject moveTrackFields() {
    return {{"index", integer(0, 2147483646)}};
}
}


namespace {
// One entry for each kind of operation in apply_edits.
QJsonArray operationSchemas() {
    QJsonArray operations;
    for (const auto& kind : {QString("project"), QString("track"), QString("clip"), QString("marker"),
            QString("delete_clip"), QString("delete_marker"), QString("delete_track"), QString("delete_asset"),
            QString("split_clip"), QString("move_track")}) {
        QJsonObject properties{{"type", QJsonObject{{"type", "string"}, {"const", kind}}}};
        QJsonArray required{"type"};
        if (kind != "project") { properties.insert("id", QJsonObject{{"type", "string"}, {"minLength", 1}}); required.append("id"); }
        if (!kind.startsWith("delete_")) {
            QJsonObject fieldsSchema;
            if (kind == "project") fieldsSchema = objectSchema(projectFields());
            else if (kind == "track") fieldsSchema = objectSchema(trackFields());
            else if (kind == "clip") fieldsSchema = objectSchema(clipFields());
            else if (kind == "marker") fieldsSchema = objectSchema(markerFields());
            else if (kind == "split_clip") fieldsSchema = objectSchema(splitFields(), {"time"});
            else fieldsSchema = objectSchema(moveTrackFields(), {"index"});
            properties.insert("fields", fieldsSchema);
            required.append("fields");
        }
        operations.append(objectSchema(properties, required));
    }
    return operations;
}
}

const McpServer::Tool* McpServer::tool(const QString& name) {
    const auto& tools = toolTable();
    const auto match = std::find_if(tools.begin(), tools.end(), [&](const Tool& tool) { return tool.name == name; });
    return match == tools.end() ? nullptr : &*match;
}

const std::vector<McpServer::Tool>& McpServer::toolTable() {
    static const auto table = makeTools();
    return table;
}

std::vector<McpServer::Tool> McpServer::makeTools() {
    std::vector<Tool> tools;
    const auto add = [&](const char* name, void (McpServer::*run)(const Call&), const char* description, const QJsonObject& schema, bool readOnly, bool openWorld = false) {
        tools.push_back({name, {{"name", name}, {"description", description}, {"inputSchema", schema},
            {"annotations", QJsonObject{{"readOnlyHint", readOnly}, {"destructiveHint", !readOnly}, {"openWorldHint", openWorld}}}}, run});
    };

    // 1. Read-only inspection & app knowledge
    add("get_show", &McpServer::getShow, "Read the current shared show, media library, revision and operator locks. Times use 48000 Hz audio frames, not video frames (seconds * 48000). Track indices are zero-based; routing -1 means disconnected. Read again after any conflict.", objectSchema(), true);
    add("get_preflight", &McpServer::getPreflight, "Run readiness checks on the current show: Show-mode preflight problems, missing media, disconnected audio tracks that contain clips, unused library assets, upcoming cue, and show summary. Safe during playback and Show mode.", objectSchema(), true);
    add("render_preview", &McpServer::renderPreview, "Render the composed program picture at a timeline time (48000 Hz frames, defaults to the current playhead) as a PNG image plus active clip/marker metadata, without moving the playhead. Paused in Show mode to protect live program output.",
        objectSchema({{"time", integer()}, {"width", integer(160, 1280)}}), true);
    add("get_environment", &McpServer::getEnvironment, "Inspect app version, OS, audio driver/device/channel/buffer settings and health counters, available audio and MIDI devices (probed only while stopped), displays and audience output state, phone remote status, undo/redo depth, and current selection. Use this when advising on setup, routing, or troubleshooting.", objectSchema(), true);
    add("get_app_guide", &McpServer::getAppGuide, "Read chapters from SimpleAVShow's built-in user manual or search across all chapters for authoritative rules, shortcuts, settings, routing conventions, automation curves, MIDI, packages, and troubleshooting.",
        objectSchema({{"topic", field("string")}, {"query", field("string")}}), true);
    add("encode_midi", &McpServer::encodeMidi, "Encode a musical MIDI cue (note_on, note_off, cc, program, note_pressure, channel_pressure, pitch_bend, or raw_hex) into validated byte values ready for apply_edits marker.fields.message.",
        objectSchema({
            {"type", QJsonObject{{"type", "string"}, {"enum", QJsonArray{"note_on", "note_off", "cc", "program", "note_pressure", "channel_pressure", "pitch_bend", "raw_hex"}}}},
            {"channel", integer(1, 16)}, {"note", integer(0, 127)}, {"control", integer(0, 127)},
            {"value", integer(0, 127)}, {"velocity", integer(0, 127)}, {"program", integer(1, 128)},
            {"pressure", integer(0, 127)}, {"bend", integer(-8192, 8191)}, {"hex", field("string")}
        }, {"type"}), true);

    // 2. Show editing, automation, history, navigation & media
    add("apply_edits", &McpServer::applyEdits, "Apply an atomic batch as one operator undo step. Use the revision from get_show. Supports project, track, clip (including all 6 automation curves: volume, balance, positionX, positionY, size, alpha with linear/hold/curve/scurve shapes and bend), marker, split_clip, move_track, delete_clip, delete_marker, delete_track, and delete_asset. New audio tracks default disconnected. Timing and loop edits, splits, and clip deletion affect linked clip partners; delete_track keeps partners on other tracks; one left alone is unlinked. Picture clips cannot overlap on one layer.",
        objectSchema({{"expected_revision", integer()}, {"operations", QJsonObject{{"type", "array"}, {"minItems", 1}, {"maxItems", 256}, {"items", QJsonObject{{"oneOf", operationSchemas()}}}}}}, {"expected_revision", "operations"}), false);
    add("history", &McpServer::history, "Undo or redo steps in the shared 32-step project history. Blocked during playback and Show mode.",
        objectSchema({{"expected_revision", integer()}, {"action", QJsonObject{{"type", "string"}, {"enum", QJsonArray{"undo", "redo"}}}}, {"steps", integer(1, 32)}}, {"expected_revision", "action"}), false);
    add("seek_and_select", &McpServer::seekAndSelect, "Move the editor playhead to time (48000 Hz frames) and/or select a track index, clip_id, or marker_id in the timeline and inspector. Never fires cues. Blocked during playback and Show mode.",
        objectSchema({{"time", integer()}, {"track", integer(0, 2147483646)}, {"clip_id", field("string")}, {"marker_id", field("string")}}), false);
    add("list_media_files", &McpServer::listMediaFiles, "List supported audio, video, and image files in a local folder (defaults to the saved show's directory) so you can inspect available assets before calling import_media. Requires editing to be enabled.",
        objectSchema({{"directory", field("string")}, {"recursive", field("boolean")}}), true);
    add("import_media", &McpServer::importMedia, "Prepare local media files on a worker without blocking the operator. Returns a job_id. Poll get_import, then commit_import to add all prepared assets atomically. Only one staged job is retained; a new job replaces the previous completed job. No timeline clips are created.",
        objectSchema({{"expected_revision", integer()}, {"paths", QJsonObject{{"type", "array"}, {"minItems", 1}, {"maxItems", 64}, {"items", QJsonObject{{"type", "string"}, {"minLength", 1}}}}}}, {"expected_revision", "paths"}), false);
    add("get_import", &McpServer::getImport, "Read the preparation job (preparing, ready, failed, cancelled, committed) and asset metadata. Poll until ready, failed, or cancelled; failures and cancellations add no assets.", objectSchema({{"job_id", field("string")}}, {"job_id"}), true);
    add("commit_import", &McpServer::commitImport, "Add the ready job's assets to the current show as one undo step. Read get_show for a fresh revision before committing. Operator edits can continue during preparation; conflicts retain prepared assets for retry.", objectSchema({{"expected_revision", integer()}, {"job_id", field("string")}}, {"expected_revision", "job_id"}), false);
    add("relink_media", &McpServer::relinkMedia, "Search a local folder recursively by file name to relink missing media assets as one undo step. Blocked during playback and Show mode.",
        objectSchema({{"expected_revision", integer()}, {"directory", QJsonObject{{"type", "string"}, {"minLength", 1}}}}, {"expected_revision", "directory"}), false);

    // 3. Hardware outputs, phone remote, project files & rehearsal transport
    add("configure_outputs", &McpServer::configureOutputs, "Configure audio driver/device/channels/buffer, connect or disconnect the MIDI output port, open or close the fullscreen audience display (pass display.screen_name from get_environment when opening so a disconnected monitor cannot redirect output), or send a single test MIDI message. Blocked during playback and Show mode.",
        objectSchema({
            {"audio", objectSchema({{"api", field("string")}, {"device", field("string")}, {"channels", integer(1, 256)}, {"buffer", integer(32, 8192)}})},
            {"midi", objectSchema({{"port", field("string")}}, {"port"})},
            {"display", objectSchema({{"open", field("boolean")}, {"screen_name", field("string")}, {"allow_cover_editor", field("boolean")}}, {"open"})},
            {"test_midi", objectSchema({{"message", QJsonObject{{"type", "array"}, {"minItems", 1}, {"items", integer(0, 255)}}}}, {"message"})}
        }), false);
    add("configure_remote", &McpServer::configureRemote, "Enable or disable the local-network phone remote, choose its port, or rotate its secret link key. Blocked in Show mode.",
        objectSchema({{"enabled", field("boolean")}, {"port", integer(1024, 65535)}, {"change_key", field("boolean")}}, {"enabled"}), false);
    add("project_action", &McpServer::projectAction, "Save the show (.savshow), save to a new path (a show is named after its file), export a portable .savpack package, create a new show, open the built-in demo, or open an existing .savshow/.savpack file. Show-replacing actions (new_show, open_demo, open_project) require expected_revision from get_show and refuse to discard unsaved edits unless discard_unsaved is true. save_as and export_package refuse to overwrite an existing file unless overwrite is true. Blocked during playback and Show mode.",
        objectSchema({
            {"action", QJsonObject{{"type", "string"}, {"enum", QJsonArray{"save", "save_as", "export_package", "new_show", "open_demo", "open_project"}}}},
            {"path", field("string")}, {"discard_unsaved", field("boolean")}, {"overwrite", field("boolean")}, {"expected_revision", integer()}
        }, {"action"}), false);
    add("transport_control", &McpServer::transportControl, "Rehearse with play, pause, continue (resume a hold), stop_all, or seek to a frame. Playback can send MIDI, HTTP and OSC cues to external devices. Blocked in Show mode.",
        objectSchema({
            {"action", QJsonObject{{"type", "string"}, {"enum", QJsonArray{"play", "pause", "continue", "stop_all", "seek"}}}},
            {"time", integer()}
        }, {"action"}), false, true);
    return tools;
}
}
