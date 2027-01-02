#include "app/MainWindow.h"
#include "app/Fields.h"
#include "app/Inspector.h"
#include "app/OscCueEditor.h"
#include "app/Settings.h"
#include "app/SimpleAUHostSettings.h"
#include "app/Theme.h"
#include "media/AudioSources.h"
#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QGroupBox>
#include <QGuiApplication>
#include <QLabel>
#include <QLocale>
#include <QMenu>
#include <QMessageBox>
#include <QPushButton>
#include <QScreen>
#include <QScrollArea>
#include <QShortcut>
#include <QVBoxLayout>
#include <QWindow>
#include <algorithm>
#include <limits>
#include <tuple>

namespace sav {
void MainWindow::showOutputs(OutputSection focus) {
    if (c_.showMode || c_.busy) { c_.report(c_.showMode ? "Leave show mode to open Outputs" : "Wait for media preparation to finish"); return; }
    QDialog dialog(this); dialog.setObjectName("outputSettingsDialog"); dialog.setWindowTitle("Outputs"); dialog.setMinimumWidth(580);
    auto* outer = new QVBoxLayout(&dialog);
    auto* scroll = new QScrollArea; scroll->setWidgetResizable(true);
    auto* content = new QWidget; content->setObjectName("outputSettingsContent"); auto* layout = new QVBoxLayout(content); scroll->setWidget(content); outer->addWidget(scroll);
    dialog.resize(620, std::min(780, screen()->availableGeometry().height() - 60));
    auto* connectionStatus = new QLabel; connectionStatus->setObjectName("outputConnectionStatus"); connectionStatus->setWordWrap(true);
    layout->addWidget(connectionStatus);
    auto* stopForSettings = button("Stop All to change connections", layout, "stopForOutputSettings", "danger");
    const auto audio = settings::audio();
    auto* audioBox = new QGroupBox("Audio · speakers or show interface"); auto* audioLayout = new QVBoxLayout(audioBox);
    auto* audioHint = theme::note("Play prepares audio automatically. Selecting a device below switches audio to it. Use audio settings to apply channel or latency changes."); audioLayout->addWidget(audioHint);
    auto* form = new QFormLayout; audioLayout->addLayout(form); layout->addWidget(audioBox);
    auto* api = new QComboBox; auto* devices = new QComboBox; auto* channels = intSpin(1, std::numeric_limits<int>::max()); channels->setValue(2);
    auto* buffer = new QComboBox; for (int n : {128, 256, 512, 1024, 2048}) buffer->addItem(QString::number(n) + " samples", n); buffer->setCurrentIndex(2);
    const auto apis = c_.device.apis(); for (const auto& [id, name] : apis) api->addItem(name, static_cast<int>(id));
    const int previousApi = api->findData(static_cast<int>(audio.api));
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
            const auto saved = settings::audio();
            const QString savedName = selected == saved.api || saved.api == RtAudio::UNSPECIFIED ? saved.device : QString();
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
    channels->setValue(static_cast<int>(audio.channels));
    const int savedBufferVal = static_cast<int>(audio.buffer);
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
    auto* audioApply = button("Use audio settings", nullptr, "connectAudioOutput"); form->addRow(audioApply);
    auto useAudio = [&] {
        if (!devices->currentData().isValid()) { c_.report("Choose an available audio output, or plug in the missing device and click Refresh devices."); return; }
        const bool ok = c_.configureAudio(static_cast<RtAudio::Api>(api->currentData().toInt()), devices->currentData().toUInt(), devices->currentData(Qt::UserRole + 2).toString(), channels->value(), buffer->currentData().toUInt());
        if (!ok) QMessageBox::warning(&dialog, "Audio connection failed", c_.status);
    };
    connect(audioApply, &QPushButton::clicked, &dialog, useAudio);
    connect(devices, &QComboBox::activated, &dialog, useAudio);
    auto* routing = theme::note("Track routing is edited in the track inspector.\nGuide and Click start disconnected. For one interface with four outputs,\nuse Main 1/2, Guide 3/Off, Click 4/Off. Windows: prefer the interface's ASIO driver."); form->addRow(routing);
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
    auto* clearCache = button("Clear audio cache", nullptr, "clearAudioCache");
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
    auto* midiHint = theme::note("Only needed for cues that send MIDI. Choose a destination once; selecting it connects immediately and Play reconnects it next time."); midiForm->addRow(midiHint);
    auto* midiPort = new QComboBox; midiPort->setObjectName("midiOutputDevice");
    auto refreshMidi = [&] {
        midiPort->clear(); midiPort->addItem("No MIDI device", -1);
        const QString remembered = c_.midi.connected() ? c_.midi.name() : settings::midiPort();
        const auto ports = c_.canEdit(false) ? c_.midi.ports() : QStringList{c_.midi.name()};
        for (int i = 0; i < ports.size(); ++i) if (!ports[i].isEmpty()) midiPort->addItem(ports[i], i);
        const int savedPort = midiPort->findText(remembered);
        if (savedPort >= 0) midiPort->setCurrentIndex(savedPort);
        else if (!remembered.isEmpty()) { midiPort->addItem(remembered + " (missing)", -2); midiPort->setCurrentIndex(midiPort->count() - 1); }
    };
    refreshMidi(); midiForm->addRow("Send cues to", midiPort);
    auto* midiConnect = button("Reconnect MIDI device", nullptr, "connectMidiOutput"); midiForm->addRow(midiConnect);
    auto useMidi = [&] {
        const int port = midiPort->currentData().toInt();
        if (port == -2) { c_.report("This MIDI destination is missing. Plug it in and click Refresh devices."); return; }
        if (!c_.configureMidi(port)) QMessageBox::warning(&dialog, "MIDI connection failed", c_.status);
    };
    connect(midiPort, &QComboBox::activated, &dialog, useMidi);
    connect(midiConnect, &QPushButton::clicked, &dialog, useMidi);
    auto* refreshPorts = button("Refresh devices", layout, "refreshOutputDevices");
    connect(refreshPorts, &QPushButton::clicked, &dialog, [&] { if (c_.canEdit(false)) { refreshDevices(); refreshMidi(); } });
    auto* displayBox = new QGroupBox("Picture · audience display"); auto* displayForm = new QFormLayout(displayBox); layout->addWidget(displayBox);
    auto* displays = new QComboBox; displays->setObjectName("audienceOutputDisplay"); const auto screens = QGuiApplication::screens();
    for (int i = 0; i < screens.size(); ++i) displays->addItem(screenLabel(screens[i]), i);
    displayForm->addRow("Show picture on", displays); auto* displayOpen = button("Open fullscreen program output", nullptr, "openProgramDisplay"); displayForm->addRow(displayOpen);
    if (const int remembered = displays->findText(settings::outputScreen(), Qt::MatchStartsWith); remembered >= 0) displays->setCurrentIndex(remembered);
    connect(displayOpen, &QPushButton::clicked, &dialog, [&] { openOutput(displays->currentData().toInt()); });
    auto* displayClose = button("Close program output"); displayForm->addRow(displayClose); connect(displayClose, &QPushButton::clicked, this, &MainWindow::closeOutput);
    auto* host = new SimpleAUHostSettings(c_);
    layout->addWidget(host);
    auto* console = grandMA3Settings(c_);
    layout->addWidget(console);
    if (focus != OutputSection::General) QTimer::singleShot(0, &dialog, [scroll, host, console, focus] {
        auto* section = focus == OutputSection::GrandMA3 ? console : host;
        section->setFocus();
        scroll->ensureWidgetVisible(section);
    });
    auto* feedback = new QLabel; feedback->setWordWrap(true); feedback->setStyleSheet(QString("color: %1;").arg(theme::css(theme::warning))); outer->addWidget(feedback);
    connect(&c_, &Controller::message, &dialog, [feedback](const QString& text) { feedback->setText(text); });
    auto* close = new QDialogButtonBox(QDialogButtonBox::Close); outer->addWidget(close); connect(close, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    bool wasEditable = c_.canEdit(false);
    auto updateConnections = [&] {
        if (c_.showMode || c_.busy) { dialog.reject(); return; }
        const bool editable = c_.canEdit(false);
        if (editable && !wasEditable) {
            const int requestedChannels = static_cast<int>(settings::audio().channels);
            refreshDevices(); refreshMidi(); channels->setValue(requestedChannels);
        }
        wasEditable = editable;
        const QString reason = editable ? QString() : "Use Stop All before changing audio, MIDI, SimpleAUHost or grandMA3 connections.";
        for (QWidget* control : std::initializer_list<QWidget*>{api, devices, channels, buffer, sources, midiPort, midiConnect, refreshPorts, host, console}) {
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
            (c_.midi.connected() ? "MIDI: " + c_.midi.name() : c_.needsMidi() ? "MIDI: choose a destination for this show's cues" : "MIDI: not needed for this show") : state + " Audio, MIDI, SimpleAUHost and grandMA3 connections are locked. Use Stop All to silence audio and unlock them.");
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
    outputScreen_ = ScreenIdentity::of(*target);
    outputWasNonEditor_ = (target.data() != screen());
    // Remember any other already-connected displays sharing the exact same reported identity so
    // unplugging the chosen display never redirects fullscreen output onto a surviving twin monitor.
    outputTwinScreens_.clear();
    for (QScreen* s : QGuiApplication::screens())
        if (s && s != target.data() && ScreenIdentity::of(*s) == outputScreen_) outputTwinScreens_.append(s);
    settings::setOutputScreen(outputScreen_.name);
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
    for (int i = 0; i < screens.size(); ++i) if (!outputScreen_.name.isEmpty() && screens[i]->name() == outputScreen_.name) { match = i; ++matches; }
    if (matches == 1) return match;
    for (int i = 0; i < screens.size(); ++i) if (screens[i] != screen()) return i;
    return std::max(0, int(screens.indexOf(screen())));
}

QString MainWindow::screenLabel(const QScreen* target) const {
    return QString("%1 · %2 × %3%4").arg(target->name()).arg(target->size().width()).arg(target->size().height()).arg(target == screen() ? " (editor)" : "");
}

MainWindow::ScreenIdentity MainWindow::ScreenIdentity::of(const QScreen& screen) {
    return {screen.name(), screen.manufacturer(), screen.model(), screen.serialNumber()};
}
bool MainWindow::outputOpen() const { return outputWindow_ && outputWindow_->isVisible(); }

void MainWindow::closeOutput() {
    outputLost_ = false; outputTargetScreen_.clear(); outputTwinScreens_.clear();
    if (outputWindow_) outputWindow_->hide();
    updatePlayback();
}

void MainWindow::confirmCloseOutput() {
    if (!outputOpen()) return;
    if (c_.showMode && QMessageBox::question(this, "Close show output?", "The audience will no longer see the program picture.",
            QMessageBox::Close | QMessageBox::Cancel, QMessageBox::Cancel) != QMessageBox::Close) return;
    closeOutput();
}

void MainWindow::toggleOutput() {
    if (outputOpen()) confirmCloseOutput();
    else openOutput(defaultOutputScreen());
}

void MainWindow::showOutputMenu() {
    QMenu menu(this); menu.setObjectName("showOutputMenu");
    const auto screens = QGuiApplication::screens();
    const bool open = outputOpen();
    menu.addSection("Show output on");
    for (int i = 0; i < screens.size(); ++i) {
        auto* action = menu.addAction(screenLabel(screens[i]));
        action->setCheckable(true); action->setChecked(open && outputWindow_->screen() == screens[i]);
        // Resolve the screen on click: displays can come and go while the menu is open.
        connect(action, &QAction::triggered, this, [this, target = QPointer<QScreen>(screens[i])] {
            const int index = target ? int(QGuiApplication::screens().indexOf(target.data())) : -1;
            if (index < 0) { c_.report("That display is no longer connected."); return; }
            // Re-selecting the display already showing the program must not interrupt the live picture.
            if (outputOpen() && outputWindow_->screen() == target.data()) return;
            openOutput(index);
        });
    }
    if (open) {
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
    if (outputOpen()) {
        const auto screens = QGuiApplication::screens();
        const bool targetValid = outputTargetScreen_ && screens.contains(outputTargetScreen_.data());
        const bool onTarget = targetValid && outputWindow_->screen() == outputTargetScreen_.data();
        const bool hijackedEditor = outputWasNonEditor_ && outputWindow_->screen() == screen();
        if (!targetValid || !onTarget || hijackedEditor) {
            outputWindow_->hide(); outputTargetScreen_.clear(); outputLost_ = true;
            c_.report("Program display “" + outputScreen_.name + "” disconnected. The output reopens when it returns."); c_.playbackProblem = c_.status;
            return;
        }
    } else if (outputLost_) {
        const auto screens = QGuiApplication::screens();
        int match = -1, matches = 0;
        for (int i = 0; i < screens.size(); ++i) {
            if (screens[i] == screen() || outputTwinScreens_.contains(screens[i]) || ScreenIdentity::of(*screens[i]) != outputScreen_) continue;
            match = i; ++matches;
        }
        // Only auto-reopen on an unambiguous non-editor identity match so a duplicate-named screen cannot steal output.
        if (matches == 1) {
            outputLost_ = false; openOutput(match, false);
            c_.report("Program display “" + outputScreen_.name + "” reconnected."); if (c_.playbackProblem.contains("Program display")) c_.playbackProblem.clear();
        }
    }
}

QStringList MainWindow::showModeProblems() {
    auto problems = c_.preflight();
    const bool picture = std::any_of(c_.project.show.clips.begin(), c_.project.show.clips.end(), [this](const Clip& clip) { return c_.project.show.tracks[clip.track].visual; });
    if (picture && !outputOpen()) problems << "The program output is not open. Click Open show output above the program preview.";
    return problems;
}

void MainWindow::requestShowMode(bool enabled) {
    if (enabled) showSource();
    if (enabled) inspector_->commit(); // Preflight and its revision check must see what is typed in the inspector.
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
        const auto checked = [this] {
            return std::tuple(c_.projectRevision(), c_.audioName, c_.audioConfigured(), c_.device.running(), c_.midi.name(), c_.midi.connected(), outputOpen());
        };
        const auto before = checked();
        const auto problems = showModeProblems();
        bool confirmed = true;
        if (!problems.isEmpty()) {
            QMessageBox box(QMessageBox::Warning, "Check before the show", "Show mode can start, but these need attention:", QMessageBox::Cancel, this);
            box.setInformativeText("• " + problems.join("\n• "));
            auto* start = box.addButton("Enter Show mode anyway", QMessageBox::AcceptRole); box.setDefaultButton(QMessageBox::Cancel); box.exec();
            confirmed = box.clickedButton() == start;
        }
        if (!confirmed) { showButton_->setChecked(false); return; }
        if (checked() != before) {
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
}
