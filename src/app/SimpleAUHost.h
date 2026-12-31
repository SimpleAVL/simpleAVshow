#pragma once
#include "core/Model.h"
#include <QJsonObject>
#include <QNetworkRequest>
#include <QStringList>
#include <functional>

namespace sav::tune {
inline constexpr char localUrl[] = "http://127.0.0.1:52719";
inline constexpr char path[] = "/api/v1/actions/tune/";
enum Preset { SetKey, StageKey, ApplyKey, TuneOn, TuneOff, Toggle, Panic, Next, Previous, Scale, Letter, Accidental };
inline const QStringList presets{"Set key now", "Stage key only", "Apply staged key", "Tune on", "Tune off", "Toggle tune",
                          "Panic · Chromatic", "Next song", "Previous song", "Stage scale", "Stage note", "Stage accidental"};
inline const QStringList roots{"c", "c#", "db", "d", "d#", "eb", "e", "f", "f#", "gb", "g", "g#", "ab", "a", "a#", "bb", "b"};
inline const QStringList scales{"major", "minor", "chromatic"};
inline const QStringList letters{"c", "d", "e", "f", "g", "a", "b"};
inline const QStringList accidentals{"natural", "sharp", "flat"};

HttpRequest tuneRequest(int preset, const QString& root = {}, const QString& scale = {}, const QString& letter = {}, const QString& accidental = {});
int presetFor(const HttpRequest& request, QJsonObject& values);
bool isCanonicalAction(const HttpRequest& request);
bool usesConnection(const std::vector<HttpRequest>& requests);
QString actionUrl(const HttpRequest& request, const QString& baseUrl);

// Machine settings, never part of a Show, an undo snapshot or a tool response.
struct Connection {
    QString url = localUrl;
    QByteArray token;
    bool remember = false;
    QString error() const;
    bool operator==(const Connection&) const = default;
};
QString normalizedUrl(QString input);
bool needsToken(const QString& url);
QString credentialStoreName();
// The store is scoped by origin. An empty value removes that origin's credential.
struct CredentialStore {
    std::function<QByteArray(const QString&)> read;
    std::function<bool(const QString&, const QByteArray&)> write;
};
const CredentialStore& systemCredentialStore();
Connection loadConnection(const CredentialStore& store = systemCredentialStore());
struct SaveResult {
    bool applied;
    QString message;
};
SaveResult saveConnection(const Connection& previous, const Connection& next, const CredentialStore& store = systemCredentialStore());
QNetworkRequest requestFor(const Connection& connection, const QString& apiPath);
QString httpError(int status);
}
