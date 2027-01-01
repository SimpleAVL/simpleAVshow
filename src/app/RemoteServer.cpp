#include "app/RemoteServer.h"
#include <QApplication>
#include <QCryptographicHash>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QNetworkInterface>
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
const QByteArray& page() {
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
    QSettings().setValue("remote/port", server_->serverPort());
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
        if (targetPort >= 1024) QSettings().setValue("remote/port", targetPort);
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
    QSettings().setValue("remote/port", server_->serverPort());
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
    for (const auto& interface : QNetworkInterface::allInterfaces()) {
        const auto flags = interface.flags();
        if (!flags.testFlag(QNetworkInterface::IsUp) || !flags.testFlag(QNetworkInterface::IsRunning) || flags.testFlag(QNetworkInterface::IsLoopBack)) continue;
        for (const auto& entry : interface.addressEntries()) {
            const auto ip = entry.ip();
            if (ip.protocol() != QAbstractSocket::IPv4Protocol || ip.isLinkLocal()) continue;
            result << QString("http://%1:%2/%3/").arg(ip.toString()).arg(port()).arg(key_);
        }
    }
    result.removeDuplicates();
    return result;
}
int RemoteServer::clients() const {
    return static_cast<int>(std::count_if(seen_.cbegin(), seen_.cend(), [](const QElapsedTimer& t) { return !t.hasExpired(clientWindow); }));
}
QJsonArray RemoteServer::cueList() const {
    std::vector<const Marker*> sorted;
    for (const auto& marker : c_.project.show.markers) sorted.push_back(&marker);
    std::stable_sort(sorted.begin(), sorted.end(), [](const Marker* a, const Marker* b) { return a->time < b->time; });
    QJsonArray result;
    for (const auto* m : sorted)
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
            {"name", clip.text.empty() ? c_.project.assets.value(QString::fromStdString(clip.assetId)).name : QString::fromStdString(clip.text).section('\n', 0, 0)}};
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
            const auto& markers = c_.project.show.markers;
            const auto it = std::find_if(markers.begin(), markers.end(), [id = cue.toStdString()](const Marker& m) { return m.id == id; });
            if (it == markers.end()) { c_.report("That cue no longer exists"); return false; }
            target = it->time; name = QString::fromStdString(it->name);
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
                socket->write("HTTP/1.1 " + QByteArray::number(status) + " " + reason + "\r\n" + (type.isEmpty() ? QByteArray() : "Content-Type: " + type + "\r\n") +
                    "Content-Length: " + QByteArray::number(body.size()) + "\r\nConnection: close\r\nCache-Control: no-store\r\nReferrer-Policy: no-referrer\r\n"
                    "X-Content-Type-Options: nosniff\r\nX-Frame-Options: DENY\r\n" + extra + "\r\n" + body);
                socket->disconnectFromHost();
            };
            auto json = [&](const QJsonObject& value) { respond(200, "OK", "application/json", QJsonDocument(value).toJson(QJsonDocument::Compact)); };
            buffer->append(socket->readAll());
            const auto boundary = buffer->indexOf("\r\n\r\n");
            if (boundary < 0) { if (buffer->size() > maxHeader) respond(431, "Request Header Fields Too Large"); return; }
            if (boundary > maxHeader) { respond(431, "Request Header Fields Too Large"); return; }
            const auto lines = buffer->left(boundary).split('\n'); const auto requestLine = lines.front().trimmed().split(' ');
            if (requestLine.size() != 3 || requestLine[2] != "HTTP/1.1") { respond(400, "Bad Request"); return; }
            QMap<QByteArray, QByteArray> headers;
            for (int i = 1; i < lines.size(); ++i) {
                const auto colon = lines[i].indexOf(':');
                if (colon <= 0) { respond(400, "Bad Request"); return; }
                const auto name = lines[i].left(colon).toLower();
                if (headers.contains(name)) { respond(400, "Bad Request"); return; }
                headers.insert(name, lines[i].mid(colon + 1).trimmed());
            }
            // Unknown and outdated keys look like missing pages.
            const auto target = requestLine[1].split('?').front(); const QByteArray base = "/" + key_.toUtf8();
            if (target != base && !target.startsWith(base + "/")) { respond(404, "Not Found"); return; }
            const auto route = target.mid(base.size()); const auto& method = requestLine[0];
            if (route == "" || route == "/") {
                if (method != "GET") { respond(405, "Method Not Allowed", {}, {}, "Allow: GET\r\n"); return; }
                respond(200, "OK", "text/html; charset=utf-8", page(), "Content-Security-Policy: default-src 'none'; script-src 'unsafe-inline'; style-src 'unsafe-inline'; "
                    "connect-src 'self'; base-uri 'none'; form-action 'none'; frame-ancestors 'none'\r\n");
                return;
            }
            if (route == "/state") {
                if (method != "GET") { respond(405, "Method Not Allowed", {}, {}, "Allow: GET\r\n"); return; }
                auto& seen = seen_[socket->peerAddress().toString()]; seen.start();
                for (auto it = seen_.begin(); it != seen_.end();) it = it->hasExpired(clientWindow) ? seen_.erase(it) : std::next(it);
                json(state()); return;
            }
            if (route == "/cues") {
                if (method != "GET") { respond(405, "Method Not Allowed", {}, {}, "Allow: GET\r\n"); return; }
                json(cues()); return;
            }
            if (route == "/timeline") {
                if (method != "GET") { respond(405, "Method Not Allowed", {}, {}, "Allow: GET\r\n"); return; }
                json(timeline()); return;
            }
            if (route != "/command") { respond(404, "Not Found"); return; }
            if (method != "POST") { respond(405, "Method Not Allowed", {}, {}, "Allow: POST\r\n"); return; }
            // Requiring JSON makes browsers preflight cross-site requests, which this server never approves.
            if (headers.contains("origin") && headers["origin"] != "http://" + headers["host"]) { respond(403, "Forbidden"); return; }
            if (headers["content-type"].split(';').front().trimmed().toLower() != "application/json") { respond(415, "Unsupported Media Type"); return; }
            if (headers.contains("transfer-encoding")) { respond(400, "Bad Request"); return; }
            bool ok = false; const auto length = headers["content-length"].toLongLong(&ok);
            if (!ok || length < 0) { respond(400, "Bad Request"); return; }
            if (length > maxBody) { respond(413, "Content Too Large"); return; }
            const auto received = buffer->size() - boundary - 4;
            if (received < length) return;
            if (received != length) { respond(400, "Bad Request"); return; }
            const auto request = QJsonDocument::fromJson(buffer->mid(boundary + 4)).object();
            const auto action = request["action"].toString(), cue = request["cue"].toString();
            if (!QStringList{"go", "pause", "stop", "cue", "start", "seek", "lock", "unlock"}.contains(action) || (action == "cue") == cue.isEmpty() ||
                (action == "seek") != request["seconds"].isDouble()) { respond(400, "Bad Request"); return; }
            if (action == "lock" || action == "unlock") {
                auto result = setShowMode(action == "lock", socket->peerAddress().toString(), request["reviewed"].toString());
                result.insert("state", state()); json(result); return;
            }
            const bool accepted = command(action, socket->peerAddress().toString(), cue, request["confirmed"].toBool(), request["seconds"].toDouble());
            json({{"accepted", accepted}, {"state", state()}});
        });
    }
}
}
