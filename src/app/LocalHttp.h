#pragma once
#include <QByteArray>
#include <QMap>
#include <QStringList>
#include <optional>

// The small part of HTTP/1.1 that the MCP server and the phone remote both answer.
namespace sav::localhttp {
struct Refusal { int status = 0; QByteArray reason; }; // Status 0: wait for more data.
struct Request {
    QByteArray method, target;
    QMap<QByteArray, QByteArray> headers; // Lower-case names
    qsizetype bodyStart = 0;
    bool isJson() const;
};
// Without a result, answer with the refusal, or wait for more data if it has no status.
std::optional<Request> readHead(const QByteArray& received, qsizetype maxHeader, Refusal& refusal);
std::optional<QByteArray> readBody(const QByteArray& received, const Request& request, qsizetype maxBody, Refusal& refusal);
QByteArray response(int status, const QByteArray& reason, const QByteArray& contentType, const QByteArray& body, const QByteArray& extraHeaders);
// This computer's IPv4 addresses that other devices on the network can reach.
QStringList lanAddresses();
}
