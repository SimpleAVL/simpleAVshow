#pragma once
#include "app/Controller.h"
#include <QTcpServer>
#include <QElapsedTimer>
#include <QHash>
#include <functional>
#include <memory>

namespace sav {
// An opt-in web remote for phones and tablets on the local network. The page and its
// JSON API live below a secret path; all controller access stays on the GUI thread.
class RemoteServer : public QObject {
    Q_OBJECT
public:
    explicit RemoteServer(Controller& controller, QObject* parent = nullptr);
    bool start(quint16 port = 48124);
    void stop();
    // Atomically binds any replacement port before stopping the current listener or rotating the key.
    bool reconfigure(bool enable, quint16 port, bool rotateKey, QString& error);
    bool running() const { return server_ && server_->isListening(); }
    quint16 port() const { return server_ ? server_->serverPort() : 0; }
    QString errorString() const { return server_ ? server_->errorString() : QString(); }
    // The secret path segment. It is remembered across launches so phones can bookmark the page.
    QString key() const { return key_; }
    // Replaces the key, invalidating bookmarks and closing open connections.
    void changeKey();
    // One link per local network address; the phone must be on the same network.
    QStringList links() const;
    // Devices that read the show state within the last few seconds.
    int clients() const;
    QJsonObject state() const;
    // Every cue in show order, with a revision that also appears in state() and changes with the list.
    QJsonObject cues() const;
    // go plays or continues a hold, pause pauses, stop is Stop All. go and pause do nothing in the
    // other state, so a delayed or repeated tap cannot toggle the show back. cue jumps to the cue with
    // the given id and start to the beginning: absolute targets, so a repeated tap cannot skip further.
    // Like every seek, both are refused in Show mode. While anything plays or holds they must be confirmed;
    // checked here because the phone's view may be older than a start on the computer.
    bool command(const QString& action, const QString& from = {}, const QString& cue = {}, bool confirmed = false);
    // Enters or leaves Show mode; asking for the current mode succeeds. Entering runs preflight: problems
    // come back with a review token instead of opening a dialog on the computer, and entering anyway
    // needs the token of exactly the problems that were reviewed. A refusal has problems but no token.
    QJsonObject setShowMode(bool enabled, const QString& from = {}, const QString& reviewed = {});
    // The editor's checks before Show mode; without one, only the controller's preflight runs.
    std::function<QStringList()> showModeProblems;
signals:
    void stateChanged();
private:
    Controller& c_;
    std::unique_ptr<QTcpServer> server_;
    QString key_;
    QHash<QString, QElapsedTimer> seen_;
    QJsonArray cueList() const;
    // What the last remote tap did or why it was refused, shown on the phones for a few seconds.
    QString notice_;
    QElapsedTimer noticeAge_;
    void notify(const QString& notice) { notice_ = notice; noticeAge_.start(); }
    bool run(const QString& action, const QString& cue, bool confirmed, const std::function<void(const QString&)>& log);
    void acceptConnection();
    void closeConnections();
};
}
