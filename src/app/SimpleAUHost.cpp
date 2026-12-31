#include "app/SimpleAUHost.h"
#include <QJsonDocument>
#include <QRegularExpression>

namespace sav::tune {
namespace {
const std::string tuneBase = std::string(localUrl) + path;
}
HttpRequest tuneRequest(int preset, const QString& root, const QString& scale, const QString& letter, const QString& accidental) {
    const auto post = [](const char* action, const QJsonObject& body = {}) {
        return HttpRequest{"POST", tuneBase + action, QJsonDocument(body).toJson(QJsonDocument::Compact).toStdString(), true};
    };
    switch (preset) {
    case SetKey:
    case StageKey: return post("staged-key", {{"root", root}, {"scaleMode", scale}});
    case ApplyKey: return post("apply");
    case TuneOn: return post("enabled", {{"enabled", true}});
    case TuneOff: return post("enabled", {{"enabled", false}});
    case Toggle: return post("toggle-enabled");
    case Panic: return post("panic");
    case Next: return post("step-song", {{"direction", 1}});
    case Previous: return post("step-song", {{"direction", -1}});
    case Scale: return post("scale-mode", {{"scaleMode", scale}});
    case Letter: return post("note-letter", {{"noteLetter", letter}});
    case Accidental: return post("accidental", {{"accidental", accidental}});
    }
    return {};
}

// Store actual requests in the show. Only recognize an exact preset, so opening a
// hand-written URL/body in the editor can never rewrite it or lose extra fields.
int presetFor(const HttpRequest& r, QJsonObject& values) {
    if (!r.simpleAUHost || r.method != "POST" || !r.url.starts_with(tuneBase)) return -1;
    values = QJsonDocument::fromJson(QByteArray::fromStdString(r.body)).object();
    const auto root = values.value("root").toString(), scale = values.value("scaleMode").toString();
    const auto letter = values.value("noteLetter").toString(), accidental = values.value("accidental").toString();
    if ((values.contains("root") && !roots.contains(root)) || (values.contains("scaleMode") && !scales.contains(scale)) ||
        (values.contains("noteLetter") && !letters.contains(letter)) || (values.contains("accidental") && !accidentals.contains(accidental))) return -1;
    for (int i = StageKey; i < presets.size(); ++i)
        if (r == tuneRequest(i, root, scale, letter, accidental)) return i;
    return -1;
}
bool isCanonicalAction(const HttpRequest& request) {
    if (request.method != "POST" || !request.url.starts_with(tuneBase)) return false;
    auto action = request;
    action.simpleAUHost = true;
    QJsonObject values;
    return presetFor(action, values) >= 0;
}
bool usesConnection(const std::vector<HttpRequest>& requests) {
    return std::any_of(requests.begin(), requests.end(), [](const HttpRequest& r) { return r.simpleAUHost; });
}
QString actionUrl(const HttpRequest& request, const QString& baseUrl) {
    const auto url = QString::fromStdString(request.url);
    if (!request.simpleAUHost) return url;
    return baseUrl + QUrl(url).path();
}

QString normalizedUrl(QString input) {
    input = input.trimmed();
    if (!input.contains("://")) input.prepend("http://");
    QUrl url(input, QUrl::StrictMode);
    if (!url.isValid() || (url.scheme() != "http" && url.scheme() != "https") || url.host().isEmpty() ||
        url.authority().contains('@') || url.port() == 0 || url.hasQuery() || url.hasFragment() ||
        (!url.path().isEmpty() && url.path() != "/")) return {};
    url.setPath({});
    if (url.port() < 0 && url.scheme() == "http") url.setPort(52719);
    return url.toString(QUrl::FullyEncoded);
}
bool needsToken(const QString& url) {
    const auto host = QUrl(url).host();
    return host != "localhost" && host != "127.0.0.1" && host != "::1";
}
QString Connection::error() const {
    if (url.isEmpty() || normalizedUrl(url) != url)
        return "Enter the SimpleAUHost address without a path, query, credentials or fragment.";
    if (token.isEmpty() && needsToken(url))
        return "SimpleAUHost needs a LAN access token. Paste it in Outputs.";
    static const QRegularExpression bearer("\\A[A-Za-z0-9._~+/-]+=*\\z");
    if (!token.isEmpty() && (token.size() > 1024 || !bearer.match(QString::fromLatin1(token)).hasMatch()))
        return "Paste just the access token from SimpleAUHost, without the Bearer prefix.";
    return {};
}
QNetworkRequest requestFor(const Connection& connection, const QString& apiPath) {
    // The operator owns the origin. A project can never choose where the token goes.
    QUrl url(connection.url, QUrl::StrictMode);
    url.setPath(apiPath);
    QNetworkRequest request(url);
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
    request.setAttribute(QNetworkRequest::CookieLoadControlAttribute, QNetworkRequest::Manual);
    request.setAttribute(QNetworkRequest::CookieSaveControlAttribute, QNetworkRequest::Manual);
    if (!connection.token.isEmpty()) request.setRawHeader("Authorization", "Bearer " + connection.token);
    return request;
}
QString httpError(int status) {
    if (status == 401 || status == 403)
        return QString("SimpleAUHost rejected the access token (HTTP %1). Check Outputs and Setup → Companion.").arg(status);
    if (status >= 300 && status < 400) return "SimpleAUHost redirected the request. Enter the final address in Outputs.";
    return QString("SimpleAUHost returned HTTP %1.").arg(status);
}
}
