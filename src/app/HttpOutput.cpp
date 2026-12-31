#include "app/HttpOutput.h"
#include "app/SimpleAUHost.h"
#include <QElapsedTimer>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QTimer>
#include <list>
#include <mutex>

namespace sav {
namespace {
constexpr int timeoutMs = 3000;
constexpr std::size_t maxActive = 32;

struct Delivery {
    std::uint64_t epoch, test; // Zero test generation means a live cue.
    QString label;
    std::vector<HttpRequest> requests;
    std::size_t index = 0;
    QNetworkReply* reply = nullptr;
    QElapsedTimer elapsed{};
    std::size_t tuneEnd = 0;
    bool needsTune() const { return index < tuneEnd; }
};
}

class HttpOutput::Worker : public QObject {
public:
    Worker(HttpOutput& output, std::shared_ptr<const Show> show) : output_(output), show_(std::move(show)) {}
    void start() {
        network_ = new QNetworkAccessManager(this);
        auto* poll = new QTimer(this);
        poll->setTimerType(Qt::PreciseTimer);
        connect(poll, &QTimer::timeout, this, &Worker::tick);
        poll->start(1);
    }
    // Called on the GUI thread. The audio callback never touches the test queue.
    bool queueTest(Delivery job) {
        std::lock_guard lock(testMutex_);
        if (tests_.size() >= 4) return false;
        tests_.push_back(std::move(job));
        return true;
    }
private:
    HttpOutput& output_;
    std::shared_ptr<const Show> show_;
    QNetworkAccessManager* network_ = nullptr;
    std::list<Delivery> waiting_, active_;
    std::mutex testMutex_;
    std::list<Delivery> tests_;

    bool current(const Delivery& job) const {
        return !thread()->isInterruptionRequested() && job.epoch == output_.transport_.epoch() &&
            !output_.transport_.stopAllPending() && (!job.test || job.test == output_.testGeneration_);
    }
    void report(const Delivery& job, const QString& result) {
        const auto text = job.label + " · " + result;
        QMetaObject::invokeMethod(&output_, [out = &output_, text, epoch = job.epoch, test = job.test] {
            if (epoch == out->transport_.epoch() && (!test || test == out->testGeneration_)) emit out->message(text);
        }, Qt::QueuedConnection);
    }
    void enqueue(Delivery job) {
        if (!current(job) || job.requests.empty()) return;
        if (tune::usesConnection(job.requests)) {
            if (const auto error = output_.connection_.error(); !error.isEmpty()) {
                report(job, error);
                return;
            }
            // Only built-in actions may acquire a bearer token, even when a
            // caller supplies a show or a test directly to this worker.
            for (const auto& r : job.requests) {
                if (r.simpleAUHost && !tune::isCanonicalAction(r)) {
                    report(job, "Invalid SimpleAUHost Tune action.");
                    return;
                }
            }
        }
        // Release SimpleAUHost as soon as the last Tune action completes. A
        // trailing request to another controller need not delay the next key.
        for (auto i = job.requests.size(); i > 0; --i) {
            if (QUrl(QString::fromStdString(job.requests[i - 1].url)).path().startsWith(tune::path)) {
                job.tuneEnd = i;
                break;
            }
        }
        job.elapsed.start();
        waiting_.push_back(std::move(job));
    }
    void startWaiting() {
        // SimpleAUHost has one staged key. Keep the whole stage/apply sequence
        // together even across adjacent cues, without holding up other devices.
        bool tuneBusy = std::any_of(active_.begin(), active_.end(), [](const Delivery& d) { return d.needsTune(); });
        for (auto it = waiting_.begin(); it != waiting_.end();) {
            if (!current(*it)) {
                it = waiting_.erase(it);
            } else if (it->elapsed.hasExpired(timeoutMs)) {
                report(*it, "Request timed out waiting to send");
                it = waiting_.erase(it);
            } else if (active_.size() >= maxActive || (it->needsTune() && tuneBusy)) {
                ++it;
            } else {
                tuneBusy |= it->needsTune();
                auto next = it++;
                active_.splice(active_.end(), waiting_, next);
                send(*next);
            }
        }
    }
    void send(Delivery& job) {
        const auto& r = job.requests[job.index];
        const QUrl url(QString::fromStdString(r.url), QUrl::StrictMode);
        auto request = r.simpleAUHost ? tune::requestFor(output_.connection_, url.path()) : QNetworkRequest(url);
        request.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");
        // A cue may address a local controller. Never forward its body to a redirect
        // or carry a cookie from one cue to another.
        request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
        request.setAttribute(QNetworkRequest::CookieLoadControlAttribute, QNetworkRequest::Manual);
        request.setAttribute(QNetworkRequest::CookieSaveControlAttribute, QNetworkRequest::Manual);
        job.elapsed.start();
        job.reply = network_->sendCustomRequest(request, QByteArray::fromStdString(r.method), QByteArray::fromStdString(r.body));
        job.reply->setReadBufferSize(16384);
        connect(job.reply, &QIODevice::readyRead, job.reply, [reply = job.reply] { reply->readAll(); });
    }
    void tick() {
        // Separate cues can be in flight together. Each cue's next request requires
        // a successful response, so a failed staged-key never applies an old key.
        for (auto it = active_.begin(); it != active_.end();) {
            auto& job = *it;
            auto* reply = job.reply;
            if (!current(job)) {
                reply->abort();
            } else if (reply->isFinished()) {
                const int code = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
                if (reply->error() != QNetworkReply::NoError || code < 200 || code >= 300) {
                    const QString reason = code ? QString("HTTP %1").arg(code) : reply->errorString();
                    if (code && job.requests[job.index].simpleAUHost)
                        report(job, tune::httpError(code));
                    else report(job, QString("Request %1 failed (%2)").arg(job.index + 1).arg(reason));
                } else if (++job.index < job.requests.size() && current(job)) {
                    reply->deleteLater();
                    send(job);
                    ++it;
                    continue;
                } else if (job.test) {
                    report(job, QString("Sent successfully (HTTP %1)").arg(code));
                }
            } else if (job.elapsed.hasExpired(timeoutMs)) {
                reply->abort();
                report(job, QString("Request %1 timed out").arg(job.index + 1));
            } else {
                ++it;
                continue;
            }
            reply->deleteLater();
            it = active_.erase(it);
        }
        CueEvent event;
        while (show_ && !thread()->isInterruptionRequested() && output_.transport_.takeHttp(event)) {
            if (event.epoch != output_.transport_.epoch() || event.marker < 0 ||
                static_cast<std::size_t>(event.marker) >= show_->markers.size()) continue;
            const auto& marker = show_->markers[event.marker];
            enqueue({event.epoch, 0, "HTTP cue “" + QString::fromStdString(marker.name) + "”", marker.http});
        }
        std::list<Delivery> tests;
        { std::lock_guard lock(testMutex_); tests.swap(tests_); }
        for (auto& job : tests) enqueue(std::move(job));
        if (!waiting_.empty()) startWaiting();
    }
};

void HttpOutput::start(std::shared_ptr<const Show> show) {
    worker_ = new Worker(*this, std::move(show));
    worker_->moveToThread(&thread_);
    connect(&thread_, &QThread::started, worker_, &Worker::start);
    connect(&thread_, &QThread::finished, worker_, &QObject::deleteLater);
    thread_.start();
}
void HttpOutput::arm(std::shared_ptr<const Show> show) {
    if (worker_) stop();
    if (show && show->httpCueCount()) start(std::move(show));
}
void HttpOutput::setConnection(const tune::Connection& connection, std::shared_ptr<const Show> show) {
    // The worker only reads the connection between start and join.
    stop();
    connection_ = connection;
    arm(std::move(show));
}
void HttpOutput::stop() {
    cancelTests();
    if (!worker_) return;
    thread_.requestInterruption();
    thread_.quit();
    thread_.wait();
    worker_ = nullptr;
}
bool HttpOutput::test(const std::vector<HttpRequest>& requests) {
    if (!worker_) start({});
    return worker_->queueTest({transport_.epoch(), testGeneration_.load(), "HTTP test", requests});
}
}
