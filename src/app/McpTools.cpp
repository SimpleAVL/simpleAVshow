#include "app/McpTools.h"
#include <QJsonDocument>
#include <cmath>
#include <stdexcept>

namespace sav {
using namespace mcp;
namespace mcp {
[[noreturn]] void fail(const QString& message) { throw std::runtime_error(message.toStdString()); }
QByteArray compact(const QJsonObject& value) { return QJsonDocument(value).toJson(QJsonDocument::Compact); }
void knownFields(const QJsonObject& values, const QStringList& allowed) {
    for (const auto& key : values.keys()) if (!allowed.contains(key)) fail("Unknown field: " + key);
}
qint64 integerIn(const QJsonValue& value, double minimum, double maximum, const QString& error) {
    const double number = value.toDouble(std::nan(""));
    if (!std::isfinite(number) || std::floor(number) != number || number < minimum || number > maximum) fail(error);
    return static_cast<qint64>(number);
}
QString stringArg(const QJsonObject& from, const QString& key, const QString& prefix) {
    if (from.contains(key) && !from[key].isString()) fail(prefix + key + " must be a string");
    return from[key].toString();
}
bool boolArg(const QJsonObject& from, const QString& key, const QString& prefix) {
    if (from.contains(key) && !from[key].isBool()) fail(prefix + key + " must be a boolean");
    return from[key].toBool();
}
QJsonObject objectArg(const QJsonObject& from, const QString& key, const QStringList& allowed) {
    if (!from[key].isObject()) fail(key + " must be an object");
    knownFields(from[key].toObject(), allowed);
    return from[key].toObject();
}
QJsonObject toolResult(const QJsonObject& value, bool error) {
    return {{"content", QJsonArray{QJsonObject{{"type", "text"}, {"text", QString::fromUtf8(compact(value))}}}},
        {"structuredContent", value}, {"isError", error}};
}
QJsonObject assetInfo(const MediaAsset& a) {
    return {{"id", a.id}, {"name", a.name}, {"path", a.path}, {"bin", a.binId}, {"image", a.image}, {"video", a.video},
        {"audio", bool(a.audio)}, {"offline", a.offline}, {"problem", a.problem}, {"duration_seconds", a.duration},
        {"width", a.width}, {"height", a.height}, {"fps", a.fps}};
}
}

namespace {
constexpr int maxAsyncJobs = 8;
}

void McpServer::checkEnabledAndUnlocked(bool requireStopped) {
    if (!editing_) fail("Agent editing is disabled by the operator");
    emit aboutToEdit();
    if (c_.showMode) fail("Editing and control are locked in Show mode. The operator must leave Show mode first");
    if (c_.preflightLock) fail("Editing and control are paused while the operator reviews Show-mode preflight");
    if (c_.busy) fail("Wait for the current busy operation to finish");
    if (requireStopped && !c_.canEdit(false))
        fail("Editing is locked while playback or async voices are active. Use transport_control stop_all (or ask the operator to Stop All) first");
}

bool McpServer::atRevision(const QJsonObject& arguments) const {
    return arguments["expected_revision"] == static_cast<double>(revision_);
}

void McpServer::checkWrite(const QJsonObject& arguments) {
    checkEnabledAndUnlocked();
    if (!atRevision(arguments)) fail("Revision conflict. Read get_show and rebase your edits on the operator's current show");
}

void McpServer::checkJobSlot() const {
    if (activeAsyncJobs_ >= maxAsyncJobs) fail("Too many concurrent async MCP operations; wait for in-flight requests to finish");
}

bool McpServer::mayStillEdit(quint64 editGeneration) const {
    return running() && editing_ && editGeneration_ == editGeneration && c_.canEdit(false);
}

Frame McpServer::showTime(const QJsonValue& value, const QString& what) const {
    const auto time = static_cast<Frame>(integerIn(value, 0, maxFrame, QString("Provide the %1 time as a whole number of 48000 Hz frames").arg(what)));
    if (time > c_.project.show.duration) fail(QString("The %1 time is after the end of the show").arg(what));
    return time;
}

CommandSource McpServer::commandSource(const QString& bearerToken) const {
    return chatTokens_.contains(bearerToken) ? CommandSource::ChatAgent : CommandSource::ExternalAgent;
}

QJsonObject McpServer::errorResult(const QString& message, std::optional<quint64> about) const {
    return toolResult({{"error", message}, {"revision", static_cast<double>(about.value_or(revision_))}}, true);
}
}
