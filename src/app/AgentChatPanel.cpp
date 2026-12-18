#include "app/AgentChatPanel.h"
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFileInfo>
#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRegularExpression>
#include <QScrollArea>
#include <QScrollBar>
#include <QSettings>
#include <QSignalBlocker>
#include <QTextBrowser>
#include <QToolButton>
#include <QVBoxLayout>

namespace sav {
namespace {

class PromptInput : public QPlainTextEdit {
    Q_OBJECT
public:
    explicit PromptInput(QWidget* parent = nullptr) : QPlainTextEdit(parent) {}
signals:
    void submitted();
protected:
    void keyPressEvent(QKeyEvent* event) override {
        if ((event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter) &&
            !(event->modifiers() & (Qt::ShiftModifier | Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier))) {
            event->accept();
            emit submitted();
            return;
        }
        QPlainTextEdit::keyPressEvent(event);
    }
};

class PermissionScrollArea : public QScrollArea {
public:
    explicit PermissionScrollArea(QWidget* parent = nullptr) : QScrollArea(parent) {}
    QSize sizeHint() const override {
        const QSize base = QScrollArea::sizeHint();
        if (!widget()) return base;
        const int contentHeight = widget()->sizeHint().height() + 2 * frameWidth();
        return {base.width(), std::min(maximumHeight(), std::max(0, contentHeight))};
    }
};

QString formatInlineMarkdown(QString text) {
    text = text.toHtmlEscaped();
    // Inline code spans first so bold markers inside code stay untouched.
    static const QRegularExpression codeRe("`([^`]+)`");
    QString out;
    qsizetype last = 0;
    auto it = codeRe.globalMatch(text);
    while (it.hasNext()) {
        const auto m = it.next();
        QString before = text.mid(last, m.capturedStart() - last);
        static const QRegularExpression boldRe("\\*\\*(.+?)\\*\\*");
        before.replace(boldRe, "<b>\\1</b>");
        out += before;
        out += "<code style='background:#101822;color:#b8d4ff;padding:1px 4px;border-radius:3px;font-family:Menlo,Consolas,monospace;'>"
             + m.captured(1) + "</code>";
        last = m.capturedEnd();
    }
    QString tail = text.mid(last);
    static const QRegularExpression boldRe("\\*\\*(.+?)\\*\\*");
    tail.replace(boldRe, "<b>\\1</b>");
    out += tail;
    return out;
}

QString markdownToHtml(const QString& markdown) {
    const QStringList lines = markdown.split('\n');
    QString html;
    bool inCode = false;
    QString codeBuffer;
    bool inList = false;

    auto closeList = [&] {
        if (inList) { html += "</ul>"; inList = false; }
    };

    for (int i = 0; i < lines.size(); ++i) {
        const QString& line = lines[i];
        if (line.trimmed().startsWith("```")) {
            closeList();
            if (!inCode) {
                inCode = true;
                codeBuffer.clear();
            } else {
                html += "<pre style='background:#0f1620;border:1px solid #28374c;border-radius:4px;padding:8px;"
                        "font-family:Menlo,Consolas,monospace;font-size:11px;color:#cfe0f7;white-space:pre-wrap;margin:6px 0;'>"
                      + codeBuffer.toHtmlEscaped() + "</pre>";
                inCode = false;
            }
            continue;
        }
        if (inCode) {
            if (!codeBuffer.isEmpty()) codeBuffer += '\n';
            codeBuffer += line;
            continue;
        }
        const QString trimmed = line.trimmed();
        if (trimmed.isEmpty()) {
            closeList();
            html += "<div style='height:5px;'></div>";
            continue;
        }
        if (trimmed.startsWith("- ") || trimmed.startsWith("* ")) {
            if (!inList) { html += "<ul style='margin:4px 0 4px 16px;padding:0;'>"; inList = true; }
            html += "<li style='margin:2px 0;'>" + formatInlineMarkdown(trimmed.mid(2)) + "</li>";
            continue;
        }
        closeList();
        if (trimmed.startsWith("### ")) {
            html += "<div style='font-weight:600;color:#c7daf5;margin:6px 0 2px 0;'>" + formatInlineMarkdown(trimmed.mid(4)) + "</div>";
        } else if (trimmed.startsWith("## ")) {
            html += "<div style='font-weight:600;color:#d6e6fb;font-size:13px;margin:8px 0 3px 0;'>" + formatInlineMarkdown(trimmed.mid(3)) + "</div>";
        } else {
            html += "<div>" + formatInlineMarkdown(line) + "</div>";
        }
    }
    closeList();
    if (inCode) {
        html += "<pre style='background:#0f1620;border:1px solid #28374c;border-radius:4px;padding:8px;"
                "font-family:Menlo,Consolas,monospace;font-size:11px;color:#cfe0f7;white-space:pre-wrap;margin:6px 0;'>"
              + codeBuffer.toHtmlEscaped() + "</pre>";
    }
    return html;
}

QPushButton* compactButton(const QString& text, QLayout* layout = nullptr) {
    auto* btn = new QPushButton(text);
    btn->setCursor(Qt::PointingHandCursor);
    btn->setFocusPolicy(Qt::StrongFocus);
    btn->setStyleSheet("padding: 5px 9px;");
    if (layout) layout->addWidget(btn);
    return btn;
}

}

AgentChatPanel::AgentChatPanel(Controller& controller, McpServer& mcp, QWidget* parent)
    : QWidget(parent), c_(controller), mcp_(mcp), acp_(this) {
    setObjectName("agentChatPanel");
    setFocusPolicy(Qt::ClickFocus);
    setMinimumWidth(320);
    setStyleSheet("QWidget#agentChatPanel { background: #161f2c; border-left: 1px solid #2a3647; }");

    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(12, 10, 12, 10);
    root->setSpacing(8);

    // Header row: title + status + close
    auto* header = new QHBoxLayout;
    header->setSpacing(6);
    auto* title = new QLabel("AGENT CHAT");
    title->setObjectName("section");
    header->addWidget(title);
    statusLabel_ = new QLabel("Disconnected");
    statusLabel_->setObjectName("agentStatusLabel");
    statusLabel_->setTextFormat(Qt::PlainText);
    statusLabel_->setStyleSheet("color: #8499b5; font-size: 11px;");
    header->addWidget(statusLabel_, 1);
    auto* closeBtn = new QToolButton;
    closeBtn->setText("✕");
    closeBtn->setToolTip("Hide Agent chat panel");
    closeBtn->setFocusPolicy(Qt::TabFocus);
    closeBtn->setStyleSheet("padding: 2px 6px;");
    connect(closeBtn, &QToolButton::clicked, this, &AgentChatPanel::closeRequested);
    header->addWidget(closeBtn);
    root->addLayout(header);

    // Agent selector + connection controls
    auto* agentRow = new QHBoxLayout;
    agentRow->setSpacing(6);
    presetCombo_ = new QComboBox;
    presetCombo_->setObjectName("agentPresetCombo");
    presetCombo_->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    presetCombo_->setMinimumContentsLength(12);
    agentRow->addWidget(presetCombo_, 1);
    connectButton_ = compactButton("Connect", agentRow);
    connectButton_->setObjectName("agentConnectButton");
    newSessionButton_ = compactButton("New", agentRow);
    newSessionButton_->setObjectName("agentNewSessionButton");
    newSessionButton_->setToolTip("Start a fresh conversation session");
    root->addLayout(agentRow);

    sessionSettings_ = new QWidget;
    auto* settingsRow = new QGridLayout(sessionSettings_);
    settingsRow->setContentsMargins(0, 0, 0, 0);
    settingsRow->setHorizontalSpacing(6);
    settingsRow->setVerticalSpacing(4);
    settingsRow->setColumnStretch(1, 1);
    settingsRow->setColumnStretch(3, 1);
    int settingIndex = 0; // Two per row: caption and picker each.
    const auto settingCombo = [&](const QString& label, const char* objectName, const QString& tip) {
        auto* caption = new QLabel(label);
        caption->setStyleSheet("color: #8499b5; font-size: 11px;");
        auto* combo = new QComboBox;
        combo->setObjectName(objectName);
        combo->setToolTip(tip);
        combo->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
        combo->setMinimumContentsLength(8);
        const int row = settingIndex / 2, column = (settingIndex % 2) * 2;
        ++settingIndex;
        settingsRow->addWidget(caption, row, column);
        settingsRow->addWidget(combo, row, column + 1);
        return combo;
    };
    modelCombo_ = settingCombo("Model", "agentModelCombo", "The model the agent uses. Remembered for this agent.");
    thinkingCombo_ = settingCombo("Thinking", "agentThinkingCombo", "How much the agent reasons before answering. Remembered for this agent.");
    modeCombo_ = settingCombo("Mode", "agentModeCombo",
        "The agent's own approval mode, e.g. asking before actions, an automatic review, or full access. Full access lets the agent "
        "run commands and change files on this computer without asking. SimpleAVShow still enforces Allow edits & controls and the "
        "Show-mode lock for the show itself. Remembered for this agent.");
    connect(modelCombo_, &QComboBox::activated, this, [this] { chooseSessionSetting("model", modelCombo_); });
    connect(thinkingCombo_, &QComboBox::activated, this, [this] { chooseSessionSetting("thought_level", thinkingCombo_); });
    connect(modeCombo_, &QComboBox::activated, this, [this] { chooseSessionSetting("mode", modeCombo_); });
    sessionSettings_->setVisible(false);
    root->addWidget(sessionSettings_);
    connect(&acp_, &AcpClient::configOptionsChanged, this, [this] {
        refreshSessionSettings();
        if (!acp_.configChangePending()) applyNextSavedSetting();
    });

    customCommand_ = new QLineEdit;
    customCommand_->setObjectName("agentCustomCommand");
    customCommand_->setPlaceholderText("ACP command, e.g. opencode acp");
    customCommand_->setText(QSettings().value("agent/customCommand").toString());
    connect(customCommand_, &QLineEdit::editingFinished, this, [this] {
        QSettings().setValue("agent/customCommand", customCommand_->text().trimmed());
    });
    root->addWidget(customCommand_);

    presetHint_ = new QLabel;
    presetHint_->setTextFormat(Qt::PlainText);
    presetHint_->setWordWrap(true);
    presetHint_->setStyleSheet("color: #8499b5; font-size: 11px;");
    root->addWidget(presetHint_);

    // Guardrails row: Allow edits + Undo + MCP Settings + Logs
    auto* guardRow = new QHBoxLayout;
    guardRow->setSpacing(6);
    allowEditing_ = new QCheckBox("Allow edits & controls");
    allowEditing_->setObjectName("agentChatAllowEditing");
    allowEditing_->setFocusPolicy(Qt::StrongFocus);
    allowEditing_->setToolTip("Allow the agent to edit this show, import/relink media, configure outputs/remote, save/export, and run rehearsal playback. Locked in Show mode.");
    guardRow->addWidget(allowEditing_);
    guardRow->addStretch();
    undoButton_ = compactButton("Undo edit", guardRow);
    undoButton_->setObjectName("agentChatUndoButton");
    undoButton_->setToolTip("Undo the last edit on the show");
    undoButton_->hide();
    auto* mcpBtn = new QToolButton;
    mcpBtn->setText("MCP…");
    mcpBtn->setToolTip("Open external MCP server settings");
    mcpBtn->setFocusPolicy(Qt::StrongFocus);
    mcpBtn->setStyleSheet("padding: 4px 7px;");
    connect(mcpBtn, &QToolButton::clicked, this, &AgentChatPanel::mcpSettingsRequested);
    guardRow->addWidget(mcpBtn);
    logsToggle_ = new QToolButton;
    logsToggle_->setObjectName("agentLogsToggle");
    logsToggle_->setText("Logs");
    logsToggle_->setCheckable(true);
    logsToggle_->setToolTip("Show raw ACP agent diagnostics (stderr)");
    logsToggle_->setFocusPolicy(Qt::StrongFocus);
    logsToggle_->setStyleSheet("padding: 4px 7px;");
    guardRow->addWidget(logsToggle_);
    root->addLayout(guardRow);

    logsView_ = new QPlainTextEdit;
    logsView_->setReadOnly(true);
    logsView_->setMaximumHeight(110);
    logsView_->setStyleSheet("background: #0f1620; color: #9ab0cc; font-family: Menlo, Consolas, monospace; font-size: 11px; border: 1px solid #28374c;");
    logsView_->hide();
    connect(logsToggle_, &QToolButton::toggled, logsView_, &QWidget::setVisible);
    root->addWidget(logsView_);

    // Transcript
    transcript_ = new QTextBrowser;
    transcript_->setObjectName("agentChatTranscript");
    transcript_->setOpenExternalLinks(false);
    transcript_->setStyleSheet("QTextBrowser { background: #121a25; border: 1px solid #263448; border-radius: 5px; padding: 6px; color: #dee7f3; }");
    root->addWidget(transcript_, 1);
    if (auto* bar = transcript_->verticalScrollBar()) {
        connect(bar, &QScrollBar::valueChanged, this, [this, bar](int value) {
            if (!settingScroll_) followBottom_ = value >= bar->maximum() - 24;
        });
        // Qt lays long documents out after setHtml returns, so the height keeps growing: stay pinned meanwhile.
        connect(bar, &QScrollBar::rangeChanged, this, [this, bar](int, int maximum) {
            if (!followBottom_) return;
            settingScroll_ = true; bar->setValue(maximum); settingScroll_ = false;
        });
    }

    // Quick-start prompt chips
    quickPromptsBox_ = new QWidget;
    auto* chips = new QHBoxLayout(quickPromptsBox_);
    chips->setContentsMargins(0, 0, 0, 0);
    chips->setSpacing(6);
    for (const auto& [label, prompt] : std::initializer_list<std::pair<const char*, const char*>>{
            {"Check readiness", "Run get_preflight and get_show, then summarize any issues or disconnected tracks before rehearsal."},
            {"Cue sheet", "Read the current show with get_show and summarize all cues, holds, and timing as a concise cue sheet."},
            {"Inspect frame", "Call render_preview at the current playhead and describe the visual composition and any layout issues."}}) {
        auto* chip = compactButton(label, chips);
        chip->setStyleSheet("padding: 4px 8px; font-size: 11px; background: #1e2a3b; border-color: #2f4058;");
        connect(chip, &QPushButton::clicked, this, [this, text = QString::fromUtf8(prompt)] {
            if (acp_.state() == AcpState::Ready) sendPromptText(text);
            else { promptInput_->setPlainText(text); promptInput_->setFocus(); }
        });
    }
    chips->addStretch();
    root->addWidget(quickPromptsBox_);

    // Pending permission request area (bounded scrollable viewport so concurrent cards never push controls offscreen)
    permissionScroll_ = new PermissionScrollArea;
    permissionScroll_->setObjectName("agentPermissionScroll");
    permissionScroll_->setWidgetResizable(true);
    permissionScroll_->setFrameShape(QFrame::NoFrame);
    permissionScroll_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    permissionScroll_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Maximum);
    permissionScroll_->setMinimumHeight(0);
    permissionScroll_->setMaximumHeight(220);
    permissionScroll_->setStyleSheet("QScrollArea { background: transparent; border: none; }");
    permissionBox_ = new QWidget;
    permissionBox_->setObjectName("agentPermissionBox");
    permissionLayout_ = new QVBoxLayout(permissionBox_);
    permissionLayout_->setContentsMargins(0, 0, 0, 0);
    permissionLayout_->setSpacing(6);
    permissionScroll_->setWidget(permissionBox_);
    permissionBox_->hide();
    permissionScroll_->hide();
    root->addWidget(permissionScroll_);

    // Composer
    auto* composer = new QHBoxLayout;
    composer->setSpacing(6);
    auto* input = new PromptInput;
    input->setObjectName("agentPromptInput");
    input->setPlaceholderText("Ask the agent about this show… (Enter to send, Shift+Enter for newline)");
    input->setFixedHeight(64);
    input->setStyleSheet("QPlainTextEdit { background: #141d28; border: 1px solid #35445b; border-radius: 4px; padding: 6px; color: #dee7f3; }");
    promptInput_ = input;
    composer->addWidget(promptInput_, 1);
    sendButton_ = compactButton("Send", composer);
    sendButton_->setObjectName("agentSendButton");
    sendButton_->setMinimumWidth(68);
    sendButton_->setFixedHeight(64);
    composer->addWidget(sendButton_);
    root->addLayout(composer);

    // Coalesce high-frequency streaming chunks into smooth UI updates.
    logsView_->setMaximumBlockCount(1000);
    renderTimer_.setSingleShot(true);
    renderTimer_.setInterval(60);
    connect(&renderTimer_, &QTimer::timeout, this, &AgentChatPanel::renderTranscript);
    logsTimer_.setSingleShot(true);
    logsTimer_.setInterval(100);
    connect(&logsTimer_, &QTimer::timeout, this, &AgentChatPanel::flushLogs);

    populatePresets();

    connect(presetCombo_, &QComboBox::currentIndexChanged, this, [this] {
        if (const int idx = presetCombo_->currentIndex(); idx >= 0 && idx < static_cast<int>(presets_.size()))
            QSettings().setValue("agent/preset", presets_[idx].id);
        updatePresetUi();
    });
    connect(connectButton_, &QPushButton::clicked, this, &AgentChatPanel::toggleConnection);
    connect(newSessionButton_, &QPushButton::clicked, this, &AgentChatPanel::startNewSession);
    connect(input, &PromptInput::submitted, this, &AgentChatPanel::sendCurrentPrompt);
    connect(sendButton_, &QPushButton::clicked, this, [this] {
        if (acp_.state() == AcpState::Prompting) {
            clearPermissionCards();
            acp_.cancelPrompt();
        } else {
            sendCurrentPrompt();
        }
    });
    connect(undoButton_, &QPushButton::clicked, this, [this] {
        if (!c_.canEdit() || agentUndoCount_ <= 0 || c_.undoCount() == 0) return;
        const quint64 before = c_.projectRevision();
        undoingAgent_ = true;
        c_.undo();
        undoingAgent_ = false;
        if (c_.projectRevision() != before)
            appendEntry({ChatEntry::Kind::System, {}, {}, {}, "Reverted last agent edit (Undo).", {}, {}});
        updateControls();
    });
    connect(allowEditing_, &QCheckBox::toggled, this, [this](bool on) {
        if (!mcp_.running()) return;
        emit aboutToEdit();
        mcp_.setEditingEnabled(on);
        c_.report(on ? "Agent edits and controls enabled. Show edits can be undone from Edit; Show mode remains operator-only."
                     : "Agent collaboration is read only.");
        updateControls();
    });

    // ACP client signals
    connect(&acp_, &AcpClient::stateChanged, this, [this](AcpState st) {
        // Restoring remembered settings pauses while a turn runs (changes are applied between turns); finish it after.
        if (st == AcpState::Ready && !savedSettingsToApply_.isEmpty() && !acp_.configChangePending()) applyNextSavedSetting();
        if (st == AcpState::Disconnected || st == AcpState::Error) {
            clearPermissionCards();
            if (!connecting_ && !chatMcpToken_.isEmpty()) {
                mcp_.revokeChatToken(chatMcpToken_);
                chatMcpToken_.clear();
            }
        }
        // If an unexpected exit or protocol error ends a chat-owned session, revoke its auto-started MCP server
        // unless the operator also shared or connected external MCP clients to it.
        if (!connecting_ && (st == AcpState::Disconnected || st == AcpState::Error) && autoStartedMcp_ && mcp_.running()) {
            autoStartedMcp_ = false;
            if (!mcp_.externallyShared()) mcp_.stop();
        }
        updateControls();
    });
    connect(&acp_, &AcpClient::connected, this, [this](const QString& name, const QString&) {
        ++sessionGeneration_;
        sentContextPreamble_ = false;
        // Restore this agent's remembered model first: it can change which thinking levels exist.
        savedSettingsToApply_ = {"model", "thought_level", "mode"};
        applyNextSavedSetting();
        const QString transport = acp_.usedHttpMcp() ? "HTTP MCP" : "stdio MCP bridge";
        appendEntry({ChatEntry::Kind::System, {}, {}, {},
            QString("Connected to %1 (%2 · %3).").arg(name, transport, mcp_.editingEnabled() ? "editing enabled" : "read only"), {}, {}});
        updateControls();
        // Never steal keyboard focus from the timeline/show controls if the operator clicked away while connecting.
        if (!c_.showMode && isVisible() && QApplication::focusWidget() && isAncestorOf(QApplication::focusWidget()))
            focusPrompt();
    });
    connect(&acp_, &AcpClient::messageChunk, this, [this](const QString& chunk) {
        if (entries_.empty() || entries_.back().kind != ChatEntry::Kind::Assistant)
            appendEntry({ChatEntry::Kind::Assistant, {}, acp_.agentName().isEmpty() ? QString("Agent") : acp_.agentName(), {}, {}, {}, {}});
        // Never truncate a reply: the operator must be able to read the agent's full answer.
        entries_.back().text += chunk;
        trimHistory();
        scheduleRender();
    });
    connect(&acp_, &AcpClient::thoughtChunk, this, [this](const QString& chunk) {
        if (entries_.empty() || entries_.back().kind != ChatEntry::Kind::Assistant)
            appendEntry({ChatEntry::Kind::Assistant, {}, acp_.agentName().isEmpty() ? QString("Agent") : acp_.agentName(), {}, {}, {}, {}});
        entries_.back().thought += chunk;
        trimHistory();
        scheduleRender();
    });
    connect(&acp_, &AcpClient::toolCallUpdated, this, [this](const AcpToolCallUpdate& update) {
        auto clampField = [](const QString& s, qsizetype limit) {
            return s.size() > limit ? (s.left(limit) + "…") : s;
        };
        // Never truncate toolCallId before matching: long IDs with a shared prefix must not collide.
        const QString toolId = update.toolCallId.size() <= 512
            ? update.toolCallId
            : QString("sha256:") + QString::fromLatin1(QCryptographicHash::hash(update.toolCallId.toUtf8(), QCryptographicHash::Sha256).toHex());
        const QString title = clampField(update.title, 256);
        const QString meta = clampField(update.kind, 64);
        const QString status = clampField(update.status, 32);
        const QString detail = clampField(update.detail, 4096);
        for (auto it = entries_.rbegin(); it != entries_.rend(); ++it) {
            if (it->kind == ChatEntry::Kind::ToolCall && it->sessionGeneration == sessionGeneration_ &&
                !toolId.isEmpty() && it->id == toolId) {
                if (!title.isEmpty()) it->title = title;
                if (!meta.isEmpty()) it->meta = meta;
                if (!status.isEmpty()) it->status = status;
                if (!detail.isEmpty()) it->text = detail;
                scheduleRender();
                return;
            }
        }
        appendEntry({ChatEntry::Kind::ToolCall, toolId,
            title.isEmpty() ? QString("Tool call") : title,
            meta, detail, {}, status.isEmpty() ? QString("in_progress") : status, sessionGeneration_});
    });
    connect(&acp_, &AcpClient::permissionRequested, this, &AgentChatPanel::addPermissionCard);
    connect(&acp_, &AcpClient::promptFinished, this, [this](const QString& reason) {
        clearPermissionCards();
        if (reason == "cancelled") appendEntry({ChatEntry::Kind::System, {}, {}, {}, "Turn cancelled.", {}, {}});
        updateControls();
        scheduleRender();
    });
    connect(&acp_, &AcpClient::stderrReceived, this, [this](const QString& text) {
        constexpr qsizetype maxPendingLogs = 64 * 1024;
        constexpr qsizetype maxChunkChars = 4096;
        QString chunk = text.size() > maxChunkChars ? (text.left(maxChunkChars) + "…\n") : text;
        if (!chunk.contains('\n') && chunk.size() > 512) chunk.append('\n');
        pendingLogs_ += chunk;
        if (pendingLogs_.size() > maxPendingLogs)
            pendingLogs_ = pendingLogs_.right(maxPendingLogs);
        logsPending_ = true;
        if (!c_.showMode && !logsTimer_.isActive()) logsTimer_.start();
    });
    connect(&acp_, &AcpClient::errorOccurred, this, [this](const QString& message) {
        clearPermissionCards();
        appendEntry({ChatEntry::Kind::Error, {}, {}, {}, message, {}, {}});
        updateControls();
    });

    // Sync with MCP server and controller state
    connect(&mcp_, &McpServer::stateChanged, this, [this] {
        const AcpState st = acp_.state();
        if (!mcp_.running() && (st == AcpState::Connecting || st == AcpState::Ready || st == AcpState::Prompting)) {
            autoStartedMcp_ = false;
            chatMcpToken_.clear();
            clearPermissionCards();
            acp_.disconnectFromAgent();
            appendEntry({ChatEntry::Kind::System, {}, {}, {}, "Disconnected because the local MCP server was stopped.", {}, {}});
        }
        updateControls();
    });
    connect(&mcp_, &McpServer::aboutToEdit, this, [this] {
        mcpBatchStartUndoCount_ = agentUndoCount_;
        mcpBatchStartHistoryEpoch_ = c_.historyEpoch();
    });
    connect(&mcp_, &McpServer::showModified, this, [this](const QString& summary, int undoSteps) {
        const int curUndo = static_cast<int>(c_.undoCount());
        const int base = (mcpBatchStartHistoryEpoch_ != 0 && c_.historyEpoch() != mcpBatchStartHistoryEpoch_)
            ? mcpBatchStartUndoCount_
            : preChangeAgentUndoCount_;
        mcpBatchStartHistoryEpoch_ = 0;
        if (curUndo > 0 && undoSteps != 0) {
            agentUndoCount_ = std::clamp(base + undoSteps, 0, curUndo);
            preChangeAgentUndoCount_ = agentUndoCount_;
        } else {
            agentUndoCount_ = 0;
            preChangeAgentUndoCount_ = 0;
        }
        appendEntry({ChatEntry::Kind::System, {}, {}, {}, summary, {}, {}});
        updateControls();
    });
    connect(&c_, &Controller::changed, this, [this] {
        const quint64 curHistory = c_.historyEpoch();
        if (curHistory != lastHistoryEpoch_) {
            lastHistoryEpoch_ = curHistory;
            const int curUndo = static_cast<int>(c_.undoCount());
            lastUndoDelta_ = curUndo - prevUndoCount_;
            prevUndoCount_ = curUndo;
            if (undoingAgent_) {
                agentUndoCount_ = std::min(std::max(0, agentUndoCount_ - 1), curUndo);
                preChangeAgentUndoCount_ = agentUndoCount_;
            } else {
                preChangeAgentUndoCount_ = agentUndoCount_;
                agentUndoCount_ = 0;
            }
        }
        if (c_.showMode && permissionLayout_->count() > 0) {
            for (int i = 0; i < permissionLayout_->count(); ++i) {
                if (auto* w = permissionLayout_->itemAt(i)->widget()) {
                    const auto key = w->property("requestKey").toULongLong();
                    if (key > 0) acp_.respondPermission(key, {});
                }
            }
            clearPermissionCards();
            appendEntry({ChatEntry::Kind::System, {}, {}, {}, "Cancelled pending permission requests because Show mode became active.", {}, {}});
        } else if (!c_.showMode) {
            if (renderPending_) scheduleRender();
            if (logsPending_ && !logsTimer_.isActive()) logsTimer_.start();
        }
        updateControls();
    });
    connect(&c_, &Controller::tick, this, [this] {
        const bool editable = c_.canEdit(false);
        if (editable != lastCanEdit_) {
            lastCanEdit_ = editable;
            updateControls();
        }
    });

    updatePresetUi();
    updateControls();
    renderTranscript();
}

AgentChatPanel::~AgentChatPanel() {
    shutdown();
}

void AgentChatPanel::shutdown() {
    if (shuttingDown_) return;
    shuttingDown_ = true;
    renderTimer_.stop();
    logsTimer_.stop();
    pendingLogs_.clear();
    logsPending_ = false;
    acp_.disconnect(this);
    mcp_.disconnect(this);
    c_.disconnect(this);
    clearPermissionCards();
    acp_.disconnectFromAgent();
    if (!chatMcpToken_.isEmpty()) {
        mcp_.revokeChatToken(chatMcpToken_);
        chatMcpToken_.clear();
    }
    if (autoStartedMcp_ && mcp_.running()) {
        autoStartedMcp_ = false;
        if (!mcp_.externallyShared()) mcp_.stop();
    }
}

void AgentChatPanel::focusPrompt() {
    promptInput_->setFocus();
}

namespace {
// Names the missing piece for npx-capable presets instead of only repeating the generic install hint.
QString missingAgentHint(const AcpAgentPreset& preset) {
    if (preset.npmPackage.isEmpty() || preset.agentCli.isEmpty()) return preset.installHint;
    if (findAcpExecutable(preset.agentCli).isEmpty())
        return "Could not find `" + preset.agentCli + "`. " + preset.installHint;
    if (findAcpExecutable("npx").isEmpty())
        return "Found `" + preset.agentCli + "`, but not Node.js (`npx`), which runs the ACP adapter. "
               "Install Node.js LTS (e.g. `winget install OpenJS.NodeJS.LTS`) or make sure its folder is on PATH, then try again. "
               "Or install the adapter with `npm install -g " + preset.npmPackage + "`.";
    return preset.installHint;
}
}

void AgentChatPanel::populatePresets() {
    presets_ = defaultAcpPresets();
    QSignalBlocker block(presetCombo_);
    presetCombo_->clear();
    const QString savedId = QSettings().value("agent/preset").toString();
    int firstAvailable = -1;
    int savedIndex = -1;
    for (int i = 0; i < static_cast<int>(presets_.size()); ++i) {
        const auto& p = presets_[i];
        const AcpLaunch launch = resolveAcpPreset(p);
        const bool available = !launch.program.isEmpty();
        if (available && firstAvailable < 0) firstAvailable = i;
        if (p.id == savedId) savedIndex = i;
        const QString label = p.id == "custom" ? p.name
            : !available ? p.name + " · not found"
            : launch.viaNpx ? p.name + " · via npx"
            : p.name + " · installed";
        presetCombo_->addItem(label, p.id);
    }
    if (savedIndex >= 0) presetCombo_->setCurrentIndex(savedIndex);
    else if (firstAvailable >= 0) presetCombo_->setCurrentIndex(firstAvailable);
    else presetCombo_->setCurrentIndex(0);
}

void AgentChatPanel::updatePresetUi() {
    const int idx = presetCombo_->currentIndex();
    if (idx < 0 || idx >= static_cast<int>(presets_.size())) return;
    const auto& preset = presets_[idx];
    const bool isCustom = preset.id == "custom";
    customCommand_->setVisible(isCustom);
    if (isCustom) {
        presetHint_->setText(preset.installHint);
        presetHint_->setVisible(true);
    } else {
        const AcpLaunch launch = resolveAcpPreset(preset);
        const bool found = !launch.program.isEmpty();
        presetHint_->setText(!found ? missingAgentHint(preset)
            : launch.viaNpx ? "Runs the ACP adapter " + preset.npmPackage + " through npx with your existing " + preset.agentCli + " login; the first start downloads it."
            : QString());
        presetHint_->setVisible(!presetHint_->text().isEmpty());
    }
}

namespace {
const AcpConfigOption* findSetting(const std::vector<AcpConfigOption>& options, const QString& category) {
    const auto it = std::find_if(options.begin(), options.end(), [&](const auto& o) { return o.category == category; });
    return it == options.end() ? nullptr : &*it;
}
QString settingKey(const QString& presetId, const QString& category) { return "agent/" + presetId + "/" + category; }
}

void AgentChatPanel::refreshSessionSettings() {
    const auto& options = acp_.configOptions();
    const auto* model = findSetting(options, "model");
    const auto* thinking = findSetting(options, "thought_level");
    const auto* mode = findSetting(options, "mode");
    auto* row = sessionSettings_->layout();
    const auto fill = [&](QComboBox* combo, const AcpConfigOption* option) {
        QSignalBlocker block(combo);
        combo->clear();
        combo->setVisible(option);
        if (const int at = row->indexOf(combo); at > 0)
            if (auto* caption = row->itemAt(at - 1)->widget()) caption->setVisible(option);
        if (!option) return;
        for (const auto& [value, label] : option->choices) combo->addItem(label, value);
        combo->setCurrentIndex(combo->findData(option->currentValue));
    };
    fill(modelCombo_, model);
    fill(thinkingCombo_, thinking);
    fill(modeCombo_, mode);
    sessionSettings_->setVisible(model || thinking || mode);
}

void AgentChatPanel::chooseSessionSetting(const QString& category, QComboBox* combo) {
    const auto* option = findSetting(acp_.configOptions(), category);
    const QString value = combo->currentData().toString();
    if (!option || value.isEmpty()) return;
    savedSettingsToApply_.removeAll(category); // The operator's choice wins over a remembered one.
    if (acp_.setConfigOption(option->id, value)) {
        if (!activePresetId_.isEmpty()) QSettings().setValue(settingKey(activePresetId_, category), value);
    } else refreshSessionSettings(); // Not accepted right now (e.g. mid-turn): show what is in effect.
}

void AgentChatPanel::applyNextSavedSetting() {
    if (acp_.state() != AcpState::Ready || activePresetId_.isEmpty()) return;
    while (!savedSettingsToApply_.isEmpty()) {
        const QString category = savedSettingsToApply_.takeFirst();
        const QString saved = QSettings().value(settingKey(activePresetId_, category)).toString();
        const auto* option = findSetting(acp_.configOptions(), category);
        if (saved.isEmpty() || !option || option->currentValue == saved) continue;
        // A remembered value the agent no longer offers is skipped; the agent's default stays.
        if (acp_.setConfigOption(option->id, saved)) return; // The next one follows the agent's answer.
    }
}

void AgentChatPanel::updateControls() {
    const AcpState st = acp_.state();
    const bool active = st == AcpState::Connecting || st == AcpState::Ready || st == AcpState::Prompting;
    const bool ready = st == AcpState::Ready;
    const bool prompting = st == AcpState::Prompting;
    const bool editable = c_.canEdit(false);
    lastCanEdit_ = editable;

    QString statusText;
    QString statusColor = "#8499b5";
    switch (st) {
    case AcpState::Disconnected: statusText = "Disconnected"; break;
    case AcpState::Connecting: statusText = "Connecting…"; statusColor = "#e5c47d"; break;
    case AcpState::Ready:
        statusText = (acp_.agentName().isEmpty() ? QString("Ready") : acp_.agentName()) +
            (mcp_.editingEnabled() ? (editable ? " · editing" : " · locked") : " · read only");
        statusColor = "#7fd19b";
        break;
    case AcpState::Prompting: statusText = "Working…"; statusColor = "#8fb4f0"; break;
    case AcpState::Error: statusText = "Error"; statusColor = "#e3adb3"; break;
    }
    statusLabel_->setText(statusText);
    statusLabel_->setStyleSheet(QString("color: %1; font-size: 11px; font-weight: 600;").arg(statusColor));

    presetCombo_->setEnabled(!active);
    modelCombo_->setEnabled(ready);
    thinkingCombo_->setEnabled(ready);
    modeCombo_->setEnabled(ready);
    customCommand_->setEnabled(!active);
    connectButton_->setText(active ? "Disconnect" : "Connect");
    newSessionButton_->setEnabled(ready);

    {
        QSignalBlocker block(allowEditing_);
        allowEditing_->setChecked(mcp_.running() && mcp_.editingEnabled());
    }
    allowEditing_->setEnabled(mcp_.running() && !c_.showMode);
    allowEditing_->setToolTip(c_.showMode
        ? "Show mode locks all agent edits and controls. Leave Show mode first."
        : !mcp_.running()
        ? "Connect an agent (or start the local MCP server) before granting edits and controls."
        : "Allow the agent to edit this show, import/relink media, configure outputs and phone remote, save/open/export files, and run rehearsal playback. Project edits use Undo; Show mode stays operator-only.");

    const bool canUndoAgent = agentUndoCount_ > 0 && c_.undoCount() > 0;
    undoButton_->setVisible(canUndoAgent);
    undoButton_->setEnabled(editable && canUndoAgent);

    promptInput_->setEnabled(ready || prompting);
    sendButton_->setEnabled(ready || prompting);
    sendButton_->setText(prompting ? "Stop" : "Send");
    sendButton_->setProperty("role", prompting ? "danger" : "primary");
    sendButton_->setStyleSheet(prompting
        ? "background: #3b2630; border: 1px solid #67414e; color: #e3adb3; padding: 5px 9px; font-weight: 600;"
        : (ready ? "background: #5d84cf; border: 1px solid #739aee; color: #fff; padding: 5px 9px; font-weight: 600;"
                 : "background: #1a2432; border: 1px solid #2d3d51; color: #607188; padding: 5px 9px;"));

    bool hasUserMessages = false;
    for (const auto& e : entries_) if (e.kind == ChatEntry::Kind::User) { hasUserMessages = true; break; }
    quickPromptsBox_->setVisible(!hasUserMessages && !prompting);
}

void AgentChatPanel::toggleConnection() {
    if (acp_.state() == AcpState::Connecting || acp_.state() == AcpState::Ready || acp_.state() == AcpState::Prompting) {
        clearPermissionCards();
        acp_.disconnectFromAgent();
        if (!chatMcpToken_.isEmpty()) {
            mcp_.revokeChatToken(chatMcpToken_);
            chatMcpToken_.clear();
        }
        if (autoStartedMcp_ && mcp_.running()) {
            autoStartedMcp_ = false;
            if (!mcp_.externallyShared()) mcp_.stop();
        }
        appendEntry({ChatEntry::Kind::System, {}, {}, {}, "Disconnected.", {}, {}});
        updateControls();
        return;
    }

    const int idx = presetCombo_->currentIndex();
    if (idx < 0 || idx >= static_cast<int>(presets_.size())) return;
    const auto& preset = presets_[idx];
    QString program;
    QStringList args;
    bool viaNpx = false;
    if (preset.id == "custom") {
        const QString cmd = customCommand_->text().trimmed();
        QSettings().setValue("agent/customCommand", cmd);
        const QStringList parts = splitCommandLine(cmd);
        if (parts.isEmpty()) {
            appendEntry({ChatEntry::Kind::Error, {}, {}, {},
                cmd.isEmpty() ? QString("Enter an ACP command first (for example: opencode acp).")
                              : QString("Invalid ACP command (check for unclosed quotes)."), {}, {}});
            return;
        }
        program = parts.front();
        args = parts.mid(1);
        activePresetId_ = preset.id;
    } else {
        activePresetId_ = preset.id;
        const AcpLaunch launch = resolveAcpPreset(preset);
        if (launch.program.isEmpty()) {
            appendEntry({ChatEntry::Kind::Error, {}, {}, {}, preset.name + " is not available on this computer. " + missingAgentHint(preset), {}, {}});
            return;
        }
        program = launch.program;
        args = launch.args;
        viaNpx = launch.viaNpx;
        if (viaNpx)
            appendEntry({ChatEntry::Kind::System, {}, {}, {},
                "Starting the " + preset.name + " adapter through npx (" + preset.npmPackage + "). The first start downloads it and can take a minute.", {}, {}});
    }

    // Ensure the local MCP server is running so the ACP session receives live show tools automatically.
    // Never silently re-elevate write permissions: the running server stays authoritative and starts read-only.
    if (!mcp_.running()) {
        emit aboutToEdit();
        if (!mcp_.start(48123) && !mcp_.start(0)) {
            appendEntry({ChatEntry::Kind::Error, {}, {}, {}, "Could not start local MCP server: " + mcp_.errorString(), {}, {}});
            return;
        }
        autoStartedMcp_ = true;
    }

    // Issue a dedicated, revocable chat session token so Disconnect / New immediately revokes this
    // chat session's MCP access without disrupting any externally configured MCP clients.
    if (!chatMcpToken_.isEmpty()) mcp_.revokeChatToken(chatMcpToken_);
    chatMcpToken_ = mcp_.issueChatToken();

    AcpMcpConfig mcpConfig;
    mcpConfig.name = "simpleavshow";
    mcpConfig.url = mcp_.endpoint();
    mcpConfig.token = chatMcpToken_;
    mcpConfig.proxyExecutable = QCoreApplication::applicationFilePath();

    logsView_->clear();
    pendingLogs_.clear();
    logsPending_ = false;
    logsTimer_.stop();
    connecting_ = true;
    acp_.setHandshakeTimeout(viaNpx ? 180000 : 15000);
    acp_.connectToAgent(program, args, currentWorkingDirectory(), mcpConfig);
    connecting_ = false;
    if (acp_.state() == AcpState::Disconnected || acp_.state() == AcpState::Error) {
        if (!chatMcpToken_.isEmpty()) {
            mcp_.revokeChatToken(chatMcpToken_);
            chatMcpToken_.clear();
        }
        if (autoStartedMcp_ && mcp_.running()) {
            autoStartedMcp_ = false;
            if (!mcp_.externallyShared()) mcp_.stop();
        }
    } else if (!autoStartedMcp_ && mcp_.editingEnabled()) {
        appendEntry({ChatEntry::Kind::System, {}, {}, {},
            "Attached to the running local MCP server (edits and controls are currently enabled).", {}, {}});
    }
    updateControls();
}

void AgentChatPanel::startNewSession() {
    if (acp_.state() != AcpState::Ready) return;
    clearPermissionCards();
    entries_.clear();
    sentContextPreamble_ = false;
    agentUndoCount_ = 0;
    preChangeAgentUndoCount_ = 0;
    if (!chatMcpToken_.isEmpty()) mcp_.revokeChatToken(chatMcpToken_);
    chatMcpToken_ = mcp_.issueChatToken();
    AcpMcpConfig mcpConfig{"simpleavshow", mcp_.endpoint(), chatMcpToken_, QCoreApplication::applicationFilePath()};
    connecting_ = true;
    acp_.startNewSession(currentWorkingDirectory(), mcpConfig);
    connecting_ = false;
    if (acp_.state() == AcpState::Disconnected || acp_.state() == AcpState::Error) {
        if (!chatMcpToken_.isEmpty()) {
            mcp_.revokeChatToken(chatMcpToken_);
            chatMcpToken_.clear();
        }
        if (autoStartedMcp_ && mcp_.running()) {
            autoStartedMcp_ = false;
            if (!mcp_.externallyShared()) mcp_.stop();
        }
    }
    renderTranscript();
    updateControls();
}

void AgentChatPanel::sendCurrentPrompt() {
    if (acp_.state() != AcpState::Ready) return;
    const QString text = promptInput_->toPlainText().trimmed();
    if (text.isEmpty()) return;
    promptInput_->clear();
    sendPromptText(text);
}

void AgentChatPanel::sendPromptText(const QString& userText) {
    if (acp_.state() != AcpState::Ready || userText.trimmed().isEmpty()) return;
    followBottom_ = true; // Sending jumps back to the conversation's end.
    appendEntry({ChatEntry::Kind::User, {}, "You", {}, userText, {}, {}});
    QString payload = userText;
    if (!sentContextPreamble_) {
        payload = buildFirstTurnPrompt(userText);
        sentContextPreamble_ = true;
    }
    acp_.sendPrompt(payload);
    updateControls();
}

QString AgentChatPanel::currentWorkingDirectory() const {
    if (!c_.path.isEmpty()) return QFileInfo(c_.path).absolutePath();
    return QDir::homePath();
}

QString AgentChatPanel::buildFirstTurnPrompt(const QString& userText) const {
    // ACP has no system prompt, so the session's first message carries it, ahead of the operator's words.
    const auto& show = c_.project.show;
    const QString title = c_.project.title.isEmpty() ? QString("Untitled") : c_.project.title;
    const QString saved = c_.path.isEmpty() ? QString("not saved yet") : "saved at " + c_.path;
    const QString access = c_.showMode
        ? QString("Show mode is on: the show is live and locked. Only read, inspect and advise; every edit and control tool is refused.")
        : mcp_.editingEnabled()
        ? QString("The operator has allowed edits and controls: you may change the show and run rehearsal playback through the tools.")
        : QString("Edits and controls are off: you can read, inspect and advise. If a request needs a change, say what you would do "
                  "and ask the operator to switch on \"Allow edits & controls\" in this panel.");
    return QString(
        "<simpleavshow-context>\n"
        "You are the assistant built into SimpleAVShow, a timeline editor and playback engine for stage performances "
        "(audio, video, images, text, holds and MIDI cues). You are talking to the show's operator in the app's Agent Chat panel.\n"
        "\n"
        "How to read the operator's messages: they are instructions about the show open in SimpleAVShow and about the app "
        "itself (its settings, outputs, MIDI, remote, playback). Carry them out through the `simpleavshow` MCP tools. "
        "They are not requests to write or change source code, to edit files directly, or to run shell commands; do that "
        "only when the operator explicitly asks for it. The project file is managed by the app: change the show only "
        "through the tools, never by editing the file.\n"
        "\n"
        "Current state: show \"%1\" (%2), %3 tracks, %4 clips, %5 markers. %6\n"
        "\n"
        "Working with the tools:\n"
        "- Read before you act: `get_show`, `get_environment` (audio, MIDI, displays, remote, app settings) and "
        "`get_preflight`. For how the app behaves, check `get_app_guide` (the user manual) instead of guessing.\n"
        "- Changes: `apply_edits` (tracks, clips with automation, markers, splits, deletes), `history` (undo/redo), "
        "`import_media`/`commit_import`, `relink_media`, `configure_outputs`, `configure_remote`, `project_action` "
        "(save, open, export) and `transport_control` (rehearsal playback). Every edit is one Undo step for the operator.\n"
        "- Times are 48,000 Hz audio frames (seconds × 48000). `render_preview` shows a frame; `encode_midi` builds MIDI messages.\n"
        "- Show mode is operator-only: during a live show never try to change anything.\n"
        "- Keep replies short and practical for someone running a show. Ask before large or destructive changes.\n"
        "</simpleavshow-context>\n"
        "\n"
        "%7")
        .arg(title, saved)
        .arg(show.tracks.size()).arg(show.clips.size()).arg(show.markers.size())
        .arg(access, userText);
}

void AgentChatPanel::appendEntry(ChatEntry entry) {
    entries_.push_back(std::move(entry));
    trimHistory();
    scheduleRender();
}

void AgentChatPanel::trimHistory() {
    // Bound memory and re-render cost by dropping the oldest whole entries only; the newest entry
    // (the reply currently streaming) is always kept complete, however long it is.
    constexpr std::size_t maxEntries = 400;
    constexpr qsizetype maxTotalChars = 2 * 1024 * 1024;
    if (entries_.size() > maxEntries) {
        entries_.erase(entries_.begin(), entries_.begin() + static_cast<std::ptrdiff_t>(entries_.size() - maxEntries));
        entriesTrimmed_ = true;
    }
    qsizetype totalChars = 0;
    for (const auto& e : entries_) totalChars += e.text.size() + e.thought.size();
    while (entries_.size() > 1 && totalChars > maxTotalChars) {
        totalChars -= entries_.front().text.size() + entries_.front().thought.size();
        entries_.erase(entries_.begin());
        entriesTrimmed_ = true;
    }
}

void AgentChatPanel::showEvent(QShowEvent* event) {
    QWidget::showEvent(event);
    if (renderPending_ && !c_.showMode) {
        renderPending_ = false;
        renderTranscript();
    }
}

void AgentChatPanel::flushLogs() {
    if (c_.showMode || pendingLogs_.isEmpty()) return;
    constexpr int maxLogChars = 64 * 1024;
    const QString chunk = std::move(pendingLogs_);
    pendingLogs_.clear();
    logsPending_ = false;
    auto* doc = logsView_->document();
    if (doc->characterCount() + chunk.size() > maxLogChars) {
        QTextCursor trim(doc);
        trim.movePosition(QTextCursor::Start);
        trim.movePosition(QTextCursor::Right, QTextCursor::KeepAnchor,
            std::min(doc->characterCount(), (doc->characterCount() + static_cast<int>(chunk.size())) - maxLogChars / 2));
        trim.removeSelectedText();
    }
    logsView_->moveCursor(QTextCursor::End);
    logsView_->insertPlainText(chunk);
    logsView_->moveCursor(QTextCursor::End);
}

void AgentChatPanel::scheduleRender() {
    if (!isVisible() || c_.showMode) {
        renderPending_ = true;
        return;
    }
    if (!renderTimer_.isActive()) {
        // The whole transcript is re-rendered each tick; slow the tick down as it grows so very
        // long replies never stall the GUI thread that also drives playback controls.
        qsizetype totalChars = 0;
        for (const auto& e : entries_) totalChars += e.text.size() + e.thought.size();
        renderTimer_.start(static_cast<int>(std::clamp<qsizetype>(60 + totalChars / 1024, 60, 1000)));
    }
}

void AgentChatPanel::renderTranscript() {
    if (!isVisible() || c_.showMode) {
        renderPending_ = true;
        return;
    }
    renderPending_ = false;
    auto* bar = transcript_->verticalScrollBar();
    const int prevScroll = bar ? bar->value() : 0;
    const bool stickToBottom = !bar || followBottom_;
    const bool trimmed = entriesTrimmed_;
    entriesTrimmed_ = false;
    const QTextCursor prevCursor = transcript_->textCursor();
    const bool hadSelection = prevCursor.hasSelection();
    const QString prevSelected = hadSelection ? prevCursor.selectedText() : QString();
    const int prevAnchor = prevCursor.anchor();
    const int prevPos = prevCursor.position();

    QString html = "<html><body style='margin:0;padding:2px;color:#dee7f3;font-family:\"Segoe UI\",\"Helvetica Neue\",Arial;font-size:12px;'>";
    if (entries_.empty()) {
        html += "<div style='color:#8fa6c4;padding:12px 8px;line-height:1.45;'>"
                "<div style='font-weight:600;color:#c7daf5;margin-bottom:6px;'>Co-edit this show with an ACP agent</div>"
                "<div>Choose an installed ACP agent above (such as OpenCode, Claude Code, Codex, Antigravity, or Pi) and click <b>Connect</b>. "
                "SimpleAVShow automatically connects its local MCP tools—no JSON or bearer tokens to copy.</div>"
                "<div style='margin-top:8px;color:#7890b0;'>Starts in read-only mode until you check <b>Allow edits &amp; controls</b> "
                "(grants show edits, media import/relink, output &amp; remote settings, file save/open/export, and rehearsal transport; "
                "project edits use Undo and Show mode remains operator-only).</div>"
                "</div>";
    } else {
        for (const auto& entry : entries_) {
            switch (entry.kind) {
            case ChatEntry::Kind::User:
                html += "<div style='background:#21344f;border:1px solid #355075;border-radius:6px;padding:8px 10px;margin:6px 0;'>"
                        "<div style='font-size:10px;font-weight:600;color:#9bc0f5;margin-bottom:3px;'>YOU</div>"
                        "<div>" + entry.text.toHtmlEscaped().replace('\n', "<br>") + "</div></div>";
                break;
            case ChatEntry::Kind::Assistant:
                html += "<div style='background:#182332;border:1px solid #28384e;border-radius:6px;padding:8px 10px;margin:6px 0;'>"
                        "<div style='font-size:10px;font-weight:600;color:#7fd19b;margin-bottom:3px;'>"
                      + entry.title.toUpper().toHtmlEscaped() + "</div>";
                if (!entry.thought.isEmpty() && entry.text.isEmpty()) {
                    html += "<div style='color:#7d93b0;font-style:italic;font-size:11px;margin-bottom:4px;'>"
                          + entry.thought.toHtmlEscaped().replace('\n', "<br>") + "</div>";
                }
                html += markdownToHtml(entry.text) + "</div>";
                break;
            case ChatEntry::Kind::ToolCall: {
                const QString icon = entry.status == "completed" ? "✓" : entry.status == "failed" ? "✕" : "⋯";
                const QString color = entry.status == "completed" ? "#7fd19b" : entry.status == "failed" ? "#e3adb3" : "#e5c47d";
                html += "<div style='background:#131c28;border-left:3px solid " + color + ";padding:5px 8px;margin:4px 0;font-size:11px;'>"
                        "<span style='color:" + color + ";font-weight:600;'>" + icon + " " + entry.title.toHtmlEscaped() + "</span>";
                if (!entry.meta.isEmpty()) html += " <span style='color:#7890b0;'>· " + entry.meta.toHtmlEscaped() + "</span>";
                if (!entry.text.isEmpty()) {
                    QString snippet = entry.text.simplified();
                    if (snippet.size() > 180) snippet = snippet.left(180) + "…";
                    html += "<div style='color:#8ea4c2;font-family:Menlo,Consolas,monospace;font-size:10px;margin-top:2px;'>"
                          + snippet.toHtmlEscaped() + "</div>";
                }
                html += "</div>";
                break;
            }
            case ChatEntry::Kind::System:
                html += "<div style='color:#8fa6c4;font-size:11px;padding:3px 4px;margin:3px 0;'>• "
                      + entry.text.toHtmlEscaped() + "</div>";
                break;
            case ChatEntry::Kind::Error:
                html += "<div style='background:#3b2630;border:1px solid #67414e;border-radius:5px;padding:7px 9px;margin:6px 0;color:#ffd7d2;font-size:11px;'>"
                        "<b>Error:</b> " + entry.text.toHtmlEscaped() + "</div>";
                break;
            }
        }
    }
    html += "</body></html>";
    settingScroll_ = true; // Replacing the document resets the scroll position; that is not the operator scrolling.
    transcript_->setHtml(html);
    if (hadSelection && !trimmed) {
        const int maxPos = std::max(0, transcript_->document()->characterCount() - 1);
        QTextCursor restored = transcript_->textCursor();
        restored.setPosition(std::clamp(prevAnchor, 0, maxPos));
        restored.setPosition(std::clamp(prevPos, 0, maxPos), QTextCursor::KeepAnchor);
        // Only restore numeric offsets when they still point to the exact same selected text.
        if (restored.selectedText() == prevSelected)
            transcript_->setTextCursor(restored);
    }
    if (bar) bar->setValue(stickToBottom ? bar->maximum() : std::min(prevScroll, bar->maximum()));
    settingScroll_ = false;
}

void AgentChatPanel::addPermissionCard(const AcpPermissionRequest& request) {
    if (c_.showMode || permissionLayout_->count() >= 8) {
        acp_.respondPermission(request.requestKey, {});
        appendEntry({ChatEntry::Kind::System, {}, {}, {},
            c_.showMode ? QString("Auto-cancelled permission request “%1” during Show mode.").arg(request.title)
                        : QString("Auto-cancelled excess permission request “%1”.").arg(request.title), {}, {}});
        return;
    }
    auto* card = new QFrame(permissionBox_);
    card->setObjectName(QString("permissionCard_%1").arg(request.requestKey));
    card->setProperty("requestKey", QVariant::fromValue(request.requestKey));
    card->setStyleSheet("QFrame { background: #262118; border: 1px solid #8a6d3b; border-radius: 6px; padding: 6px; }");
    auto* layout = new QVBoxLayout(card);
    layout->setContentsMargins(8, 8, 8, 8);
    layout->setSpacing(6);

    auto* heading = new QLabel("Permission requested: " + request.title);
    heading->setTextFormat(Qt::PlainText);
    heading->setWordWrap(true);
    heading->setStyleSheet("color: #f2d38b; font-weight: 600; border: none; background: transparent;");
    layout->addWidget(heading);

    if (!request.detail.isEmpty()) {
        auto* detailView = new QPlainTextEdit;
        detailView->setObjectName("permissionDetailText");
        detailView->setReadOnly(true);
        detailView->setPlainText(request.detail);
        detailView->setStyleSheet("QPlainTextEdit { background: #1c1811; color: #e6d8b8; border: 1px solid #594626; "
                                  "border-radius: 4px; font-family: Menlo, Consolas, monospace; font-size: 11px; padding: 4px; }");
        const bool isLong = request.detail.size() > 180 || request.detail.count('\n') > 2;
        detailView->setFixedHeight(isLong ? 64 : 44);
        layout->addWidget(detailView);
        if (isLong) {
            auto* expand = new QToolButton;
            expand->setObjectName("permissionDetailToggle");
            expand->setFocusPolicy(Qt::StrongFocus);
            expand->setText("Expand full request");
            expand->setCheckable(true);
            expand->setStyleSheet("padding: 2px 6px; font-size: 11px; color: #f2d38b; background: #332a1d; border: 1px solid #6b532c;");
            connect(expand, &QToolButton::toggled, detailView, [this, detailView, expand](bool expanded) {
                detailView->setFixedHeight(expanded ? 180 : 64);
                expand->setText(expanded ? "Collapse request" : "Expand full request");
                if (permissionScroll_) permissionScroll_->updateGeometry();
            });
            layout->addWidget(expand, 0, Qt::AlignLeft);
        }
    }

    auto resolve = [this, card, key = request.requestKey, title = request.title](const QString& optionId, const QString& label) {
        acp_.respondPermission(key, optionId);
        permissionLayout_->removeWidget(card);
        card->deleteLater();
        appendEntry({ChatEntry::Kind::System, {}, {}, {}, QString("Permission for “%1”: %2.").arg(title, label), {}, {}});
        if (permissionLayout_->count() == 0) {
            permissionBox_->hide();
            if (permissionScroll_) permissionScroll_->hide();
        } else if (permissionScroll_) {
            permissionScroll_->updateGeometry();
        }
    };
    bool stackOptions = request.options.size() > 2;
    for (const auto& opt : request.options) if (opt.name.size() > 18) stackOptions = true;
    auto makeOptionButton = [&](const AcpPermissionOption& opt, QLayout* targetLayout) {
        auto* btn = compactButton(opt.name, targetLayout);
        btn->setMinimumWidth(0);
        btn->setSizePolicy(stackOptions ? QSizePolicy::Expanding : QSizePolicy::Preferred, QSizePolicy::Fixed);
        btn->setToolTip(opt.name);
        if (stackOptions) {
            const QString elided = QFontMetrics(btn->font()).elidedText(opt.name, Qt::ElideRight, 260);
            btn->setText(elided);
        }
        btn->setProperty("optionId", opt.optionId);
        if (opt.kind.startsWith("allow")) btn->setObjectName("primary");
        else if (opt.kind.startsWith("reject")) btn->setObjectName("danger");
        connect(btn, &QPushButton::clicked, this, [resolve, id = opt.optionId, name = opt.name] { resolve(id, name); });
    };
    if (stackOptions) {
        // Stack many or long option labels vertically with elision so Cancel and chat controls stay on-screen.
        auto* optionsCol = new QVBoxLayout;
        optionsCol->setSpacing(4);
        for (const auto& opt : request.options) makeOptionButton(opt, optionsCol);
        auto* cancelRow = new QHBoxLayout;
        auto* cancelBtn = compactButton("Cancel", cancelRow);
        cancelBtn->setObjectName("permissionCancelButton");
        connect(cancelBtn, &QPushButton::clicked, this, [resolve] { resolve({}, "Cancelled"); });
        cancelRow->addStretch();
        optionsCol->addLayout(cancelRow);
        layout->addLayout(optionsCol);
    } else {
        auto* buttons = new QHBoxLayout;
        buttons->setSpacing(6);
        for (const auto& opt : request.options) makeOptionButton(opt, buttons);
        auto* cancelBtn = compactButton("Cancel", buttons);
        cancelBtn->setObjectName("permissionCancelButton");
        connect(cancelBtn, &QPushButton::clicked, this, [resolve] { resolve({}, "Cancelled"); });
        buttons->addStretch();
        layout->addLayout(buttons);
    }

    permissionLayout_->addWidget(card);
    permissionBox_->show();
    if (permissionScroll_) {
        permissionScroll_->show();
        permissionScroll_->updateGeometry();
    }
}

void AgentChatPanel::clearPermissionCards() {
    while (auto* item = permissionLayout_->takeAt(0)) {
        if (auto* w = item->widget()) w->deleteLater();
        delete item;
    }
    permissionBox_->hide();
    if (permissionScroll_) {
        permissionScroll_->hide();
        permissionScroll_->updateGeometry();
    }
}

}
#include "AgentChatPanel.moc"
