#include "app/MainWindow.h"
#include "app/Fields.h"
#include "app/Inspector.h"
#include "app/MediaPool.h"
#include "app/Settings.h"
#include "app/SourceMonitor.h"
#include "app/Theme.h"
#include <QFileDialog>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QLabel>
#include <QListWidget>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QPainter>
#include <QPushButton>
#include <QScreen>
#include <QSignalBlocker>
#include <QSlider>
#include <QStackedWidget>
#include <QStatusBar>
#include <QTabWidget>
#include <QVBoxLayout>
#include <tuple>

namespace sav {
namespace {
class SourceName : public QLabel {
protected:
    void paintEvent(QPaintEvent*) override {
        QPainter painter(this); painter.setPen(theme::text);
        painter.drawText(rect(), Qt::AlignVCenter | Qt::AlignLeft, fontMetrics().elidedText(text(), Qt::ElideMiddle, width()));
    }
};
}

McpHost MainWindow::mcpHost() {
    McpHost host;
    host.displayStatus = [this] {
        QJsonArray screens;
        const auto list = QGuiApplication::screens();
        for (int i = 0; i < list.size(); ++i) {
            screens.append(QJsonObject{{"index", i}, {"name", list[i]->name()},
                {"width", list[i]->size().width()}, {"height", list[i]->size().height()},
                {"is_editor", list[i] == screen()}});
        }
        return QJsonObject{{"screens", screens}, {"remembered_screen", settings::outputScreen()},
            {"output_open", outputOpen()},
            {"output_screen", outputScreen_.name}};
    };
    host.openDisplay = [this](const QString& screenName, bool allowCoverEditor, QString& error) {
        const auto list = QGuiApplication::screens();
        int matchedIndex = -1;
        int matchCount = 0;
        for (int i = 0; i < list.size(); ++i) {
            if (list[i]->name() == screenName) {
                matchedIndex = i;
                ++matchCount;
            }
        }
        if (matchCount == 0) {
            error = "Display not found: " + screenName;
            return false;
        }
        if (matchCount > 1) {
            error = QString("Multiple displays share the name “%1”; choose the display from the arrow beside Open show output").arg(screenName);
            return false;
        }
        if (list[matchedIndex] == screen() && !allowCoverEditor) {
            error = "That screen currently shows the editor. Choose another display or pass allow_cover_editor: true.";
            return false;
        }
        openOutput(matchedIndex, false);
        return outputOpen();
    };
    host.closeDisplay = [this] { closeOutput(); };
    host.remoteStatus = [this] {
        return QJsonObject{{"available", true}, {"running", remote_.running()},
            {"port", remote_.running() ? static_cast<int>(remote_.port()) : settings::remotePort()},
            {"clients", remote_.clients()}, {"has_network", !remote_.links().isEmpty()}};
    };
    host.configureRemote = [this](bool enable, int port, bool changeKey, QString& error) {
        const quint16 targetPort = port >= 1024 && port <= 65535
            ? static_cast<quint16>(port)
            : static_cast<quint16>(remote_.running() ? remote_.port() : settings::remotePort());
        return remote_.reconfigure(enable, targetPort, changeKey, error);
    };
    host.selectItem = [this](int track, const QString& clipId, const QString& markerId) {
        if (!timeline_) return;
        if (!clipId.isEmpty()) timeline_->selectClip(clipId);
        else if (!markerId.isEmpty()) timeline_->selectMarker(markerId);
        else if (track >= 0 && track < static_cast<int>(c_.project.show.tracks.size())) {
            timeline_->selectTrack(track);
            showSelection();
        }
    };
    host.currentSelection = [this] {
        return QJsonObject{{"selected_track", timeline_ ? timeline_->selectedTrack : -1},
            {"selected_clip", timeline_ ? timeline_->selectedClip : QString()},
            {"selected_marker", timeline_ ? timeline_->selectedMarker : QString()}};
    };
    return host;
}

void MainWindow::buildMenus() {
    auto* file = menuBar()->addMenu("File");
    file->setToolTipsVisible(true);
    file->addAction("New show", QKeySequence::New, this, [this] {
        replaceShow([this](bool discardAutosave) {
            if (discardAutosave) c_.discardAutosave();
            c_.replace(newProject());
        });
    });
    file->addAction("Open…", QKeySequence::Open, this, [this] {
        replaceShow([this](bool discardAutosave) {
            const quint64 revision = c_.projectRevision();
            const auto path = QFileDialog::getOpenFileName(this, "Open show", {}, "SimpleAVShow (*.savshow *.savshow.autosave *.savpack);;Show packages (*.savpack)");
            if (!path.isEmpty() && unchangedSince(revision, "Open")) openPath(path, discardAutosave);
        });
    });
    recentMenu_ = file->addMenu("Open recent");
    recentMenu_->setObjectName("recentMenu");
    rebuildRecentMenu();
    file->addAction("Save", QKeySequence::Save, this, [this] { save(); });
    file->addAction("Save as…", QKeySequence::SaveAs, this, [this] { save(true); });
    exportPackageAction_ = file->addAction("Export package…", this, &MainWindow::exportPackage);
    exportPackageAction_->setObjectName("exportPackageAction");
    exportPackageAction_->setToolTip("Copy this show and all media library items into a portable .savpack file");
    file->addSeparator(); file->addAction("Open demonstration", this, [this] {
        replaceShow([this](bool discardAutosave) {
            if (discardAutosave) c_.discardAutosave();
            c_.replace(demoProject(), {}, true, {}, demoName);
        });
    });
    file->addSeparator(); file->addAction("Import media…", QKeySequence("Ctrl+I"), this, &MainWindow::importMedia);
    file->addAction("Relink missing media…", this, [this] { relinkMedia(); });
    auto* edit = menuBar()->addMenu("Edit");
    edit->addAction("Undo", QKeySequence::Undo, &c_, &Controller::undo);
    edit->addAction("Redo", QKeySequence::Redo, &c_, &Controller::redo);
    edit->addAction("Delete selected clip / cue", this, &MainWindow::deleteSelection);
    edit->addSeparator();
    edit->addAction("Copy clip", QKeySequence::Copy, this, [this] {
        if (const auto* clip = selectedClip()) {
            if (clip->track < 0 || static_cast<std::size_t>(clip->track) >= c_.project.show.tracks.size()) return;
            // Paste binds audio by asset; holding it here would keep a replaced show's media open.
            clipboard_ = *clip; clipboard_->audio.reset();
            clipboardVisual_ = c_.project.show.tracks[clip->track].visual;
            c_.report("Copied clip. Paste places it at the playhead on the selected track.");
        }
    });
    edit->addAction("Paste clip at playhead", QKeySequence::Paste, this, [this] {
        if (!clipboard_ || !c_.canEdit()) return;
        const int targetTrack = timeline_->selectedTrack;
        if (targetTrack < 0 || static_cast<std::size_t>(targetTrack) >= c_.project.show.tracks.size()) return;
        if (c_.project.show.tracks[targetTrack].visual != clipboardVisual_) { c_.report("Choose a compatible picture or audio track before pasting"); return; }
        if (!clipboard_->assetId.empty() && !c_.project.assets.contains(QString::fromStdString(clipboard_->assetId))) {
            c_.report("The copied clip's media asset is no longer in this show"); return;
        }
        Clip clip = *clipboard_; clip.id = newId().toStdString(); clip.link.clear(); clip.track = targetTrack; clip.start = c_.position();
        if (c_.edit([=](Project& p) { p.show.clips.push_back(clip); })) timeline_->selectClip(QString::fromStdString(clip.id));
    });
    edit->addAction("Duplicate clip", QKeySequence("Ctrl+D"), this, [this] {
        const auto* clip = selectedClip(); if (!clip || !c_.canEdit()) return;
        Clip copy = *clip; copy.id = newId().toStdString(); copy.link.clear(); copy.start = clip->end();
        if (c_.edit([=](Project& p) { p.show.clips.push_back(copy); })) timeline_->selectClip(QString::fromStdString(copy.id));
    });
    edit->addAction("Split clip at playhead", QKeySequence("Ctrl+B"), this, &MainWindow::splitClip);
    edit->addAction("Split clips at selected cue", QKeySequence("Ctrl+Shift+B"), this, &MainWindow::splitAtCue);
    edit->addAction("Unlink clip", this, [this] {
        const auto* clip = selectedClip(); if (!clip || clip->link.empty() || !c_.canEdit()) { if (clip && clip->link.empty()) c_.report("This clip is not linked"); return; }
        const auto link = clip->link;
        if (c_.edit([=](Project& p) { for (auto& c : p.show.clips) if (c.link == link) c.link.clear(); })) c_.report("Picture and sound now move independently");
    });
    for (const auto& [label, keys, step] : std::initializer_list<std::tuple<const char*, const char*, int>>{
            {"Nudge left one frame", "Alt+Left", -1}, {"Nudge right one frame", "Alt+Right", 1},
            {"Nudge left one second", "Alt+Shift+Left", -1000}, {"Nudge right one second", "Alt+Shift+Right", 1000}})
        edit->addAction(label, QKeySequence(keys), this, [this, step] { nudge(step); });
    edit->addSeparator();
    edit->addAction("Insert time at playhead…", this, [this] { timeline_->editTime(Timeline::TimeEdit::Insert, c_.position()); });
    edit->addAction("Remove time at playhead…", this, [this] { timeline_->editTime(Timeline::TimeEdit::Remove, c_.position()); });
    edit->addAction("Close gap at playhead…", this, [this] { timeline_->editTime(Timeline::TimeEdit::CloseGap, c_.position()); });
    auto* playback = menuBar()->addMenu("Playback");
    playback->addAction("Previous cue", QKeySequence("Ctrl+Left"), this, [this] { jumpToCue(false); });
    playback->addAction("Next cue", QKeySequence("Ctrl+Right"), this, [this] { jumpToCue(true); });
    auto* project = menuBar()->addMenu("Project");
    project->setToolTipsVisible(true);
    project->addAction("Project settings…", this, &MainWindow::projectSettings);
    auto* agentAction = project->addAction("Agent collaboration…", this, &MainWindow::agentSettings);
    agentAction->setObjectName("agentCollaborationAction");
    agentChatAction_ = project->addAction("Agent chat", QKeySequence("Ctrl+Shift+A"), this, &MainWindow::setAgentChatVisible);
    agentChatAction_->setObjectName("agentChatAction");
    agentChatAction_->setCheckable(true);
    auto* remoteAction = project->addAction("Phone remote…", this, &MainWindow::remoteSettings);
    remoteAction->setObjectName("remoteControlAction");
    outputsAction_ = project->addAction("Outputs…", this, &MainWindow::outputSettings);
    outputsAction_->setObjectName("outputSettingsAction");
    project->addSeparator();
    addPictureTrack_ = project->addAction("Add picture track", this, [this] { addTrack(true); });
    addPictureTrack_->setToolTip("For images, video and text, in front of the other picture tracks");
    addAudioTrack_ = project->addAction("Add audio track", this, [this] { addTrack(false); });
    addAudioTrack_->setToolTip("Plays on outputs 1 and 2 until you change its routing");
    moveTrackUp_ = project->addAction("Move track up", this, [this] { inspector_->commit(); timeline_->moveSelectedTrack(timeline_->selectedTrack - 1); });
    moveTrackDown_ = project->addAction("Move track down", this, [this] { inspector_->commit(); timeline_->moveSelectedTrack(timeline_->selectedTrack + 1); });
    deleteTrack_ = project->addAction("Delete selected track…", this, &MainWindow::deleteTrack);
    auto* help = menuBar()->addMenu("Help");
    updateAction_ = help->addAction("Check for updates…", this, [this] {
        manualUpdateCheck_ = true; statusBar()->showMessage("Checking for updates…"); updates_.check();
    });
    updateAction_->setObjectName("checkUpdatesAction");
    auto* automaticUpdates = help->addAction("Check for updates automatically"); automaticUpdates->setObjectName("automaticUpdatesAction");
    automaticUpdates->setCheckable(true); automaticUpdates->setChecked(UpdateChecker::automatic());
    connect(automaticUpdates, &QAction::toggled, this, [](bool on) { UpdateChecker::setAutomatic(on); });
    help->addSeparator();
    help->addAction("About SimpleAVShow", this, [this] {
        QMessageBox::about(this, "About SimpleAVShow", QString(
            "<b>SimpleAVShow %1</b><p>Copyright © 2026 the SimpleAVShow contributors.</p>"
            "<p>This program is free software: you can redistribute it and/or modify it under the terms of the "
            "GNU General Public License as published by the Free Software Foundation, either version 3 of the License, "
            "or (at your option) any later version.</p>"
            "<p>This program is distributed in the hope that it will be useful, but <b>without any warranty</b>; without even "
            "the implied warranty of merchantability or fitness for a particular purpose. See the LICENSE file included "
            "with this program or <a href='https://www.gnu.org/licenses/gpl-3.0.html'>gnu.org/licenses</a>.</p>"
            "<p>Source code: <a href='https://github.com/SimpleAVL/simpleAVshow'>github.com/SimpleAVL/simpleAVshow</a>. "
            "Third-party notices are in the bundled licenses folder.</p>").arg(QCoreApplication::applicationVersion()));
    });
    help->addAction("Keyboard and playback rules", this, [this] {
        QMessageBox::information(this, "Operating SimpleAVShow",
            "Space: play / pause / resume a hold (outside text fields).\nEscape: Stop All, including async audio and video (press twice in Show mode).\nDelete: delete the selected clip or marker.\n\n"
            "Select a file in Media to preview it in Source. Check the output, then press Enter in the list to play or pause it.\nDrag it onto a compatible track or double-click to place it at the playhead.\n"
            "Drag a clip to move, or drag its edges to trim. Click the ruler to seek.\nAdd tracks with + Track and drag a track header to reorder it (Alt+Up / Alt+Down).\nUse the inspector to edit routing, cues, transformations, and automation.\n\n"
            "Holds and manual pauses leave running async audio and video playing.\nA seek inside an active async clip preserves its source position.\nA seek outside that clip stops it. Seeking alone sends no cues.\n\n"
            "Guide and Click outputs start disconnected. Route them in the track inspector.\nShow mode locks editing and timeline seeks. Use Stop All before editing.\n"
            "At the end of the project, playback and async media stop.\n\nRehearse the full show on the show machine before a performance.");
    });
}

QWidget* MainWindow::buildTopBar() {
    // Top bar: the show on the left, global connections and Show mode on the right. Each button shows its
    // state with a colored dot; the tooltip carries the detail.
    auto* top = new QWidget; auto* bar = new QHBoxLayout(top); bar->setContentsMargins(16, 7, 12, 7); bar->setSpacing(4);
    projectLabel_ = new QLabel; projectLabel_->setObjectName("projectTitle"); projectLabel_->setTextFormat(Qt::RichText);
    projectLabel_->setToolTip("Project settings: picture size, frame rate and duration");
    connect(projectLabel_, &QLabel::linkActivated, this, &MainWindow::projectSettings);
    bar->addWidget(projectLabel_); bar->addStretch();
    updateButton_ = button(QString(), bar, "updateButton", "ghost");
    updateButton_->setIcon(theme::dot(theme::accent)); updateButton_->hide();
    connect(updateButton_, &QPushButton::clicked, this, &MainWindow::showUpdate);
    connect(&updates_, &UpdateChecker::changed, this, &MainWindow::refreshUpdate);
    connect(&updates_, &UpdateChecker::checked, this, &MainWindow::updateChecked);
    outputsButton_ = button("Outputs", bar, "outputSettingsButton", "ghost");
    connect(outputsButton_, &QPushButton::clicked, this, &MainWindow::outputSettings);
    remoteButton_ = button("Remote", bar, "remoteControlButton", "ghost");
    connect(remoteButton_, &QPushButton::clicked, this, &MainWindow::remoteSettings);
    agentButton_ = button("Agent", bar, "agentCollaborationButton", "ghost");
    connect(agentButton_, &QPushButton::clicked, this, &MainWindow::agentSettings);
    agentChatButton_ = button(" Agent chat", bar, "agentChatButton", "ghost"); agentChatButton_->setAccessibleName("Agent chat");
    agentChatButton_->setCheckable(true); agentChatButton_->setIcon(theme::icon(theme::Icon::Chat));
    agentChatButton_->setToolTip("Open the built-in ACP agent chat panel (Ctrl+Shift+A)");
    connect(agentChatButton_, &QPushButton::clicked, this, &MainWindow::setAgentChatVisible);
    bar->addSpacing(8);
    showButton_ = button(" Show mode", bar, "showModeButton", "ghost"); showButton_->setAccessibleName("Show mode"); showButton_->setCheckable(true);
    showButton_->setIcon(theme::icon(theme::Icon::Lock));
    connect(showButton_, &QPushButton::clicked, this, &MainWindow::requestShowMode);
    return top;
}

QWidget* MainWindow::buildLibrary() {
    auto* libraryPane = new QWidget; libraryPane->setObjectName("pane"); libraryPane->setAttribute(Qt::WA_StyledBackground);
    auto* libraryLayout = new QVBoxLayout(libraryPane); libraryLayout->setContentsMargins(0, 4, 0, 0);
    auto* tabs = new QTabWidget; tabs->tabBar()->setExpanding(false); libraryLayout->addWidget(tabs, 1);
    mediaPool_ = new MediaPool(c_); tabs->addTab(mediaPool_, "Media");
    connect(mediaPool_, &MediaPool::placeRequested, this, [this](const QString& id) { placeAsset(id, timeline_->selectedTrack, c_.position()); });
    cues_ = new QListWidget; tabs->addTab(cues_, "Cues");
    cues_->setToolTip("Click to select a cue; double-click to jump to it.\nPause symbol: holds. Play symbol: does not hold.\nSolid: sends MIDI, HTTP or OSC. Outlined: sends nothing.");
    theme::useTwoLineRows(cues_); cues_->setIconSize({16, 16});
    tabs->setStyleSheet("QTabBar::tab:first { margin-left: 12px; }");
    auto* import = button(QString(), nullptr, "importMediaButton", "ghost");
    import->setIcon(theme::icon(theme::Icon::Plus)); import->setToolTip("Import media… (Ctrl+I). You can also drop files on the window.");
    import->setFixedSize(26, 24); import->setAccessibleName("Import media"); tabs->setCornerWidget(import, Qt::TopRightCorner);
    connect(import, &QPushButton::clicked, this, &MainWindow::importMedia);
    connect(cues_, &QListWidget::itemClicked, this, [this](QListWidgetItem* item) { if (item->data(Qt::UserRole).isValid()) timeline_->selectMarker(item->data(Qt::UserRole).toString()); });
    connect(cues_, &QListWidget::itemDoubleClicked, this, [this](QListWidgetItem* item) {
        if (const auto* marker = c_.project.show.marker(item->data(Qt::UserRole).toString().toStdString())) c_.seek(marker->time);
    });
    libraryPane->setMinimumWidth(226);
    connect(tabs, &QTabWidget::currentChanged, this, [this](int index) { if (index != 0) showSource(); });
    return libraryPane;
}

QWidget* MainWindow::buildMonitors() {
    auto* previewPane = new QWidget; auto* previewLayout = new QVBoxLayout(previewPane); previewLayout->setContentsMargins(16, 8, 16, 12); previewLayout->setSpacing(8);
    auto* previewTop = new QHBoxLayout; previewTop->setSpacing(0);
    programButton_ = button("Program", previewTop, "programMonitorButton");
    programButton_->setToolTip("Show the timeline picture");
    sourceButton_ = button("Source", previewTop, "sourceMonitorButton");
    sourceButton_->setToolTip("Select an item in Media to preview the original source");
    for (auto* monitor : {programButton_, sourceButton_}) { theme::setRole(monitor, "ghost"); monitor->setCheckable(true); }
    programButton_->setChecked(true);
    previewTop->addSpacing(10);
    sourceName_ = new SourceName; sourceName_->setObjectName("sourceName"); sourceName_->setTextFormat(Qt::PlainText);
    sourceName_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    previewTop->addWidget(sourceName_, 1);
    // One click puts the program on the audience display; the arrow picks another display or opens Outputs.
    showOutputButton_ = button(" Open show output", previewTop, "showOutputButton", "ghost");
    connect(showOutputButton_, &QPushButton::clicked, this, &MainWindow::toggleOutput);
    showOutputMenuButton_ = button(QString(), previewTop, "showOutputMenuButton", "ghost");
    showOutputMenuButton_->setIcon(theme::icon(theme::Icon::ChevronDown)); showOutputMenuButton_->setFixedWidth(24); showOutputMenuButton_->setAccessibleName("Choose the audience display");
    showOutputMenuButton_->setToolTip("Choose the audience display"); showOutputMenuButton_->setStyleSheet("padding: 4px 0;");
    connect(showOutputMenuButton_, &QPushButton::clicked, this, &MainWindow::showOutputMenu); previewLayout->addLayout(previewTop);
    // Clicking the preview takes focus out of inspector fields, which applies what was typed there.
    monitors_ = new QStackedWidget; previewLayout->addWidget(monitors_, 1);
    preview_ = new ProgramView; preview_->setObjectName("programView"); preview_->setFocusPolicy(Qt::ClickFocus);
    monitors_->addWidget(preview_);
    source_ = new SourceMonitor(c_); monitors_->addWidget(source_);
    connect(mediaPool_, &MediaPool::previewRequested, this, &MainWindow::showSource);
    connect(mediaPool_, &MediaPool::playRequested, this, [this](const QString& id) {
        showSource(id);
        if (source_->active()) source_->togglePlayback();
    });
    connect(programButton_, &QPushButton::clicked, this, [this] { showSource(); });
    connect(sourceButton_, &QPushButton::clicked, this, [this] { showSource(mediaPool_->selectedAsset()); });
    connect(&c_, &Controller::returnToProgram, this, [this] { if (source_->active()) showSource(); });
    hint_ = new QLabel; hint_->setObjectName("programHint"); hint_->setWordWrap(true); previewLayout->addWidget(hint_);
    return previewPane;
}

QWidget* MainWindow::buildTimelinePane() {
    auto* lower = new QWidget; auto* lowerLayout = new QVBoxLayout(lower); lowerLayout->setContentsMargins(0, 0, 0, 0); lowerLayout->setSpacing(0);
    auto* tools = new QWidget; auto* toolLayout = new QHBoxLayout(tools); toolLayout->setContentsMargins(10, 5, 10, 5); toolLayout->setSpacing(4);
    auto* hold = button(" Cue", toolLayout, "addCueButton", "ghost");
    hold->setIcon(theme::icon(theme::Icon::Plus)); hold->setToolTip("Add a hold, MIDI, HTTP or OSC cue at the playhead");
    connect(hold, &QPushButton::clicked, this, &MainWindow::addMarker);
    auto* text = button(" Text", toolLayout, "addTextButton", "ghost");
    text->setIcon(theme::icon(theme::Icon::Plus)); text->setToolTip("Add a text clip at the playhead on a picture track");
    connect(text, &QPushButton::clicked, this, &MainWindow::addText);
    auto* track = button(" Track", toolLayout, "addTrackButton", "ghost");
    track->setIcon(theme::icon(theme::Icon::Plus)); track->setToolTip("Add a picture or audio track. Drag track headers to reorder them.");
    connect(track, &QPushButton::clicked, this, [this, track] { showTrackMenu(track->mapToGlobal(QPoint(0, track->height())), false); });
    toolLayout->addSpacing(6); toolLayout->addWidget(theme::hairlineWidget(true)); toolLayout->addSpacing(6);
    auto* snap = button("Snap", toolLayout, "snapButton", "ghost"); snap->setCheckable(true); snap->setChecked(true);
    snap->setToolTip("Snap clips and cues to edges, cues and the playhead");
    auto* follow = button("Follow", toolLayout, "followButton", "ghost"); follow->setCheckable(true); follow->setChecked(true);
    follow->setToolTip("Keep the playhead in view while playing");
    toolLayout->addStretch();
    auto* zoom = new QSlider(Qt::Horizontal); zoom->setRange(4, 160); zoom->setValue(22); zoom->setFixedWidth(120); toolLayout->addWidget(zoom);
    zoom->setToolTip("Zoom (Ctrl+wheel zooms at the cursor)");
    auto* fit = button(QString(), toolLayout, "zoomToFitButton", "ghost"); fit->setIcon(theme::icon(theme::Icon::Fit));
    fit->setFixedSize(28, 24); fit->setAccessibleName("Zoom to fit"); fit->setToolTip("Fit the whole show into the timeline");
    lowerLayout->addWidget(theme::hairlineWidget()); lowerLayout->addWidget(tools); lowerLayout->addWidget(theme::hairlineWidget());
    lowerLayout->addWidget(timeline_, 1);
    connect(zoom, &QSlider::valueChanged, timeline_, &Timeline::setZoom);
    // Blocking keeps a fitted zoom exact instead of re-applying the slider's rounded value.
    connect(timeline_, &Timeline::zoomChanged, zoom, [zoom](double value) { QSignalBlocker block(zoom); zoom->setValue(qRound(value)); });
    connect(fit, &QPushButton::clicked, timeline_, &Timeline::zoomToFit);
    connect(follow, &QPushButton::toggled, this, [this](bool on) { timeline_->follow = on; });
    connect(snap, &QPushButton::clicked, this, [this](bool checked) { timeline_->snapping = checked; });
    connect(timeline_, &Timeline::selectionChanged, this, &MainWindow::showSelection);
    connect(timeline_, &Timeline::selectionChanged, this, [this] { if (source_->active()) showSource(); });
    connect(timeline_, &Timeline::assetDropped, this, &MainWindow::placeAsset);
    connect(timeline_, &Timeline::trackMenuRequested, this, &MainWindow::showTrackMenu);
    connect(timeline_, &Timeline::splitAtCueRequested, this, &MainWindow::splitAtCue);
    connect(timeline_, &Timeline::splitAtPlayheadRequested, this, &MainWindow::splitClip);
    connect(timeline_, &Timeline::curvePropertyRequested, inspector_, &Inspector::showCurve);
    return lower;
}

QWidget* MainWindow::buildTransportBar() {
    // Transport: Play is the one primary action; Stop All sits apart so a hurried press cannot hit it.
    auto* transportBar = new QWidget; auto* controls = new QHBoxLayout(transportBar); controls->setContentsMargins(16, 9, 16, 9); controls->setSpacing(0);
    play_ = button(" Play", controls, "playButton", "primary"); play_->setMinimumSize(132, 32);
    play_->setToolTip("Play / Pause / Continue (Space)");
    connect(play_, &QPushButton::clicked, &c_, &Controller::toggle);
    controls->addSpacing(24);
    auto* stop = button(" Stop All", controls, "stopAllButton", "danger"); stop->setMinimumHeight(32);
    stop->setIcon(theme::icon(theme::Icon::Stop, theme::danger)); stop->setToolTip("Stop all audio and video, including async tracks (Escape; twice in Show mode)");
    connect(stop, &QPushButton::clicked, &c_, [this] { c_.stopAll(); });
    controls->addSpacing(20);
    clock_ = new QLabel; clock_->setObjectName("clock");
    clock_->setStyleSheet("font-family: 'Menlo', 'Consolas', monospace; font-size: 22px; letter-spacing: 1px;"); controls->addWidget(clock_);
    controls->addSpacing(14);
    state_ = new QLabel; state_->setMinimumWidth(92); state_->setTextFormat(Qt::RichText); controls->addWidget(state_);
    controls->addSpacing(14); controls->addWidget(theme::hairlineWidget(true)); controls->addSpacing(14);
    next_ = new QLabel; next_->setObjectName("nextCue"); next_->setStyleSheet("font-size: 13px;"); controls->addWidget(next_); controls->addStretch();
    health_ = new QLabel; health_->setObjectName("health"); controls->addWidget(health_);
    return transportBar;
}
}
