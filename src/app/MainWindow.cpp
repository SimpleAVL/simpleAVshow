#include "app/MainWindow.h"
#include "app/AgentChatPanel.h"
#include "app/HttpCueEditor.h"
#include "app/Inspector.h"
#include "app/MediaPool.h"
#include "app/MidiMessageEditor.h"
#include "app/Settings.h"
#include "app/SourceMonitor.h"
#include "app/Theme.h"
#include <QAbstractItemView>
#include <QAbstractSpinBox>
#include <QApplication>
#include <QCloseEvent>
#include <QComboBox>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QGuiApplication>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QMimeData>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScreen>
#include <QScrollBar>
#include <QSignalBlocker>
#include <QSplitter>
#include <QStackedWidget>
#include <QStatusBar>
#include <QTableWidget>
#include <QTextEdit>
#include <QVBoxLayout>

namespace sav {
namespace {
// A quiet, unselectable row for an empty list.
void placeholder(QListWidget* list, const QString& text) {
    auto* item = new QListWidgetItem(text, list); item->setFlags(Qt::NoItemFlags); item->setForeground(theme::muted);
}
// The readouts refresh on every transport tick; restyling or re-iconing only on change keeps that cheap.
void setSheet(QWidget* widget, const QString& sheet) { if (widget->styleSheet() != sheet) widget->setStyleSheet(sheet); }
void setDot(QPushButton* button, const QColor& color) {
    const QString key = color.isValid() ? color.name() : QString();
    if (button->property("dotColor").toString() == key && !button->property("dotColor").isNull()) return;
    button->setProperty("dotColor", key); button->setIcon(color.isValid() ? theme::dot(color) : QIcon());
}
void setState(QPushButton* button, const QString& state, const QString& tip) { button->setAccessibleName(state); button->setToolTip(state + "\n" + tip); }
}

MainWindow::MainWindow(QWidget* parent, const QUrl& releases) : QMainWindow(parent), mcp_(c_, this), remote_(c_, this), updates_(this, releases) {
    mcp_.setHost(mcpHost());
    remote_.showModeProblems = [this] { inspector_->commit(); return showModeProblems(); };
    setWindowTitle("SimpleAVShow"); resize(1440, 960); setMinimumSize(1100, 720);
    setStyleSheet(theme::styleSheet());
    buildMenus();
    auto* root = new QWidget; auto* vertical = new QVBoxLayout(root); vertical->setContentsMargins(0, 0, 0, 0); vertical->setSpacing(0);
    vertical->addWidget(buildTopBar()); vertical->addWidget(theme::hairlineWidget());
    workspaceSplit_ = new QSplitter(Qt::Horizontal); workspaceSplit_->setHandleWidth(1); vertical->addWidget(workspaceSplit_, 1);
    auto* split = new QSplitter(Qt::Vertical); split->setHandleWidth(1); workspaceSplit_->addWidget(split);
    auto* upper = new QSplitter(Qt::Horizontal); upper->setHandleWidth(1); split->addWidget(upper);
    upper->addWidget(buildLibrary());
    upper->addWidget(buildMonitors());
    timeline_ = new Timeline(c_); // The inspector follows its selection.
    inspector_ = new Inspector(c_, *timeline_);
    connect(inspector_, &Inspector::deleteTrackRequested, this, &MainWindow::deleteTrack);
    connect(inspector_, &Inspector::outputSettingsRequested, this, &MainWindow::outputSettings);
    connect(inspector_, &Inspector::simpleAUHostSettingsRequested, this, [this] { showOutputs(OutputSection::SimpleAUHost); });
    connect(inspector_, &Inspector::consoleSettingsRequested, this, [this] { showOutputs(OutputSection::GrandMA3); });
    connect(&mcp_, &McpServer::aboutToEdit, inspector_, &Inspector::commit);
    connect(mediaPool_, &MediaPool::aboutToEdit, inspector_, &Inspector::commit);
    // Play never takes focus from the inspector, so commit what is typed there before playback locks editing.
    connect(&c_, &Controller::aboutToPlay, inspector_, &Inspector::commit);
    upper->addWidget(inspector_); upper->setSizes({292, 738, 330});
    split->addWidget(buildTimelinePane()); split->setSizes({430, 420});
    agentChat_ = new AgentChatPanel(c_, mcp_, this);
    agentChat_->hide();
    workspaceSplit_->addWidget(agentChat_);
    workspaceSplit_->setStretchFactor(0, 1);
    workspaceSplit_->setStretchFactor(1, 0);
    connect(agentChat_, &AgentChatPanel::closeRequested, this, [this] { setAgentChatVisible(false); });
    connect(agentChat_, &AgentChatPanel::mcpSettingsRequested, this, &MainWindow::agentSettings);
    connect(agentChat_, &AgentChatPanel::aboutToEdit, inspector_, &Inspector::commit);
    vertical->addWidget(theme::hairlineWidget()); vertical->addWidget(buildTransportBar());
    setCentralWidget(root); statusBar()->setSizeGripEnabled(false);
    connect(&c_, &Controller::changed, this, &MainWindow::refresh);
    connect(&c_, &Controller::tick, this, &MainWindow::updatePlayback);
    connect(&c_, &Controller::message, this, [this](QString message) { statusBar()->showMessage(message); });
    connect(qApp, &QGuiApplication::screenRemoved, this, &MainWindow::screensChanged, Qt::QueuedConnection);
    connect(qApp, &QGuiApplication::screenAdded, this, &MainWindow::screensChanged, Qt::QueuedConnection);
    outputScreen_.name = settings::outputScreen();
    setAcceptDrops(true);
    qApp->installEventFilter(this); refresh();
}

MainWindow::~MainWindow() {
    // ~QWidget closes the window, which moves focus and makes a focused inspector field emit editingFinished.
    // Its slots must not run on a MainWindow whose destructor has already run (Qt 6.12 asserts on it).
    for (auto* child : findChildren<QObject*>()) disconnect(child, nullptr, this, nullptr);
    // Destroy child widgets that hold references to mcp_/c_ before member destructors run.
    delete inspector_;
    delete source_;
    delete mediaPool_;
    if (agentChat_) {
        agentChat_->shutdown();
        delete agentChat_;
        agentChat_ = nullptr;
    }
    mcp_.setHost({});
    mcp_.stop();
    remote_.stop();
}
Clip* MainWindow::selectedClip() { return c_.project.show.clip(timeline_->selectedClip.toStdString()); }
Marker* MainWindow::selectedMarker() { return c_.project.show.marker(timeline_->selectedMarker.toStdString()); }

void MainWindow::showSource(const QString& id) {
    source_->setSource(id);
    const bool active = source_->active();
    programButton_->setChecked(!active); sourceButton_->setChecked(active);
    monitors_->setCurrentIndex(active ? 1 : 0);
    const auto name = active ? c_.project.assets.value(id).name : QString();
    sourceName_->setText(name); sourceName_->setToolTip(name);
    sourceButton_->setEnabled(c_.canEdit(false) && !mediaPool_->selectedAsset().isEmpty());
    if (active) hint_->hide();
}

void MainWindow::refresh() {
    mediaPool_->refresh();
    if (source_->active()) showSource(mediaPool_->selectedAsset());
    const int cueScroll = cues_->verticalScrollBar()->value();
    cues_->clear(); const auto sorted = cuesInOrder(c_.project.show);
    for (const auto* m : sorted) {
        QString text = QString::fromStdString(m->name) + "\n" + timecode(m->time, c_.project.fps);
        if (!m->message.empty()) text += "  ·  " + midiSummary(m->message);
        if (!m->http.empty()) text += "\n" + httpSummary(m->http);
        if (m->hasOsc()) text += "\n" + osc::summary(m->osc);
        auto* item = new QListWidgetItem(theme::cueIcon(m->hold, m->sends()), text, cues_);
        item->setData(Qt::AccessibleTextRole, QString(m->hold ? "Hold: " : "Timed cue: ") + text);
        item->setData(Qt::UserRole, QString::fromStdString(m->id));
    }
    if (sorted.empty()) placeholder(cues_, "No cues yet\nAdd one with + Cue above the timeline");
    cues_->verticalScrollBar()->setValue(cueScroll);
    // One arg() call, so a % in the file name is not taken for a placeholder.
    projectLabel_->setText(QString("<span style='font-weight:600; font-size:13px;'>%1</span>%2&nbsp;&nbsp;&nbsp;<a href='settings' style='color:%3; text-decoration:none;'>%4 × %5 · %6 fps</a>")
        .arg(c_.showName().toHtmlEscaped(), c_.dirty ? QString("&nbsp;<span style='color:%1;' title='Unsaved changes'>●</span>").arg(theme::css(theme::warning)) : QString(),
             theme::css(theme::muted), QString::number(c_.project.width), QString::number(c_.project.height), QString::number(c_.project.fps)));
    setWindowTitle(c_.showName() + (c_.dirty ? " *" : "") + " — SimpleAVShow");
    if (c_.path != recentRecorded_) { recentRecorded_ = c_.path; if (!c_.path.isEmpty()) addRecentProject(c_.path); }
    showButton_->setChecked(c_.showMode); theme::setRole(showButton_, c_.showMode ? "locked" : "ghost");
    showButton_->setIcon(theme::icon(theme::Icon::Lock, c_.showMode ? theme::warning : theme::secondary));
    showButton_->setToolTip(c_.showMode ? "Show mode is on: editing and timeline seeks are locked. Click to unlock." : "Lock editing for the performance");
    timeline_->refresh(); showSelection(); updatePlayback(); statusBar()->showMessage(c_.status);
}

void MainWindow::showSelection() {
    inspector_->refresh();
    moveTrackUp_->setEnabled(timeline_->selectedTrack > 0);
    moveTrackDown_->setEnabled(timeline_->selectedTrack + 1 < static_cast<int>(c_.project.show.tracks.size()));
    deleteTrack_->setEnabled(c_.project.show.tracks.size() > 1);
    const QSignalBlocker block(cues_); cues_->clearSelection();
    for (int i = 0; i < cues_->count(); ++i) if (cues_->item(i)->data(Qt::UserRole).toString() == timeline_->selectedMarker) { cues_->setCurrentRow(i); break; }
}

void MainWindow::updatePlayback() {
    refreshUpdate();
    const bool editable = c_.canEdit(false) && !c_.preflightLock;
    if (!editable && source_->active()) showSource();
    sourceButton_->setEnabled(editable && !mediaPool_->selectedAsset().isEmpty());
    const QString agentState = !mcp_.running() ? "Agent · off" : !mcp_.editingEnabled() ? "Agent · read only" : c_.canEdit(false) ? "Agent · editing" : "Agent · locked";
    setDot(agentButton_, !mcp_.running() ? QColor() : !mcp_.editingEnabled() ? theme::accent : c_.canEdit(false) ? theme::success : theme::warning);
    setState(agentButton_, agentState, "Connect an agent to help build this show through MCP");
    const int remotes = remote_.clients();
    remoteButton_->setText(remote_.running() && remotes ? QString("Remote · %1").arg(remotes) : "Remote");
    setDot(remoteButton_, remote_.running() ? theme::success : QColor());
    setState(remoteButton_, !remote_.running() ? "Remote · off" : remotes ? QString("Remote · %1 connected").arg(remotes) : "Remote · on",
        "Run playback from a phone or tablet on this network");
    exportPackageAction_->setEnabled(c_.canEdit(false));
    const bool outputsAvailable = !c_.showMode && !c_.busy;
    const QString outputsTip = c_.showMode ? "Leave show mode to open Outputs" : c_.busy ? "Wait for media preparation to finish" :
        "Inspect outputs or choose the program display. Stop all playback before changing connections.";
    const bool midiMissing = c_.needsMidi() && !c_.midi.connected() && c_.midiDestination().isEmpty();
    outputsButton_->setEnabled(outputsAvailable);
    setDot(outputsButton_, midiMissing ? theme::warning : c_.device.running() ? theme::success : QColor());
    setState(outputsButton_, midiMissing ? "Outputs · MIDI needed" : c_.device.running() ? "Outputs · audio connected" : "Outputs", outputsTip);
    const bool open = outputOpen();
    // The screen icon turns green while the audience sees the program.
    if (showOutputButton_->property("open").toBool() != open || showOutputButton_->property("open").isNull()) {
        showOutputButton_->setProperty("open", open);
        showOutputButton_->setIcon(theme::icon(theme::Icon::Display, open ? theme::success : theme::secondary));
    }
    showOutputButton_->setText(open ? " Close show output" : " Open show output");
    showOutputButton_->setAccessibleName(open ? "Close show output" : "Open show output");
    if (open) showOutputButton_->setToolTip("Close the fullscreen show output on “" + outputScreen_.name + "”");
    else if (const auto screens = QGuiApplication::screens(); !screens.isEmpty()) {
        QScreen* target = screens.value(defaultOutputScreen());
        showOutputButton_->setToolTip(target == screen() ? "Open the fullscreen show output over the editor; connect a second display to keep the editor visible"
            : "Open the fullscreen show output on “" + target->name() + "”");
    }
    outputsAction_->setEnabled(outputsAvailable); outputsAction_->setToolTip(outputsTip);
    const State state = c_.transport.state(); const bool playing = state == State::Playing;
    clock_->setText(timecode(c_.position(), c_.project.fps));
    const QString label = state == State::Playing ? "PLAYING" : state == State::Held ? "HOLDING" : state == State::Paused ? "PAUSED" : state == State::Ended ? "ENDED" : "STOPPED";
    const QColor stateColor = state == State::Playing ? theme::success : state == State::Held ? theme::warning : state == State::Paused ? theme::accent : theme::muted;
    state_->setText(QString("<span style='color:%1;'>●</span>&nbsp;<span style='color:%1; font-weight:600;'>%2</span>").arg(theme::css(stateColor), label));
    state_->setAccessibleName(label);
    // Operator readout: the next cue and the time left in the show.
    const Frame now = c_.position(); const Marker* upcoming = c_.nextCue();
    next_->setText(QString("<span style='color:%1;'>Next</span>&nbsp;&nbsp;").arg(theme::css(theme::muted)) +
        (upcoming ? QString("%1 %2 · in %3").arg(theme::cueImage(upcoming->hold, upcoming->sends()), QString::fromStdString(upcoming->name).toHtmlEscaped(), countdown(upcoming->time - now))
                  : QString("<span style='color:%1;'>No further cues</span>").arg(theme::css(theme::muted))) +
        QString("<span style='color:%1;'>&nbsp;&nbsp;&nbsp;·&nbsp;&nbsp;&nbsp;%2 left</span>").arg(theme::css(theme::muted), countdown(c_.project.show.duration - now)));
    // The symbol is an image, so screen readers get words instead.
    const QString nextName = (upcoming ? QString("Next: %1, %2, in %3").arg(QString::fromStdString(upcoming->name), Timeline::cueSummary(*upcoming), countdown(upcoming->time - now)) : QString("No further cues")) +
        ", " + countdown(c_.project.show.duration - now) + " left";
    if (next_->accessibleName() != nextName) next_->setAccessibleName(nextName);
    const QString playLabel = playing ? "Pause" : state == State::Held ? "Continue" : "Play";
    if (play_->text() != " " + playLabel || play_->icon().isNull()) { play_->setText(" " + playLabel); play_->setAccessibleName(playLabel); play_->setIcon(theme::icon(playing ? theme::Icon::Pause : theme::Icon::Play, QColor("#0d1217"), 14)); }
    QString async = c_.transport.asyncVoices() ? QString(" · %1 async playing").arg(c_.transport.asyncVoices()) : "";
    health_->setText((c_.device.running() ? QString("%1 ch · 48 kHz").arg(c_.device.channels()) : "Audio · connects on Play") + async +
        (c_.needsMidi() ? (c_.midi.connected() ? " · MIDI connected" : c_.midiDestination().isEmpty() ? " · MIDI needs a device" : " · MIDI reconnects on Play") : "") +
        (c_.transport.clipped() ? " · CLIPPING" : "") + (c_.device.underruns() ? QString(" · %1 underruns").arg(c_.device.underruns()) : "") +
        (c_.transport.bufferWaits() ? QString(" · %1 audio waits").arg(c_.transport.bufferWaits()) : "") +
        (c_.transport.audioGaps() ? QString(" · %1 audio gaps").arg(c_.transport.audioGaps()) : "") +
        (c_.transport.readRetries() ? QString(" · %1 disk retries").arg(c_.transport.readRetries()) : "") +
        (c_.lateFrames ? QString(" · %1 video waits").arg(c_.lateFrames) : ""));
    health_->setToolTip(c_.device.running() ? "Audio: " + c_.audioName + "\nMIDI: " + (c_.midi.connected() ? c_.midi.name() : c_.needsMidi() ? "Choose a destination in Outputs" : "Not needed for this show") : "Play connects your remembered audio interface, or your default speakers on first use.");
    // The banner under the program only appears when there is something to act on.
    const bool problem = state != State::Held && !c_.playbackProblem.isEmpty();
    QString hint;
    if (state == State::Held) {
        const int index = c_.transport.heldMarker(); const QString media = c_.missingMediaWarning();
        hint = "Ⅱ  " + (index >= 0 && static_cast<std::size_t>(index) < c_.project.show.markers.size() ? QString::fromStdString(c_.project.show.markers[index].name) : "Hold") + "  ·  Space to continue" + async +
            // A hold must not hide a problem: missing media keeps its own line next to any other.
            (media.isEmpty() ? QString() : "  ·  ⚠  " + media) +
            (c_.playbackProblem.isEmpty() || c_.playbackProblem == media ? QString() : "  ·  ⚠  " + c_.playbackProblem);
    } else if (problem) hint = "⚠  " + c_.playbackProblem + (c_.showMode ? " Leave Show mode to change Outputs." : "");
    else if (c_.project.show.clips.empty() && c_.project.show.markers.empty()) hint = "Import media with + in Media or drop files here, or add a Text clip. Play uses your speakers automatically.";
    else if (c_.showMode) hint = "Space: play / pause  ·  Escape twice: Stop All";
    hint_->setText(hint); hint_->setVisible(!hint.isEmpty() && !source_->active());
    setSheet(hint_, state == State::Held ? QString("color: %1; font-weight: 600;").arg(theme::css(theme::warning)) :
        problem ? QString("color: #ffd7d2; background: %1; border-radius: 4px; padding: 6px 8px;").arg(theme::css(theme::dangerDim)) :
        QString("color: %1;").arg(theme::css(theme::muted)));
    setSheet(health_, QString("color: %1; font-size: 11px;").arg(theme::css(c_.transport.clipped() || c_.device.underruns() || c_.transport.bufferWaits() || c_.transport.audioGaps() || c_.transport.readRetries() || c_.lateFrames ? theme::warning : theme::muted)));
    inspector_->updatePlayback();
    mediaPool_->setEditingEnabled(editable);
    const auto picture = c_.compose(); preview_->setPicture(picture); if (output_) output_->setPicture(picture);
}

// The update button is the only unprompted notice. A live show hides it: nothing may distract, and a dialog would take Space.
void MainWindow::refreshUpdate() {
    const bool live = isLive();
    updateAction_->setEnabled(!live);
    const auto& release = updates_.available();
    updateButton_->setVisible(release && !updates_.skipped() && !live);
    if (!release) return;
    const QString version = release->label, label = "Update to " + version;
    if (updateButton_->text() == label) return;
    updateButton_->setText(label); setState(updateButton_, label, "SimpleAVShow " + version + " is available. Click to see what is new.");
}

void MainWindow::dragEnterEvent(QDragEnterEvent* event) {
    if (event->mimeData()->hasUrls() && c_.canEdit(false)) event->acceptProposedAction();
}

void MainWindow::dropEvent(QDropEvent* event) {
    QStringList paths;
    for (const auto& url : event->mimeData()->urls()) if (url.isLocalFile()) paths << url.toLocalFile();
    if (paths.isEmpty()) return;
    event->acceptProposedAction();
    // A dropped show opens; anything else imports into the media library.
    if (paths.size() == 1 && (paths[0].endsWith(".savshow", Qt::CaseInsensitive) || isProjectPackage(paths[0])))
        replaceShow([this, path = paths[0]](bool discardAutosave) { openPath(path, discardAutosave); });
    else importPaths(paths);
}

bool MainWindow::isLive() const {
    const State state = c_.effectiveState();
    return c_.showMode || c_.playInFlight() || state == State::Playing || state == State::Held || c_.transport.asyncVoices() > 0;
}

void MainWindow::closeEvent(QCloseEvent* event) {
    if (c_.busy) { c_.report("Wait for media preparation to finish before closing"); event->ignore(); return; }
    inspector_->commit(); // Closing must not decide about unsaved changes before typed text is applied.
    bool confirmedLiveStop = false;
    // Quitting mid-performance must be deliberate; Cancel is the default so Space or Enter keeps the show running.
    if (isLive()) {
        QMessageBox box(QMessageBox::Warning, "Show is running", c_.showMode ? "Show mode is active." : "Playback is active.",
            QMessageBox::Cancel, this);
        box.setInformativeText("Quitting stops all audio, scheduled cues, and the program output.");
        auto* quit = box.addButton("Stop and quit", QMessageBox::DestructiveRole);
        box.setDefaultButton(QMessageBox::Cancel); box.exec();
        if (box.clickedButton() != quit) { event->ignore(); return; }
        confirmedLiveStop = true;
        if (c_.busy) { c_.report("Wait for media preparation to finish before closing"); event->ignore(); return; }
    }
    bool discardAutosave = false;
    const bool discarded = checkDiscard(discardAutosave), started = !confirmedLiveStop && isLive();
    if (started) c_.report("Quit cancelled because playback or Show mode became active.");
    if (!discarded || c_.busy || started) { event->ignore(); return; }
    if (discardAutosave) c_.discardAutosave();
    if (agentChat_) agentChat_->shutdown();
    c_.stopAll(); event->accept();
}

bool MainWindow::eventFilter(QObject* object, QEvent* event) {
    if (event->type() != QEvent::KeyPress || !isVisible()) return QMainWindow::eventFilter(object, event);
    auto* key = static_cast<QKeyEvent*>(event); auto* widget = qobject_cast<QWidget*>(object);
    if (!widget || (widget->window() != this && widget->window() != outputWindow_)) return QMainWindow::eventFilter(object, event);
    auto isEditableWidget = [](QWidget* w) {
        if (!w) return false;
        auto* le = qobject_cast<QLineEdit*>(w);
        auto* te = qobject_cast<QTextEdit*>(w);
        auto* pe = qobject_cast<QPlainTextEdit*>(w);
        auto* cb = qobject_cast<QComboBox*>(w);
        const bool activeCombo = cb && (cb->isEditable() || (cb->view() && cb->view()->isVisible()));
        return (le && !le->isReadOnly()) || (te && !te->isReadOnly()) ||
            (pe && !pe->isReadOnly()) || qobject_cast<QAbstractSpinBox*>(w) || activeCombo;
    };
    QWidget* focusWidget = QApplication::focusWidget();
    // Check both the event target and current focus widget so keys ignored by an editable field
    // (such as Escape in QPlainTextEdit) do not become global Stop All when propagated to a parent.
    const bool editing = isEditableWidget(widget) || isEditableWidget(focusWidget);
    // Keep Space and Backspace/Delete inside the Agent Chat drawer (transcript, logs, permission
    // cards, buttons) from accidentally toggling live playback or deleting selected timeline clips.
    // Let child controls inside the drawer handle them first; if ignored and propagated up to the
    // Agent Chat panel boundary, consume them there so they never bubble out to MainWindow.
    const bool focusInAgentChat = agentChat_ && focusWidget && (focusWidget == agentChat_ || agentChat_->isAncestorOf(focusWidget));
    const bool targetInAgentChat = agentChat_ && (widget == agentChat_ || agentChat_->isAncestorOf(widget));
    // Outside Show mode Escape is Stop All unless it cancels a field edit. In Show mode a stray press
    // must not end the performance: two presses within 600 ms stop everything (the button still takes one click).
    if (key->key() == Qt::Key_Escape && !key->isAutoRepeat() && (c_.showMode || !editing)) {
        if (!c_.showMode) { c_.stopAll(); return true; }
        if (escape_.isValid() && !escape_.hasExpired(600)) { escape_.invalidate(); c_.stopAll(); }
        else { escape_.start(); c_.report("Press Escape again to Stop All."); }
        return true;
    }
    const bool isTransportSpace = key->key() == Qt::Key_Space && key->modifiers() == Qt::NoModifier;
    const bool isDeleteKey = key->key() == Qt::Key_Delete || key->key() == Qt::Key_Backspace;
    if ((isTransportSpace || isDeleteKey) && (targetInAgentChat || focusInAgentChat)) {
        // Consume at the panel boundary (or above it if Qt already propagated out) so ignored
        // keypresses on chat buttons/transcripts never reach timeline deletion or playback toggle.
        if (widget == agentChat_ || !targetInAgentChat) return true;
        return QMainWindow::eventFilter(object, event);
    }
    if (isTransportSpace && !editing) { if (!key->isAutoRepeat()) c_.toggle(); return true; }
    // Managing media must never accidentally delete a selected timeline clip.
    if (isDeleteKey && !editing && (mediaPool_->isAncestorOf(widget) || monitors_->isAncestorOf(widget))) return true;
    if (isDeleteKey && !editing && !qobject_cast<QTableWidget*>(widget)) { if (!key->isAutoRepeat()) deleteSelection(); return true; }
    return QMainWindow::eventFilter(object, event);
}
}
