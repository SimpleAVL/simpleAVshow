#pragma once
#include "core/Transport.h"
#include "app/SimpleAUHost.h"
#include <QObject>
#include <QThread>

namespace sav {
// Owns the sole consumer of the transport's HTTP queue. The worker and its network
// objects live only while a show uses HTTP or an operator is testing a request.
class HttpOutput : public QObject {
    Q_OBJECT
public:
    explicit HttpOutput(Transport& transport) : transport_(transport), connection_(tune::loadConnection()) {}
    ~HttpOutput() override { stop(); }
    void arm(std::shared_ptr<const Show> show);
    const tune::Connection& connection() const { return connection_; }
    void setConnection(const tune::Connection& connection, std::shared_ptr<const Show> show);
    void stop();
    bool test(const std::vector<HttpRequest>& requests);
    void cancelTests() { ++testGeneration_; }
signals:
    void message(QString text);
private:
    class Worker;
    Transport& transport_;
    tune::Connection connection_;
    QThread thread_;
    Worker* worker_ = nullptr;
    std::atomic<std::uint64_t> testGeneration_{1};
    void start(std::shared_ptr<const Show> show);
};
}
