#include "app/RemoteServer.h"
#include "app/LocalHttp.h"
#include "app/Settings.h"
#include <QApplication>
#include <QCryptographicHash>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRandomGenerator>
#include <QRegularExpression>
#include <QTcpSocket>

namespace sav {
namespace {
constexpr qsizetype maxHeader = 8192, maxBody = 1024;
constexpr qint64 clientWindow = 3000, noticeWindow = 5000;
// Unambiguous characters, in three groups of four, so the link can be typed on a phone (about 59 bits).
QString newKey() {
    const QString alphabet = "abcdefghjkmnpqrstuvwxyz23456789"; QString key;
    for (int i = 0; i < 12; ++i) {
        if (i && i % 4 == 0) key += '-';
        key += alphabet[QRandomGenerator::system()->bounded(static_cast<int>(alphabet.size()))];
    }
    return key;
}
bool validKey(const QString& key) {
    static const QRegularExpression format("^[a-hjkmnp-z2-9]{4}-[a-hjkmnp-z2-9]{4}-[a-hjkmnp-z2-9]{4}$");
    return format.match(key).hasMatch();
}
const QByteArray& remotePage() {
    static const QByteArray html = [] { QFile file(":/remote/remote.html"); return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray(); }();
    return html;
}
}

RemoteServer::RemoteServer(Controller& controller, QObject* parent) : QObject(parent), c_(controller), server_(std::make_unique<QTcpServer>(this)) {
    key_ = QSettings().value("remote/key").toString();
    if (!validKey(key_)) { key_ = newKey(); QSettings().setValue("remote/key", key_); }
    connect(server_.get(), &QTcpServer::newConnection, this, &RemoteServer::acceptConnection);
    connect(&c_, &Controller::changed, this, [this] { timeline_ = {}; });
}
bool RemoteServer::start(quint16 port) {
    if (running()) return true;
    // Phones reach the computer through its network address, so this listens beyond loopback.
    if (!server_->listen(QHostAddress::AnyIPv4, port)) return false;
    settings::setRemotePort(server_->serverPort());
    c_.report("Phone remote enabled. Anyone with its link on this network can control playback.");
    emit stateChanged(); return true;
}
void RemoteServer::stop() {
    if (server_) server_->close();
    closeConnections(); seen_.clear();
    emit stateChanged();
}
bool RemoteServer::reconfigure(bool enable, quint16 targetPort, bool rotateKey, QString& error) {
    if (!enable) {
        const bool wasRunning = running();
        if (targetPort >= 1024) settings::setRemotePort(targetPort);
        if (rotateKey) changeKey();
        if (wasRunning) { stop(); c_.report("Phone remote disabled."); }
        else if (targetPort >= 1024) emit stateChanged();
        return true;
    }
    if (running() && port() == targetPort) {
        if (rotateKey) changeKey();
        return true;
    }
    // Bind the replacement listener before closing the active listener or rotating the key.
    auto replacement = std::make_unique<QTcpServer>(this);
    if (!replacement->listen(QHostAddress::AnyIPv4, targetPort)) {
        error = replacement->errorString();
        return false;
    }
    const bool wasRunning = running();
    if (server_) server_->close();
    closeConnections();
    seen_.clear();
    server_ = std::move(replacement);
    connect(server_.get(), &QTcpServer::newConnection, this, &RemoteServer::acceptConnection);
    settings::setRemotePort(server_->serverPort());
    if (rotateKey) {
        key_ = newKey();
        QSettings().setValue("remote/key", key_);
    }
    if (!wasRunning) c_.report("Phone remote enabled. Anyone with its link on this network can control playback.");
    emit stateChanged();
    return true;
}
void RemoteServer::changeKey() {
    key_ = newKey(); QSettings().setValue("remote/key", key_);
    closeConnections(); seen_.clear();
    emit stateChanged();
}
void RemoteServer::closeConnections() {
    for (auto* socket : findChildren<QTcpSocket*>()) socket->abort();
}
QStringList RemoteServer::links() const {
    QStringList result;
    if (!running()) return result;
    for (const auto& ip : localhttp::lanAddresses()) result << QString("http://%1:%2/%3/").arg(ip).arg(port()).arg(key_);
    return result;
}
int RemoteServer::clients() const {
    return static_cast<int>(std::count_if(seen_.cbegin(), seen_.cend(), [](const QElapsedTimer& t) { return !t.hasExpired(clientWindow); }));
}
QJsonArray RemoteServer::cueList() const {
    QJsonArray result;
    for (const auto* m : cuesInOrder(c_.project.show))
        result.append(QJsonObject{{"id", QString::fromStdString(m->id)}, {"name", QString::fromStdString(m->name)}, {"hold", m->hold},
            {"midi", !m->message.empty()}, {"http", !m->http.empty()}, {"osc", m->hasOsc()},
            {"clock", timecode(m->time, c_.project.fps)}, {"seconds", seconds(m->time)}});
    return result;
}
// Derived from the content, so it also differs after the app restarts or opens another show.
static QString revisionOf(const QJsonDocument& content) {
    return QString::fromLatin1(QCryptographicHash::hash(content.toJson(QJsonDocument::Compact), QCryptographicHash::Sha1).toHex().first(16));
}
QJsonObject RemoteServer::cues() const {
    const auto list = cueList();
    return {{"revision", revisionOf(QJsonDocument(list))}, {"cues", list}};
}
QJsonObject RemoteServer::timeline() const {
    if (!timeline_.isEmpty()) return timeline_;
    const auto& show = c_.project.show;
    // Waveforms have at most ten levels a second, and fewer in long shows so that the reply stays small.
    double audible = 0;
    for (const auto& clip : show.clips) if (clip.audio) audible += seconds(clip.duration);
    const double rate = std::min(10., 20000. / std::max(1., audible));
    const auto waveform = [&](const Clip& clip) {
        constexpr int samples = 10; // The loudest of these stands for each level.
        const auto range = clip.sourceRange(clip.audio->length());
        QString levels;
        for (int i = 0, count = static_cast<int>(std::ceil(seconds(clip.duration) * rate)); i < count; ++i) {
            float peak = 0;
            for (int s = 0; s < samples; ++s) peak = std::max(peak, clip.audio->peakAt(range.wrap(clip.offset + frames((i + static_cast<double>(s) / samples) / rate))));
            levels += QChar("0123456789abcdef"[std::clamp(static_cast<int>(std::lround(peak * 32)), 0, 15)]);
        }
        return levels;
    };
    QJsonArray tracks, clips;
    for (const auto& track : show.tracks)
        tracks.append(QJsonObject{{"name", QString::fromStdString(track.name)}, {"kind", track.visual ? "picture" : track.async ? "async" : "audio"}, {"muted", track.muted}});
    for (const auto& clip : show.clips) {
        QJsonObject item{{"track", clip.track}, {"start", seconds(clip.start)}, {"length", seconds(clip.duration)}, {"loop", clip.loop},
            {"name", clipName(c_.project, clip)}};
        if (clip.audio) item.insert("levels", waveform(clip));
        clips.append(item);
    }
    QJsonObject result{{"duration", seconds(show.duration)}, {"fps", c_.project.fps}, {"rate", rate}, {"tracks", tracks}, {"clips", clips}};
    result.insert("revision", revisionOf(QJsonDocument(result)));
    return timeline_ = result;
}
QJsonObject RemoteServer::state() const {
    const State state = c_.transport.state(); const Frame now = c_.position();
    QJsonObject result{{"title", c_.showName()}, {"state", stateName(state)}, {"clock", timecode(now, c_.project.fps)},
        {"left", countdown(c_.project.show.duration - now)}, {"show_mode", c_.showMode}, {"busy", c_.busy},
        {"async", c_.transport.asyncVoices()}, {"problem", c_.playbackProblem},
        {"position", seconds(now)}, {"duration", seconds(c_.project.show.duration)}, {"cues", revisionOf(QJsonDocument(cueList()))},
        {"timeline", timeline()["revision"]}};
    for (const bool forward : {false, true})
        if (const auto* cue = c_.adjacentCue(forward))
            result.insert(forward ? "jump_next" : "jump_previous", QJsonObject{{"id", QString::fromStdString(cue->id)}, {"name", QString::fromStdString(cue->name)}});
    if (const auto* next = c_.nextCue())
        result.insert("next", QJsonObject{{"id", QString::fromStdString(next->id)}, {"name", QString::fromStdString(next->name)}, {"hold", next->hold}, {"sends", next->sends()}, {"in", countdown(next->time - now)}});
    // The phone already shows a playback problem on its own.
    if (!notice_.isEmpty() && !noticeAge_.hasExpired(noticeWindow) && notice_ != c_.playbackProblem) result.insert("notice", notice_);
    const int held = c_.transport.heldMarker();
    if (state == State::Held && held >= 0 && static_cast<std::size_t>(held) < c_.project.show.markers.size()) {
        const auto& marker = c_.project.show.markers[held];
        result.insert("hold", QString::fromStdString(marker.name)); result.insert("hold_id", QString::fromStdString(marker.id));
    }
    return result;
}
bool RemoteServer::command(const QString& action, const QString& from, const QString& cue, bool confirmed, double at) {
    if (c_.busy) { notify("The computer is busy with a file."); return false; }
    const QString by = (from.isEmpty() ? QString("Phone remote") : "Phone remote " + from) + ": ";
    QString done, said;
    const auto listening = connect(&c_, &Controller::message, this, [&said](const QString& text) { said = text; });
    const bool accepted = run(action, cue, confirmed, at, [&](const QString& label) { done = label; c_.report(by + label); });
    disconnect(listening);
    // The editor's other messages, such as the audio device Play connected to, stay on the computer.
    if (accepted) notify(done);
    else if (!said.isEmpty()) notify(said == by + done ? done + " did not work" : said);
    return accepted;
}
bool RemoteServer::run(const QString& action, const QString& cue, bool confirmed, double at, const std::function<void(const QString&)>& log) {
    const State state = c_.effectiveState();
    if (action == "go" && state != State::Playing) {
        // Report first so a failed start's own explanation replaces it in the status bar.
        log(state == State::Held ? "Continue" : "Play"); return c_.play();
    }
    if (action == "pause" && state == State::Playing) { log("Pause"); return c_.pause(); }
    if (action == "stop") { log("Stop All"); return c_.stopAll(); }
    if (action == "cue" || action == "start" || action == "seek") {
        Frame target = 0; QString name = "the start";
        if (action == "cue") {
            const auto* marker = c_.project.show.marker(cue.toStdString());
            if (!marker) { c_.report("That cue no longer exists"); return false; }
            target = marker->time; name = QString::fromStdString(marker->name);
        } else if (action == "seek") {
            target = frames(std::clamp(at, 0., seconds(c_.project.show.duration))); name = timecode(target, c_.project.fps);
        }
        if (!c_.showMode && !confirmed && (state == State::Playing || state == State::Held || c_.transport.asyncVoices())) {
            c_.report("The show is running. Tap twice to jump."); return false;
        }
        if (!c_.seek(target)) return false; // It reported why, such as Show mode.
        log("Jump to " + name); return true;
    }
    return false;
}
QJsonObject RemoteServer::setShowMode(bool enabled, const QString& from, const QString& reviewed) {
    if (enabled == c_.showMode) return {{"accepted", true}};
    const auto refuse = [](const QString& why) { return QJsonObject{{"accepted", false}, {"problems", QJsonArray{why}}}; };
    if (c_.busy) return refuse("The computer is busy with a file. Try again when it has finished.");
    if (enabled) {
        // An open dialog was opened with editing unlocked; do not lock the show underneath it.
        if (QApplication::activeModalWidget()) return refuse("A dialog is open on the computer. Close it first.");
        const auto problems = QJsonArray::fromStringList(showModeProblems ? showModeProblems() : c_.preflight());
        if (!problems.isEmpty() && reviewed != revisionOf(QJsonDocument(problems)))
            return {{"accepted", false}, {"problems", problems}, {"review", revisionOf(QJsonDocument(problems))}};
    }
    c_.report((from.isEmpty() ? QString("Phone remote") : "Phone remote " + from) + (enabled ? ": Show mode on" : ": Show mode off"));
    c_.setShowMode(enabled); notify(enabled ? "Show mode on" : "Show mode off");
    return {{"accepted", true}};
}

void RemoteServer::acceptConnection() {
    while (server_ && server_->hasPendingConnections()) {
        auto* socket = server_->nextPendingConnection(); socket->setParent(this);
        if (findChildren<QTcpSocket*>().size() > 32) { socket->abort(); socket->deleteLater(); continue; }
        socket->setReadBufferSize(maxHeader + maxBody);
        connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
        auto* timeout = new QTimer(socket); timeout->setSingleShot(true); timeout->start(10000);
        connect(timeout, &QTimer::timeout, socket, &QTcpSocket::abort);
        auto buffer = std::make_shared<QByteArray>(); auto done = std::make_shared<bool>(false);
        connect(socket, &QTcpSocket::readyRead, this, [this, socket, buffer, done] {
            if (*done) return;
            auto respond = [&](int status, const QByteArray& reason, const QByteArray& type = {}, const QByteArray& body = {}, const QByteArray& extra = {}) {
                *done = true;
                // The key is in the URL: never leak it through referrers, caches or embedding.
                socket->write(localhttp::response(status, reason, type, body,
                    "Referrer-Policy: no-referrer\r\nX-Content-Type-Options: nosniff\r\nX-Frame-Options: DENY\r\n" + extra));
                socket->disconnectFromHost();
            };
            auto json = [&](const QJsonObject& value) { respond(200, "OK", "application/json", QJsonDocument(value).toJson(QJsonDocument::Compact)); };
            buffer->append(socket->readAll());
            localhttp::Refusal refusal;
            const auto request = localhttp::readHead(*buffer, maxHeader, refusal);
            if (!request) { if (refusal.status) respond(refusal.status, refusal.reason); return; }
            // Unknown and outdated keys look like missing pages.
            const auto target = request->target.split('?').front(); const QByteArray base = "/" + key_.toUtf8();
            if (target != base && !target.startsWith(base + "/")) { respond(404, "Not Found"); return; }
            const auto route = target.mid(base.size()); const auto& method = request->method;
            const bool command = route == "/command", page = route == "" || route == "/";
            if (!command && !page && route != "/state" && route != "/cues" && route != "/timeline") { respond(404, "Not Found"); return; }
            const QByteArray allowed = command ? "POST" : "GET";
            if (method != allowed) { respond(405, "Method Not Allowed", {}, {}, "Allow: " + allowed + "\r\n"); return; }
            if (page) {
                respond(200, "OK", "text/html; charset=utf-8", remotePage(), "Content-Security-Policy: default-src 'none'; script-src 'unsafe-inline'; style-src 'unsafe-inline'; "
                    "connect-src 'self'; base-uri 'none'; form-action 'none'; frame-ancestors 'none'\r\n");
                return;
            }
            if (route == "/state") {
                seen_[socket->peerAddress().toString()].start();
                seen_.removeIf([](const auto& client) { return client.value().hasExpired(clientWindow); });
                json(state()); return;
            }
            if (route == "/cues") { json(cues()); return; }
            if (route == "/timeline") { json(timeline()); return; }
            // Requiring JSON makes browsers preflight cross-site requests, which this server never approves.
            const auto& headers = request->headers;
            if (headers.contains("origin") && headers["origin"] != "http://" + headers["host"]) { respond(403, "Forbidden"); return; }
            if (!request->isJson()) { respond(415, "Unsupported Media Type"); return; }
            const auto body = localhttp::readBody(*buffer, *request, maxBody, refusal);
            if (!body) { if (refusal.status) respond(refusal.status, refusal.reason); return; }
            const auto order = QJsonDocument::fromJson(*body).object();
            const auto action = order["action"].toString(), cue = order["cue"].toString();
            if (!QStringList{"go", "pause", "stop", "cue", "start", "seek", "lock", "unlock"}.contains(action) || (action == "cue") == cue.isEmpty() ||
                (action == "seek") != order["seconds"].isDouble()) { respond(400, "Bad Request"); return; }
            if (action == "lock" || action == "unlock") {
                auto result = setShowMode(action == "lock", socket->peerAddress().toString(), order["reviewed"].toString());
                result.insert("state", state()); json(result); return;
            }
            const bool accepted = this->command(action, socket->peerAddress().toString(), cue, order["confirmed"].toBool(), order["seconds"].toDouble());
            json({{"accepted", accepted}, {"state", state()}});
        });
    }
}
}
