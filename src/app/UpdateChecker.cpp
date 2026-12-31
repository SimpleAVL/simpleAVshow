#include "app/UpdateChecker.h"
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSettings>
#include <QStandardPaths>
#include <memory>

namespace sav {
namespace {
constexpr auto installerName = "SimpleAVShow-windows-x86_64-setup.exe";
constexpr qint64 day = 24 * 60 * 60 * 1000;
QVersionNumber currentVersion() { return QVersionNumber::fromString(QCoreApplication::applicationVersion()).normalized(); }
QString downloadDirectory() { return QStandardPaths::writableLocation(QStandardPaths::TempLocation) + "/SimpleAVShow-update"; }
QNetworkRequest requestFor(const QUrl& url, int timeout) {
    QNetworkRequest request(url);
    // GitHub requires a User-Agent; it names the app and nothing about this computer or show.
    request.setHeader(QNetworkRequest::UserAgentHeader, "SimpleAVShow");
    request.setTransferTimeout(timeout);
    return request;
}
}

std::optional<Release> parseRelease(const QByteArray& json) {
    const auto object = QJsonDocument::fromJson(json).object();
    if (object["draft"].toBool() || object["prerelease"].toBool()) return {};
    QString tag = object["tag_name"].toString();
    if (tag.startsWith('v')) tag.remove(0, 1);
    static const QRegularExpression plainVersion("^\\d+(\\.\\d+){1,3}$");
    if (!plainVersion.match(tag).hasMatch()) return {};
    Release release;
    release.version = QVersionNumber::fromString(tag).normalized();
    release.label = tag;
    release.page = QUrl(object["html_url"].toString());
    if (release.page.scheme() != "https") return {};
    release.notes = object["body"].toString();
    release.notes.remove('\r');
    if (const auto downloads = release.notes.indexOf("\n## Downloads"); downloads >= 0) release.notes.truncate(downloads);
    static const QRegularExpression sha256("^sha256:([0-9a-f]{64})$");
    for (const auto& value : object["assets"].toArray()) {
        const auto asset = value.toObject();
        if (asset["name"].toString() != installerName) continue;
        if (const auto digest = sha256.match(asset["digest"].toString()); digest.hasMatch()) {
            release.installer = QUrl(asset["browser_download_url"].toString());
            release.installerSha = digest.captured(1).toLatin1();
        }
    }
    return release;
}

UpdateChecker::UpdateChecker(QObject* parent, QUrl endpoint) : QObject(parent), endpoint_(std::move(endpoint)), network_(new QNetworkAccessManager(this)) {
#ifdef Q_OS_WIN
    // Only the installer puts its uninstaller beside bin; the portable ZIP has none.
    installedCopy = QFileInfo::exists(QCoreApplication::applicationDirPath() + "/../unins000.exe");
#else
    installedCopy = false;
#endif
}
UpdateChecker::~UpdateChecker() {
    // Aborting emits finished; nobody may hear it from a half-destroyed object.
    for (QNetworkReply* reply : {check_.data(), download_.data()}) if (reply) { reply->disconnect(this); reply->abort(); }
}

bool UpdateChecker::automatic() { return QSettings().value("updates/automatic", true).toBool(); }
void UpdateChecker::setAutomatic(bool on) { QSettings().setValue("updates/automatic", on); }
void UpdateChecker::startAutomatic(std::function<bool()> busy) {
    // The hourly timer retries after a performance or while offline; a successful check lasts a day.
    connect(&timer_, &QTimer::timeout, this, [this, busy] { checkIfDue(busy); });
    timer_.start(60 * 60 * 1000);
    QTimer::singleShot(5000, this, [this, busy] { checkIfDue(busy); });
}
void UpdateChecker::checkIfDue(const std::function<bool()>& busy) {
    if (automatic() && !busy() && (!lastSuccess_ || QDateTime::currentMSecsSinceEpoch() - lastSuccess_ >= day)) check();
}

void UpdateChecker::check() {
    if (check_) return;
    auto request = requestFor(endpoint_, 15000);
    request.setRawHeader("Accept", "application/vnd.github+json");
    auto* reply = network_->get(request); check_ = reply;
    connect(reply, &QNetworkReply::finished, this, [this, reply] {
        reply->deleteLater(); check_ = nullptr;
        if (reply->error() != QNetworkReply::NoError) { emit checked("Could not reach GitHub: " + reply->errorString()); return; }
        auto release = parseRelease(reply->readAll());
        if (!release) { emit checked("GitHub sent an answer SimpleAVShow could not read."); return; }
        // An encrypted answer must not lead to an unencrypted download.
        if (endpoint_.scheme() == "https" && release->installer.scheme() != "https") release->installer.clear();
        lastSuccess_ = QDateTime::currentMSecsSinceEpoch();
        if (release->version > currentVersion()) available_ = std::move(release); else available_.reset();
        emit changed(); emit checked({});
    });
}

bool UpdateChecker::skipped() const { return available_ && QSettings().value("updates/skip").toString() == available_->label; }
void UpdateChecker::skip() { if (available_) { QSettings().setValue("updates/skip", available_->label); emit changed(); } }
bool UpdateChecker::canInstall() const { return installedCopy && available_ && !available_->installer.isEmpty(); }

void UpdateChecker::download() {
    if (download_ || !canInstall()) return;
    const QString path = downloadDirectory() + "/" + installerName;
    auto file = std::make_shared<QSaveFile>(path);
    if (!QDir().mkpath(downloadDirectory()) || !file->open(QIODevice::WriteOnly)) { emit downloaded({}, "Could not store the update: " + file->errorString()); return; }
    auto hash = std::make_shared<QCryptographicHash>(QCryptographicHash::Sha256);
    auto* reply = network_->get(requestFor(available_->installer, 30000)); download_ = reply;
    auto store = [reply, file, hash] {
        const QByteArray data = reply->readAll(); hash->addData(data);
        if (file->write(data) != data.size()) reply->abort();
    };
    connect(reply, &QNetworkReply::readyRead, this, store);
    connect(reply, &QNetworkReply::downloadProgress, this, &UpdateChecker::progress);
    connect(reply, &QNetworkReply::finished, this, [this, reply, file, hash, store, path, expected = available_->installerSha] {
        reply->deleteLater(); download_ = nullptr;
        QString error;
        if (reply->error() == QNetworkReply::NoError) store();
        if (file->error() != QFileDevice::NoError) error = "Could not store the update: " + file->errorString();
        else if (reply->error() != QNetworkReply::NoError) error = "The download failed: " + reply->errorString();
        else if (hash->result().toHex() != expected) error = "The download was damaged. Try again.";
        else if (!file->commit()) error = "Could not store the update: " + file->errorString();
        emit downloaded(error.isEmpty() ? path : QString(), error);
    });
}
void UpdateChecker::cancelDownload() {
    if (!download_) return;
    auto* reply = download_.data(); download_ = nullptr;
    reply->disconnect(this); reply->abort(); reply->deleteLater();
}
void UpdateChecker::removeDownloads() { QDir(downloadDirectory()).removeRecursively(); }
}
