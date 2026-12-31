#include "app/SimpleAUHostSettings.h"
#include "app/Controller.h"
#include "app/Theme.h"
#include <QCheckBox>
#include <QEvent>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QPushButton>
#include <QTimer>
#include <utility>

namespace sav {
SimpleAUHostSettings::SimpleAUHostSettings(Controller& controller, QWidget* parent)
    : QGroupBox("SimpleAUHost · Tune presets", parent), controller_(controller) {
    setObjectName("simpleAUHostSettings");
    auto* form = new QFormLayout(this);
    form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    auto* instructions = new QLabel("For LAN, enable access in SimpleAUHost → Setup → Companion. Enter the Mac’s selected IP address and access token. Use a trusted network because HTTP sends the token in clear text.");
    instructions->setWordWrap(true);
    instructions->setProperty("tone", "muted");
    form->addRow(instructions);
    const auto& active = controller_.simpleAUHost();
    tokenOrigin_ = active.url;
    url_ = new QLineEdit(active.url);
    setFocusProxy(url_);
    url_->setPlaceholderText("http://192.168.1.20:52719");
    url_->setObjectName("simpleAUHostUrl");
    url_->setToolTip("Use the Mac’s IP address or base URL. HTTP defaults to port 52719. Applies to every SimpleAUHost preset on this computer.");
    auto* local = new QPushButton("Use local");
    local->setObjectName("simpleAUHostLocal");
    local->setToolTip("Reset the address to this computer and clear the token. Click Apply connection to save.");
    auto* row = new QHBoxLayout;
    row->addWidget(url_, 1); row->addWidget(local);
    form->addRow("Host URL", row);
    token_ = new QLineEdit;
    token_->setEchoMode(QLineEdit::Password);
    token_->setObjectName("simpleAUHostToken");
    token_->setMaxLength(1025);
    token_->setText(QString::fromLatin1(active.token));
    form->addRow("Access token", token_);
    const auto store = tune::credentialStoreName();
    remember_ = new QCheckBox(store.isEmpty() ? "Session only · no system credential store available" : "Remember token in " + store);
    remember_->setObjectName("rememberSimpleAUHostToken");
    remember_->setToolTip("The URL stays on this computer. The token stays out of project files and packages.");
    remember_->setChecked(active.remember && !store.isEmpty());
    form->addRow("", remember_);
    auto* buttons = new QHBoxLayout;
    test_ = new QPushButton("Test connection");
    test_->setObjectName("testSimpleAUHost");
    test_->setToolTip("Check the entered address and token without changing the host or saving these settings.");
    apply_ = new QPushButton("Apply connection");
    apply_->setObjectName("applySimpleAUHost");
    for (auto* b : {local, test_, apply_}) {
        b->setAutoDefault(false);
        b->setCursor(Qt::PointingHandCursor);
    }
    buttons->addWidget(test_); buttons->addWidget(apply_); buttons->addStretch();
    form->addRow("", buttons);
    feedback_ = new QLabel;
    feedback_->setObjectName("simpleAUHostFeedback");
    feedback_->setTextFormat(Qt::PlainText);
    feedback_->setWordWrap(true);
    form->addRow(feedback_);
    network_ = new QNetworkAccessManager(this);
    connect(local, &QPushButton::clicked, this, [this] {
        url_->setText(tune::localUrl);
        token_->clear();
        remember_->setChecked(false);
    });
    connect(url_, &QLineEdit::textChanged, this, [this] {
        const auto origin = tune::normalizedUrl(url_->text());
        if (origin != tokenOrigin_) {
            tokenOrigin_ = origin;
            token_->clear();
            remember_->setChecked(false);
        }
        updateFields();
    });
    connect(token_, &QLineEdit::textChanged, this, &SimpleAUHostSettings::updateFields);
    connect(remember_, &QCheckBox::toggled, this, &SimpleAUHostSettings::updateFields);
    connect(test_, &QPushButton::clicked, this, &SimpleAUHostSettings::check);
    connect(apply_, &QPushButton::clicked, this, [this] {
        // A late health response must not overwrite an Apply error.
        cancelCheck();
        const auto next = input();
        if (!controller_.configureSimpleAUHost(next)) {
            updateFields();
            feedback(controller_.status, theme::danger);
            return;
        }
        url_->setText(next.url);
        updateFields();
    });
    updateFields();
}
SimpleAUHostSettings::~SimpleAUHostSettings() { cancelCheck(); }
tune::Connection SimpleAUHostSettings::input() const {
    const auto token = token_->text().trimmed().toLatin1();
    return {tune::normalizedUrl(url_->text()), token, !token.isEmpty() && remember_->isChecked()};
}
void SimpleAUHostSettings::feedback(const QString& text, const QColor& color) {
    feedback_->setStyleSheet("color: " + theme::css(color));
    feedback_->setText(text);
}
void SimpleAUHostSettings::updateFields() {
    cancelCheck();
    const auto draft = input();
    token_->setPlaceholderText(tune::needsToken(draft.url) ? "Paste the token from Setup → Companion" : "Optional on this computer");
    remember_->setEnabled(!tune::credentialStoreName().isEmpty() && !draft.token.isEmpty());
    const auto error = draft.error();
    const bool changed = draft != controller_.simpleAUHost();
    test_->setEnabled(error.isEmpty());
    apply_->setEnabled(error.isEmpty() && changed);
    if (!error.isEmpty()) feedback(error, theme::danger);
    else if (changed) feedback("Apply to use these settings for all SimpleAUHost presets on this computer.", theme::warning);
    else if (!draft.token.isEmpty() && !draft.remember) feedback("Connection applied. The token lasts until you quit SimpleAVShow.", theme::secondary);
    else feedback("All SimpleAUHost presets on this computer use this connection.", theme::secondary);
}
void SimpleAUHostSettings::changeEvent(QEvent* event) {
    QGroupBox::changeEvent(event);
    if (event->type() == QEvent::EnabledChange && !isEnabled() && checking_) updateFields();
}
void SimpleAUHostSettings::cancelCheck() {
    if (auto* reply = std::exchange(checking_, nullptr)) reply->abort();
}
void SimpleAUHostSettings::check() {
    const auto draft = input();
    if (!controller_.canEdit() || !draft.error().isEmpty() || checking_) return;
    feedback("Checking SimpleAUHost…", theme::secondary);
    test_->setEnabled(false);
    auto* reply = network_->get(tune::requestFor(draft, "/api/v1/health"));
    checking_ = reply;
    reply->setReadBufferSize(16384);
    connect(reply, &QNetworkReply::finished, reply, &QObject::deleteLater);
    connect(reply, &QNetworkReply::finished, this, [this, reply] {
        if (checking_ != reply) return;
        checking_ = nullptr;
        test_->setEnabled(true);
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        if (status && status != 200) {
            feedback(tune::httpError(status), theme::danger);
        } else if (reply->error() != QNetworkReply::NoError) {
            feedback("Cannot reach SimpleAUHost. Check the URL and the networks selected in Setup → Companion.", theme::danger);
        } else {
            const auto response = QJsonDocument::fromJson(reply->readAll()).object();
            if (!response["ok"].toBool() || response["apiVersion"].toInt() < 1)
                feedback("The server did not return a SimpleAUHost health response.", theme::danger);
            else feedback(apply_->isEnabled() ? "Connected to SimpleAUHost. Click Apply connection to use these settings."
                                             : "Connected to SimpleAUHost.", theme::success);
        }
    });
    QTimer::singleShot(3000, reply, [this, reply] {
        if (checking_ != reply) return;
        cancelCheck();
        test_->setEnabled(true);
        feedback("Connection timed out. Check the Mac’s address and network access.", theme::danger);
    });
}
}
