#pragma once
#include <QJsonObject>

// What the MCP server and the --mcp-proxy process must agree on about JSON-RPC messages.
namespace sav::jsonrpc {
// Request IDs are strings or integers; MCP does not allow null.
bool validId(const QJsonValue& id);
// Tells "1" from 1. Empty when the ID is not valid.
QString idKey(const QJsonValue& id);
QJsonObject error(const QJsonValue& id, int code, const QString& message);
// Tools that copy or search media before they answer, which can take many minutes.
bool isLongFileTool(const QString& tool);
inline constexpr int longFileTimeoutMs = 30 * 60 * 1000, requestTimeoutMs = 60 * 1000;
}
