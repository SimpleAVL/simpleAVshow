#include "app/MainWindow.h"
#include "app/AgentChatPanel.h"
#include "app/Fields.h"
#include "app/Inspector.h"
#include "app/Settings.h"
#include "app/Theme.h"
#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QDesktopServices>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QProgressBar>
#include <QPushButton>
#include <QScreen>
#include <QSignalBlocker>
#include <QSplitter>
#include <QStatusBar>
#include <QTextBrowser>
#include <QTextEdit>
#include <QVBoxLayout>
#include <algorithm>
#include <utility>

namespace sav {
void MainWindow::projectSettings() {
    if (!c_.canEdit()) return;
    inspector_->commit(); // The dialog takes focus; commit typed text first so it does not count as a concurrent change.
    const quint64 initialRev = c_.projectRevision();
    QDialog dialog(this); dialog.setWindowTitle("Project settings"); auto* layout = new QVBoxLayout(&dialog); auto* form = new QFormLayout;
    auto* width = intSpin(320, 7680); width->setValue(c_.project.width); auto* height = intSpin(240, 4320); height->setValue(c_.project.height);
    auto* fps = realSpin(1, 120, 1); fps->setValue(c_.project.fps); auto* duration = realSpin(.001, maxSeconds, 10); duration->setValue(seconds(c_.project.show.duration));
    form->addRow("Width", width); form->addRow("Height", height); form->addRow("Frames / second", fps); form->addRow("Duration (s)", duration);
    form->addRow(new QLabel("Audio engine: 48 kHz. Picture is fitted to the selected display.")); layout->addLayout(form);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel); layout->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept); connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    if (dialog.exec() == QDialog::Accepted) {
        if (!unchangedSince(initialRev, "Project settings")) return;
        const int w = width->value(), h = height->value(); const double rate = fps->value(); const Frame length = frames(duration->value());
        const bool fitted = length < contentEnd(c_.project.show);
        if (c_.edit([=](Project& p) { p.width = w; p.height = h; p.fps = rate; p.show.duration = length; }) && fitted)
            c_.report("Duration kept at the end of the last clip or cue; trim or move them to shorten the show");
    }
}

void MainWindow::setAgentChatVisible(bool visible) {
    if (!agentChat_) return;
    {
        QSignalBlocker a(agentChatButton_), b(agentChatAction_);
        agentChatButton_->setChecked(visible);
        agentChatAction_->setChecked(visible);
    }
    agentChat_->setVisible(visible);
    if (visible) {
        const int total = std::max(width(), 1100);
        const int chatWidth = std::clamp(total / 4, 340, 440);
        workspaceSplit_->setSizes({total - chatWidth, chatWidth});
        agentChat_->focusPrompt();
    }
}

void MainWindow::agentSettings() {
    QDialog dialog(this); dialog.setWindowTitle("Agent collaboration · MCP"); dialog.resize(620, 380);
    auto* layout = new QVBoxLayout(&dialog);
    auto* hint = new QLabel("Connect an agent to this open show. Read-only mode lets the agent inspect the show, settings, and user manual. "
        "Allowing edits and controls permits show edits (single-step Undo), media import/relink, output and phone remote configuration, "
        "saving/opening/exporting files, and rehearsal playback. Show mode always stays operator-only.");
    hint->setWordWrap(true); layout->addWidget(hint);
    auto* enabled = new QCheckBox("Enable local MCP server"); enabled->setObjectName("agentServerEnabled"); layout->addWidget(enabled);
    auto* form = new QFormLayout; layout->addLayout(form);
    auto* port = intSpin(1024, 65535); port->setObjectName("agentServerPort"); port->setValue(mcp_.running() ? QUrl(mcp_.endpoint()).port() : 48123); form->addRow("Local port", port);
    auto* external = new QCheckBox("Allow connections from other computers on the network"); external->setObjectName("agentServerExternal");
    external->setToolTip("Listens on all network interfaces instead of only this computer. Clients still need the bearer token. Traffic is unencrypted HTTP; use only on trusted networks.");
    external->setChecked(mcp_.externalAccess()); form->addRow(external);
    auto* editing = new QCheckBox("Allow agent edits and controls (show, media, outputs, remote, files, rehearsal)"); editing->setObjectName("agentEditingEnabled"); form->addRow(editing);
    auto* endpoint = new QLineEdit; endpoint->setReadOnly(true); form->addRow("MCP URL", endpoint);
    auto* token = new QLineEdit; token->setReadOnly(true); token->setEchoMode(QLineEdit::Password); form->addRow("Bearer token", token);
    auto* copy = button("Copy connection configuration", layout);
    auto* copyToken = button("Copy bearer token", layout);
    auto* status = new QLabel; status->setWordWrap(true); layout->addWidget(status);
    auto refresh = [&] {
        QSignalBlocker a(enabled), b(editing);
        enabled->setChecked(mcp_.running()); editing->setChecked(mcp_.editingEnabled());
        port->setEnabled(!mcp_.running()); external->setEnabled(!mcp_.running()); editing->setEnabled(mcp_.running());
        if (mcp_.running()) external->setChecked(mcp_.externalAccess());
        copy->setEnabled(mcp_.running()); copyToken->setEnabled(mcp_.running());
        const auto lan = mcp_.networkEndpoints();
        endpoint->setText(lan.isEmpty() ? mcp_.endpoint() : lan.join("  ·  ")); token->setText(mcp_.token());
        status->setText(mcp_.running() ? (mcp_.externalAccess() ? QString("Reachable from the network (unencrypted HTTP, token required). ") : QString()) +  (mcp_.editingEnabled() ? "Agent edits and controls enabled. Project edits use Undo; Show mode locks all changes and transport." : "Read only. Enable edits and controls above to let the agent modify the show or settings.") : "Disabled. Connections and tokens last for this app session only.");
    };
    connect(&mcp_, &McpServer::stateChanged, &dialog, refresh);
    connect(enabled, &QCheckBox::toggled, &dialog, [&](bool on) {
        if (on) {
            inspector_->commit();
            if (!mcp_.start(static_cast<quint16>(port->value()), external->isChecked())) {
                refresh(); status->setText("Cannot start MCP server: " + mcp_.errorString());
            } else {
                mcp_.markExternallyShared();
            }
        } else { mcp_.stop(); c_.report("Agent collaboration disabled."); }
    });
    connect(editing, &QCheckBox::toggled, &dialog, [&](bool on) {
        inspector_->commit(); mcp_.setEditingEnabled(on);
        c_.report(on ? "Agent edits and controls enabled. Project edits can be undone from Edit; Show mode stays operator-only." : "Agent collaboration is read only.");
    });
    connect(copy, &QPushButton::clicked, &dialog, [&] {
        mcp_.markExternallyShared();
        QApplication::clipboard()->setText(QString::fromUtf8(QJsonDocument(mcp_.clientConfig()).toJson(QJsonDocument::Indented)));
        status->setText("Connection configuration copied. Paste it into your agent's MCP server settings.");
    });
    connect(copyToken, &QPushButton::clicked, &dialog, [&] {
        mcp_.markExternallyShared();
        QApplication::clipboard()->setText(mcp_.token());
        status->setText("Bearer token copied.");
    });
    auto* close = button("Close", layout); connect(close, &QPushButton::clicked, &dialog, &QDialog::accept);
    refresh(); dialog.exec();
}

void MainWindow::updateChecked(const QString& error) {
    if (!std::exchange(manualUpdateCheck_, false)) return; // An automatic check that fails (offline show computer) stays silent.
    if (isLive()) return; // The show may have started while GitHub was answering.
    const auto& release = updates_.available();
    const QString result = !error.isEmpty() ? error : release ? "SimpleAVShow " + release->label + " is available."
        : "SimpleAVShow " + QCoreApplication::applicationVersion() + " is up to date.";
    statusBar()->showMessage(result);
    if (QApplication::activeModalWidget()) return; // Another dialog was opened meanwhile; the status bar is enough.
    if (error.isEmpty() && release) { showUpdate(); return; }
    QMessageBox box(error.isEmpty() ? QMessageBox::Information : QMessageBox::Warning, "Check for updates", result, QMessageBox::Ok, this);
    closeWhenLive(box); box.exec();
}

void MainWindow::closeWhenLive(QDialog& dialog) {
    auto yield = [this, &dialog] { if (isLive()) dialog.reject(); };
    connect(&c_, &Controller::changed, &dialog, yield); connect(&c_, &Controller::tick, &dialog, yield);
}

void MainWindow::showUpdate() {
    if (!updates_.available() || isLive()) return;
    const Release release = *updates_.available(); const bool install = updates_.canInstall();
    QDialog dialog(this); dialog.setObjectName("updateDialog"); dialog.setWindowTitle("Update SimpleAVShow"); dialog.resize(620, 480);
    auto* layout = new QVBoxLayout(&dialog);
    auto* heading = new QLabel(QString("<b>SimpleAVShow %1 is available.</b> You have %2.").arg(release.label, QCoreApplication::applicationVersion().toHtmlEscaped()));
    layout->addWidget(heading);
    auto* notes = new QTextBrowser; notes->setOpenExternalLinks(true); notes->setMarkdown(release.notes); notes->setAccessibleName("What is new"); layout->addWidget(notes, 1);
    const QString advice = QString(install ? "SimpleAVShow closes, updates itself and opens again. Your shows and settings stay as they are."
        : "The download page has the new version for this computer. Your shows and settings stay as they are.") + " Rehearse with the new version before a performance.";
    auto* status = new QLabel(advice); status->setObjectName("updateStatus"); status->setWordWrap(true); layout->addWidget(status);
    auto* progress = new QProgressBar; progress->setTextVisible(false); progress->setFixedHeight(6); progress->hide(); layout->addWidget(progress);
    auto* row = new QHBoxLayout; layout->addLayout(row);
    auto* skip = button("Skip this version", row, "skipUpdateButton"); row->addStretch();
    auto* later = button("Later", row);
    auto* go = button(install ? "Install and restart" : "Open download page", row, "installUpdateButton"); theme::setRole(go, "primary"); go->setDefault(true);
    connect(later, &QPushButton::clicked, &dialog, &QDialog::reject);
    connect(skip, &QPushButton::clicked, &dialog, [&] { updates_.skip(); dialog.reject(); });
    QString installer;
    connect(go, &QPushButton::clicked, &dialog, [&] {
        if (!install) { QDesktopServices::openUrl(release.page); dialog.accept(); return; }
        go->setEnabled(false); skip->setEnabled(false); later->setText("Cancel"); progress->setRange(0, 0); progress->show(); status->setText("Downloading the update…");
        updates_.download();
    });
    connect(&updates_, &UpdateChecker::progress, &dialog, [&](qint64 received, qint64 total) {
        if (total > 0) { progress->setRange(0, 1000); progress->setValue(static_cast<int>(received * 1000 / total)); }
    });
    connect(&updates_, &UpdateChecker::downloaded, &dialog, [&](const QString& path, const QString& error) {
        if (error.isEmpty()) { installer = path; dialog.accept(); return; }
        go->setEnabled(true); skip->setEnabled(true); later->setText("Later"); progress->hide(); status->setText(error);
    });
    closeWhenLive(dialog);
    dialog.exec();
    updates_.cancelDownload();
    if (installer.isEmpty()) return;
    // Closing asks about unsaved changes and a running show as usual; main starts the installer once the app is shut down.
    if (!close()) { c_.report("The update was not installed. Choose it again when you are ready."); return; }
    pendingInstaller_ = installer; QCoreApplication::exit();
}

void MainWindow::remoteSettings() {
    QDialog dialog(this); dialog.setObjectName("remoteControlDialog"); dialog.setWindowTitle("Phone remote"); dialog.resize(580, 380);
    auto* layout = new QVBoxLayout(&dialog);
    auto* hint = new QLabel("Run playback from a phone or tablet on the same network: Play, Pause, Continue holds and Stop All, with the clock and next cue. "
        "Anyone who has the link can control playback, so use a trusted network.");
    hint->setWordWrap(true); layout->addWidget(hint);
    auto* enabled = new QCheckBox("Enable phone remote"); enabled->setObjectName("remoteEnabled"); layout->addWidget(enabled);
    auto* form = new QFormLayout; layout->addLayout(form);
    auto* port = intSpin(1024, 65535); port->setObjectName("remotePort"); form->addRow("Network port", port);
    port->setValue(remote_.running() ? remote_.port() : settings::remotePort());
    auto* links = new QTextEdit; links->setObjectName("remoteLinks"); links->setReadOnly(true); links->setMaximumHeight(96);
    links->setStyleSheet("font-family: 'Menlo', 'Consolas'; font-size: 14px;"); form->addRow("Open on the phone", links);
    auto* actions = new QHBoxLayout; layout->addLayout(actions);
    auto* copy = button("Copy link", actions, "copyRemoteLink");
    auto* change = button("Change link…", actions, "changeRemoteLink");
    change->setToolTip("Phones using the current link stop working until they open the new one");
    actions->addStretch();
    auto* status = new QLabel; status->setObjectName("remoteStatus"); status->setWordWrap(true); layout->addWidget(status);
    auto* note = theme::note("The link stays the same between sessions, so the page can be bookmarked or added to the home screen. "
        "Keep the phone awake and charged; the page shows when its connection drops. Stop All needs two taps on the phone."); layout->addWidget(note);
    layout->addStretch();
    const auto updateStatus = [&] {
        const int devices = remote_.clients();
        status->setText(!remote_.running() ? "Disabled." : remote_.links().isEmpty() ? "No network connection found. Connect this computer to the phone's network." :
            devices ? counted(devices, "device") + " connected." : "Waiting for a phone to open the link.");
    };
    bool lastRunning = remote_.running();
    int lastSavedPort = remote_.running() ? remote_.port() : settings::remotePort();
    const auto refresh = [&] {
        QSignalBlocker block(enabled), blockPort(port);
        const bool nowRunning = remote_.running();
        enabled->setChecked(nowRunning); port->setEnabled(!nowRunning);
        if (nowRunning) {
            port->setValue(remote_.port());
            lastSavedPort = remote_.port();
        } else {
            const int persistedPort = settings::remotePort();
            if (lastRunning || persistedPort != lastSavedPort) {
                port->setValue(persistedPort);
                lastSavedPort = persistedPort;
            }
        }
        lastRunning = nowRunning;
        const auto addresses = remote_.links();
        links->setPlainText(addresses.join("\n")); links->setEnabled(nowRunning);
        copy->setEnabled(!addresses.isEmpty()); change->setEnabled(true);
        updateStatus();
    };
    connect(&remote_, &RemoteServer::stateChanged, &dialog, refresh);
    connect(&c_, &Controller::tick, &dialog, updateStatus);
    connect(enabled, &QCheckBox::toggled, &dialog, [&](bool on) {
        if (!on) { remote_.stop(); c_.report("Phone remote disabled."); return; }
        if (!remote_.start(static_cast<quint16>(port->value()))) { refresh(); status->setText("Cannot start the phone remote: " + remote_.errorString()); }
    });
    connect(copy, &QPushButton::clicked, &dialog, [&] {
        if (const auto addresses = remote_.links(); !addresses.isEmpty()) { QApplication::clipboard()->setText(addresses.front()); status->setText("Link copied."); }
    });
    connect(change, &QPushButton::clicked, &dialog, [&] {
        if (QMessageBox::question(&dialog, "Change remote link?", "Phones using the current link stop working until they open the new one.",
                QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel) == QMessageBox::Yes) remote_.changeKey();
    });
    auto* close = button("Close", layout); connect(close, &QPushButton::clicked, &dialog, &QDialog::accept);
    refresh(); dialog.exec();
}
}
