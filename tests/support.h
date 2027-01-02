#pragma once
// What several test programs share.
#include "app/Controller.h"
#include <QComboBox>
#include <QDir>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QSettings>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTimer>
#include <QtTest>
#include <memory>
#include "ReportUncaught.h"

namespace sav::test {
// Settings and caches of this run only, so tests never touch the user's and can run side by side.
class Home {
public:
    void setUp(const QString& name) {
        QVERIFY(settings_.isValid());
        QCoreApplication::setOrganizationName("SimpleAVShowTests");
        QCoreApplication::setApplicationName(name + "-" + newId());
        QStandardPaths::setTestModeEnabled(true);
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings_.path());
        QSettings::setPath(QSettings::IniFormat, QSettings::SystemScope, settings_.path());
    }
    void removeCaches() {
        const auto cache = QStandardPaths::writableLocation(QStandardPaths::CacheLocation);
        if (!cache.isEmpty()) QVERIFY(QDir(cache).removeRecursively());
    }
private:
    QTemporaryDir settings_;
};

// Picks a row the way the operator does.
inline void choose(QComboBox* box, int row) {
    QVERIFY(box && row >= 0 && row < box->count());
    box->setCurrentIndex(row);
    box->activated(row);
}
inline void playOneFrame(Transport& transport) {
    QVERIFY(transport.command({Action::Play}));
    transport.render(nullptr, 1, 0);
}
// Sends a request and waits up to five seconds for the reply.
inline std::unique_ptr<QNetworkReply> exchange(QNetworkAccessManager& manager, const QNetworkRequest& request, const QByteArray& method, const QByteArray& body) {
    std::unique_ptr<QNetworkReply> reply(manager.sendCustomRequest(request, method, body));
    QEventLoop loop; QTimer timer; timer.setSingleShot(true);
    QObject::connect(reply.get(), &QNetworkReply::finished, &loop, &QEventLoop::quit);
    QObject::connect(&timer, &QTimer::timeout, &loop, &QEventLoop::quit); timer.start(5000); loop.exec();
    return reply;
}
}
