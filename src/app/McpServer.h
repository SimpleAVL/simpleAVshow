#pragma once
#include "app/Controller.h"
#include <QTcpServer>
#include <QJsonArray>
#include <atomic>
#include <functional>
#include <memory>
#include <optional>

namespace sav {
// Optional UI/window hooks supplied by MainWindow so MCP tools can inspect and control
// displays, timeline selection, and the phone remote while staying testable headlessly.
struct McpHost {
    std::function<QJsonObject()> displayStatus;
    std::function<bool(const QString& screenName, bool allowCoverEditor, QString& error)> openDisplay;
    std::function<void()> closeDisplay;
    std::function<QJsonObject()> remoteStatus;
    std::function<bool(bool enable, int port, bool changeKey, QString& error)> configureRemote;
    std::function<void(int track, const QString& clipId, const QString& markerId)> selectItem;
    std::function<QJsonObject()> currentSelection;
};

// A local, opt-in Streamable HTTP MCP endpoint. All project access stays on the GUI thread.
class McpServer : public QObject {
    Q_OBJECT
public:
    explicit McpServer(Controller& controller, QObject* parent = nullptr);
    void setHost(McpHost host) { host_ = std::move(host); }
    // allowExternal binds all IPv4 interfaces so other machines on the LAN can connect (bearer token still required).
    bool start(quint16 port = 48123, bool allowExternal = false);
    void stop();
    bool running() const { return server_.isListening(); }
    QString endpoint() const;
    bool externalAccess() const { return running() && external_; }
    // LAN URLs reachable from other machines; empty unless external access is on.
    QStringList networkEndpoints() const;
    QString token() const { return token_; }
    // Issues a revocable bearer token for an embedded chat session without affecting external clients.
    QString issueChatToken();
    void revokeChatToken(const QString& token);
    bool externallyShared() const { return externallyShared_; }
    void markExternallyShared() { if (running()) externallyShared_ = true; }
    QString errorString() const { return server_.errorString(); }
    bool editingEnabled() const { return editing_; }
    void setEditingEnabled(bool enabled);
    QJsonObject clientConfig() const;
signals:
    void stateChanged();
    // Flush in-progress inspector fields before checking the caller's revision.
    void aboutToEdit();
    void showModified(const QString& summary, int undoSteps = 1);
private:
    using Flag = std::shared_ptr<std::atomic<bool>>;
    static Flag newFlag() { return std::make_shared<std::atomic<bool>>(false); }
    // Cancels whatever holds the flag and starts a new one for later work.
    static void renew(Flag& flag);
    using Finish = std::function<void(QJsonObject)>;
    // One tools/call request. A tool either finishes it, later or at once, or throws the reason it cannot.
    struct Call {
        QJsonObject arguments;
        QString bearerToken;
        Flag cancelled;
        Finish finish;
    };
    struct Tool;
    static std::vector<Tool> makeTools();
    static const std::vector<Tool>& toolTable();
    static const Tool* tool(const QString& name);

    Controller& c_;
    McpHost host_;
    QTcpServer server_;
    QString token_;
    QSet<QString> chatTokens_;
    QMap<QString, Flag> chatTokenCancelled_;
    QMap<QString, QString> issuedSessions_; // Mcp-Session-Id -> issuing bearer token
    QMap<QString, QStringList> bearerSessions_; // bearer token -> FIFO session IDs
    QStringList sessionOrder_; // global FIFO session IDs
    bool editing_ = false;
    bool external_ = false;
    bool externallyShared_ = false;
    quint64 revision_ = 0;
    quint64 generation_ = 0;
    quint64 editGeneration_ = 0;
    quint64 importShowEpoch_ = 0;
    QString importOwnerBearer_;
    Flag editSessionCancelled_ = newFlag(), importCancelled_ = newFlag(), previewCancelled_ = newFlag();
    int activeAsyncJobs_ = 0;
    std::weak_ptr<void> previewJob_; // Alive while a preview is rendering
    struct InflightRequest {
        QString bearerToken;
        Flag cancelled;
        std::function<void()> abortConnection;
    };
    QMap<QString, InflightRequest> inflightRequests_;
    struct TrackedLease {
        quint64 lease = 0;
        std::weak_ptr<std::atomic<bool>> cancelled;
    };
    std::vector<TrackedLease> activeLeases_;
    // Keeps the operator from editing until the lease is released; throws if something else is busy.
    quint64 acquireBusyLease(const Flag& cancelled);
    void releaseBusyLease(quint64 lease);
    void releaseAllBusyLeases();
    void releaseCancelledBusyLeases();
    void cancelSessionRequests(const QString& sessionId);
    void invalidateEditSession();
    void invalidatePreviews() { renew(previewCancelled_); }
    void cancelImport(const QString& reason);
    QByteArray openSession(const QString& bearerToken);
    QString importId_, importState_, importError_;
    std::vector<MediaAsset> imported_;
    AudioPreparation importPreparation_ = AudioPreparation::Stream;
    void acceptConnection();
    bool allowedCaller(const QMap<QByteArray, QByteArray>& headers) const;
    void dispatch(const QJsonObject& request, const QString& bearerToken, const QString& clientScope, Flag cancelled,
                  std::function<void()> abortConnection, std::function<void(QJsonObject, QByteArray)> finish);
    void callTool(const QString& name, const Call& call);
    QJsonObject snapshot() const;
    QJsonObject environmentReport() const;
    QJsonObject preflightReport() const;
    QJsonObject importStatus() const;
    // Names the show's current revision, or the one the failed work was about.
    QJsonObject errorResult(const QString& message, std::optional<quint64> about = {}) const;

    void getShow(const Call& call);
    void getPreflight(const Call& call);
    void renderPreview(const Call& call);
    void getEnvironment(const Call& call);
    void getAppGuide(const Call& call);
    void encodeMidi(const Call& call);
    void applyEdits(const Call& call);
    void history(const Call& call);
    void seekAndSelect(const Call& call);
    void listMediaFiles(const Call& call);
    void importMedia(const Call& call);
    void getImport(const Call& call);
    void commitImport(const Call& call);
    void relinkMedia(const Call& call);
    void configureOutputs(const Call& call);
    void configureRemote(const Call& call);
    void projectAction(const Call& call);
    void transportControl(const Call& call);

    // The parts of project_action.
    void saveShow(const Call& call, const QString& action, const QString& path, bool overwrite);
    void exportPackage(const Call& call, QString path, bool overwrite);
    void openProject(const Call& call, const QString& path, bool discard);
    void finishProjectAction(const Call& call, const QString& action, const QString& targetPath = {});

    bool atRevision(const QJsonObject& arguments) const;
    void checkWrite(const QJsonObject& arguments);
    void checkEnabledAndUnlocked(bool requireStopped = true);
    void checkImportJob(const QJsonObject& arguments) const;
    void checkJobSlot() const;
    Frame showTime(const QJsonValue& value, const QString& what) const;
    CommandSource commandSource(const QString& bearerToken) const;
    // Tells whether an edit that began under this permission may still be completed.
    bool mayStillEdit(quint64 editGeneration) const;

    // Runs work on another thread, then passes its result to done on this one. done is skipped once the
    // request is cancelled or the server has stopped, as nobody is waiting for an answer then.
    template <class Work, class Done> void runJob(Flag cancelled, quint64 lease, Work work, Done done);
};
}
