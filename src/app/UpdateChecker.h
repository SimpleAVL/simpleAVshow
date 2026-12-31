#pragma once
#include <QNetworkReply>
#include <QObject>
#include <QPointer>
#include <QTimer>
#include <QUrl>
#include <QVersionNumber>
#include <functional>
#include <optional>

class QNetworkAccessManager;

namespace sav {
struct Release {
    QVersionNumber version;  // Normalized for comparing: 1.2.0 becomes 1.2.
    QString label;           // As published: 1.2.0.
    QUrl page;
    QString notes;           // Markdown, without the download table.
    QUrl installer;          // Windows setup program; empty unless the release lists its checksum.
    QByteArray installerSha; // SHA-256, lowercase hex.
};
inline const QUrl latestRelease{"https://api.github.com/repos/SimpleAVL/simpleAVshow/releases/latest"};
// Reads GitHub's "latest release" answer; nothing for drafts, prereleases and malformed answers.
std::optional<Release> parseRelease(const QByteArray& json);

// Asks GitHub for the latest stable release and, for copies set up by the Windows installer, downloads its
// setup program. It never interrupts: MainWindow decides when to show what was found.
class UpdateChecker : public QObject {
    Q_OBJECT
public:
    explicit UpdateChecker(QObject* parent, QUrl endpoint);
    ~UpdateChecker() override;
    // Checks shortly after startup and then once a day while automatic checks are on; busy() postpones a check.
    void startAutomatic(std::function<bool()> busy);
    static bool automatic();
    static void setAutomatic(bool on);
    void check();
    bool checking() const { return check_; }
    // The newest release, if it is newer than this app.
    const std::optional<Release>& available() const { return available_; }
    bool skipped() const;
    void skip();
    // True for a copy the Windows installer set up, when the release has a setup program for it.
    bool canInstall() const;
    void download();
    void cancelDownload();
    // Removes a setup program left by an earlier update.
    static void removeDownloads();
    bool installedCopy; // Set from the app's folder; tests override it.
signals:
    void checked(const QString& error); // Empty on success; available() then holds the result.
    void changed();
    void progress(qint64 received, qint64 total);
    void downloaded(const QString& path, const QString& error); // Exactly one is set.
private:
    void checkIfDue(const std::function<bool()>& busy);
    QUrl endpoint_;
    QNetworkAccessManager* network_;
    QPointer<QNetworkReply> check_, download_;
    std::optional<Release> available_;
    QTimer timer_;
    qint64 lastSuccess_ = 0;
};
}
