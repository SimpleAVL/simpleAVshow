#pragma once
// Private to the files that implement McpServer: what its tools share.
#include "app/McpServer.h"
#include <QFutureWatcher>
#include <QJsonArray>
#include <QJsonDocument>
#include <QtConcurrent>
#include <type_traits>

namespace sav {
namespace mcp {
// Ends the tool call with this message.
[[noreturn]] void fail(const QString& message);
QByteArray compact(const QJsonObject& value);
QJsonObject toolResult(const QJsonObject& value, bool error = false);
QJsonObject assetInfo(const MediaAsset& a);

void knownFields(const QJsonObject& values, const QStringList& allowed);
// The whole number in value; fails with error when it is not one within the range.
qint64 integerIn(const QJsonValue& value, double minimum, double maximum, const QString& error);
// Optional settings: empty or false when they are absent.
QString stringArg(const QJsonObject& from, const QString& key, const QString& prefix = {});
bool boolArg(const QJsonObject& from, const QString& key, const QString& prefix = {});
QJsonObject objectArg(const QJsonObject& from, const QString& key, const QStringList& allowed);

// The keyframed properties of a clip.
extern const QStringList curveKeys;
// The fields an operation in apply_edits may set, with their schemas.
QJsonObject projectFields();
QJsonObject trackFields();
QJsonObject clipFields();
QJsonObject markerFields();
QJsonObject splitFields();
QJsonObject moveTrackFields();

// A chapter of the user manual.
struct DocChapter {
    QString topic, resource, title;
    QString read() const;
};
const std::vector<DocChapter>& docChapters();
const DocChapter* docChapter(const QString& topic);
}

struct McpServer::Tool {
    QString name;
    QJsonObject listing; // As tools/list describes it
    void (McpServer::*run)(const Call&);
};

template <class Work, class Done> void McpServer::runJob(Flag cancelled, quint64 lease, Work work, Done done) {
    using Result = std::invoke_result_t<Work&>;
    ++activeAsyncJobs_;
    auto* watcher = new QFutureWatcher<Result>(this);
    connect(watcher, &QFutureWatcher<Result>::finished, this,
        [this, watcher, lease, cancelled = std::move(cancelled), generation = generation_, done = std::move(done)]() mutable {
            auto finished = std::move(done); // Released on return, before the watcher is deleted.
            auto result = watcher->result(); watcher->deleteLater();
            releaseBusyLease(lease);
            --activeAsyncJobs_;
            if ((cancelled && cancelled->load()) || generation_ != generation) return;
            finished(std::move(result));
        });
    watcher->setFuture(QtConcurrent::run(std::move(work)));
}
}
