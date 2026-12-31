#include "app/MainWindow.h"
#include "app/AgentChatPanel.h"
#include "app/HttpCueEditor.h"
#include "app/SimpleAUHostSettings.h"
#include "app/MidiMessageEditor.h"
#include "app/Theme.h"
#include "media/AudioSources.h"
#include <limits>
#include <utility>
#include <QApplication>
#include <QAbstractItemView>
#include <QAbstractSpinBox>
#include <QCheckBox>
#include <QCloseEvent>
#include <QDesktopServices>
#include <QCollator>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFileDialog>
#include <QFileInfo>
#include <QTemporaryDir>
#include <QFocusEvent>
#include <QFormLayout>
#include <QFutureWatcher>
#include <QGroupBox>
#include <QDirIterator>
#include <QGuiApplication>
#include <QLocale>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QMimeData>
#include <QPlainTextEdit>
#include <QProgressBar>
#include <QProgressDialog>
#include <QPushButton>
#include <QClipboard>
#include <QJsonDocument>
#include <QScreen>
#include <QScrollArea>
#include <QScrollBar>
#include <QShortcut>
#include <QSignalBlocker>
#include <QSlider>
#include <QSpinBox>
#include <QSplitter>
#include <QStackedWidget>
#include <QStatusBar>
#include <QTableWidget>
#include <QTabWidget>
#include <QTextBrowser>
#include <QTextEdit>
#include <QToolButton>
#include <QVBoxLayout>
#include <QValidator>
#include <QtConcurrent>
#include <QDrag>
#include <QWindow>

namespace sav {
namespace {
class LibraryList : public QListWidget {
public:
    using QListWidget::QListWidget;
protected:
    void startDrag(Qt::DropActions) override {
        if (!currentItem()) return;
        const QString id = currentItem()->data(Qt::UserRole).toString();
        if (id.isEmpty()) return;
        auto* data = new QMimeData;
        data->setData("application/x-simpleavshow-asset", id.toUtf8());
        auto* drag = new QDrag(this); drag->setMimeData(data); drag->exec(Qt::CopyAction);
    }
};
QDoubleSpinBox* realSpin(double min, double max, double step, QWidget* parent = nullptr) {
    auto* box = new QDoubleSpinBox(parent); box->setRange(min, max); box->setDecimals(3); box->setSingleStep(step); box->setKeyboardTracking(false); return box;
}
// Times display as project timecode like the clock, and accept timecode, MM:SS, or plain seconds.
class TimeSpin : public QDoubleSpinBox {
public:
    TimeSpin(const double& fps, double min) : fps_(fps) {
        setRange(min, maxSeconds); setDecimals(3); setSingleStep(1); setKeyboardTracking(false);
        setToolTip("Timecode HH:MM:SS:FF. You can also type seconds (12.5), MM:SS, or MM:SS:FF.");
    }
protected:
    QString textFromValue(double value) const override { return timecode(frames(value), fps_); }
    double valueFromText(const QString& text) const override {
        // Leaving an unedited field must not round a sub-frame time to the displayed frame.
        if (text == textFromValue(value())) return value();
        return parseTime(text, fps_).value_or(value());
    }
    QValidator::State validate(QString& text, int&) const override {
        for (const QChar c : text) if (!c.isDigit() && c != ':' && c != '.' && !c.isSpace()) return QValidator::Invalid;
        const auto parsed = parseTime(text, fps_);
        return parsed && *parsed >= minimum() && *parsed <= maximum() ? QValidator::Acceptable : QValidator::Intermediate;
    }
private:
    const double& fps_;
};
QSpinBox* intSpin(int min, int max) { auto* box = new QSpinBox; box->setRange(min, max); box->setKeyboardTracking(false); return box; }
QPushButton* button(QString text, QLayout* layout = nullptr) {
    auto* b = new QPushButton(text); b->setCursor(Qt::PointingHandCursor); b->setFocusPolicy(Qt::TabFocus); // Reachable by Tab; clicks never steal focus from Space handling.
    if (layout) layout->addWidget(b); return b;
}
QFormLayout* formLayout() {
    auto* form = new QFormLayout; form->setLabelAlignment(Qt::AlignRight | Qt::AlignVCenter); form->setHorizontalSpacing(10); form->setVerticalSpacing(6);
    form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow); form->setContentsMargins(0, 0, 0, 0); return form;
}
void addFormRow(QFormLayout* form, const QString& label, QWidget* field) {
    auto* text = new QLabel(label); text->setProperty("tone", "secondary"); text->setMinimumWidth(64); text->setAlignment(Qt::AlignRight | Qt::AlignVCenter); form->addRow(text, field);
}
struct ProjectResult { Project project; QString error; };
struct MediaResult { std::vector<MediaAsset> assets; QStringList errors; };
class PackageProgress : public QProgressDialog {
public:
    using QProgressDialog::QProgressDialog;
    // Keep the modal wait alive until the worker completes, including Escape and window close.
    void reject() override {}
    void closeEvent(QCloseEvent* event) override { event->ignore(); }
};
}

MainWindow::MainWindow(QWidget* parent, const QUrl& releases) : QMainWindow(parent), mcp_(c_, this), remote_(c_, this), updates_(this, releases) {
    connect(&mcp_, &McpServer::aboutToEdit, this, &MainWindow::commitInspector);
    // Play never takes focus from the inspector, so commit what is typed there before playback locks editing.
    connect(&c_, &Controller::aboutToPlay, this, &MainWindow::commitInspector);
    McpHost host;
    host.displayStatus = [this] {
        QJsonArray screens;
        const auto list = QGuiApplication::screens();
        for (int i = 0; i < list.size(); ++i) {
            screens.append(QJsonObject{{"index", i}, {"name", list[i]->name()},
                {"width", list[i]->size().width()}, {"height", list[i]->size().height()},
                {"is_editor", list[i] == screen()}});
        }
        return QJsonObject{{"screens", screens}, {"remembered_screen", QSettings().value("display/screen").toString()},
            {"output_open", bool(outputWindow_ && outputWindow_->isVisible())},
            {"output_screen", outputScreen_}};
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
        return bool(outputWindow_ && outputWindow_->isVisible());
    };
    host.closeDisplay = [this] { closeOutput(); };
    host.remoteStatus = [this] {
        return QJsonObject{{"available", true}, {"running", remote_.running()},
            {"port", remote_.running() ? static_cast<int>(remote_.port()) : QSettings().value("remote/port", 48124).toInt()},
            {"clients", remote_.clients()}, {"has_network", !remote_.links().isEmpty()}};
    };
    host.configureRemote = [this](bool enable, int port, bool changeKey, QString& error) {
        const quint16 targetPort = port >= 1024 && port <= 65535
            ? static_cast<quint16>(port)
            : static_cast<quint16>(remote_.running() ? remote_.port() : QSettings().value("remote/port", 48124).toInt());
        return remote_.reconfigure(enable, targetPort, changeKey, error);
    };
    host.selectItem = [this](int track, const QString& clipId, const QString& markerId) {
        if (!timeline_) return;
        if (!clipId.isEmpty()) timeline_->selectClip(clipId);
        else if (!markerId.isEmpty()) timeline_->selectMarker(markerId);
        else if (track >= 0 && track < static_cast<int>(c_.project.show.tracks.size())) {
            timeline_->selectTrack(track);
            updateInspector();
        }
    };
    host.currentSelection = [this] {
        return QJsonObject{{"selected_track", timeline_ ? timeline_->selectedTrack : -1},
            {"selected_clip", timeline_ ? timeline_->selectedClip : QString()},
            {"selected_marker", timeline_ ? timeline_->selectedMarker : QString()}};
    };
    mcp_.setHost(std::move(host));
    remote_.showModeProblems = [this] { commitInspector(); return showModeProblems(); };
    setWindowTitle("SimpleAVShow"); resize(1440, 960); setMinimumSize(1100, 720);
    setStyleSheet(theme::styleSheet());
    auto* file = menuBar()->addMenu("File");
    file->setToolTipsVisible(true);
    file->addAction("New show", QKeySequence::New, this, [this] {
        quint64 confirmedRev = 0;
        bool shouldDiscardAutosave = false;
        if (!c_.canEdit() || !checkDiscard(&confirmedRev, false, &shouldDiscardAutosave)) return;
        if (!c_.canEdit() || c_.projectRevision() != confirmedRev) { c_.report("New show cancelled because the show changed."); return; }
        if (shouldDiscardAutosave) c_.discardAutosave();
        c_.replace(newProject());
    });
    file->addAction("Open…", QKeySequence::Open, this, [this] {
        quint64 confirmedRev = 0;
        bool shouldDiscardAutosave = false;
        if (!c_.canEdit() || !checkDiscard(&confirmedRev, false, &shouldDiscardAutosave)) return;
        const auto path = QFileDialog::getOpenFileName(this, "Open show", {}, "SimpleAVShow (*.savshow *.savshow.autosave *.savpack);;Show packages (*.savpack)");
        if (path.isEmpty()) return;
        if (!c_.canEdit() || c_.projectRevision() != confirmedRev) { c_.report("Open cancelled because the show changed while choosing a file."); return; }
        openPath(path, shouldDiscardAutosave);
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
        quint64 confirmedRev = 0;
        bool shouldDiscardAutosave = false;
        if (!c_.canEdit() || !checkDiscard(&confirmedRev, false, &shouldDiscardAutosave)) return;
        if (!c_.canEdit() || c_.projectRevision() != confirmedRev) { c_.report("Open demonstration cancelled because the show changed."); return; }
        if (shouldDiscardAutosave) c_.discardAutosave();
        c_.replace(demoProject(), {}, true);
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
    moveTrackUp_ = project->addAction("Move track up", this, [this] { commitInspector(); timeline_->moveSelectedTrack(timeline_->selectedTrack - 1); });
    moveTrackDown_ = project->addAction("Move track down", this, [this] { commitInspector(); timeline_->moveSelectedTrack(timeline_->selectedTrack + 1); });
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
            "Import media, then drag it from Media onto a compatible track.\nDrag a clip to move; drag its edges to trim. Click the ruler to seek.\nAdd tracks with + Track; drag a track header to reorder it (Alt+Up / Alt+Down).\nUse the inspector to edit routing, cues, transformations, and automation.\n\n"
            "Holds and manual pauses leave running async audio and video playing.\nA seek inside an active async clip preserves its source position.\nA seek outside that clip stops it. Seeking alone sends neither MIDI nor HTTP.\n\n"
            "Guide and Click outputs start disconnected. Route them in the track inspector.\nShow mode locks editing and timeline seeks. Use Stop All before editing.\n"
            "At the end of the project, playback and async media stop.\n\nRehearse the full show on the show machine before a performance.");
    });
    auto* root = new QWidget; auto* vertical = new QVBoxLayout(root); vertical->setContentsMargins(0, 0, 0, 0); vertical->setSpacing(0);
    // Top bar: the show on the left, global connections and Show mode on the right. Each button shows its
    // state with a colored dot; the tooltip carries the detail.
    auto* top = new QWidget; auto* bar = new QHBoxLayout(top); bar->setContentsMargins(16, 7, 12, 7); bar->setSpacing(4);
    projectLabel_ = new QLabel; projectLabel_->setObjectName("projectTitle"); projectLabel_->setTextFormat(Qt::RichText);
    projectLabel_->setToolTip("Project settings: title, picture size, frame rate and duration");
    connect(projectLabel_, &QLabel::linkActivated, this, &MainWindow::projectSettings);
    bar->addWidget(projectLabel_); bar->addStretch();
    updateButton_ = button(QString(), bar); updateButton_->setObjectName("updateButton"); theme::setRole(updateButton_, "ghost");
    updateButton_->setIcon(theme::dot(theme::accent)); updateButton_->hide();
    connect(updateButton_, &QPushButton::clicked, this, &MainWindow::showUpdate);
    connect(&updates_, &UpdateChecker::changed, this, &MainWindow::refreshUpdate);
    connect(&updates_, &UpdateChecker::checked, this, &MainWindow::updateChecked);
    outputsButton_ = button("Outputs", bar); outputsButton_->setObjectName("outputSettingsButton"); theme::setRole(outputsButton_, "ghost");
    connect(outputsButton_, &QPushButton::clicked, this, &MainWindow::outputSettings);
    remoteButton_ = button("Remote", bar);
    remoteButton_->setObjectName("remoteControlButton"); theme::setRole(remoteButton_, "ghost");
    connect(remoteButton_, &QPushButton::clicked, this, &MainWindow::remoteSettings);
    agentButton_ = button("Agent", bar);
    agentButton_->setObjectName("agentCollaborationButton"); theme::setRole(agentButton_, "ghost");
    connect(agentButton_, &QPushButton::clicked, this, &MainWindow::agentSettings);
    agentChatButton_ = button(" Agent chat", bar);
    agentChatButton_->setObjectName("agentChatButton"); agentChatButton_->setAccessibleName("Agent chat"); theme::setRole(agentChatButton_, "ghost");
    agentChatButton_->setCheckable(true); agentChatButton_->setIcon(theme::icon(theme::Icon::Chat));
    agentChatButton_->setToolTip("Open the built-in ACP agent chat panel (Ctrl+Shift+A)");
    connect(agentChatButton_, &QPushButton::clicked, this, &MainWindow::setAgentChatVisible);
    bar->addSpacing(8);
    showButton_ = button(" Show mode", bar); showButton_->setObjectName("showModeButton"); showButton_->setAccessibleName("Show mode"); showButton_->setCheckable(true);
    showButton_->setIcon(theme::icon(theme::Icon::Lock)); theme::setRole(showButton_, "ghost");
    connect(showButton_, &QPushButton::clicked, this, &MainWindow::requestShowMode);
    vertical->addWidget(top); vertical->addWidget(theme::hairlineWidget());
    workspaceSplit_ = new QSplitter(Qt::Horizontal); workspaceSplit_->setHandleWidth(1); vertical->addWidget(workspaceSplit_, 1);
    auto* split = new QSplitter(Qt::Vertical); split->setHandleWidth(1); workspaceSplit_->addWidget(split);
    auto* upper = new QSplitter(Qt::Horizontal); upper->setHandleWidth(1); split->addWidget(upper);
    auto* libraryPane = new QWidget; libraryPane->setObjectName("pane"); libraryPane->setAttribute(Qt::WA_StyledBackground);
    auto* libraryLayout = new QVBoxLayout(libraryPane); libraryLayout->setContentsMargins(0, 4, 0, 0);
    auto* tabs = new QTabWidget; tabs->tabBar()->setExpanding(false); libraryLayout->addWidget(tabs, 1);
    auto* mediaTab = new QWidget; auto* mediaLayout = new QVBoxLayout(mediaTab);
    mediaLayout->setContentsMargins(0, 8, 0, 0); mediaLayout->setSpacing(6);
    mediaSearch_ = new QLineEdit; mediaSearch_->setObjectName("mediaSearch");
    mediaSearch_->setPlaceholderText("Filter media…"); mediaSearch_->setClearButtonEnabled(true); mediaSearch_->setAccessibleName("Filter media");
    auto* mediaTools = new QVBoxLayout; mediaTools->setContentsMargins(12, 0, 12, 0); mediaTools->setSpacing(6); mediaLayout->addLayout(mediaTools);
    mediaTools->addWidget(mediaSearch_);
    auto* mediaControls = new QHBoxLayout; mediaControls->setContentsMargins(0, 0, 0, 0); mediaControls->setSpacing(4);
    mediaSort_ = new QComboBox; mediaSort_->setObjectName("mediaSort");
    mediaSort_->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    mediaSort_->setMinimumContentsLength(6);
    mediaSort_->setToolTip("Sort media library"); mediaSort_->setAccessibleName("Sort media library");
    mediaSort_->addItem("Name", "name");
    mediaSort_->addItem("Type", "type");
    mediaSort_->addItem("Duration", "duration");
    mediaSort_->addItem("Timeline", "timeline");
    mediaSort_->addItem("Usage", "usage");
    mediaSortDir_ = new QToolButton; mediaSortDir_->setObjectName("mediaSortDir");
    mediaSortDir_->setCursor(Qt::PointingHandCursor); mediaSortDir_->setFocusPolicy(Qt::TabFocus);
    mediaSortDir_->setFixedWidth(26); mediaSortDir_->setProperty("role", "ghost");
    mediaSortDir_->setStyleSheet("padding: 4px 0;");
    mediaFilter_ = new QComboBox; mediaFilter_->setObjectName("mediaFilter");
    mediaFilter_->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    mediaFilter_->setMinimumContentsLength(5);
    mediaFilter_->setToolTip("Filter media by type or status"); mediaFilter_->setAccessibleName("Filter media by type or status");
    mediaFilter_->addItem("All", "all");
    mediaFilter_->addItem("Audio", "audio");
    mediaFilter_->addItem("Video", "video");
    mediaFilter_->addItem("Image", "image");
    mediaFilter_->addItem("Used", "used");
    mediaFilter_->addItem("Unused", "unused");
    mediaFilter_->addItem("Offline", "offline");
    mediaControls->addWidget(mediaSort_, 1);
    mediaControls->addWidget(mediaSortDir_);
    mediaControls->addWidget(mediaFilter_, 1);
    mediaTools->addLayout(mediaControls);
    library_ = new LibraryList; library_->setObjectName("mediaLibrary"); library_->setDragEnabled(true);
    mediaLayout->addWidget(library_, 1);
    mediaEmpty_ = new QLabel("No matching media"); mediaEmpty_->setObjectName("mediaEmpty");
    mediaEmpty_->setAlignment(Qt::AlignCenter);
    mediaEmpty_->setProperty("tone", "muted");
    mediaEmpty_->setVisible(false);
    mediaLayout->addWidget(mediaEmpty_, 1);
    tabs->addTab(mediaTab, "Media");
    library_->setToolTip("Drag media onto a track, or double-click to place it at the playhead on the selected track.");
    cues_ = new QListWidget; tabs->addTab(cues_, "Cues");
    cues_->setToolTip("Click to select a cue; double-click to jump to it.");
    theme::useTwoLineRows(library_); theme::useTwoLineRows(cues_);
    tabs->setStyleSheet("QTabBar::tab:first { margin-left: 12px; }");
    auto* import = button(QString()); import->setObjectName("importMediaButton"); theme::setRole(import, "ghost");
    import->setIcon(theme::icon(theme::Icon::Plus)); import->setToolTip("Import media… (Ctrl+I). You can also drop files on the window.");
    import->setFixedSize(26, 24); import->setAccessibleName("Import media"); tabs->setCornerWidget(import, Qt::TopRightCorner);
    connect(import, &QPushButton::clicked, this, &MainWindow::importMedia);
    const QString savedSort = QSettings().value("media/sort", "name").toString();
    if (const int idx = mediaSort_->findData(savedSort); idx >= 0) mediaSort_->setCurrentIndex(idx);
    mediaSortDescending_ = QSettings().value("media/sortDescending", false).toBool();
    auto updateSortDirButton = [this] {
        mediaSortDir_->setText(mediaSortDescending_ ? "↓" : "↑");
        mediaSortDir_->setToolTip(mediaSortDescending_ ? "Descending order — click for ascending" : "Ascending order — click for descending");
        mediaSortDir_->setAccessibleName(mediaSortDescending_ ? "Descending order" : "Ascending order");
    };
    updateSortDirButton();
    connect(mediaSearch_, &QLineEdit::textChanged, this, [this] { refreshLibrary(); });
    connect(mediaSort_, &QComboBox::currentIndexChanged, this, [this] {
        QSettings().setValue("media/sort", mediaSort_->currentData().toString());
        refreshLibrary(true);
    });
    connect(mediaSortDir_, &QToolButton::clicked, this, [this, updateSortDirButton] {
        mediaSortDescending_ = !mediaSortDescending_;
        QSettings().setValue("media/sortDescending", mediaSortDescending_);
        updateSortDirButton();
        refreshLibrary(true);
    });
    connect(mediaFilter_, &QComboBox::currentIndexChanged, this, [this] { refreshLibrary(); });
    connect(library_, &QListWidget::itemDoubleClicked, this, [this](QListWidgetItem* item) {
        if (!item) return;
        const QString id = item->data(Qt::UserRole).toString();
        if (!id.isEmpty()) placeAsset(id, timeline_->selectedTrack, c_.position());
    });
    connect(cues_, &QListWidget::itemClicked, this, [this](QListWidgetItem* item) { if (item->data(Qt::UserRole).isValid()) timeline_->selectMarker(item->data(Qt::UserRole).toString()); });
    connect(cues_, &QListWidget::itemDoubleClicked, this, [this](QListWidgetItem* item) {
        for (const auto& m : c_.project.show.markers) if (m.id == item->data(Qt::UserRole).toString().toStdString()) c_.seek(m.time);
    });
    libraryPane->setMinimumWidth(210); upper->addWidget(libraryPane);
    auto* previewPane = new QWidget; auto* previewLayout = new QVBoxLayout(previewPane); previewLayout->setContentsMargins(16, 8, 16, 12); previewLayout->setSpacing(8);
    auto* previewTop = new QHBoxLayout; previewTop->setSpacing(0); previewTop->addWidget(theme::sectionTitle("Program")); previewTop->addStretch();
    // One click puts the program on the audience display; the arrow picks another display or opens Outputs.
    showOutputButton_ = button(" Open show output", previewTop); showOutputButton_->setObjectName("showOutputButton"); theme::setRole(showOutputButton_, "ghost");
    connect(showOutputButton_, &QPushButton::clicked, this, &MainWindow::toggleOutput);
    showOutputMenuButton_ = button(QString(), previewTop); showOutputMenuButton_->setObjectName("showOutputMenuButton"); theme::setRole(showOutputMenuButton_, "ghost");
    showOutputMenuButton_->setIcon(theme::icon(theme::Icon::ChevronDown)); showOutputMenuButton_->setFixedWidth(24); showOutputMenuButton_->setAccessibleName("Choose the audience display");
    showOutputMenuButton_->setToolTip("Choose the audience display"); showOutputMenuButton_->setStyleSheet("padding: 4px 0;");
    connect(showOutputMenuButton_, &QPushButton::clicked, this, &MainWindow::showOutputMenu); previewLayout->addLayout(previewTop);
    // Clicking the preview takes focus out of inspector fields, which applies what was typed there.
    preview_ = new ProgramView; preview_->setFocusPolicy(Qt::ClickFocus); previewLayout->addWidget(preview_, 1);
    hint_ = new QLabel; hint_->setObjectName("programHint"); hint_->setWordWrap(true); previewLayout->addWidget(hint_);
    upper->addWidget(previewPane);
    buildInspector(); upper->addWidget(inspectorScroll_); upper->setSizes({250, 780, 330});
    auto* lower = new QWidget; auto* lowerLayout = new QVBoxLayout(lower); lowerLayout->setContentsMargins(0, 0, 0, 0); lowerLayout->setSpacing(0);
    auto* tools = new QWidget; auto* toolLayout = new QHBoxLayout(tools); toolLayout->setContentsMargins(10, 5, 10, 5); toolLayout->setSpacing(4);
    auto* hold = button(" Cue", toolLayout); hold->setObjectName("addCueButton"); theme::setRole(hold, "ghost");
    hold->setIcon(theme::icon(theme::Icon::Plus)); hold->setToolTip("Add a hold, MIDI or HTTP cue at the playhead");
    connect(hold, &QPushButton::clicked, this, &MainWindow::addMarker);
    auto* text = button(" Text", toolLayout); text->setObjectName("addTextButton"); theme::setRole(text, "ghost");
    text->setIcon(theme::icon(theme::Icon::Plus)); text->setToolTip("Add a text clip at the playhead on a picture track");
    connect(text, &QPushButton::clicked, this, &MainWindow::addText);
    auto* track = button(" Track", toolLayout); track->setObjectName("addTrackButton"); theme::setRole(track, "ghost");
    track->setIcon(theme::icon(theme::Icon::Plus)); track->setToolTip("Add a picture or audio track. Drag track headers to reorder them.");
    connect(track, &QPushButton::clicked, this, [this, track] { showTrackMenu(track->mapToGlobal(QPoint(0, track->height())), false); });
    toolLayout->addSpacing(6); toolLayout->addWidget(theme::hairlineWidget(true)); toolLayout->addSpacing(6);
    auto* snap = button("Snap", toolLayout); snap->setObjectName("snapButton"); theme::setRole(snap, "ghost"); snap->setCheckable(true); snap->setChecked(true);
    snap->setToolTip("Snap clips and cues to edges, cues and the playhead");
    auto* follow = button("Follow", toolLayout); follow->setObjectName("followButton"); theme::setRole(follow, "ghost"); follow->setCheckable(true); follow->setChecked(true);
    follow->setToolTip("Keep the playhead in view while playing");
    toolLayout->addStretch();
    auto* zoom = new QSlider(Qt::Horizontal); zoom->setRange(4, 160); zoom->setValue(22); zoom->setFixedWidth(120); toolLayout->addWidget(zoom);
    zoom->setToolTip("Zoom (Ctrl+wheel zooms at the cursor)");
    auto* fit = button(QString(), toolLayout); fit->setObjectName("zoomToFitButton"); theme::setRole(fit, "ghost"); fit->setIcon(theme::icon(theme::Icon::Fit));
    fit->setFixedSize(28, 24); fit->setAccessibleName("Zoom to fit"); fit->setToolTip("Fit the whole show into the timeline");
    lowerLayout->addWidget(theme::hairlineWidget()); lowerLayout->addWidget(tools); lowerLayout->addWidget(theme::hairlineWidget());
    timeline_ = new Timeline(c_); lowerLayout->addWidget(timeline_, 1); split->addWidget(lower); split->setSizes({430, 420});
    agentChat_ = new AgentChatPanel(c_, mcp_, this);
    agentChat_->hide();
    workspaceSplit_->addWidget(agentChat_);
    workspaceSplit_->setStretchFactor(0, 1);
    workspaceSplit_->setStretchFactor(1, 0);
    connect(agentChat_, &AgentChatPanel::closeRequested, this, [this] { setAgentChatVisible(false); });
    connect(agentChat_, &AgentChatPanel::mcpSettingsRequested, this, &MainWindow::agentSettings);
    connect(agentChat_, &AgentChatPanel::aboutToEdit, this, &MainWindow::commitInspector);
    connect(zoom, &QSlider::valueChanged, timeline_, &Timeline::setZoom);
    // Blocking keeps a fitted zoom exact instead of re-applying the slider's rounded value.
    connect(timeline_, &Timeline::zoomChanged, zoom, [zoom](double value) { QSignalBlocker block(zoom); zoom->setValue(qRound(value)); });
    connect(fit, &QPushButton::clicked, timeline_, &Timeline::zoomToFit);
    connect(follow, &QPushButton::toggled, this, [this](bool on) { timeline_->follow = on; });
    connect(snap, &QPushButton::clicked, this, [this](bool checked) { timeline_->snapping = checked; });
    connect(timeline_, &Timeline::selectionChanged, this, &MainWindow::updateInspector);
    connect(timeline_, &Timeline::assetDropped, this, &MainWindow::placeAsset);
    connect(timeline_, &Timeline::trackMenuRequested, this, &MainWindow::showTrackMenu);
    connect(timeline_, &Timeline::curvePropertyRequested, this, [this](int property) { curveProperty_->setCurrentIndex(property); });
    // Transport: Play is the one primary action; Stop All sits apart so a hurried press cannot hit it.
    auto* transportBar = new QWidget; auto* controls = new QHBoxLayout(transportBar); controls->setContentsMargins(16, 9, 16, 9); controls->setSpacing(0);
    play_ = button(" Play", controls); play_->setObjectName("playButton"); theme::setRole(play_, "primary"); play_->setMinimumSize(132, 32);
    play_->setToolTip("Play / Pause / Continue (Space)");
    connect(play_, &QPushButton::clicked, &c_, &Controller::toggle);
    controls->addSpacing(24);
    auto* stop = button(" Stop All", controls); stop->setObjectName("stopAllButton"); theme::setRole(stop, "danger"); stop->setMinimumHeight(32);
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
    vertical->addWidget(theme::hairlineWidget()); vertical->addWidget(transportBar);
    setCentralWidget(root); statusBar()->setSizeGripEnabled(false);
    connect(&c_, &Controller::changed, this, &MainWindow::refresh);
    connect(&c_, &Controller::tick, this, &MainWindow::updatePlayback);
    connect(&c_, &Controller::message, this, [this](QString message) { statusBar()->showMessage(message); });
    connect(qApp, &QGuiApplication::screenRemoved, this, &MainWindow::screensChanged, Qt::QueuedConnection);
    connect(qApp, &QGuiApplication::screenAdded, this, &MainWindow::screensChanged, Qt::QueuedConnection);
    outputScreen_ = QSettings().value("display/screen").toString();
    setAcceptDrops(true);
    qApp->installEventFilter(this); refresh();
}

MainWindow::~MainWindow() {
    // ~QWidget closes the window, which moves focus and makes a focused inspector field emit editingFinished.
    // Its slots must not run on a MainWindow whose destructor has already run (Qt 6.12 asserts on it).
    for (auto* child : findChildren<QObject*>()) disconnect(child, nullptr, this, nullptr);
    // Destroy child widgets that hold references to mcp_/c_ before member destructors run.
    if (agentChat_) {
        agentChat_->shutdown();
        delete agentChat_;
        agentChat_ = nullptr;
    }
    mcp_.setHost({});
    mcp_.stop();
    remote_.stop();
}

void MainWindow::buildInspector() {
    auto* wrapper = new QWidget; wrapper->setObjectName("inspectorContent"); auto* layout = new QVBoxLayout(wrapper); layout->setContentsMargins(16, 10, 16, 16); layout->setSpacing(10);
    // The header names what is selected, colored like its track, instead of a generic "Inspector" title.
    inspectorTitle_ = new QLabel; inspectorTitle_->setObjectName("inspectorTitle"); inspectorTitle_->setTextFormat(Qt::RichText);
    // Long clip names wrap instead of widening the whole inspector.
    inspectorTitle_->setWordWrap(true); inspectorTitle_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    inspectorTitle_->setTextInteractionFlags(Qt::NoTextInteraction); layout->addWidget(inspectorTitle_);
    inspector_ = new QStackedWidget; layout->addWidget(inspector_, 1);
    // Track panel.
    auto* trackPage = new QWidget; auto* trackLayout = new QVBoxLayout(trackPage); trackLayout->setContentsMargins(0, 0, 0, 0);
    auto* trackForm = formLayout(); trackName_ = new QLineEdit; trackMute_ = new QCheckBox("Mute / hide track");
    trackAsync_ = new QCheckBox("Keep playing through pauses / holds");
    addFormRow(trackForm, "Name", trackName_); trackForm->addRow(trackMute_); trackForm->addRow(trackAsync_); trackLayout->addLayout(trackForm);
    trackAudio_ = new QGroupBox("Routing"); auto* audio = formLayout(); trackAudio_->setLayout(audio);
    trackGain_ = realSpin(0, 4, .05); trackPan_ = realSpin(-1, 1, .05); trackLeft_ = intSpin(0, std::numeric_limits<int>::max()); trackRight_ = intSpin(0, std::numeric_limits<int>::max());
    trackLeft_->setObjectName("trackLeftOutput"); trackRight_->setObjectName("trackRightOutput");
    trackLeft_->setSpecialValueText("Off"); trackRight_->setSpecialValueText("Off");
    auto* route = trackRouting_ = new QComboBox; route->setObjectName("trackRoutingPreset");
    route->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon); route->setMinimumContentsLength(10);
    route->setToolTip("Presets and fields apply immediately. Guide and Click start silent so they do not reach the audience; use separate interface outputs for them.");
    updateRoutingPresets();
    addFormRow(audio, "Preset", route);
    connect(route, &QComboBox::activated, this, [this, route] {
        const int output = route->currentData().toInt();
        if (output == -1) { trackLeft_->setValue(1); trackRight_->setValue(2); trackPan_->setValue(0); }
        else if (output == -3) { trackLeft_->setValue(0); trackRight_->setValue(0); }
        else if (output > 0) { trackLeft_->setValue(output); trackRight_->setValue(0); trackPan_->setValue(0); }
        route->setCurrentIndex(0); if (output != -2) { inspectorDirty_ = true; touched_.insert({trackLeft_, trackRight_, trackPan_}); commitInspector(); }
    });
    trackGain_->setToolTip("1 = full level");
    trackPan_->setToolTip("−1 = left, 0 = center, +1 = right. With one connected output, stereo sources are summed to mono at full level and pan has no effect.");
    addFormRow(audio, "Volume", trackGain_); addFormRow(audio, "Pan", trackPan_); addFormRow(audio, "Left → out", trackLeft_); addFormRow(audio, "Right → out", trackRight_);
    trackLayout->addWidget(trackAudio_);
    // Quiet on purpose: red is reserved for Stop All.
    deleteTrackButton_ = button("Delete track"); deleteTrackButton_->setObjectName("deleteTrackButton");
    trackLayout->addSpacing(8); trackLayout->addWidget(deleteTrackButton_, 0, Qt::AlignLeft);
    connect(deleteTrackButton_, &QPushButton::clicked, this, &MainWindow::deleteTrack);
    trackLayout->addStretch(); inspector_->addWidget(trackPage);
    // Clip panel.
    auto* clipPage = new QWidget; auto* clipLayout = new QVBoxLayout(clipPage); clipLayout->setContentsMargins(0, 0, 0, 0);
    auto* clipForm = formLayout(); clipStart_ = new TimeSpin(c_.project.fps, 0); clipDuration_ = new TimeSpin(c_.project.fps, .001); clipOffset_ = new TimeSpin(c_.project.fps, 0); clipStart_->setObjectName("clipStart"); clipDuration_->setObjectName("clipDuration");
    clipLoop_ = new QCheckBox("Loop source");
    addFormRow(clipForm, "Start", clipStart_); addFormRow(clipForm, "Length", clipDuration_); addFormRow(clipForm, "Source in", clipOffset_); clipForm->addRow(clipLoop_);
    clipCrossfade_ = new QCheckBox("Crossfade"); clipCrossfade_->setObjectName("clipCrossfade");
    clipCrossfadeLength_ = realSpin(0, maxSeconds, .05); clipCrossfadeLength_->setObjectName("clipCrossfadeLength");
    clipCrossfadeLength_->setSuffix(" s"); clipCrossfadeLength_->setAccessibleName("Loop crossfade length in seconds");
    clipCrossfade_->setToolTip("Blend the end with the next pass from Source in. Each repeat is shorter by the overlap.");
    clipCrossfadeLength_->setToolTip("Overlap in seconds, up to half the source remaining after Source in.");
    auto* crossfadeRow = new QHBoxLayout; crossfadeRow->setSpacing(10);
    crossfadeRow->addWidget(clipCrossfade_); crossfadeRow->addWidget(clipCrossfadeLength_, 1);
    clipForm->addRow(crossfadeRow); clipLayout->addLayout(clipForm);
    clipText_ = new QTextEdit; clipText_->setObjectName("clipText"); clipText_->setMinimumHeight(64); clipText_->setMaximumHeight(90); clipText_->setPlaceholderText("Text on the program output"); clipLayout->addWidget(clipText_);
    audioTransform_ = new QGroupBox("Audio"); auto* audioForm = formLayout(); audioTransform_->setLayout(audioForm); clipGain_ = realSpin(0, 4, .05); clipPan_ = realSpin(-1, 1, .05);
    addFormRow(audioForm, "Gain", clipGain_); addFormRow(audioForm, "Pan", clipPan_); clipLayout->addWidget(audioTransform_);
    videoTransform_ = new QGroupBox("Picture"); auto* videoForm = formLayout(); videoTransform_->setLayout(videoForm);
    clipX_ = realSpin(-2, 2, .05); clipY_ = realSpin(-2, 2, .05); clipScale_ = realSpin(.01, 8, .05); clipOpacity_ = realSpin(0, 1, .05); clipScale_->setObjectName("clipScale"); clipOpacity_->setObjectName("clipOpacity");
    clipX_->setToolTip("Horizontal position in frame widths"); clipY_->setToolTip("Vertical position in frame heights");
    addFormRow(videoForm, "X", clipX_); addFormRow(videoForm, "Y", clipY_); addFormRow(videoForm, "Scale", clipScale_); addFormRow(videoForm, "Opacity", clipOpacity_); clipLayout->addWidget(videoTransform_);
    auto* automation = new QGroupBox("Automation"); automation->setToolTip("Automation follows show time and holds while paused.");
    auto* automationLayout = new QVBoxLayout(automation); automationLayout->setContentsMargins(0, 0, 0, 0); automationLayout->setSpacing(6);
    auto* curveTop = new QHBoxLayout; curveTop->setSpacing(2);
    curveProperty_ = new QComboBox; curveProperty_->addItems({"Volume", "Pan", "Position X", "Position Y", "Scale", "Opacity"}); curveTop->addWidget(curveProperty_, 1);
    auto* addPoint = button(QString(), curveTop); addPoint->setObjectName("addCurvePoint"); theme::setRole(addPoint, "ghost"); addPoint->setIcon(theme::icon(theme::Icon::Plus));
    addPoint->setFixedSize(26, 26); addPoint->setAccessibleName("Add automation point"); addPoint->setToolTip("Add a point at the playhead");
    auto* removePoint = button(QString(), curveTop); removePoint->setObjectName("removeCurvePoint"); theme::setRole(removePoint, "ghost"); removePoint->setIcon(theme::icon(theme::Icon::Minus));
    removePoint->setFixedSize(26, 26); removePoint->setAccessibleName("Remove automation point"); removePoint->setToolTip("Remove the selected point");
    automationLayout->addLayout(curveTop);
    curveTable_ = new QTableWidget(0, 4); curveTable_->setHorizontalHeaderLabels({"Time (s)", "Value", "Shape", "Bend"}); curveTable_->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
    curveTable_->horizontalHeader()->setSectionResizeMode(2, QHeaderView::ResizeToContents); curveTable_->setShowGrid(false);
    curveTable_->verticalHeader()->hide(); curveTable_->setMinimumHeight(140); automationLayout->addWidget(curveTable_);
    curveTable_->setToolTip("Times are relative to clip start. Shape and bend (−1…1) apply to the segment after each point.\n"
        "On the timeline: drag points, click the line to add one, double-click a point to delete it, Alt-drag a segment to bend it, right-click for shapes.");
    auto* curveButtons = new QHBoxLayout; curveButtons->setSpacing(4);
    auto* fadeIn = button("Fade in", curveButtons); fadeIn->setToolTip("Fade in over the first 2 seconds");
    auto* fadeOut = button("After hold", curveButtons); fadeOut->setToolTip("Fade out over 4 seconds after the next hold inside this clip");
    curveButtons->addStretch();
    auto* applyCurveButton = button("Apply curve", curveButtons); theme::setRole(applyCurveButton, "primary");
    automationLayout->addLayout(curveButtons);
    clipLayout->addWidget(automation); clipLayout->addStretch(); inspector_->addWidget(clipPage);
    connect(curveProperty_, &QComboBox::currentIndexChanged, this, [this] { if (!refreshing_) updateCurve(); });
    connect(addPoint, &QPushButton::clicked, this, [this] {
        auto* clip = selectedClip(); if (!clip || !c_.canEdit()) return;
        const Frame local = std::clamp(c_.position() - clip->start, Frame{0}, clip->duration);
        const double value = envelope(*clip, curveProperty_->currentIndex())->at(local, propertyValue(*clip, curveProperty_->currentIndex()));
        addCurveRow({local, value});
    });
    connect(removePoint, &QPushButton::clicked, this, [this] { if (c_.canEdit() && curveTable_->currentRow() >= 0) curveTable_->removeRow(curveTable_->currentRow()); });
    connect(applyCurveButton, &QPushButton::clicked, this, &MainWindow::applyCurve);
    connect(fadeIn, &QPushButton::clicked, this, [this] {
        auto* clip = selectedClip(); if (!clip || !c_.canEdit()) return; const auto id = clip->id;
        const int property = c_.project.show.tracks[clip->track].visual ? 5 : 0;
        c_.edit([=](Project& p) { for (auto& c : p.show.clips) if (c.id == id) envelope(c, property)->points = {{0, 0}, {std::min(c.duration, frames(2)), propertyValue(c, property)}}; });
        curveProperty_->setCurrentIndex(property); updateCurve();
    });
    connect(fadeOut, &QPushButton::clicked, this, [this] {
        auto* clip = selectedClip(); if (!clip || !c_.canEdit()) return;
        Frame time = clip->duration;
        for (const auto& m : c_.project.show.markers) if (m.hold && m.time >= std::max(c_.position(), clip->start) && m.time < clip->end()) time = std::min(time, m.time - clip->start);
        if (time >= clip->duration) { c_.report("No following hold marker inside this clip"); return; }
        const auto id = clip->id; const int property = c_.project.show.tracks[clip->track].visual ? 5 : 0;
        c_.edit([=](Project& p) { for (auto& c : p.show.clips) if (c.id == id) {
            auto* e = envelope(c, property); const double value = e->at(time, propertyValue(c, property));
            std::erase_if(e->points, [=](const Keyframe& point) { return point.time >= time; });
            e->points.push_back({time, value}); e->points.push_back({std::min(c.duration, time + frames(4)), 0});
        }});
        curveProperty_->setCurrentIndex(property); updateCurve();
    });
    // Cue panel.
    auto* cuePage = new QWidget; auto* cueLayout = new QVBoxLayout(cuePage); cueLayout->setContentsMargins(0, 0, 0, 0);
    auto* cueForm = formLayout(); markerName_ = new QLineEdit; markerTime_ = new TimeSpin(c_.project.fps, 0); markerHold_ = new QCheckBox("Hold until Space");
    markerHold_->setToolTip("Playback stops at this cue; Space (or Continue) resumes it.");
    addFormRow(cueForm, "Name", markerName_); addFormRow(cueForm, "Time", markerTime_); cueForm->addRow(markerHold_); cueLayout->addLayout(cueForm);
    cueTiming_ = new QComboBox; cueTiming_->addItems({"At this cue", "After continuing the hold"});
    cueTiming_->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon); cueTiming_->setMinimumContentsLength(10);
    cueTiming_->setObjectName("midiCueTiming");
    addFormRow(cueForm, "Send", cueTiming_);
    auto* midiBox = new QGroupBox("MIDI"); auto* midiLayout = new QVBoxLayout(midiBox); midiLayout->setContentsMargins(0, 0, 0, 0); midiLayout->setSpacing(6);
    midiEditor_ = new MidiMessageEditor; midiLayout->addWidget(midiEditor_);
    auto* midiButtons = new QHBoxLayout; midiButtons->setSpacing(4);
    midiDestination_ = new QLabel; midiDestination_->setWordWrap(true); midiDestination_->setProperty("tone", "muted"); midiButtons->addWidget(midiDestination_, 1);
    midiTest_ = button("Test MIDI", midiButtons); midiTest_->setObjectName("testMidiMessage"); theme::setRole(midiTest_, "ghost");
    midiTest_->setToolTip("Send only the MIDI message now, without sending HTTP or moving the playhead.");
    connect(midiTest_, &QPushButton::clicked, this, [this] {
        std::vector<unsigned char> bytes; QString error;
        if (!midiEditor_->message(bytes, error)) { c_.report(error); return; }
        if (bytes.empty()) { c_.report("Choose a MIDI action before sending a test message."); return; }
        c_.testMidi(bytes);
    });
    auto* midiSetup = button("Device…", midiButtons); theme::setRole(midiSetup, "ghost"); midiSetup->setToolTip("Choose the MIDI destination in Outputs");
    connect(midiSetup, &QPushButton::clicked, this, &MainWindow::outputSettings);
    for (auto* field : std::initializer_list<QWidget*>{midiDestination_, midiTest_, midiSetup})
        connect(midiEditor_, &MidiMessageEditor::actionSelected, field, &QWidget::setVisible);
    midiLayout->addLayout(midiButtons);
    cueLayout->addWidget(midiBox);
    connect(midiEditor_, &MidiMessageEditor::edited, this, [this] { if (!refreshing_) { inspectorDirty_ = true; touched_.insert(midiEditor_); } });
    connect(midiEditor_, &MidiMessageEditor::editingFinished, this, &MainWindow::commitInspector);
    auto* httpBox = new QGroupBox("HTTP"); auto* httpLayout = new QVBoxLayout(httpBox); httpLayout->setContentsMargins(0, 0, 0, 0);
    httpEditor_ = new HttpCueEditor; httpLayout->addWidget(httpEditor_); cueLayout->addWidget(httpBox);
    auto updateHost = [this] { httpEditor_->setSimpleAUHost(c_.simpleAUHost().url, c_.simpleAUHost().error()); };
    updateHost();
    connect(&c_, &Controller::simpleAUHostChanged, this, updateHost);
    connect(httpEditor_, &HttpCueEditor::hostSettingsRequested, this, [this] { outputSettings(true); });
    connect(httpEditor_, &HttpCueEditor::edited, this, [this] { if (!refreshing_) { inspectorDirty_ = true; touched_.insert(httpEditor_); } });
    connect(httpEditor_, &HttpCueEditor::editingFinished, this, &MainWindow::commitInspector);
    connect(httpEditor_, &HttpCueEditor::testRequested, this, [this] {
        if (const auto error = httpEditor_->error(); !error.isEmpty()) { c_.report(error); return; }
        commitInspector();
        c_.testHttp(httpEditor_->requests());
    });
    connect(markerHold_, &QCheckBox::toggled, this, [this](bool hold) {
        if (!hold) cueTiming_->setCurrentIndex(0);
        cueTiming_->setEnabled(hold); cueTiming_->setToolTip(hold ? "MIDI and HTTP share this timing." : "Timed cues send MIDI and HTTP on arrival.");
    });
    cueLayout->addStretch(); inspector_->addWidget(cuePage);
    auto* pane = new QWidget; pane->setObjectName("pane"); pane->setAttribute(Qt::WA_StyledBackground); auto* paneLayout = new QVBoxLayout(pane);
    paneLayout->setContentsMargins(0, 0, 0, 0); paneLayout->addWidget(wrapper);
    inspectorScroll_ = new QScrollArea; inspectorScroll_->setWidgetResizable(true); inspectorScroll_->setWidget(pane); inspectorScroll_->setMinimumWidth(290);
    inspectorScroll_->setFrameShape(QFrame::NoFrame);
    // Fields apply when left (Enter or focus change) and toggles at once; each change is one undo step.
    for (QWidget* field : std::initializer_list<QWidget*>{trackName_, trackMute_, trackAsync_, trackGain_, trackPan_, trackLeft_, trackRight_,
            clipStart_, clipDuration_, clipOffset_, clipLoop_, clipCrossfade_, clipCrossfadeLength_, clipText_, clipGain_, clipPan_, clipX_, clipY_, clipScale_, clipOpacity_,
            markerName_, markerTime_, markerHold_, cueTiming_}) autoApply(field);
}

Clip* MainWindow::selectedClip() { for (auto& clip : c_.project.show.clips) if (clip.id == timeline_->selectedClip.toStdString()) return &clip; return nullptr; }
Marker* MainWindow::selectedMarker() { for (auto& marker : c_.project.show.markers) if (marker.id == timeline_->selectedMarker.toStdString()) return &marker; return nullptr; }
namespace {
// A quiet, unselectable row for an empty list.
void placeholder(QListWidget* list, const QString& text) {
    auto* item = new QListWidgetItem(text, list); item->setFlags(Qt::NoItemFlags); item->setForeground(theme::muted);
}
}
void MainWindow::refreshLibrary(bool revealSelection) {
    const int libraryScroll = library_->verticalScrollBar()->value();
    const QString selectedId = library_->currentItem() ? library_->currentItem()->data(Qt::UserRole).toString() : QString();
    QHash<QString, int> usageCount;
    QHash<QString, Frame> firstUse;
    for (const auto& clip : c_.project.show.clips) {
        if (clip.assetId.empty()) continue;
        const QString id = QString::fromStdString(clip.assetId);
        usageCount[id] += 1;
        const auto it = firstUse.find(id);
        if (it == firstUse.end() || clip.start < it.value()) firstUse.insert(id, clip.start);
    }
    const QString query = mediaSearch_ ? mediaSearch_->text().trimmed() : QString();
    const QString filter = mediaFilter_ ? mediaFilter_->currentData().toString() : QString("all");
    const QString sortKey = mediaSort_ ? mediaSort_->currentData().toString() : QString("name");
    const bool desc = mediaSortDescending_;
    enum class MediaKind { Audio = 0, Image = 1, Video = 2, Unknown = 3 };
    auto mediaKind = [](const MediaAsset& a) -> MediaKind {
        if (a.image) return MediaKind::Image;
        if (a.video) return MediaKind::Video;
        if (!a.offline) return MediaKind::Audio;
        const QString ext = QFileInfo(a.path.isEmpty() ? a.name : a.path).suffix().toLower();
        if (ext == "png" || ext == "jpg" || ext == "jpeg" || ext == "bmp" || ext == "webp") return MediaKind::Image;
        if (ext == "mp4" || ext == "mov" || ext == "mkv" || ext == "webm" || ext == "avi") return MediaKind::Video;
        if (ext == "wav" || ext == "aiff" || ext == "aif" || ext == "flac" || ext == "mp3" || ext == "ogg" || ext == "m4a") return MediaKind::Audio;
        return MediaKind::Unknown;
    };
    auto typeLabel = [&](const MediaAsset& a) -> QString {
        switch (mediaKind(a)) {
        case MediaKind::Image: return QStringLiteral("Image");
        case MediaKind::Video: return QStringLiteral("Video");
        case MediaKind::Audio: return QStringLiteral("Audio");
        case MediaKind::Unknown: return QStringLiteral("Offline");
        }
        return QStringLiteral("Audio");
    };
    auto typeRank = [&](const MediaAsset& a) -> int { return static_cast<int>(mediaKind(a)); };
    std::vector<const MediaAsset*> items;
    items.reserve(static_cast<std::size_t>(c_.project.assets.size()));
    for (const auto& a : c_.project.assets) {
        const MediaKind kind = mediaKind(a);
        if (filter == "audio" && kind != MediaKind::Audio) continue;
        if (filter == "video" && kind != MediaKind::Video) continue;
        if (filter == "image" && kind != MediaKind::Image) continue;
        if (filter == "used" && usageCount.value(a.id) == 0) continue;
        if (filter == "unused" && usageCount.value(a.id) > 0) continue;
        if (filter == "offline" && !a.offline) continue;
        if (!query.isEmpty()) {
            const bool matches = a.name.contains(query, Qt::CaseInsensitive)
                || (!a.path.isEmpty() && QFileInfo(a.path).fileName().contains(query, Qt::CaseInsensitive))
                || typeLabel(a).contains(query, Qt::CaseInsensitive)
                || (a.offline && QStringLiteral("offline").contains(query, Qt::CaseInsensitive));
            if (!matches) continue;
        }
        items.push_back(&a);
    }
    QCollator collator;
    // Qt ignores numeric mode and case folding in the C locale, which minimal Linux setups use.
    if (collator.locale().language() == QLocale::C) collator.setLocale(QLocale(QLocale::English));
    collator.setNumericMode(true);
    collator.setCaseSensitivity(Qt::CaseInsensitive);
    auto compareName = [&](const MediaAsset* a, const MediaAsset* b) -> int {
        if (const int c = collator.compare(a->name, b->name); c != 0) return c;
        if (const int c = a->name.compare(b->name); c != 0) return c;
        return a->id.compare(b->id);
    };
    std::sort(items.begin(), items.end(), [&](const MediaAsset* a, const MediaAsset* b) {
        if (sortKey == "type") {
            const int ra = typeRank(*a), rb = typeRank(*b);
            if (ra != rb) return desc ? ra > rb : ra < rb;
            return compareName(a, b) < 0;
        }
        if (sortKey == "duration") {
            if (a->duration != b->duration) return desc ? a->duration > b->duration : a->duration < b->duration;
            return compareName(a, b) < 0;
        }
        if (sortKey == "timeline") {
            const bool ua = firstUse.contains(a->id), ub = firstUse.contains(b->id);
            if (ua != ub) return ua;
            if (ua && ub) {
                const Frame fa = firstUse.value(a->id), fb = firstUse.value(b->id);
                if (fa != fb) return desc ? fa > fb : fa < fb;
            }
            return compareName(a, b) < 0;
        }
        if (sortKey == "usage") {
            const int ca = usageCount.value(a->id), cb = usageCount.value(b->id);
            if (ca != cb) return desc ? ca > cb : ca < cb;
            return compareName(a, b) < 0;
        }
        const int c = compareName(a, b);
        return desc ? c > 0 : c < 0;
    });
    const QSignalBlocker guard(library_);
    library_->clear();
    QListWidgetItem* restored = nullptr;
    for (const auto* a : items) {
        const int uses = usageCount.value(a->id);
        const QString usageSuffix = uses > 0 ? QString(" · %1 %2").arg(uses).arg(uses == 1 ? "clip" : "clips") : QString();
        const QString subtitle = a->offline
            ? QString("Offline · relink from File")
            : typeLabel(*a) + " · " + QString::number(a->duration, 'f', 1) + " s" + usageSuffix;
        auto* item = new QListWidgetItem(a->name + "\n" + subtitle, library_);
        item->setData(Qt::UserRole, a->id);
        item->setToolTip(a->path.isEmpty() ? "Generated demonstration media" : a->offline ? a->path + "\n" + a->problem : a->path);
        if (a->offline) item->setForeground(theme::warning);
        if (!selectedId.isEmpty() && a->id == selectedId) restored = item;
    }
    if (restored) library_->setCurrentItem(restored);
    if (c_.project.assets.isEmpty()) placeholder(library_, "No media yet\nClick + or drop files on the window");
    const bool filteredEmpty = items.empty() && !c_.project.assets.isEmpty();
    library_->setVisible(!filteredEmpty);
    if (mediaEmpty_) mediaEmpty_->setVisible(filteredEmpty);
    if (revealSelection && restored) library_->scrollToItem(restored, QAbstractItemView::EnsureVisible);
    else library_->verticalScrollBar()->setValue(libraryScroll);
}

void MainWindow::refresh() {
    refreshLibrary();
    const int cueScroll = cues_->verticalScrollBar()->value();
    cues_->clear(); std::vector<const Marker*> sorted;
    for (const auto& marker : c_.project.show.markers) sorted.push_back(&marker);
    std::stable_sort(sorted.begin(), sorted.end(), [](const Marker* a, const Marker* b) { return a->time < b->time; });
    for (const auto* m : sorted) {
        QString text = (m->hold ? "Ⅱ  " : "◆  ") + QString::fromStdString(m->name) + "\n" + timecode(m->time, c_.project.fps);
        if (!m->message.empty()) text += "  ·  " + midiSummary(m->message);
        if (!m->http.empty()) text += "\n" + httpSummary(m->http);
        auto* item = new QListWidgetItem(text, cues_);
        item->setData(Qt::UserRole, QString::fromStdString(m->id));
    }
    if (sorted.empty()) placeholder(cues_, "No cues yet\nAdd one with + Cue above the timeline");
    cues_->verticalScrollBar()->setValue(cueScroll);
    projectLabel_->setText(QString("<span style='font-weight:600; font-size:13px;'>%1</span>%2&nbsp;&nbsp;&nbsp;<a href='settings' style='color:%3; text-decoration:none;'>%4 × %5 · %6 fps</a>")
        .arg(c_.project.title.toHtmlEscaped(), c_.dirty ? QString("&nbsp;<span style='color:%1;' title='Unsaved changes'>●</span>").arg(theme::css(theme::warning)) : QString(),
             theme::css(theme::muted)).arg(c_.project.width).arg(c_.project.height).arg(c_.project.fps));
    setWindowTitle(c_.project.title + (c_.dirty ? " *" : "") + " — SimpleAVShow");
    if (c_.path != recentRecorded_) { recentRecorded_ = c_.path; if (!c_.path.isEmpty()) addRecentProject(c_.path); }
    // A focused search field would swallow Space, which must stay play/pause during a performance.
    mediaSearch_->setEnabled(!c_.showMode);
    showButton_->setChecked(c_.showMode); theme::setRole(showButton_, c_.showMode ? "locked" : "ghost");
    showButton_->setIcon(theme::icon(theme::Icon::Lock, c_.showMode ? theme::warning : theme::secondary));
    showButton_->setToolTip(c_.showMode ? "Show mode is on: editing and timeline seeks are locked. Click to unlock." : "Lock editing for the performance");
    timeline_->refresh(); updateInspector(); updatePlayback(); statusBar()->showMessage(c_.status);
}
namespace {
// The readouts refresh on every transport tick; restyling or re-iconing only on change keeps that cheap.
void setSheet(QWidget* widget, const QString& sheet) { if (widget->styleSheet() != sheet) widget->setStyleSheet(sheet); }
void setDot(QPushButton* button, const QColor& color) {
    const QString key = color.isValid() ? color.name() : QString();
    if (button->property("dotColor").toString() == key && !button->property("dotColor").isNull()) return;
    button->setProperty("dotColor", key); button->setIcon(color.isValid() ? theme::dot(color) : QIcon());
}
void setState(QPushButton* button, const QString& state, const QString& tip) { button->setAccessibleName(state); button->setToolTip(state + "\n" + tip); }
}
void MainWindow::updatePlayback() {
    refreshUpdate();
    const QString agentState = !mcp_.running() ? "Agent · off" : !mcp_.editingEnabled() ? "Agent · read only" : c_.canEdit(false) ? "Agent · editing" : "Agent · locked";
    setDot(agentButton_, !mcp_.running() ? QColor() : !mcp_.editingEnabled() ? theme::accent : c_.canEdit(false) ? theme::success : theme::warning);
    setState(agentButton_, agentState, "Connect an agent to help build this show through MCP");
    const int remotes = remote_.clients();
    remoteButton_->setText(remote_.running() && remotes ? QString("Remote · %1").arg(remotes) : "Remote");
    setDot(remoteButton_, remote_.running() ? theme::success : QColor());
    setState(remoteButton_, !remote_.running() ? "Remote · off" : remotes ? QString("Remote · %1 connected").arg(remotes) : "Remote · on",
        "Run playback from a phone or tablet on this network");
    exportPackageAction_->setEnabled(c_.canEdit(false));
    updateRoutingPresets();
    const bool outputsAvailable = !c_.showMode && !c_.busy;
    const QString outputsTip = c_.showMode ? "Leave show mode to open Outputs" : c_.busy ? "Wait for media preparation to finish" :
        "Inspect outputs or choose the program display; stop all playback before changing audio or MIDI connections";
    const bool midiMissing = c_.needsMidi() && !c_.midi.connected() && c_.midiDestination().isEmpty();
    outputsButton_->setEnabled(outputsAvailable);
    setDot(outputsButton_, midiMissing ? theme::warning : c_.device.running() ? theme::success : QColor());
    setState(outputsButton_, midiMissing ? "Outputs · MIDI needed" : c_.device.running() ? "Outputs · audio connected" : "Outputs", outputsTip);
    const bool outputOpen = outputWindow_ && outputWindow_->isVisible();
    // The screen icon turns green while the audience sees the program.
    if (showOutputButton_->property("open").toBool() != outputOpen || showOutputButton_->property("open").isNull()) {
        showOutputButton_->setProperty("open", outputOpen);
        showOutputButton_->setIcon(theme::icon(theme::Icon::Display, outputOpen ? theme::success : theme::secondary));
    }
    showOutputButton_->setText(outputOpen ? " Close show output" : " Open show output");
    showOutputButton_->setAccessibleName(outputOpen ? "Close show output" : "Open show output");
    if (outputOpen) showOutputButton_->setToolTip("Close the fullscreen show output on “" + outputScreen_ + "”");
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
        (upcoming ? QString("%1 %2 · in %3").arg(upcoming->hold ? "Ⅱ" : "◆", QString::fromStdString(upcoming->name).toHtmlEscaped(), countdown(upcoming->time - now))
                  : QString("<span style='color:%1;'>No further cues</span>").arg(theme::css(theme::muted))) +
        QString("<span style='color:%1;'>&nbsp;&nbsp;&nbsp;·&nbsp;&nbsp;&nbsp;%2 left</span>").arg(theme::css(theme::muted), countdown(c_.project.show.duration - now)));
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
    midiDestination_->setText(c_.midi.connected() ? "→ " + c_.midi.name() : c_.midiDestination().isEmpty() ? "No MIDI device chosen" : "Reconnects to " + c_.midiDestination() + " on Play");
    midiDestination_->setToolTip("Choose a MIDI device once in Outputs; Play reconnects it automatically.");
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
    hint_->setText(hint); hint_->setVisible(!hint.isEmpty());
    setSheet(hint_, state == State::Held ? QString("color: %1; font-weight: 600;").arg(theme::css(theme::warning)) :
        problem ? QString("color: #ffd7d2; background: %1; border-radius: 4px; padding: 6px 8px;").arg(theme::css(theme::dangerDim)) :
        QString("color: %1;").arg(theme::css(theme::muted)));
    setSheet(health_, QString("color: %1; font-size: 11px;").arg(theme::css(c_.transport.clipped() || c_.device.underruns() || c_.transport.bufferWaits() || c_.transport.audioGaps() || c_.transport.readRetries() || c_.lateFrames ? theme::warning : theme::muted)));
    inspector_->setEnabled(c_.canEdit(false));
    const auto picture = c_.compose(); preview_->setPicture(picture); if (output_) output_->setPicture(picture);
}
void MainWindow::updateRoutingPresets() {
    // Until an interface is connected, offer common routes. Custom channel
    // fields remain unrestricted; connected interfaces supply the full list.
    const unsigned channels = c_.device.running() ? c_.device.channels() : 4;
    if (channels == routingChannels_) return;
    routingChannels_ = channels;
    trackRouting_->clear();
    trackRouting_->addItem("Choose a routing preset…", -2);
    trackRouting_->addItem("Speakers · stereo outputs 1 + 2", -1);
    trackRouting_->addItem("Silent · no output", -3);
    for (unsigned n = 1; n <= channels; ++n)
        trackRouting_->addItem(QString("Mono · output %1").arg(n), n);
}
void MainWindow::updateInspector() {
    commitInspector();
    refreshing_ = true; inspectorDirty_ = false; touched_.clear();
    inspectedClip_ = selectedClip() ? selectedClip()->id : std::string(); inspectedMarker_ = !selectedClip() && selectedMarker() ? selectedMarker()->id : std::string();
    if (inspectedMarker_.empty()) httpEditor_->setRequests({}, {});
    inspectedTrack_ = timeline_->selectedTrack;
    moveTrackUp_->setEnabled(inspectedTrack_ > 0);
    moveTrackDown_->setEnabled(inspectedTrack_ + 1 < static_cast<int>(c_.project.show.tracks.size()));
    // A show keeps at least one track.
    const bool deletable = c_.project.show.tracks.size() > 1;
    deleteTrack_->setEnabled(deletable); deleteTrackButton_->setEnabled(deletable);
    deleteTrackButton_->setToolTip(deletable ? "Delete this track and its clips. Undo brings them back." : "A show needs at least one track");
    const auto heading = [this](const QColor& color, const QString& name, const QString& kind) {
        inspectorTitle_->setText(QString("<span style='color:%1;'>●</span>&nbsp; <span style='font-weight:600; font-size:13px;'>%2</span>"
            "&nbsp;&nbsp;<span style='color:%3;'>%4</span>").arg(theme::css(color), name.toHtmlEscaped(), theme::css(theme::muted), kind));
    };
    const auto kindColor = [](const Track& track) { return track.visual ? theme::picture : track.async ? theme::asyncAudio : theme::audio; };
    if (auto* clip = selectedClip()) {
        const auto& track = c_.project.show.tracks[clip->track];
        heading(kindColor(track), clip->text.empty() ? c_.project.assets.value(QString::fromStdString(clip->assetId)).name : QString::fromStdString(clip->text).section('\n', 0, 0),
            clip->text.empty() ? "Clip on " + QString::fromStdString(track.name).toHtmlEscaped() : "Text on " + QString::fromStdString(track.name).toHtmlEscaped());
        inspector_->setCurrentIndex(1); clipStart_->setValue(seconds(clip->start)); clipDuration_->setValue(seconds(clip->duration)); clipOffset_->setValue(seconds(clip->offset)); clipLoop_->setChecked(clip->loop);
        const Frame span = clip->linkedLoopSpan > 0 ? clip->linkedLoopSpan : ownSourceLength(c_.project, *clip) - clip->offset;
        const bool canCrossfade = clip->loop && clip->text.empty() && span >= 2;
        clipCrossfade_->setVisible(canCrossfade); clipCrossfadeLength_->setVisible(canCrossfade);
        clipCrossfade_->setChecked(clip->crossfade); clipCrossfadeLength_->setEnabled(clip->crossfade);
        clipCrossfadeLength_->setRange(.001, std::max(.001, seconds(span / 2)));
        clipCrossfadeLength_->setValue(seconds(clip->crossfadeLength));
        const bool visual = c_.project.show.tracks[clip->track].visual; audioTransform_->setVisible(!visual); videoTransform_->setVisible(visual); clipText_->setVisible(!clip->text.empty());
        clipText_->setPlainText(QString::fromStdString(clip->text)); clipGain_->setValue(clip->gain); clipPan_->setValue(clip->pan); clipX_->setValue(clip->x); clipY_->setValue(clip->y); clipScale_->setValue(clip->scale); clipOpacity_->setValue(clip->opacity);
        const int property = curveProperty_->currentIndex(); if (visual && property < 2) curveProperty_->setCurrentIndex(5); if (!visual && property >= 2) curveProperty_->setCurrentIndex(0);
        updateCurve();
    } else if (auto* marker = selectedMarker()) {
        heading(theme::cue, QString::fromStdString(marker->name), marker->hold ? "Hold cue" : "Cue");
        inspector_->setCurrentIndex(2); markerName_->setText(QString::fromStdString(marker->name)); markerTime_->setValue(seconds(marker->time)); markerHold_->setChecked(marker->hold);
        cueTiming_->setCurrentIndex(!marker->hold || marker->timing == CueTiming::Arrival ? 0 : 1);
        cueTiming_->setEnabled(marker->hold);
        cueTiming_->setToolTip(marker->hold ? "MIDI and HTTP share this timing." : "Timed cues send MIDI and HTTP on arrival.");
        midiEditor_->setMessage(marker->message);
        httpEditor_->setRequests(marker->id, marker->http);
    } else {
        inspector_->setCurrentIndex(0); const auto& track = c_.project.show.tracks[timeline_->selectedTrack];
        heading(kindColor(track), QString::fromStdString(track.name), track.visual ? (track.async ? "Async picture track" : "Picture track") : track.async ? "Async audio track" : "Audio track");
        trackName_->setText(QString::fromStdString(track.name)); trackMute_->setChecked(track.muted); trackAudio_->setVisible(!track.visual);
        trackAsync_->setChecked(track.async); trackGain_->setValue(track.gain); trackPan_->setValue(track.pan); trackLeft_->setValue(track.left + 1); trackRight_->setValue(track.right + 1);
    }
    refreshing_ = false; inspector_->setEnabled(c_.canEdit(false));
    const QSignalBlocker block(cues_); cues_->clearSelection();
    for (int i = 0; i < cues_->count(); ++i) if (cues_->item(i)->data(Qt::UserRole).toString() == timeline_->selectedMarker) { cues_->setCurrentRow(i); break; }
}
void MainWindow::updateCurve() {
    curveTable_->setRowCount(0); timeline_->setCurveProperty(curveProperty_->currentIndex()); auto* clip = selectedClip(); if (!clip) return;
    const auto* e = envelope(*clip, curveProperty_->currentIndex());
    for (const auto& point : e->points) addCurveRow(point);
}
void MainWindow::addCurveRow(const Keyframe& point) {
    const int row = curveTable_->rowCount(); curveTable_->insertRow(row);
    curveTable_->setItem(row, 0, new QTableWidgetItem(QString::number(seconds(point.time), 'f', 3)));
    curveTable_->setItem(row, 1, new QTableWidgetItem(QString::number(point.value, 'f', 3)));
    auto* shape = new QComboBox; shape->addItems({"Linear", "Hold", "Curve", "S-curve"}); shape->setCurrentIndex(static_cast<int>(point.shape));
    shape->setToolTip("Shape of the segment from this point to the next");
    curveTable_->setCellWidget(row, 2, shape);
    curveTable_->setItem(row, 3, new QTableWidgetItem(QString::number(point.bend, 'f', 2)));
}
namespace {
// Untouched fields keep their exact model value instead of the spin box's rounded display.
double kept(const QDoubleSpinBox* spin, double model) { return std::abs(spin->value() - model) < .5 * std::pow(10., -spin->decimals()) ? model : spin->value(); }
Frame kept(const QDoubleSpinBox* spin, Frame model) { return std::abs(spin->value() - seconds(model)) < .5 * std::pow(10., -spin->decimals()) ? model : frames(spin->value()); }
}
void MainWindow::applyTrack() {
    inspectorDirty_ = false;
    const int index = inspectedTrack_; if (index < 0 || static_cast<std::size_t>(index) >= c_.project.show.tracks.size()) return;
    const Track& current = c_.project.show.tracks[index]; Track edited = current;
    const auto pick = [this](QWidget* field, auto shown, auto model) { return use(field) ? shown : model; };
    edited.name = pick(trackName_, trackName_->text().toStdString(), current.name); edited.muted = pick(trackMute_, trackMute_->isChecked(), current.muted);
    edited.async = pick(trackAsync_, trackAsync_->isChecked(), current.async);
    if (!edited.visual) {
        edited.gain = pick(trackGain_, kept(trackGain_, current.gain), current.gain);
        edited.pan = pick(trackPan_, kept(trackPan_, current.pan), current.pan); edited.left = pick(trackLeft_, trackLeft_->value() - 1, current.left); edited.right = pick(trackRight_, trackRight_->value() - 1, current.right);
    }
    if (edited.name == current.name && edited.muted == current.muted && edited.async == current.async && edited.gain == current.gain && edited.pan == current.pan &&
        edited.left == current.left && edited.right == current.right) return;
    c_.edit([=](Project& p) { p.show.tracks[index] = edited; });
}
void MainWindow::applyClip() {
    inspectorDirty_ = false;
    const Clip* clip = nullptr; for (const auto& c : c_.project.show.clips) if (c.id == inspectedClip_) clip = &c;
    if (!clip) return; Clip edited = *clip;
    const auto real = [this](QDoubleSpinBox* field, auto model) { return use(field) ? kept(field, model) : model; };
    edited.start = real(clipStart_, clip->start); edited.duration = real(clipDuration_, clip->duration); edited.offset = real(clipOffset_, clip->offset);
    if (use(clipLoop_)) edited.loop = clipLoop_->isChecked();
    if (use(clipCrossfade_)) edited.crossfade = clipCrossfade_->isChecked();
    edited.crossfadeLength = real(clipCrossfadeLength_, clip->crossfadeLength);
    edited.gain = real(clipGain_, clip->gain); edited.pan = real(clipPan_, clip->pan); edited.x = real(clipX_, clip->x); edited.y = real(clipY_, clip->y);
    edited.scale = real(clipScale_, clip->scale); edited.opacity = real(clipOpacity_, clip->opacity);
    if (!edited.text.empty() && use(clipText_)) edited.text = clipText_->toPlainText().toStdString();
    // A one-shot clip cannot outlast its source; the remainder would be silence or a frozen frame.
    // New times, and turning looping off, fit the whole link, so linked sound does not run out under its picture.
    const bool fits = !edited.loop && (clip->loop || edited.duration != clip->duration || edited.offset != clip->offset); bool limited = false;
    if (const Frame source = ownSourceLength(c_.project, edited); !edited.loop && !fits && source > 0 && edited.offset + edited.duration > source) {
        edited.duration = std::max<Frame>(1, source - edited.offset); limited = true;
    }
    const auto apply = [&](Project& p) {
        const auto it = std::find_if(p.show.clips.begin(), p.show.clips.end(), [&](const Clip& c) { return c.id == edited.id; });
        if (it == p.show.clips.end()) return;
        Clip properties = edited; properties.start = it->start; properties.duration = it->duration; properties.offset = it->offset;
        const bool loopChanged = it->loop != edited.loop || it->crossfade != edited.crossfade || it->crossfadeLength != edited.crossfadeLength;
        *it = properties;
        if (loopChanged) setLinkedLoop(p, edited);
        retimeLinked(p, edited.id, edited.start, edited.duration, edited.offset);
        if (fits) limited = fitLinkedToSource(p, edited.id) || limited;
    };
    const auto reportLimit = [&] { if (limited) c_.report("Length is limited to the end of the source. Enable Loop source to play longer."); };
    // Fitting can undo the whole request, so compare its result: an edit that changes nothing adds no undo step.
    Project result = c_.project; apply(result);
    const auto& before = c_.project.show.clips; const auto& after = result.show.clips;
    const bool sameTimes = std::equal(before.begin(), before.end(), after.begin(), after.end(), [](const Clip& x, const Clip& y) {
        return x.start == y.start && x.duration == y.duration && x.offset == y.offset && x.loop == y.loop &&
               x.crossfade == y.crossfade && x.crossfadeLength == y.crossfadeLength; });
    if (sameTimes && edited.gain == clip->gain && edited.pan == clip->pan && edited.x == clip->x && edited.y == clip->y &&
        edited.scale == clip->scale && edited.opacity == clip->opacity && edited.text == clip->text) {
        const QSignalBlocker block(clipDuration_); clipDuration_->setValue(seconds(clip->duration)); // Drop a length that was refused.
        reportLimit(); return;
    }
    if (c_.edit(apply)) reportLimit();
}
void MainWindow::applyMarker() {
    inspectorDirty_ = false;
    const Marker* marker = nullptr; for (const auto& m : c_.project.show.markers) if (m.id == inspectedMarker_) marker = &m;
    if (!marker) return; Marker edited = *marker;
    if (use(markerName_)) edited.name = markerName_->text().toStdString();
    if (use(markerTime_)) edited.time = kept(markerTime_, marker->time);
    if (use(markerHold_) || use(cueTiming_)) { edited.hold = markerHold_->isChecked(); edited.timing = cueTiming_->currentIndex() == 0 ? CueTiming::Arrival : CueTiming::Resume; }
    // Keep an incomplete output's stored value while saving the other fields.
    QString error;
    if (use(midiEditor_)) if (std::vector<unsigned char> bytes; midiEditor_->message(bytes, error)) edited.message = bytes;
    if (use(httpEditor_)) {
        const auto problem = httpEditor_->error();
        if (problem.isEmpty()) edited.http = httpEditor_->requests();
        else {
            if (!error.isEmpty()) error += " ";
            error += problem + " HTTP changes were not saved.";
        }
    }
    if (edited != *marker)
        c_.edit([=](Project& p) { for (auto& m : p.show.markers) if (m.id == edited.id) m = edited; });
    if (!error.isEmpty()) c_.report(error);
}
void MainWindow::commitInspector() {
    if (refreshing_) return;
    if (!c_.canEdit(false)) { inspectorDirty_ = false; return; }
    // Spin boxes disable keyboard tracking, so typing without Enter or focus-out leaves
    // inspectorDirty_ false until interpretText() parses the pending line-edit text.
    if (inspector_) {
        QWidget* focused = QApplication::focusWidget();
        if (!focused) focused = focusWidget();
        for (QWidget* w = focused; w && inspector_->isAncestorOf(w); w = w->parentWidget()) {
            if (auto* spin = qobject_cast<QAbstractSpinBox*>(w)) {
                spin->interpretText();
                break;
            }
        }
    }
    if (!inspectorDirty_) return;
    automatic_ = true;
    if (!inspectedClip_.empty()) applyClip(); else if (!inspectedMarker_.empty()) applyMarker(); else applyTrack();
    automatic_ = false; touched_.clear();
}
void MainWindow::autoApply(QWidget* field) {
    const auto dirty = [this, field] { if (!refreshing_) { inspectorDirty_ = true; touched_.insert(field); } };
    const auto commit = [this, field] { if (!refreshing_) { inspectorDirty_ = true; touched_.insert(field); commitInspector(); } };
    if (auto* edit = qobject_cast<QLineEdit*>(field)) { connect(edit, &QLineEdit::textEdited, this, dirty); connect(edit, &QLineEdit::editingFinished, this, &MainWindow::commitInspector); }
    else if (auto* spin = qobject_cast<QDoubleSpinBox*>(field)) { connect(spin, &QDoubleSpinBox::valueChanged, this, dirty); connect(spin, &QDoubleSpinBox::editingFinished, this, &MainWindow::commitInspector); }
    else if (auto* spin = qobject_cast<QSpinBox*>(field)) { connect(spin, &QSpinBox::valueChanged, this, dirty); connect(spin, &QSpinBox::editingFinished, this, &MainWindow::commitInspector); }
    else if (auto* box = qobject_cast<QCheckBox*>(field)) connect(box, &QCheckBox::toggled, this, commit);
    else if (auto* combo = qobject_cast<QComboBox*>(field)) connect(combo, &QComboBox::activated, this, commit);
    else if (auto* text = qobject_cast<QTextEdit*>(field)) connect(text, &QTextEdit::textChanged, this, dirty);
}
void MainWindow::applyCurve() {
    const auto* clip = selectedClip(); if (!clip) return; const auto id = clip->id; const int property = curveProperty_->currentIndex(); Envelope curve;
    for (int row = 0; row < curveTable_->rowCount(); ++row) {
        bool timeOk = false, valueOk = false;
        const double time = curveTable_->item(row, 0) ? curveTable_->item(row, 0)->text().toDouble(&timeOk) : -1;
        const double value = curveTable_->item(row, 1) ? curveTable_->item(row, 1)->text().toDouble(&valueOk) : 0;
        if (!timeOk || !valueOk || !std::isfinite(time) || time < 0 || time > maxSeconds || !std::isfinite(value)) { c_.report("Each keyframe needs a valid nonnegative time and numeric value"); return; }
        bool bendOk = true; const auto* bendItem = curveTable_->item(row, 3);
        const double bend = bendItem && !bendItem->text().trimmed().isEmpty() ? bendItem->text().toDouble(&bendOk) : 0;
        if (!bendOk || !std::isfinite(bend) || std::abs(bend) > 1) { c_.report("Bend must be a number from −1 to 1"); return; }
        const auto* shape = qobject_cast<QComboBox*>(curveTable_->cellWidget(row, 2));
        curve.points.push_back({frames(time), value, shape ? static_cast<CurveShape>(shape->currentIndex()) : CurveShape::Linear, bend});
    }
    std::sort(curve.points.begin(), curve.points.end(), [](const Keyframe& a, const Keyframe& b) { return a.time < b.time; });
    c_.edit([=](Project& p) { for (auto& c : p.show.clips) if (c.id == id) *envelope(c, property) = curve; });
}

void MainWindow::importMedia() {
    if (!c_.canEdit()) return;
    commitInspector(); // The file dialog takes focus; typed text must not count as a concurrent change.
    const quint64 initialRev = c_.projectRevision();
    const auto paths = QFileDialog::getOpenFileNames(this, "Import media", {}, "Media (*.wav *.aiff *.aif *.flac *.mp3 *.ogg *.m4a *.mp4 *.mov *.mkv *.webm *.avi *.png *.jpg *.jpeg *.bmp *.webp);;All files (*)");
    if (paths.isEmpty()) return;
    if (!c_.canEdit() || c_.projectRevision() != initialRev) { c_.report("Import cancelled because the show changed."); return; }
    importPaths(paths);
}
void MainWindow::importPaths(const QStringList& paths) {
    if (paths.isEmpty() || !c_.canEdit()) return;
    const quint64 lease = c_.acquireBusy();
    if (!lease) { c_.report("Wait for the current file operation to finish"); return; }
    auto* progress = new QProgressDialog("Decoding and preparing media…", QString(), 0, 0, this); progress->setWindowModality(Qt::WindowModal); progress->setMinimumDuration(0); progress->show();
    auto* watcher = new QFutureWatcher<MediaResult>(this);
    connect(watcher, &QFutureWatcher<MediaResult>::finished, this, [this, watcher, progress, lease] {
        const auto result = watcher->result(); c_.releaseBusy(lease); progress->deleteLater(); watcher->deleteLater();
        if (!c_.canEdit()) { c_.report("Media import discarded because editing was locked."); return; }
        c_.edit([&](Project& p) { for (const auto& a : result.assets) { p.assets.insert(a.id, a); } });
        if (!result.errors.isEmpty()) QMessageBox::warning(this, "Some media could not be imported", result.errors.join("\n\n"));
        else c_.report(QString("Imported %1 media files. Drag them onto the timeline.").arg(result.assets.size()));
    });
    watcher->setFuture(QtConcurrent::run([paths]() {
        MediaResult result;
        for (const auto& path : paths) {
            try { auto a = loadMedia(path); result.assets.push_back(std::move(a)); }
            catch (const std::exception& e) { result.errors << QFileInfo(path).fileName() + ": " + QString::fromUtf8(e.what()); }
        }
        return result;
    }));
}
void MainWindow::splitClip() {
    const auto* clip = selectedClip(); if (!clip || !c_.canEdit()) return;
    const Frame time = c_.position();
    if (time <= clip->start || time >= clip->end()) { c_.report("Place the playhead inside the selected clip to split it"); return; }
    const std::string id = clip->id;
    std::string second;
    if (c_.edit([&](Project& p) { second = splitLinked(p, id, time); })) timeline_->selectClip(QString::fromStdString(second));
}
void MainWindow::nudge(int step) {
    if (!c_.canEdit()) return;
    const Frame delta = std::abs(step) == 1 ? std::max<Frame>(1, frames(1. / c_.project.fps)) * step : frames(step / 1000.);
    if (const auto* clip = selectedClip()) {
        const auto id = clip->id; const Frame start = std::clamp(clip->start + delta, Frame{0}, maxFrame - clip->duration);
        const Frame duration = clip->duration, offset = clip->offset;
        c_.edit([=](Project& p) { retimeLinked(p, id, start, duration, offset); });
    } else if (const auto* marker = selectedMarker()) {
        const auto id = marker->id; const Frame time = std::clamp(marker->time + delta, Frame{0}, maxFrame);
        c_.edit([=](Project& p) { for (auto& m : p.show.markers) if (m.id == id) m.time = time; });
    }
}
void MainWindow::jumpToCue(bool forward) {
    const Marker* target = c_.adjacentCue(forward);
    if (!target) { c_.report(forward ? "No later cue" : "No earlier cue"); return; }
    timeline_->selectMarker(QString::fromStdString(target->id)); c_.seek(target->time);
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
    if (paths.size() == 1 && (paths[0].endsWith(".savshow", Qt::CaseInsensitive) || isProjectPackage(paths[0]))) {
        quint64 confirmedRev = 0;
        bool shouldDiscardAutosave = false;
        if (c_.canEdit() && checkDiscard(&confirmedRev, false, &shouldDiscardAutosave) && c_.canEdit() && c_.projectRevision() == confirmedRev)
            openPath(paths[0], shouldDiscardAutosave);
    }
    else importPaths(paths);
}
void MainWindow::relinkMedia(bool afterOpening) {
    QStringList missing;
    // Files can vanish after opening too: anything playback needs and cannot find is offered.
    for (const auto& a : c_.project.assets) if (Controller::needsRelink(a)) missing << a.name + "  —  " + (a.offline ? a.problem : "The file is no longer at " + a.path);
    if (missing.isEmpty()) { if (!afterOpening) c_.report("All media is online."); return; }
    if (!c_.canEdit()) return;
    commitInspector(); // As in importMedia(): the folder dialog must not turn typed text into a concurrent change.
    const quint64 initialRev = c_.projectRevision();
    if (afterOpening) {
        QMessageBox box(QMessageBox::Warning, "Media is missing", QString("%1 media file%2 could not be loaded. Their clips stay on the timeline but are silent or blank until relinked.")
            .arg(missing.size()).arg(missing.size() == 1 ? "" : "s"), QMessageBox::Close, this);
        box.setDetailedText(missing.join("\n"));
        auto* locate = box.addButton("Locate folder…", QMessageBox::AcceptRole); box.setDefaultButton(locate); box.exec();
        if (box.clickedButton() != locate) return;
        if (!c_.canEdit() || c_.projectRevision() != initialRev) { c_.report("Relink cancelled because the show changed."); return; }
    }
    const QString folder = QFileDialog::getExistingDirectory(this, "Folder containing the missing media");
    if (folder.isEmpty()) return;
    if (!c_.canEdit() || c_.projectRevision() != initialRev) { c_.report("Relink cancelled because the show changed."); return; }
    // Search by file name below the chosen folder, then load matches off the GUI thread.
    QMap<QString, QString> wanted; // Lower-case file name → asset id.
    for (const auto& a : c_.project.assets) if (Controller::needsRelink(a)) wanted.insert(QFileInfo(a.path).fileName().toLower(), a.id);
    if (wanted.isEmpty()) { c_.report("All media is online."); return; }
    const quint64 lease = c_.acquireBusy();
    if (!lease) { c_.report("Wait for the current file operation to finish"); return; }
    const quint64 expectedRev = initialRev;
    auto* progress = new QProgressDialog("Searching for missing media…", QString(), 0, 0, this); progress->setWindowModality(Qt::WindowModal); progress->setMinimumDuration(0); progress->show();
    auto* watcher = new QFutureWatcher<MediaResult>(this);
    connect(watcher, &QFutureWatcher<MediaResult>::finished, this, [this, watcher, progress, lease, expectedRev] {
        const auto result = watcher->result(); c_.releaseBusy(lease); progress->deleteLater(); watcher->deleteLater();
        if (!c_.canEdit() || c_.projectRevision() != expectedRev) { c_.report("Relink discarded because the show changed while searching."); return; }
        // A replacement the show cannot use (shorter than a clip needs) is rejected as a whole; say why.
        auto errors = result.errors; std::size_t relinked = 0;
        if (!result.assets.empty()) {
            if (c_.edit([&](Project& p) { for (const auto& a : result.assets) p.assets.insert(a.id, a); })) relinked = result.assets.size();
            else errors << "The found files do not fit the show: " + c_.status;
        }
        int remaining = 0; for (const auto& a : c_.project.assets) remaining += Controller::needsRelink(a);
        const QString summary = QString("Relinked %1 media file%2.").arg(relinked).arg(relinked == 1 ? "" : "s") +
            (remaining ? QString(" %1 still missing.").arg(remaining) : "");
        if (!errors.isEmpty()) QMessageBox::warning(this, "Some media could not be relinked", summary + "\n\n" + errors.join("\n\n"));
        c_.report(summary); if (!remaining && !c_.armFailed()) c_.playbackProblem.clear(); // Still disarmed: keep that warning.
    });
    const auto offline = c_.project.assets;
    watcher->setFuture(QtConcurrent::run([folder, wanted, offline]() {
        MediaResult result; QSet<QString> found;
        for (QDirIterator it(folder, QDir::Files, QDirIterator::Subdirectories); it.hasNext();) {
            const QString path = it.next(); const auto key = QFileInfo(path).fileName().toLower();
            if (!wanted.contains(key) || found.contains(key)) continue;
            found.insert(key);
            try {
                auto a = loadMedia(path); const auto& entry = offline[wanted.value(key)];
                a.id = entry.id; a.name = entry.name; result.assets.push_back(std::move(a));
            } catch (const std::exception& e) { result.errors << QFileInfo(path).fileName() + ": " + QString::fromUtf8(e.what()); }
        }
        return result;
    }));
}
void MainWindow::reloadAudio(AudioPreparation previous) {
    // Undo and redo can bring back assets the show no longer holds; they are prepared too.
    const auto paths = c_.audioSources();
    if (paths.isEmpty()) { c_.report(audioPreparation() == AudioPreparation::Prepared ? "Audio will be prepared when imported." : "Audio will stream from media files."); return; }
    const quint64 lease = c_.acquireBusy();
    if (!lease) {
        // The show keeps its sources, so the preference does too.
        c_.setAudioPreparation(previous); c_.report("Audio sources were not changed: wait for the current file operation to finish"); return;
    }
    const bool preparing = audioPreparation() == AudioPreparation::Prepared;
    auto* progress = new QProgressDialog(preparing ? "Preparing audio for playback…" : "Switching audio to stream from media files…", QString(), 0, 0, this);
    progress->setWindowModality(Qt::WindowModal); progress->setMinimumDuration(0); progress->show();
    using Reloaded = std::pair<QMap<QString, std::shared_ptr<const AudioData>>, QStringList>;
    auto* watcher = new QFutureWatcher<Reloaded>(this);
    connect(watcher, &QFutureWatcher<Reloaded>::finished, this, [this, watcher, progress, preparing, previous, lease] {
        const auto [audio, errors] = watcher->result(); c_.releaseBusy(lease); progress->deleteLater(); watcher->deleteLater();
        const auto outcome = audio.isEmpty() ? Controller::AudioSwap::Applied : c_.replaceAudio(audio);
        if (outcome == Controller::AudioSwap::Rejected) {
            // The show could not use the reloaded audio; it keeps its sources, so the preference does too.
            const auto reason = c_.status; c_.setAudioPreparation(previous);
            c_.report("Audio sources were not changed: " + reason); return;
        }
        if (outcome == Controller::AudioSwap::ArmFailed) return; // The new sources stay; the failure stays on screen.
        if (!errors.isEmpty()) QMessageBox::warning(this, "Some audio kept its previous preparation", errors.join("\n\n"));
        else c_.report(QString("Audio sources set to %1; reloaded %2 audio sources.").arg(preparing ? "Prepared cache" : "Stream").arg(audio.size()));
    });
    watcher->setFuture(QtConcurrent::run([paths, preparation = audioPreparation()]() {
        Reloaded result;
        for (const auto& path : paths) {
            try {
                auto audio = loadMedia(path, preparation).audio;
                if (!audio) throw std::runtime_error("The file no longer contains audio");
                result.first.insert(path, std::move(audio));
            }
            catch (const std::exception& e) { result.second << QFileInfo(path).fileName() + ": " + QString::fromUtf8(e.what()); }
        }
        return result;
    }));
}
void MainWindow::placeAsset(QString id, int track, Frame time) {
    if (!c_.canEdit() || !c_.project.assets.contains(id)) return;
    const auto& asset = c_.project.assets[id]; const bool visual = c_.project.show.tracks[track].visual, async = c_.project.show.tracks[track].async;
    if ((visual && !asset.image && !asset.video) || (!visual && !asset.audio)) { c_.report("Choose a compatible picture or audio track"); return; }
    // An async video's sound goes to an async audio track so both keep playing through holds.
    const auto soundTrack = [=](const Track& t) { return !t.visual && t.async == async; };
    if (visual && async && asset.video && asset.audio && std::none_of(c_.project.show.tracks.begin(), c_.project.show.tracks.end(), soundTrack)) {
        c_.report("Add an audio track and turn on “Keep playing through pauses / holds” first, so this video's sound keeps playing with it"); return;
    }
    Clip clip; clip.id = newId().toStdString(); clip.assetId = id.toStdString(); clip.track = track; clip.start = time;
    clip.duration = frames(asset.duration); if (clip.duration > maxFrame - clip.start) { c_.report("Media extends beyond representable frame timing"); return; }
    if (c_.edit([=](Project& p) { p.show.duration = std::max(p.show.duration, clip.end() + std::min(frames(5), maxFrame - clip.end())); p.show.clips.push_back(clip);
        if (visual && asset.video && asset.audio) {
            auto audioTrack = std::find_if(p.show.tracks.begin(), p.show.tracks.end(), soundTrack);
            if (audioTrack != p.show.tracks.end()) {
                // The picture and its sound stay in sync: they move, trim, split, and delete together.
                Clip sound = clip; sound.id = newId().toStdString(); sound.track = static_cast<int>(audioTrack - p.show.tracks.begin());
                sound.link = p.show.clips.back().link = newId().toStdString(); p.show.clips.push_back(sound);
            }
        }
    })) timeline_->selectClip(QString::fromStdString(clip.id));
}
void MainWindow::addText() {
    if (!c_.canEdit()) return; int track = timeline_->selectedTrack;
    if (!c_.project.show.tracks[track].visual) {
        auto it = std::find_if(c_.project.show.tracks.begin(), c_.project.show.tracks.end(), [](const Track& t) { return t.visual; });
        if (it == c_.project.show.tracks.end()) { c_.report("Add a picture track first"); return; } track = static_cast<int>(it - c_.project.show.tracks.begin());
    }
    Clip clip; clip.id = newId().toStdString(); clip.track = track; clip.text = "Your text"; clip.start = c_.position(); clip.duration = frames(10);
    if (c_.edit([=](Project& p) { p.show.duration = std::max(p.show.duration, clip.end() + std::min(frames(5), maxFrame - clip.end())); p.show.clips.push_back(clip); })) timeline_->selectClip(QString::fromStdString(clip.id));
}
void MainWindow::addMarker() {
    // Number after the highest existing "Hold N" so names stay unique after deletions.
    int number = 0;
    for (const auto& m : c_.project.show.markers) if (m.name.starts_with("Hold ")) number = std::max(number, QString::fromStdString(m.name.substr(5)).toInt());
    Marker marker; marker.id = newId().toStdString(); marker.name = "Hold " + std::to_string(number + 1); marker.time = c_.position();
    if (c_.edit([=](Project& p) { p.show.markers.push_back(marker); })) timeline_->selectMarker(QString::fromStdString(marker.id));
}
void MainWindow::addTrack(bool visual) {
    if (!c_.canEdit()) return;
    commitInspector(); // Pending fields belong to the current track positions.
    const auto& tracks = c_.project.show.tracks;
    // Number after the highest existing name, like cues, so names stay unique after deletions.
    const std::string kind = visual ? "Picture " : "Audio "; int number = 0;
    for (const auto& t : tracks) if (t.name.starts_with(kind)) number = std::max(number, QString::fromStdString(t.name.substr(kind.size())).toInt());
    Track track; track.id = newId().toStdString(); track.name = kind + std::to_string(number + 1); track.visual = visual;
    // A new picture track goes in front of the others, a new audio track below everything.
    int index = static_cast<int>(tracks.size());
    if (visual) {
        const auto front = std::find_if(tracks.begin(), tracks.end(), [](const Track& t) { return t.visual; });
        index = front == tracks.end() ? 0 : static_cast<int>(front - tracks.begin());
    }
    if (c_.edit([=](Project& p) {
            p.show.tracks.push_back(track);
            moveTrack(p.show, static_cast<int>(p.show.tracks.size()) - 1, index);
        })) timeline_->selectTrack(index);
}
void MainWindow::deleteTrack() {
    if (!c_.canEdit()) return;
    commitInspector(); // Pending fields belong to the current track positions.
    const int index = timeline_->selectedTrack;
    if (index < 0 || static_cast<std::size_t>(index) >= c_.project.show.tracks.size()) return;
    const std::string trackId = c_.project.show.tracks[index].id;
    const quint64 rev = c_.projectRevision();
    const auto clips = std::count_if(c_.project.show.clips.begin(), c_.project.show.clips.end(), [=](const Clip& clip) { return clip.track == index; });
    if (QMessageBox::question(this, "Delete track", QString("Delete the track “%1” and its %2 clip%3?").arg(QString::fromStdString(c_.project.show.tracks[index].name))
            .arg(clips).arg(clips == 1 ? "" : "s"), QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel) != QMessageBox::Yes) return;
    if (!c_.canEdit() || c_.projectRevision() != rev) { c_.report("Track deletion cancelled because the show changed."); return; }
    c_.edit([=](Project& p) {
        int currentIndex = -1;
        for (std::size_t i = 0; i < p.show.tracks.size(); ++i) if (p.show.tracks[i].id == trackId) { currentIndex = static_cast<int>(i); break; }
        if (currentIndex < 0) return;
        std::erase_if(p.show.clips, [=](const Clip& clip) { return clip.track == currentIndex; });
        p.show.tracks.erase(p.show.tracks.begin() + currentIndex);
        for (auto& clip : p.show.clips) if (clip.track > currentIndex) --clip.track;
    });
}
void MainWindow::showTrackMenu(QPoint globalPos, bool onTrack) {
    if (!c_.canEdit()) return;
    QMenu menu(this); menu.setObjectName("trackMenu"); menu.setToolTipsVisible(true);
    if (onTrack) { menu.addActions({moveTrackUp_, moveTrackDown_, deleteTrack_}); menu.addSeparator(); }
    menu.addActions({addPictureTrack_, addAudioTrack_});
    // The commands act on the selected track, which an agent can change while the menu is open.
    connect(&c_, &Controller::changed, &menu, &QMenu::close);
    connect(timeline_, &Timeline::selectionChanged, &menu, &QMenu::close);
    menu.exec(globalPos);
}
void MainWindow::deleteSelection() {
    if (auto* clip = selectedClip()) {
        const auto ids = linkedClips(c_.project, clip->id);
        c_.edit([=](Project& p) { std::erase_if(p.show.clips, [&](const Clip& c) { return std::find(ids.begin(), ids.end(), c.id) != ids.end(); }); });
    }
    else if (auto* marker = selectedMarker()) { const auto id = marker->id; c_.edit([=](Project& p) { std::erase_if(p.show.markers, [=](const Marker& m) { return m.id == id; }); }); }
}

void MainWindow::projectSettings() {
    if (!c_.canEdit()) return;
    commitInspector(); // The dialog takes focus; commit typed text first so it does not count as a concurrent change.
    const quint64 initialRev = c_.projectRevision();
    QDialog dialog(this); dialog.setWindowTitle("Project settings"); auto* layout = new QVBoxLayout(&dialog); auto* form = new QFormLayout;
    auto* title = new QLineEdit(c_.project.title); auto* width = intSpin(320, 7680); width->setValue(c_.project.width); auto* height = intSpin(240, 4320); height->setValue(c_.project.height);
    auto* fps = realSpin(1, 120, 1); fps->setValue(c_.project.fps); auto* duration = realSpin(.001, maxSeconds, 10); duration->setValue(seconds(c_.project.show.duration));
    form->addRow("Title", title); form->addRow("Width", width); form->addRow("Height", height); form->addRow("Frames / second", fps); form->addRow("Duration (s)", duration);
    form->addRow(new QLabel("Audio engine: 48 kHz. Picture is fitted to the selected display.")); layout->addLayout(form);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel); layout->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept); connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    if (dialog.exec() == QDialog::Accepted) {
        if (!c_.canEdit() || c_.projectRevision() != initialRev) { c_.report("Project settings cancelled because the show changed."); return; }
        const QString name = title->text(); const int w = width->value(), h = height->value(); const double rate = fps->value(); const Frame length = frames(duration->value());
        const bool fitted = length < contentEnd(c_.project.show);
        if (c_.edit([=](Project& p) { p.title = name; p.width = w; p.height = h; p.fps = rate; p.show.duration = length; }) && fitted)
            c_.report("Duration kept at the end of the last clip or cue; trim or move them to shorten the show");
    }
}
void MainWindow::outputSettings(bool focusSimpleAUHost) {
    if (c_.showMode || c_.busy) { c_.report(c_.showMode ? "Leave show mode to open Outputs" : "Wait for media preparation to finish"); return; }
    QDialog dialog(this); dialog.setObjectName("outputSettingsDialog"); dialog.setWindowTitle("Outputs"); dialog.setMinimumWidth(580);
    auto* outer = new QVBoxLayout(&dialog);
    auto* scroll = new QScrollArea; scroll->setWidgetResizable(true);
    auto* content = new QWidget; content->setObjectName("outputSettingsContent"); auto* layout = new QVBoxLayout(content); scroll->setWidget(content); outer->addWidget(scroll);
    dialog.resize(620, std::min(780, screen()->availableGeometry().height() - 60));
    auto* connectionStatus = new QLabel; connectionStatus->setObjectName("outputConnectionStatus"); connectionStatus->setWordWrap(true);
    layout->addWidget(connectionStatus);
    auto* stopForSettings = button("Stop All to change connections", layout); stopForSettings->setObjectName("stopForOutputSettings"); theme::setRole(stopForSettings, "danger");
    QSettings preferences;
    auto* audioBox = new QGroupBox("Audio · speakers or show interface"); auto* audioLayout = new QVBoxLayout(audioBox);
    auto* audioHint = new QLabel("Play prepares audio automatically. Selecting a device below switches audio to it. Use audio settings to apply channel or latency changes.");
    audioHint->setWordWrap(true); audioHint->setProperty("tone", "muted"); audioLayout->addWidget(audioHint);
    auto* form = new QFormLayout; audioLayout->addLayout(form); layout->addWidget(audioBox);
    auto* api = new QComboBox; auto* devices = new QComboBox; auto* channels = intSpin(1, std::numeric_limits<int>::max()); channels->setValue(2);
    auto* buffer = new QComboBox; for (int n : {128, 256, 512, 1024, 2048}) buffer->addItem(QString::number(n) + " samples", n); buffer->setCurrentIndex(2);
    const auto apis = c_.device.apis(); for (const auto& [id, name] : apis) api->addItem(name, static_cast<int>(id));
    const int previousApi = api->findData(preferences.value("audio/api", static_cast<int>(RtAudio::UNSPECIFIED)).toInt());
    if (previousApi >= 0) api->setCurrentIndex(previousApi);
    auto refreshDevices = [&] {
        const int requestedChannels = channels->value();
        devices->clear(); const auto selected = static_cast<RtAudio::Api>(api->currentData().toInt());
        // Inspecting a live/held show must not probe and load audio drivers.
        if (!c_.canEdit(false)) {
            devices->addItem(c_.audioName.isEmpty() ? "Audio not configured" : c_.audioName);
            devices->setItemData(0, c_.device.channels(), Qt::UserRole + 1);
            channels->setMaximum(std::max(1, static_cast<int>(c_.device.channels())));
            return;
        }
        try {
            const auto list = c_.device.devices(selected); int defaultIndex = -1;
            const auto savedApi = static_cast<RtAudio::Api>(preferences.value("audio/api", 0).toInt());
            const QString savedName = selected == savedApi || savedApi == RtAudio::UNSPECIFIED ? preferences.value("audio/device").toString() : QString();
            const auto preferred = playbackDevice(list, savedName);
            for (const auto& d : list) { devices->addItem(QString("%1 (%2 outputs)").arg(d.name).arg(d.channels), d.id); devices->setItemData(devices->count() - 1, d.channels, Qt::UserRole + 1);
                devices->setItemData(devices->count() - 1, d.name, Qt::UserRole + 2); if (preferred && d.id == preferred->id) defaultIndex = devices->count() - 1; }
            if (!preferred && !savedName.isEmpty()) {
                devices->addItem(savedName + " (missing)"); defaultIndex = devices->count() - 1;
                devices->setItemData(defaultIndex, std::numeric_limits<int>::max(), Qt::UserRole + 1);
            }
            devices->setCurrentIndex(defaultIndex);
        } catch (const std::exception& error) { c_.report(QString::fromUtf8(error.what())); }
        channels->setMaximum(std::max(1, devices->currentData(Qt::UserRole + 1).toInt()));
        channels->setValue(requestedChannels);
    };
    connect(api, &QComboBox::currentIndexChanged, &dialog, refreshDevices);
    connect(devices, &QComboBox::currentIndexChanged, &dialog, [&] { channels->setMaximum(std::max(1, devices->currentData(Qt::UserRole + 1).toInt())); }); refreshDevices();
    channels->setValue(preferences.value("audio/channels", 2).toInt());
    const int savedBufferVal = preferences.value("audio/buffer", 512).toInt();
    int savedBuffer = buffer->findData(savedBufferVal);
    if (savedBuffer < 0 && savedBufferVal >= 32 && savedBufferVal <= 8192) {
        buffer->addItem(QString::number(savedBufferVal) + " samples", savedBufferVal);
        savedBuffer = buffer->count() - 1;
    }
    if (savedBuffer >= 0) buffer->setCurrentIndex(savedBuffer);
    devices->setObjectName("audioOutputDevice"); channels->setObjectName("audioOutputChannels");
    form->addRow("Play sound through", devices); form->addRow("Outputs to use", channels);
    auto* advanced = new QGroupBox("Advanced audio settings"); auto* advancedForm = new QFormLayout(advanced);
    advancedForm->addRow("Audio driver", api); advancedForm->addRow("Buffer size", buffer);
    auto* advancedToggle = new QCheckBox("Show driver and latency settings"); form->addRow(advancedToggle); form->addRow(advanced);
    advanced->hide(); connect(advancedToggle, &QCheckBox::toggled, advanced, &QWidget::setVisible);
    buffer->setToolTip("512 samples is a good starting point. Increase if audio crackles; decrease for lower latency.");
    channels->setToolTip("Stereo speakers use 2 outputs. A show interface may need more for Guide and Click.");
    auto* audioApply = button("Use audio settings"); audioApply->setObjectName("connectAudioOutput"); form->addRow(audioApply);
    auto useAudio = [&] {
        if (!devices->currentData().isValid()) { c_.report("Choose an available audio output, or plug in the missing device and click Refresh devices."); return; }
        const bool ok = c_.configureAudio(static_cast<RtAudio::Api>(api->currentData().toInt()), devices->currentData().toUInt(), devices->currentData(Qt::UserRole + 2).toString(), channels->value(), buffer->currentData().toUInt());
        if (!ok) QMessageBox::warning(&dialog, "Audio connection failed", c_.status);
    };
    connect(audioApply, &QPushButton::clicked, &dialog, useAudio);
    connect(devices, &QComboBox::activated, &dialog, useAudio);
    auto* routing = new QLabel("Track routing is edited in the track inspector.\nGuide and Click start disconnected. For one interface with four outputs,\nuse Main 1/2, Guide 3/Off, Click 4/Off. Windows: prefer the interface's ASIO driver."); routing->setWordWrap(true); routing->setProperty("tone", "muted"); form->addRow(routing);
    auto* playbackBox = new QGroupBox("Playback · audio reliability"); auto* playbackForm = new QFormLayout(playbackBox); layout->addWidget(playbackBox);
    auto* sources = new QComboBox; sources->setObjectName("audioSourcePreparation");
    sources->addItem("Stream from media files · fast import", static_cast<int>(AudioPreparation::Stream));
    sources->addItem("Prepared cache · steadiest playback", static_cast<int>(AudioPreparation::Prepared));
    sources->setCurrentIndex(sources->findData(static_cast<int>(audioPreparation())));
    sources->setToolTip("Streaming decodes compressed audio while the show plays, so imports are quick while building a show.\n"
        "Prepared decodes everything once into a disk cache before playback; choose it on the show machine before a performance.");
    auto* late = new QComboBox; late->setObjectName("lateAudioPolicy");
    late->addItem("Freeze show time until it is ready", static_cast<int>(LateAudio::Freeze));
    late->addItem("Keep time and leave a short gap", static_cast<int>(LateAudio::Gap));
    late->setCurrentIndex(late->findData(static_cast<int>(c_.transport.lateAudio())));
    late->setToolTip("Freeze keeps every track, cue and hold aligned, but the show runs slightly late.\n"
        "Gap keeps the show on time with outside clocks (a band, timecode, external video); only the late sound drops out briefly.");
    playbackForm->addRow("Audio sources", sources); playbackForm->addRow("If audio is late", late);
    auto* clearCache = button("Clear audio cache"); clearCache->setObjectName("clearAudioCache");
    auto showCacheSize = [clearCache] { clearCache->setText("Clear audio cache · " + QLocale().formattedDataSize(detail::audioCacheBytes())); };
    showCacheSize(); playbackForm->addRow(clearCache);
    clearCache->setToolTip("Removes prepared audio and waveform files the open show is not using. Other shows prepare or measure their audio again when opened.");
    connect(clearCache, &QPushButton::clicked, &dialog, [this, showCacheSize] {
        const auto before = detail::audioCacheBytes(); detail::trimAudioCache(0); const auto after = detail::audioCacheBytes();
        // What remains is in use (by this show or another running instance), the small source index, or
        // everything when another instance is trimming at the same moment.
        c_.report("Freed " + QLocale().formattedDataSize(std::max<qint64>(0, before - after)) + " of audio cache." +
            (after > 0 ? " " + QLocale().formattedDataSize(after) + " remains in the cache." : QString()));
        showCacheSize();
    });
    connect(late, &QComboBox::activated, &dialog, [&] { c_.setLateAudio(static_cast<LateAudio>(late->currentData().toInt())); });
    connect(sources, &QComboBox::activated, &dialog, [&] {
        const auto chosen = static_cast<AudioPreparation>(sources->currentData().toInt()), previous = audioPreparation();
        // Choosing the current mode again retries sources still on the other one (after a failed reload).
        if (chosen == previous && !c_.audioDiffersFrom(chosen)) return;
        if (!c_.canEdit()) { sources->setCurrentIndex(sources->findData(static_cast<int>(previous))); return; }
        // The reload's outcome (possibly restoring previous) is reported in the editor, not this dialog.
        c_.setAudioPreparation(chosen); dialog.reject(); reloadAudio(previous);
    });
    auto* midiBox = new QGroupBox("MIDI · control lights, instruments or other apps"); auto* midiForm = new QFormLayout(midiBox); layout->addWidget(midiBox);
    auto* midiHint = new QLabel("Only needed for cues that send MIDI. Choose a destination once; selecting it connects immediately and Play reconnects it next time.");
    midiHint->setWordWrap(true); midiHint->setProperty("tone", "muted"); midiForm->addRow(midiHint);
    auto* midiPort = new QComboBox; midiPort->setObjectName("midiOutputDevice");
    auto refreshMidi = [&] {
        midiPort->clear(); midiPort->addItem("No MIDI device", -1);
        const QString remembered = c_.midi.connected() ? c_.midi.name() : QSettings().value("midi/port").toString();
        const auto ports = c_.canEdit(false) ? c_.midi.ports() : QStringList{c_.midi.name()};
        for (int i = 0; i < ports.size(); ++i) if (!ports[i].isEmpty()) midiPort->addItem(ports[i], i);
        const int savedPort = midiPort->findText(remembered);
        if (savedPort >= 0) midiPort->setCurrentIndex(savedPort);
        else if (!remembered.isEmpty()) { midiPort->addItem(remembered + " (missing)", -2); midiPort->setCurrentIndex(midiPort->count() - 1); }
    };
    refreshMidi(); midiForm->addRow("Send cues to", midiPort);
    auto* midiConnect = button("Reconnect MIDI device"); midiConnect->setObjectName("connectMidiOutput"); midiForm->addRow(midiConnect);
    auto useMidi = [&] {
        const int port = midiPort->currentData().toInt();
        if (port == -2) { c_.report("This MIDI destination is missing. Plug it in and click Refresh devices."); return; }
        if (!c_.configureMidi(port)) QMessageBox::warning(&dialog, "MIDI connection failed", c_.status);
    };
    connect(midiPort, &QComboBox::activated, &dialog, useMidi);
    connect(midiConnect, &QPushButton::clicked, &dialog, useMidi);
    auto* refreshPorts = button("Refresh devices", layout); refreshPorts->setObjectName("refreshOutputDevices");
    connect(refreshPorts, &QPushButton::clicked, &dialog, [&] { if (c_.canEdit(false)) { refreshDevices(); refreshMidi(); } });
    auto* displayBox = new QGroupBox("Picture · audience display"); auto* displayForm = new QFormLayout(displayBox); layout->addWidget(displayBox);
    auto* displays = new QComboBox; displays->setObjectName("audienceOutputDisplay"); const auto screens = QGuiApplication::screens();
    for (int i = 0; i < screens.size(); ++i) displays->addItem(QString("%1 · %2 × %3%4").arg(screens[i]->name()).arg(screens[i]->size().width()).arg(screens[i]->size().height()).arg(screens[i] == screen() ? " (editor)" : ""), i);
    displayForm->addRow("Show picture on", displays); auto* displayOpen = button("Open fullscreen program output"); displayOpen->setObjectName("openProgramDisplay"); displayForm->addRow(displayOpen);
    if (const int remembered = displays->findText(QSettings().value("display/screen").toString(), Qt::MatchStartsWith); remembered >= 0) displays->setCurrentIndex(remembered);
    connect(displayOpen, &QPushButton::clicked, &dialog, [&] { openOutput(displays->currentData().toInt()); });
    auto* displayClose = button("Close program output"); displayForm->addRow(displayClose); connect(displayClose, &QPushButton::clicked, this, &MainWindow::closeOutput);
    auto* host = new SimpleAUHostSettings(c_);
    layout->addWidget(host);
    if (focusSimpleAUHost) QTimer::singleShot(0, &dialog, [scroll, host] {
        host->setFocus();
        scroll->ensureWidgetVisible(host);
    });
    auto* feedback = new QLabel; feedback->setWordWrap(true); feedback->setStyleSheet(QString("color: %1;").arg(theme::css(theme::warning))); outer->addWidget(feedback);
    connect(&c_, &Controller::message, &dialog, [feedback](const QString& text) { feedback->setText(text); });
    auto* close = new QDialogButtonBox(QDialogButtonBox::Close); outer->addWidget(close); connect(close, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    bool wasEditable = c_.canEdit(false);
    auto updateConnections = [&] {
        if (c_.showMode || c_.busy) { dialog.reject(); return; }
        const bool editable = c_.canEdit(false);
        if (editable && !wasEditable) {
            const int requestedChannels = preferences.value("audio/channels", 2).toInt();
            refreshDevices(); refreshMidi(); channels->setValue(requestedChannels);
        }
        wasEditable = editable;
        const QString reason = editable ? QString() : "Use Stop All before changing audio, MIDI or SimpleAUHost connections.";
        for (QWidget* control : std::initializer_list<QWidget*>{api, devices, channels, buffer, sources, midiPort, midiConnect, refreshPorts, host}) {
            // The lock reason replaces a control's own guidance only while locked.
            if (!control->property("guidance").isValid()) control->setProperty("guidance", control->toolTip());
            control->setEnabled(editable); control->setToolTip(editable ? control->property("guidance").toString() : reason);
        }
        const bool audioAvailable = devices->currentData().isValid();
        audioApply->setEnabled(editable && audioAvailable);
        audioApply->setToolTip(editable && !audioAvailable ? "Choose an available device or click Refresh devices after plugging it in" : reason);
        stopForSettings->setVisible(!editable);
        const QString state = c_.transport.state() == State::Held ? "Held at a stop marker." : c_.transport.state() == State::Playing ? "Playback is running." : "Async audio or video is still running.";
        connectionStatus->setText(editable ?
            (c_.device.running() ? "Audio: " + c_.audioName : "Audio: automatic on Play") + "\n" +
            (c_.midi.connected() ? "MIDI: " + c_.midi.name() : c_.needsMidi() ? "MIDI: choose a destination for this show's cues" : "MIDI: not needed for this show") : state + " Audio, MIDI and SimpleAUHost connections are locked. Use Stop All to silence audio and unlock them.");
        displayOpen->setEnabled(displays->count() > 0);
    };
    connect(&c_, &Controller::tick, &dialog, updateConnections);
    connect(&c_, &Controller::changed, &dialog, updateConnections);
    connect(stopForSettings, &QPushButton::clicked, &dialog, [&] { c_.stopAll(); updateConnections(); });
    updateConnections(); dialog.exec();
}
void MainWindow::openOutput(int index, bool confirmEditorCover) {
    const auto screens = QGuiApplication::screens(); if (index < 0 || index >= screens.size()) return;
    QPointer<QScreen> target(screens[index]);
    if (!outputWindow_) {
        outputWindow_ = new QWidget(this, Qt::Window | Qt::FramelessWindowHint); outputWindow_->setWindowTitle("SimpleAVShow — Program"); outputWindow_->setStyleSheet("background: black;");
        auto* layout = new QVBoxLayout(outputWindow_); layout->setContentsMargins(0, 0, 0, 0); output_ = new ProgramView; layout->addWidget(output_);
        outputWindow_->setCursor(Qt::BlankCursor);
        auto* close = new QShortcut(QKeySequence::Close, outputWindow_); connect(close, &QShortcut::activated, this, &MainWindow::closeOutput);
    }
    if (confirmEditorCover && target == screen() && QMessageBox::question(this, "Cover the editor?",
            "This display shows the editor. The program output will cover it until you press " + QKeySequence(QKeySequence::Close).toString(QKeySequence::NativeText) + " on the output.",
            QMessageBox::Ok | QMessageBox::Cancel, QMessageBox::Cancel) != QMessageBox::Ok) return;
    // Revalidate the target screen after the confirmation dialog's nested event loop in case it was unplugged.
    if (!target || !QGuiApplication::screens().contains(target.data())) {
        c_.report("Selected program display is no longer connected.");
        return;
    }
    outputLost_ = false;
    outputTargetScreen_ = target;
    outputScreen_ = target->name();
    outputScreenManufacturer_ = target->manufacturer();
    outputScreenModel_ = target->model();
    outputScreenSerial_ = target->serialNumber();
    outputWasNonEditor_ = (target.data() != screen());
    // Remember any other already-connected displays sharing the exact same reported identity so
    // unplugging the chosen display never redirects fullscreen output onto a surviving twin monitor.
    outputTwinScreens_.clear();
    for (QScreen* s : QGuiApplication::screens()) {
        if (!s || s == target.data()) continue;
        if (s->name() == outputScreen_ && s->manufacturer() == outputScreenManufacturer_ &&
            s->model() == outputScreenModel_ && s->serialNumber() == outputScreenSerial_) {
            outputTwinScreens_.append(s);
        }
    }
    QSettings().setValue("display/screen", outputScreen_);
    openingOutput_ = true;
    output_->setPicture(c_.compose()); outputWindow_->hide(); outputWindow_->winId();
    if (auto* handle = outputWindow_->windowHandle()) {
        disconnect(outputScreenConn_);
        outputScreenConn_ = connect(handle, &QWindow::screenChanged, this, &MainWindow::onOutputWindowScreenChanged);
        handle->setScreen(target.data());
    }
    outputWindow_->setGeometry(target->geometry()); outputWindow_->showFullScreen();
#ifdef Q_OS_WIN
    // Windows can choose the primary monitor during the fullscreen transition.
    // Apply the selected screen and native geometry after that transition too.
    if (auto* handle = outputWindow_->windowHandle()) {
        handle->setScreen(target.data());
        handle->setGeometry(target->geometry());
    }
#endif
    openingOutput_ = false;
    activateWindow(); updatePlayback();
}
int MainWindow::defaultOutputScreen() const {
    // Prefer the remembered display, then the first display that is not showing the editor.
    const auto screens = QGuiApplication::screens(); if (screens.isEmpty()) return -1;
    int match = -1, matches = 0; // outputScreen_ starts as the remembered display/screen setting.
    for (int i = 0; i < screens.size(); ++i) if (!outputScreen_.isEmpty() && screens[i]->name() == outputScreen_) { match = i; ++matches; }
    if (matches == 1) return match;
    for (int i = 0; i < screens.size(); ++i) if (screens[i] != screen()) return i;
    return std::max(0, int(screens.indexOf(screen())));
}
void MainWindow::closeOutput() {
    outputLost_ = false; outputTargetScreen_.clear(); outputTwinScreens_.clear();
    if (outputWindow_) outputWindow_->hide();
    updatePlayback();
}
void MainWindow::confirmCloseOutput() {
    if (!outputWindow_ || !outputWindow_->isVisible()) return;
    if (c_.showMode && QMessageBox::question(this, "Close show output?", "The audience will no longer see the program picture.",
            QMessageBox::Close | QMessageBox::Cancel, QMessageBox::Cancel) != QMessageBox::Close) return;
    closeOutput();
}
void MainWindow::toggleOutput() {
    if (outputWindow_ && outputWindow_->isVisible()) confirmCloseOutput();
    else openOutput(defaultOutputScreen());
}
void MainWindow::showOutputMenu() {
    QMenu menu(this); menu.setObjectName("showOutputMenu");
    const auto screens = QGuiApplication::screens();
    const bool outputOpen = outputWindow_ && outputWindow_->isVisible();
    menu.addSection("Show output on");
    for (int i = 0; i < screens.size(); ++i) {
        auto* action = menu.addAction(QString("%1 · %2 × %3%4").arg(screens[i]->name()).arg(screens[i]->size().width()).arg(screens[i]->size().height())
            .arg(screens[i] == screen() ? " (editor)" : ""));
        action->setCheckable(true); action->setChecked(outputOpen && outputWindow_->screen() == screens[i]);
        // Resolve the screen on click: displays can come and go while the menu is open.
        connect(action, &QAction::triggered, this, [this, target = QPointer<QScreen>(screens[i])] {
            const int index = target ? int(QGuiApplication::screens().indexOf(target.data())) : -1;
            if (index < 0) { c_.report("That display is no longer connected."); return; }
            // Re-selecting the display already showing the program must not interrupt the live picture.
            if (outputWindow_ && outputWindow_->isVisible() && outputWindow_->screen() == target.data()) return;
            openOutput(index);
        });
    }
    if (outputOpen) {
        menu.addSeparator();
        connect(menu.addAction("Close show output"), &QAction::triggered, this, &MainWindow::confirmCloseOutput);
    }
    menu.addSeparator();
    auto* settings = menu.addAction("Output settings…", this, &MainWindow::outputSettings);
    settings->setEnabled(outputsAction_->isEnabled()); settings->setToolTip(outputsAction_->toolTip()); menu.setToolTipsVisible(true);
    menu.exec(showOutputMenuButton_->mapToGlobal(QPoint(0, showOutputMenuButton_->height())));
}
void MainWindow::onOutputWindowScreenChanged(QScreen*) {
    if (!openingOutput_) screensChanged();
}
void MainWindow::screensChanged() {
    // A display that drops out must not leave a frameless fullscreen window over the editor; it returns with the display.
    // Track the exact QScreen pointer while open so same-named displays cannot hijack fullscreen output on unplug.
    if (outputWindow_ && outputWindow_->isVisible()) {
        const auto screens = QGuiApplication::screens();
        const bool targetValid = outputTargetScreen_ && screens.contains(outputTargetScreen_.data());
        const bool onTarget = targetValid && outputWindow_->screen() == outputTargetScreen_.data();
        const bool hijackedEditor = outputWasNonEditor_ && outputWindow_->screen() == screen();
        if (!targetValid || !onTarget || hijackedEditor) {
            outputWindow_->hide(); outputTargetScreen_.clear(); outputLost_ = true;
            c_.report("Program display “" + outputScreen_ + "” disconnected. The output reopens when it returns."); c_.playbackProblem = c_.status;
            return;
        }
    } else if (outputLost_) {
        const auto screens = QGuiApplication::screens();
        int matchedIndex = -1;
        int matchCount = 0;
        for (int i = 0; i < screens.size(); ++i) {
            QScreen* s = screens[i];
            if (s == screen()) continue;
            bool isSurvivingTwin = false;
            for (const auto& twin : outputTwinScreens_) if (twin && twin.data() == s) { isSurvivingTwin = true; break; }
            if (isSurvivingTwin) continue;
            const bool exactIdentity = s->name() == outputScreen_ &&
                s->manufacturer() == outputScreenManufacturer_ &&
                s->model() == outputScreenModel_ &&
                s->serialNumber() == outputScreenSerial_;
            if (exactIdentity) { matchedIndex = i; ++matchCount; }
        }
        // Only auto-reopen on an unambiguous non-editor identity match so a duplicate-named screen cannot steal output.
        if (matchCount == 1 && matchedIndex >= 0) {
            outputLost_ = false; openOutput(matchedIndex, false);
            c_.report("Program display “" + outputScreen_ + "” reconnected."); if (c_.playbackProblem.contains("Program display")) c_.playbackProblem.clear();
        }
    }
}
QStringList MainWindow::showModeProblems() {
    auto problems = c_.preflight();
    const bool picture = std::any_of(c_.project.show.clips.begin(), c_.project.show.clips.end(), [this](const Clip& clip) { return c_.project.show.tracks[clip.track].visual; });
    if (picture && !(outputWindow_ && outputWindow_->isVisible())) problems << "The program output is not open. Click Open show output above the program preview.";
    return problems;
}
void MainWindow::requestShowMode(bool enabled) {
    if (enabled) commitInspector(); // Preflight and its revision check must see what is typed in the inspector.
    const State state = c_.transport.state();
    if (enabled) {
        if (c_.busy) {
            showButton_->setChecked(false);
            c_.report("Wait for the current file operation to finish before entering Show mode.");
            return;
        }
        // Pause agent writes during preflight confirmation without setting c_.busy,
        // so phone remote Stop All remains available during playback.
        struct PreflightGuard { Controller& c; ~PreflightGuard() { c.preflightLock = false; } };
        c_.preflightLock = true;
        PreflightGuard guard{c_};
        const quint64 initialRev = c_.projectRevision();
        const QString initialAudio = c_.audioName;
        const bool initialAudioConfigured = c_.audioConfigured();
        const bool initialAudioRunning = c_.device.running();
        const QString initialMidi = c_.midi.name();
        const bool initialMidiConnected = c_.midi.connected();
        const bool initialOutputOpen = bool(outputWindow_ && outputWindow_->isVisible());
        const auto problems = showModeProblems();
        bool confirmed = true;
        if (!problems.isEmpty()) {
            QMessageBox box(QMessageBox::Warning, "Check before the show", "Show mode can start, but these need attention:", QMessageBox::Cancel, this);
            box.setInformativeText("• " + problems.join("\n• "));
            auto* start = box.addButton("Enter Show mode anyway", QMessageBox::AcceptRole); box.setDefaultButton(QMessageBox::Cancel); box.exec();
            confirmed = box.clickedButton() == start;
        }
        if (!confirmed) { showButton_->setChecked(false); return; }
        if (c_.projectRevision() != initialRev || c_.audioName != initialAudio ||
            c_.audioConfigured() != initialAudioConfigured || c_.device.running() != initialAudioRunning ||
            c_.midi.name() != initialMidi || c_.midi.connected() != initialMidiConnected ||
            bool(outputWindow_ && outputWindow_->isVisible()) != initialOutputOpen) {
            showButton_->setChecked(false);
            c_.report("Show or output state changed during preflight; review preflight again before entering Show mode.");
            return;
        }
    } else if (state == State::Playing || state == State::Held || c_.transport.asyncVoices()) {
        if (QMessageBox::question(this, "Leave Show mode?", "The show is running. Leaving Show mode unlocks editing and timeline seeking.",
                QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel) != QMessageBox::Yes) { showButton_->setChecked(c_.showMode); return; } // The phone may have left it meanwhile.
    }
    c_.setShowMode(enabled);
}
void MainWindow::openPath(const QString& rawPath, bool discardPreviousAutosave) {
    if (!c_.canEdit()) return;
    const QString path = QFileInfo(rawPath).absoluteFilePath();
    const quint64 initialRev = c_.projectRevision();
    const QString previousAutosave = discardPreviousAutosave ? c_.autosavePath() : QString();
    const QString previousRecoveredAutosave = discardPreviousAutosave ? c_.recoveredAutosavePath() : QString();
    // A sidecar opens as unsaved edits to its show, so Save replaces the show rather than writing "x.savshow.autosave.savshow".
    QString source = path, target = isProjectPackage(path) ? QString() : path;
    bool recovered = path.endsWith(".savshow.autosave", Qt::CaseInsensitive);
    if (!recovered && !target.isEmpty()) {
        const QFileInfo targetInfo(target);
        if (targetInfo.isSymLink() && !targetInfo.canonicalFilePath().isEmpty() &&
            targetInfo.canonicalFilePath().endsWith(".savshow", Qt::CaseInsensitive)) {
            target = targetInfo.canonicalFilePath();
        }
    }
    if (recovered) target = path == Controller::untitledAutosavePath() ? QString() : target.chopped(QString(".autosave").size());
    else if (!target.isEmpty()) {
        // Check both the canonical show's sidecar and (for legacy symlink opens) the symlink's own sidecar.
        const QDateTime savedMtime = QFileInfo(target).lastModified();
        QFileInfo newestSidecar;
        for (const QString& candidatePath : {target + ".autosave", path + ".autosave"}) {
            const QFileInfo candidate(candidatePath);
            if (!candidate.exists() || candidate.lastModified() <= savedMtime) continue;
            if (!newestSidecar.exists() || candidate.lastModified() > newestSidecar.lastModified())
                newestSidecar = candidate;
        }
        if (newestSidecar.exists()) {
            QMessageBox box(QMessageBox::Question, "Recover unsaved changes?",
                "An autosave of “" + QFileInfo(target).fileName() + "” from " + QLocale().toString(newestSidecar.lastModified(), QLocale::ShortFormat) + " is newer than the saved show.",
                QMessageBox::NoButton, this);
            box.setInformativeText("Recovering opens the autosave as unsaved changes. Opening the saved show keeps the autosave until the next autosave or save replaces it.");
            auto* recover = box.addButton("Recover autosave", QMessageBox::AcceptRole);
            box.addButton("Open saved show", QMessageBox::RejectRole); box.setDefaultButton(recover); box.exec();
            if (box.clickedButton() == recover) { source = newestSidecar.filePath(); recovered = true; }
        }
    }
    if (!c_.canEdit() || c_.projectRevision() != initialRev) { c_.report("Open cancelled because the show changed."); return; }
    const quint64 lease = c_.acquireBusy();
    if (!lease) { c_.report("Wait for the current file operation to finish"); return; }
    const quint64 expectedRev = initialRev;
    auto* progress = new QProgressDialog("Opening project and preparing media…", QString(), 0, 0, this); progress->setWindowModality(Qt::WindowModal); progress->setMinimumDuration(0); progress->show();
    auto* watcher = new QFutureWatcher<ProjectResult>(this);
    connect(watcher, &QFutureWatcher<ProjectResult>::finished, this, [this, watcher, progress, path, source, target, recovered, lease, expectedRev, previousAutosave, previousRecoveredAutosave] {
        const auto result = watcher->result(); c_.releaseBusy(lease); progress->deleteLater(); watcher->deleteLater();
        if (!result.error.isEmpty()) { QMessageBox::warning(this, "Could not open project", result.error); return; }
        if (!c_.canEdit() || c_.projectRevision() != expectedRev) { c_.report("Open cancelled because the show changed while loading."); return; }
        const auto sameFile = [](const QString& a, const QString& b) {
            if (a.isEmpty() || b.isEmpty()) return false;
            const QFileInfo ia(a), ib(b);
            if (ia.exists() && ib.exists() && ia.canonicalFilePath() == ib.canonicalFilePath()) return true;
            return QDir::cleanPath(ia.absoluteFilePath()) == QDir::cleanPath(ib.absoluteFilePath());
        };
        if (!previousAutosave.isEmpty() && !sameFile(previousAutosave, source) && !sameFile(previousAutosave, path))
            QFile::remove(previousAutosave);
        if (!previousRecoveredAutosave.isEmpty() && !sameFile(previousRecoveredAutosave, source) && !sameFile(previousRecoveredAutosave, path))
            QFile::remove(previousRecoveredAutosave);
        timeline_->selectedClip.clear(); timeline_->selectedMarker.clear(); timeline_->selectedTrack = 0;
        const bool markDirty = recovered || isProjectPackage(path);
        QString readyMessage;
        if (recovered)
            readyMessage = target.isEmpty() ? "Recovered an unsaved show. Save it to keep it." : "Recovered autosave. Save to replace " + QFileInfo(target).fileName() + ".";
        else if (isProjectPackage(path))
            readyMessage = "Opened package. Save this show to keep an editable copy, or use Export package to share it.";
        c_.replace(result.project, target, markDirty, readyMessage);
        // Record every successful open, even when the path did not change (e.g. reopening after clearing the list).
        if (!target.isEmpty()) addRecentProject(target);
        else if (isProjectPackage(path)) addRecentProject(path);
        if (recovered && !sameFile(source, c_.autosavePath()))
            c_.setRecoveredAutosavePath(source);
        QTimer::singleShot(0, this, [this] { if (std::any_of(c_.project.assets.cbegin(), c_.project.assets.cend(), [](const MediaAsset& a) { return a.offline; })) relinkMedia(true); });
    });
    watcher->setFuture(QtConcurrent::run([source] { ProjectResult result; try { result.project = readProject(source); } catch (const std::exception& e) { result.error = QString::fromUtf8(e.what()); } return result; }));
}
namespace { constexpr int maxRecentProjects = 10; }
void MainWindow::addRecentProject(const QString& rawPath) {
    const QString path = QFileInfo(rawPath).absoluteFilePath();
    QStringList recent = QSettings().value("recent/projects").toStringList();
    recent.removeAll(path); recent.prepend(path);
    while (recent.size() > maxRecentProjects) recent.removeLast();
    QSettings().setValue("recent/projects", recent);
    rebuildRecentMenu();
}
void MainWindow::rebuildRecentMenu() {
    if (!recentMenu_) return;
    recentMenu_->clear();
    const QStringList recent = QSettings().value("recent/projects").toStringList();
    for (int i = 0; i < recent.size(); ++i) {
        const QString path = recent[i];
        const QFileInfo info(path);
        auto* action = recentMenu_->addAction(QString("&%1  %2").arg((i + 1) % 10).arg(info.fileName()), this, [this, path] {
            if (!QFileInfo::exists(path)) {
                if (QMessageBox::question(this, "Show not found", "“" + path + "” no longer exists. Remove it from the recent list?") == QMessageBox::Yes) {
                    QStringList list = QSettings().value("recent/projects").toStringList(); list.removeAll(path);
                    QSettings().setValue("recent/projects", list); rebuildRecentMenu();
                }
                return;
            }
            quint64 confirmedRev = 0;
            bool shouldDiscardAutosave = false;
            if (!c_.canEdit() || !checkDiscard(&confirmedRev, false, &shouldDiscardAutosave)) return;
            if (!c_.canEdit() || c_.projectRevision() != confirmedRev) { c_.report("Open cancelled because the show changed."); return; }
            openPath(path, shouldDiscardAutosave);
        });
        action->setToolTip(path);
        if (!info.exists()) action->setText(action->text() + "  (missing)");
    }
    if (recent.isEmpty()) recentMenu_->addAction("No recent shows")->setEnabled(false);
    else {
        recentMenu_->addSeparator();
        recentMenu_->addAction("Clear recent shows", this, [this] { QSettings().remove("recent/projects"); rebuildRecentMenu(); });
    }
}
void MainWindow::save(bool as) {
    if (!c_.canEdit()) return;
    commitInspector(); // A shortcut keeps focus in the field, so save what is typed there first.
    const quint64 initialRev = c_.projectRevision();
    QString target = c_.path;
    if (as || target.isEmpty()) target = QFileDialog::getSaveFileName(this, "Save show", target, "SimpleAVShow (*.savshow)");
    if (target.isEmpty()) return;
    if (!c_.canEdit() || c_.projectRevision() != initialRev) { c_.report("Save cancelled because the show changed."); return; }
    if (!target.endsWith(".savshow", Qt::CaseInsensitive)) target += ".savshow";
    if (const QFileInfo ti(target); ti.isSymLink() && !ti.canonicalFilePath().isEmpty()) {
        if (!ti.canonicalFilePath().endsWith(".savshow", Qt::CaseInsensitive)) {
            c_.report("Save failed: Refusing to overwrite symlink target that is not a .savshow file");
            QMessageBox::warning(this, "Could not save", "Refusing to overwrite symlink target that is not a .savshow file");
            return;
        }
        target = ti.canonicalFilePath();
    }
    if (!c_.savingCopiesMedia()) { c_.save(target); return; }
    // Copying package media can take minutes; stage into a temporary sibling directory first so
    // a failed manifest write rolls back cleanly without leaving orphaned copies behind.
    const quint64 lease = c_.acquireBusy();
    if (!lease) { c_.report("Wait for the current file operation to finish"); return; }
    const QString directory = Controller::mediaDirectory(target);
    const QString stageParent = QDir(directory).exists() ? directory : QFileInfo(target).absolutePath();
    auto stagingDir = std::make_shared<QTemporaryDir>(stageParent + "/.simpleavshow-save-XXXXXX");
    if (!stagingDir->isValid()) {
        c_.releaseBusy(lease);
        c_.report("Save failed: Cannot create staging directory next to target file");
        QMessageBox::warning(this, "Could not save", "Cannot create staging directory next to target file");
        return;
    }
    const quint64 expectedRev = initialRev;
    updatePlayback();
    PackageProgress progress("Copying media next to the show…", QString(), 0, 0, this);
    progress.setWindowTitle("Saving show"); progress.setWindowModality(Qt::WindowModal); progress.setMinimumDuration(0);
    progress.setAutoClose(false); progress.setAutoReset(false); progress.setCancelButton(nullptr);
    struct GuiSavePrep { Project candidate; StagedProjectMedia staged; QString error; };
    QFutureWatcher<GuiSavePrep> watcher;
    QEventLoop loop;
    bool completed = false;
    GuiSavePrep result;
    connect(&watcher, &QFutureWatcher<GuiSavePrep>::finished, &loop, [&] {
        result = watcher.result();
        completed = true;
        c_.releaseBusy(lease);
        progress.hide();
        loop.quit();
    });
    watcher.setFuture(QtConcurrent::run([candidate = c_.project, stagingDir, directory]() mutable {
        GuiSavePrep res;
        try {
            res.staged = stageProjectMedia(candidate, stagingDir->path(), directory);
            res.candidate = std::move(candidate);
        } catch (const std::exception& e) { res.error = QString::fromUtf8(e.what()); }
        return res;
    }));
    progress.show();
    if (!completed) loop.exec();
    if (!result.error.isEmpty()) { c_.report("Save failed: " + result.error); QMessageBox::warning(this, "Could not save", result.error); refresh(); return; }
    if (!c_.canEdit() || c_.projectRevision() != expectedRev) { c_.report("Save cancelled because the show changed."); refresh(); return; }
    if (QFileInfo(target).isSymLink()) { c_.report("Save cancelled because destination became a symbolic link."); refresh(); return; }
    PublishedMediaRollback rollback;
    try {
        rollback = publishStagedProjectMedia(result.candidate, stagingDir->path(), directory, result.staged);
    } catch (const std::exception& e) {
        c_.report("Save failed: " + QString::fromUtf8(e.what()));
        QMessageBox::warning(this, "Could not save", QString::fromUtf8(e.what()));
        refresh();
        return;
    }
    if (!c_.commitSave(std::move(result.candidate), target)) {
        rollback.rollback();
        QMessageBox::warning(this, "Could not save", c_.status);
        refresh();
    }
}
void MainWindow::exportPackage() {
    if (!c_.canEdit()) return;
    commitInspector(); // As in save(): include what is typed in the inspector before the dialog takes focus.
    const quint64 initialRev = c_.projectRevision();
    const QString suggested = c_.path.isEmpty() ? "show.savpack" : QFileInfo(c_.path).absoluteDir().filePath(QFileInfo(c_.path).completeBaseName() + ".savpack");
    QFileDialog dialog(this, "Export show package", suggested, "SimpleAVShow package (*.savpack)");
    dialog.setAcceptMode(QFileDialog::AcceptSave); dialog.setDefaultSuffix("savpack");
    if (dialog.exec() != QDialog::Accepted || dialog.selectedFiles().isEmpty()) return;
    if (!c_.canEdit() || c_.projectRevision() != initialRev) { c_.report("Export cancelled because the show changed."); return; }
    auto target = dialog.selectedFiles().front();
    if (!isProjectPackage(target)) {
        target += ".savpack";
        if (QFileInfo::exists(target) && QMessageBox::question(this, "Replace package?", "A package with this name already exists. Replace it?", QMessageBox::Yes | QMessageBox::No, QMessageBox::No) != QMessageBox::Yes) return;
        if (!c_.canEdit() || c_.projectRevision() != initialRev) { c_.report("Export cancelled because the show changed."); return; }
    }
    writePackage(target);
}
void MainWindow::writePackage(const QString& path) {
    if (!c_.canEdit()) return;
    const quint64 lease = c_.acquireBusy();
    if (!lease) { c_.report("Wait for the current file operation to finish"); return; }
    updatePlayback();
    PackageProgress progress("Collecting show and media into a package…", QString(), 0, 0, this);
    progress.setWindowTitle("Exporting show package");
    progress.setWindowModality(Qt::WindowModal); progress.setMinimumDuration(0);
    progress.setAutoClose(false); progress.setAutoReset(false); progress.setCancelButton(nullptr);
    QFutureWatcher<QString> watcher;
    QEventLoop loop;
    bool completed = false;
    QString error;
    connect(&watcher, &QFutureWatcher<QString>::finished, &loop, [&] {
        error = watcher.result();
        completed = true;
        c_.releaseBusy(lease);
        progress.hide();
        loop.quit();
    });
    const Project snapshot = c_.project;
    watcher.setFuture(QtConcurrent::run([snapshot, path] {
        try { writeProjectPackage(snapshot, path); return QString(); }
        catch (const std::exception& e) { return QString::fromUtf8(e.what()); }
    }));
    progress.show();
    if (!completed) loop.exec();
    if (!error.isEmpty()) {
        c_.report("Package failed: " + error);
        QMessageBox::warning(this, "Could not write package", error);
    } else {
        c_.report("Exported " + QFileInfo(path).fileName());
    }
    refresh();
}
void MainWindow::offerUntitledRecovery() {
    const QFileInfo sidecar(Controller::untitledAutosavePath());
    if (!sidecar.exists() || !c_.canEdit(false)) return;
    const auto answer = QMessageBox::question(this, "Recover unsaved show?",
        "SimpleAVShow closed before an untitled show was saved. Recover the autosave from " + QLocale().toString(sidecar.lastModified(), QLocale::ShortFormat) + "?",
        QMessageBox::Yes | QMessageBox::Discard, QMessageBox::Yes);
    if (answer == QMessageBox::Yes) openPath(sidecar.filePath());
    else QFile::remove(sidecar.filePath());
}
bool MainWindow::checkDiscard(quint64* confirmedRev, bool discardAutosaveNow, bool* shouldDiscardAutosave) {
    commitInspector(); // Typed text counts as an unsaved change before deciding whether to ask.
    if (shouldDiscardAutosave) *shouldDiscardAutosave = false;
    if (!c_.dirty) {
        if (confirmedRev) *confirmedRev = c_.projectRevision();
        return true;
    }
    const quint64 before = c_.projectRevision();
    const auto result = QMessageBox::question(this, "Unsaved show", "Save changes to this show?", QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel);
    if (result == QMessageBox::Cancel) return false;
    if (result == QMessageBox::Save) {
        if (c_.projectRevision() != before) {
            c_.report("Save cancelled because the show changed while the prompt was open.");
            return false;
        }
        save();
        if (c_.dirty) return false;
        if (confirmedRev) *confirmedRev = c_.projectRevision();
        return true;
    }
    if (c_.projectRevision() != before) {
        c_.report("Discard cancelled because the show changed while the prompt was open.");
        return false;
    }
    if (discardAutosaveNow) c_.discardAutosave();
    else if (shouldDiscardAutosave) *shouldDiscardAutosave = true;
    if (confirmedRev) *confirmedRev = before;
    return true;
}
bool MainWindow::isLive() const {
    const State state = c_.effectiveState();
    return c_.showMode || c_.playInFlight() || state == State::Playing || state == State::Held || c_.transport.asyncVoices() > 0;
}
void MainWindow::closeEvent(QCloseEvent* event) {
    if (c_.busy) { c_.report("Wait for media preparation to finish before closing"); event->ignore(); return; }
    commitInspector(); // Closing must not decide about unsaved changes before typed text is applied.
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
    quint64 confirmedRev = 0;
    bool shouldDiscardAutosave = false;
    if (!checkDiscard(&confirmedRev, false, &shouldDiscardAutosave) || c_.busy || c_.projectRevision() != confirmedRev || (!confirmedLiveStop && isLive())) {
        if (!confirmedLiveStop && isLive()) c_.report("Quit cancelled because playback or Show mode became active.");
        else if (c_.projectRevision() != confirmedRev) c_.report("Quit cancelled because the show changed.");
        event->ignore();
        return;
    }
    if (shouldDiscardAutosave) c_.discardAutosave();
    if (agentChat_) agentChat_->shutdown();
    c_.stopAll(); event->accept();
}
bool MainWindow::eventFilter(QObject* object, QEvent* event) {
    // Multiline text has no editingFinished; like the other inspector fields it applies when left.
    // A context menu takes focus only briefly; committing then would reset the text and lose the selection it acts on.
    if (object == clipText_ && event->type() == QEvent::FocusOut && static_cast<QFocusEvent*>(event)->reason() != Qt::PopupFocusReason) commitInspector();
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
    // Escape in the media filter clears the query first, then returns focus to the list (outside Show mode).
    if (key->key() == Qt::Key_Escape && !key->isAutoRepeat() && !c_.showMode && widget == mediaSearch_) {
        if (!mediaSearch_->text().isEmpty()) mediaSearch_->clear();
        else if (library_) library_->setFocus();
        return true;
    }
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
    if (isDeleteKey && !editing && !qobject_cast<QTableWidget*>(widget)) { if (!key->isAutoRepeat()) deleteSelection(); return true; }
    return QMainWindow::eventFilter(object, event);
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
            commitInspector();
            if (!mcp_.start(static_cast<quint16>(port->value()), external->isChecked())) {
                refresh(); status->setText("Cannot start MCP server: " + mcp_.errorString());
            } else {
                mcp_.markExternallyShared();
            }
        } else { mcp_.stop(); c_.report("Agent collaboration disabled."); }
    });
    connect(editing, &QCheckBox::toggled, &dialog, [&](bool on) {
        commitInspector(); mcp_.setEditingEnabled(on);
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
    auto* skip = button("Skip this version", row); skip->setObjectName("skipUpdateButton"); row->addStretch();
    auto* later = button("Later", row);
    auto* go = button(install ? "Install and restart" : "Open download page", row); go->setObjectName("installUpdateButton"); theme::setRole(go, "primary"); go->setDefault(true);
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
    port->setValue(remote_.running() ? remote_.port() : QSettings().value("remote/port", 48124).toInt());
    auto* links = new QTextEdit; links->setObjectName("remoteLinks"); links->setReadOnly(true); links->setMaximumHeight(96);
    links->setStyleSheet("font-family: 'Menlo', 'Consolas'; font-size: 14px;"); form->addRow("Open on the phone", links);
    auto* actions = new QHBoxLayout; layout->addLayout(actions);
    auto* copy = button("Copy link", actions); copy->setObjectName("copyRemoteLink");
    auto* change = button("Change link…", actions); change->setObjectName("changeRemoteLink");
    change->setToolTip("Phones using the current link stop working until they open the new one");
    actions->addStretch();
    auto* status = new QLabel; status->setObjectName("remoteStatus"); status->setWordWrap(true); layout->addWidget(status);
    auto* note = new QLabel("The link stays the same between sessions, so the page can be bookmarked or added to the home screen. "
        "Keep the phone awake and charged; the page shows when its connection drops. Stop All needs two taps on the phone.");
    note->setWordWrap(true); note->setProperty("tone", "muted"); layout->addWidget(note);
    layout->addStretch();
    const auto updateStatus = [&] {
        const int devices = remote_.clients();
        status->setText(!remote_.running() ? "Disabled." : remote_.links().isEmpty() ? "No network connection found. Connect this computer to the phone's network." :
            devices ? QString("%1 device%2 connected.").arg(devices).arg(devices == 1 ? "" : "s") : "Waiting for a phone to open the link.");
    };
    bool lastRunning = remote_.running();
    int lastSavedPort = remote_.running() ? remote_.port() : QSettings().value("remote/port", 48124).toInt();
    const auto refresh = [&] {
        QSignalBlocker block(enabled), blockPort(port);
        const bool nowRunning = remote_.running();
        enabled->setChecked(nowRunning); port->setEnabled(!nowRunning);
        if (nowRunning) {
            port->setValue(remote_.port());
            lastSavedPort = remote_.port();
        } else {
            const int persistedPort = QSettings().value("remote/port", 48124).toInt();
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
