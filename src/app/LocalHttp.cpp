#include "app/LocalHttp.h"
#include <QNetworkInterface>

namespace sav::localhttp {
bool Request::isJson() const { return headers["content-type"].split(';').front().trimmed().toLower() == "application/json"; }

std::optional<Request> readHead(const QByteArray& received, qsizetype maxHeader, Refusal& refusal) {
    const auto end = received.indexOf("\r\n\r\n");
    if (end > maxHeader || (end < 0 && received.size() > maxHeader)) { refusal = {431, "Request Header Fields Too Large"}; return {}; }
    if (end < 0) return {};
    const auto lines = received.left(end).split('\n'); const auto start = lines.front().trimmed().split(' ');
    refusal = {400, "Bad Request"};
    if (start.size() != 3 || start[2] != "HTTP/1.1") return {};
    Request request{start[0], start[1], {}, end + 4};
    for (int i = 1; i < lines.size(); ++i) {
        const auto colon = lines[i].indexOf(':');
        if (colon <= 0) return {};
        const auto name = lines[i].left(colon).toLower();
        if (request.headers.contains(name)) return {};
        request.headers.insert(name, lines[i].mid(colon + 1).trimmed());
    }
    refusal = {};
    return request;
}

std::optional<QByteArray> readBody(const QByteArray& received, const Request& request, qsizetype maxBody, Refusal& refusal) {
    bool ok = false; const auto length = request.headers["content-length"].toLongLong(&ok);
    const auto available = received.size() - request.bodyStart;
    if (!ok || length < 0 || request.headers.contains("transfer-encoding")) { refusal = {400, "Bad Request"}; return {}; }
    if (length > maxBody) { refusal = {413, "Content Too Large"}; return {}; }
    if (available > length) { refusal = {400, "Bad Request"}; return {}; }
    if (available < length) return {};
    return received.mid(request.bodyStart);
}

QByteArray response(int status, const QByteArray& reason, const QByteArray& contentType, const QByteArray& body, const QByteArray& extraHeaders) {
    return "HTTP/1.1 " + QByteArray::number(status) + " " + reason + "\r\n" + (contentType.isEmpty() ? QByteArray() : "Content-Type: " + contentType + "\r\n") +
        "Content-Length: " + QByteArray::number(body.size()) + "\r\nConnection: close\r\nCache-Control: no-store\r\n" + extraHeaders + "\r\n" + body;
}

QStringList lanAddresses() {
    QStringList result;
    for (const auto& adapter : QNetworkInterface::allInterfaces()) {
        const auto flags = adapter.flags();
        if (!flags.testFlag(QNetworkInterface::IsUp) || !flags.testFlag(QNetworkInterface::IsRunning) || flags.testFlag(QNetworkInterface::IsLoopBack)) continue;
        for (const auto& entry : adapter.addressEntries()) {
            const auto ip = entry.ip();
            if (ip.protocol() == QAbstractSocket::IPv4Protocol && !ip.isLinkLocal()) result << ip.toString();
        }
    }
    result.removeDuplicates();
    return result;
}
}
