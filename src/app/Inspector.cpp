#include "app/Inspector.h"
#include "app/Fields.h"
#include "app/HttpCueEditor.h"
#include "app/MidiMessageEditor.h"
#include "app/OscCueEditor.h"
#include "app/Theme.h"
#include "app/Timeline.h"
#include <QAbstractSpinBox>
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QFocusEvent>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QScrollArea>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QStackedWidget>
#include <QTableWidget>
#include <QTextEdit>
#include <QVBoxLayout>
#include <QValidator>
#include <algorithm>
#include <cmath>
#include <limits>

namespace sav {
namespace {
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
}

Inspector::Inspector(Controller& c, Timeline& timeline, QWidget* parent) : QScrollArea(parent), c_(c), timeline_(timeline) {
    auto* wrapper = new QWidget; wrapper->setObjectName("inspectorContent"); auto* layout = new QVBoxLayout(wrapper); layout->setContentsMargins(16, 10, 16, 16); layout->setSpacing(10);
    // The header names what is selected, colored like its track, instead of a generic "Inspector" title.
    title_ = new QLabel; title_->setObjectName("inspectorTitle"); title_->setTextFormat(Qt::RichText);
    // Long clip names wrap instead of widening the whole inspector.
    title_->setWordWrap(true); title_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    title_->setTextInteractionFlags(Qt::NoTextInteraction); layout->addWidget(title_);
    pages_ = new QStackedWidget; layout->addWidget(pages_, 1);
    pages_->addWidget(buildTrackPage()); pages_->addWidget(buildClipPage()); pages_->addWidget(buildCuePage());
    auto* pane = new QWidget; pane->setObjectName("pane"); pane->setAttribute(Qt::WA_StyledBackground); auto* paneLayout = new QVBoxLayout(pane);
    paneLayout->setContentsMargins(0, 0, 0, 0); paneLayout->addWidget(wrapper);
    setWidgetResizable(true); setWidget(pane); setMinimumWidth(290);
    setFrameShape(QFrame::NoFrame);
    // Fields apply when left (Enter or focus change) and toggles at once; each change is one undo step.
    for (QWidget* field : std::initializer_list<QWidget*>{trackName_, trackMute_, trackAsync_, trackGain_, trackPan_, trackLeft_, trackRight_,
            clipStart_, clipDuration_, clipOffset_, clipLoop_, clipCrossfade_, clipCrossfadeLength_, clipText_, clipGain_, clipPan_, clipX_, clipY_, clipScale_, clipOpacity_,
            markerName_, markerTime_, markerHold_, cueTiming_}) autoApply(field);
    clipText_->installEventFilter(this);
}

Inspector::~Inspector() {
    // A focused field emits editingFinished as it is destroyed; see ~MainWindow.
    for (auto* child : findChildren<QObject*>()) disconnect(child, nullptr, this, nullptr);
}

QWidget* Inspector::buildTrackPage() {
    auto* trackPage = new QWidget; auto* trackLayout = new QVBoxLayout(trackPage); trackLayout->setContentsMargins(0, 0, 0, 0);
    auto* trackForm = theme::compactForm(); trackName_ = new QLineEdit; trackMute_ = new QCheckBox("Mute / hide track");
    trackAsync_ = new QCheckBox("Keep playing through pauses / holds");
    theme::addRow(trackForm, "Name", trackName_); trackForm->addRow(trackMute_); trackForm->addRow(trackAsync_); trackLayout->addLayout(trackForm);
    trackAudio_ = new QGroupBox("Routing"); auto* audio = theme::compactForm(); trackAudio_->setLayout(audio);
    trackGain_ = realSpin(0, 4, .05); trackPan_ = realSpin(-1, 1, .05); trackLeft_ = intSpin(0, std::numeric_limits<int>::max()); trackRight_ = intSpin(0, std::numeric_limits<int>::max());
    trackLeft_->setObjectName("trackLeftOutput"); trackRight_->setObjectName("trackRightOutput");
    trackLeft_->setSpecialValueText("Off"); trackRight_->setSpecialValueText("Off");
    auto* route = trackRouting_ = new QComboBox; route->setObjectName("trackRoutingPreset");
    route->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon); route->setMinimumContentsLength(10);
    route->setToolTip("Presets and fields apply immediately. Guide and Click start silent so they do not reach the audience; use separate interface outputs for them.");
    updateRoutingPresets();
    theme::addRow(audio, "Preset", route);
    connect(route, &QComboBox::activated, this, [this, route] {
        const int output = route->currentData().toInt();
        if (output == -1) { trackLeft_->setValue(1); trackRight_->setValue(2); trackPan_->setValue(0); }
        else if (output == -3) { trackLeft_->setValue(0); trackRight_->setValue(0); }
        else if (output > 0) { trackLeft_->setValue(output); trackRight_->setValue(0); trackPan_->setValue(0); }
        route->setCurrentIndex(0); if (output != -2) { dirty_ = true; touched_.insert({trackLeft_, trackRight_, trackPan_}); commit(); }
    });
    trackGain_->setToolTip("1 = full level");
    trackPan_->setToolTip("−1 = left, 0 = center, +1 = right. With one connected output, stereo sources are summed to mono at full level and pan has no effect.");
    theme::addRow(audio, "Volume", trackGain_); theme::addRow(audio, "Pan", trackPan_); theme::addRow(audio, "Left → out", trackLeft_); theme::addRow(audio, "Right → out", trackRight_);
    trackLayout->addWidget(trackAudio_);
    // Quiet on purpose: red is reserved for Stop All.
    deleteTrackButton_ = button("Delete track", nullptr, "deleteTrackButton");
    trackLayout->addSpacing(8); trackLayout->addWidget(deleteTrackButton_, 0, Qt::AlignLeft);
    connect(deleteTrackButton_, &QPushButton::clicked, this, &Inspector::deleteTrackRequested);
    trackLayout->addStretch();
    return trackPage;
}

QWidget* Inspector::buildClipPage() {
    auto* clipPage = new QWidget; auto* clipLayout = new QVBoxLayout(clipPage); clipLayout->setContentsMargins(0, 0, 0, 0);
    auto* clipForm = theme::compactForm(); clipStart_ = new TimeSpin(c_.project.fps, 0); clipDuration_ = new TimeSpin(c_.project.fps, .001); clipOffset_ = new TimeSpin(c_.project.fps, 0); clipStart_->setObjectName("clipStart"); clipDuration_->setObjectName("clipDuration");
    clipLoop_ = new QCheckBox("Loop source");
    theme::addRow(clipForm, "Start", clipStart_); theme::addRow(clipForm, "Length", clipDuration_); theme::addRow(clipForm, "Source in", clipOffset_); clipForm->addRow(clipLoop_);
    clipCrossfade_ = new QCheckBox("Crossfade"); clipCrossfade_->setObjectName("clipCrossfade");
    clipCrossfadeLength_ = realSpin(0, maxSeconds, .05); clipCrossfadeLength_->setObjectName("clipCrossfadeLength");
    clipCrossfadeLength_->setSuffix(" s"); clipCrossfadeLength_->setAccessibleName("Loop crossfade length in seconds");
    clipCrossfade_->setToolTip("Blend the end with the next pass from Source in. Each repeat is shorter by the overlap.");
    clipCrossfadeLength_->setToolTip("Overlap in seconds, up to half the source remaining after Source in.");
    auto* crossfadeRow = new QHBoxLayout; crossfadeRow->setSpacing(10);
    crossfadeRow->addWidget(clipCrossfade_); crossfadeRow->addWidget(clipCrossfadeLength_, 1);
    clipForm->addRow(crossfadeRow); clipLayout->addLayout(clipForm);
    clipText_ = new QTextEdit; clipText_->setObjectName("clipText"); clipText_->setMinimumHeight(64); clipText_->setMaximumHeight(90); clipText_->setPlaceholderText("Text on the program output"); clipLayout->addWidget(clipText_);
    audioTransform_ = new QGroupBox("Audio"); auto* audioForm = theme::compactForm(); audioTransform_->setLayout(audioForm); clipGain_ = realSpin(0, 4, .05); clipPan_ = realSpin(-1, 1, .05);
    theme::addRow(audioForm, "Gain", clipGain_); theme::addRow(audioForm, "Pan", clipPan_); clipLayout->addWidget(audioTransform_);
    videoTransform_ = new QGroupBox("Picture"); auto* videoForm = theme::compactForm(); videoTransform_->setLayout(videoForm);
    clipX_ = realSpin(-2, 2, .05); clipY_ = realSpin(-2, 2, .05); clipScale_ = realSpin(.01, 8, .05); clipOpacity_ = realSpin(0, 1, .05); clipScale_->setObjectName("clipScale"); clipOpacity_->setObjectName("clipOpacity");
    clipX_->setToolTip("Horizontal position in frame widths"); clipY_->setToolTip("Vertical position in frame heights");
    theme::addRow(videoForm, "X", clipX_); theme::addRow(videoForm, "Y", clipY_); theme::addRow(videoForm, "Scale", clipScale_); theme::addRow(videoForm, "Opacity", clipOpacity_); clipLayout->addWidget(videoTransform_);
    auto* automation = new QGroupBox("Automation"); automation->setToolTip("Automation follows show time and holds while paused.");
    auto* automationLayout = new QVBoxLayout(automation); automationLayout->setContentsMargins(0, 0, 0, 0); automationLayout->setSpacing(6);
    auto* curveTop = new QHBoxLayout; curveTop->setSpacing(2);
    curveProperty_ = new QComboBox; curveProperty_->addItems({"Volume", "Pan", "Position X", "Position Y", "Scale", "Opacity"}); curveTop->addWidget(curveProperty_, 1);
    auto* addPoint = button(QString(), curveTop, "addCurvePoint", "ghost"); addPoint->setIcon(theme::icon(theme::Icon::Plus));
    addPoint->setFixedSize(26, 26); addPoint->setAccessibleName("Add automation point"); addPoint->setToolTip("Add a point at the playhead");
    auto* removePoint = button(QString(), curveTop, "removeCurvePoint", "ghost"); removePoint->setIcon(theme::icon(theme::Icon::Minus));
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
    clipLayout->addWidget(automation); clipLayout->addStretch();
    return clipPage;
    connect(curveProperty_, &QComboBox::currentIndexChanged, this, [this] { if (!refreshing_) updateCurve(); });
    connect(addPoint, &QPushButton::clicked, this, [this] {
        auto* clip = selectedClip(); if (!clip || !c_.canEdit()) return;
        const Frame local = std::clamp(c_.position() - clip->start, Frame{0}, clip->duration);
        const double value = envelope(*clip, curveProperty_->currentIndex())->at(local, propertyValue(*clip, curveProperty_->currentIndex()));
        addCurveRow({local, value});
    });
    connect(removePoint, &QPushButton::clicked, this, [this] { if (c_.canEdit() && curveTable_->currentRow() >= 0) curveTable_->removeRow(curveTable_->currentRow()); });
    connect(applyCurveButton, &QPushButton::clicked, this, &Inspector::applyCurve);
    connect(fadeIn, &QPushButton::clicked, this, [this] {
        auto* clip = selectedClip(); if (!clip || !c_.canEdit()) return; const auto id = clip->id;
        const int property = c_.project.show.tracks[clip->track].visual ? 5 : 0;
        c_.edit([=](Project& p) { if (auto* c = p.show.clip(id)) envelope(*c, property)->points = {{0, 0}, {std::min(c->duration, frames(2)), propertyValue(*c, property)}}; });
        curveProperty_->setCurrentIndex(property); updateCurve();
    });
    connect(fadeOut, &QPushButton::clicked, this, [this] {
        auto* clip = selectedClip(); if (!clip || !c_.canEdit()) return;
        Frame time = clip->duration;
        for (const auto& m : c_.project.show.markers) if (m.hold && m.time >= std::max(c_.position(), clip->start) && m.time < clip->end()) time = std::min(time, m.time - clip->start);
        if (time >= clip->duration) { c_.report("No following hold marker inside this clip"); return; }
        const auto id = clip->id; const int property = c_.project.show.tracks[clip->track].visual ? 5 : 0;
        c_.edit([=](Project& p) { if (auto* c = p.show.clip(id)) {
            auto* e = envelope(*c, property); const double value = e->at(time, propertyValue(*c, property));
            std::erase_if(e->points, [=](const Keyframe& point) { return point.time >= time; });
            e->points.push_back({time, value}); e->points.push_back({std::min(c->duration, time + frames(4)), 0});
        }});
        curveProperty_->setCurrentIndex(property); updateCurve();
    });
}

QWidget* Inspector::buildCuePage() {
    auto* cuePage = new QWidget; auto* cueLayout = new QVBoxLayout(cuePage); cueLayout->setContentsMargins(0, 0, 0, 0);
    auto* cueForm = theme::compactForm(); markerName_ = new QLineEdit; markerTime_ = new TimeSpin(c_.project.fps, 0); markerHold_ = new QCheckBox("Hold until Space"); markerTime_->setObjectName("markerTime");
    markerHold_->setToolTip("Playback stops at this cue; Space (or Continue) resumes it.");
    theme::addRow(cueForm, "Name", markerName_); theme::addRow(cueForm, "Time", markerTime_); cueForm->addRow(markerHold_); cueLayout->addLayout(cueForm);
    cueTiming_ = new QComboBox; cueTiming_->addItems({"At this cue", "After continuing the hold"});
    cueTiming_->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon); cueTiming_->setMinimumContentsLength(10);
    cueTiming_->setObjectName("midiCueTiming");
    theme::addRow(cueForm, "Send", cueTiming_);
    auto* midiBox = new QGroupBox("MIDI"); auto* midiLayout = new QVBoxLayout(midiBox); midiLayout->setContentsMargins(0, 0, 0, 0); midiLayout->setSpacing(6);
    midiEditor_ = new MidiMessageEditor; midiLayout->addWidget(midiEditor_);
    auto* midiButtons = new QHBoxLayout; midiButtons->setSpacing(4);
    midiDestination_ = new QLabel; midiDestination_->setWordWrap(true); midiDestination_->setProperty("tone", "muted"); midiButtons->addWidget(midiDestination_, 1);
    midiTest_ = button("Test MIDI", midiButtons, "testMidiMessage", "ghost");
    midiTest_->setToolTip("Send only the MIDI message now without moving the playhead.");
    connect(midiTest_, &QPushButton::clicked, this, [this] {
        std::vector<unsigned char> bytes; QString error;
        if (!midiEditor_->message(bytes, error)) { c_.report(error); return; }
        if (bytes.empty()) { c_.report("Choose a MIDI action before sending a test message."); return; }
        c_.testMidi(bytes);
    });
    auto* midiSetup = button("Device…", midiButtons); theme::setRole(midiSetup, "ghost"); midiSetup->setToolTip("Choose the MIDI destination in Outputs");
    connect(midiSetup, &QPushButton::clicked, this, &Inspector::outputSettingsRequested);
    for (auto* field : std::initializer_list<QWidget*>{midiDestination_, midiTest_, midiSetup})
        connect(midiEditor_, &MidiMessageEditor::actionSelected, field, &QWidget::setVisible);
    midiLayout->addLayout(midiButtons);
    cueLayout->addWidget(midiBox);
    connect(midiEditor_, &MidiMessageEditor::edited, this, [this] { fieldEdited(midiEditor_); });
    connect(midiEditor_, &MidiMessageEditor::editingFinished, this, &Inspector::commit);
    auto* httpBox = new QGroupBox("HTTP"); auto* httpLayout = new QVBoxLayout(httpBox); httpLayout->setContentsMargins(0, 0, 0, 0);
    httpEditor_ = new HttpCueEditor; httpLayout->addWidget(httpEditor_); cueLayout->addWidget(httpBox);
    auto updateHost = [this] { httpEditor_->setSimpleAUHost(c_.simpleAUHost().url, c_.simpleAUHost().error()); };
    updateHost();
    connect(&c_, &Controller::simpleAUHostChanged, this, updateHost);
    connect(httpEditor_, &HttpCueEditor::hostSettingsRequested, this, &Inspector::simpleAUHostSettingsRequested);
    connect(httpEditor_, &HttpCueEditor::edited, this, [this] { fieldEdited(httpEditor_); });
    connect(httpEditor_, &HttpCueEditor::editingFinished, this, &Inspector::commit);
    connect(httpEditor_, &HttpCueEditor::testRequested, this, [this] {
        if (const auto error = httpEditor_->error(); !error.isEmpty()) { c_.report(error); return; }
        commit();
        c_.testHttp(httpEditor_->requests());
    });
    oscEditor_ = new OscCueEditor(c_); cueLayout->addWidget(oscEditor_);
    connect(oscEditor_, &OscCueEditor::consoleSettingsRequested, this, &Inspector::consoleSettingsRequested);
    connect(oscEditor_, &OscCueEditor::edited, this, [this] { fieldEdited(oscEditor_); });
    connect(oscEditor_, &OscCueEditor::editingFinished, this, &Inspector::commit);
    connect(oscEditor_, &OscCueEditor::testRequested, this, [this] {
        commit();
        c_.testOsc(oscEditor_->action());
    });
    connect(markerHold_, &QCheckBox::toggled, this, [this](bool hold) {
        if (!hold) cueTiming_->setCurrentIndex(0);
        cueTiming_->setEnabled(hold); cueTiming_->setToolTip(hold ? "MIDI, HTTP and OSC share this timing." : "Timed cues send all outputs on arrival.");
    });
    cueLayout->addStretch();
    return cuePage;
}
Clip* Inspector::selectedClip() { return c_.project.show.clip(timeline_.selectedClip.toStdString()); }
Marker* Inspector::selectedMarker() { return c_.project.show.marker(timeline_.selectedMarker.toStdString()); }

void Inspector::refresh() {
    commit();
    refreshing_ = true; dirty_ = false; touched_.clear();
    inspectedClip_ = selectedClip() ? selectedClip()->id : std::string(); inspectedMarker_ = !selectedClip() && selectedMarker() ? selectedMarker()->id : std::string();
    if (inspectedMarker_.empty()) { httpEditor_->setRequests({}, {}); oscEditor_->setAction({}, {}); }
    inspectedTrack_ = timeline_.selectedTrack;
    // A show keeps at least one track.
    const bool deletable = c_.project.show.tracks.size() > 1;
    deleteTrackButton_->setEnabled(deletable);
    deleteTrackButton_->setToolTip(deletable ? "Delete this track and its clips. Undo brings them back." : "A show needs at least one track");
    const auto heading = [this](const QColor& color, const QString& name, const QString& kind) {
        title_->setText(QString("<span style='color:%1;'>●</span>&nbsp; <span style='font-weight:600; font-size:13px;'>%2</span>"
            "&nbsp;&nbsp;<span style='color:%3;'>%4</span>").arg(theme::css(color), name.toHtmlEscaped(), theme::css(theme::muted), kind));
    };
    const auto kindColor = [](const Track& track) { return track.visual ? theme::picture : track.async ? theme::asyncAudio : theme::audio; };
    if (auto* clip = selectedClip()) {
        const auto& track = c_.project.show.tracks[clip->track];
        heading(kindColor(track), clipName(c_.project, *clip),
            clip->text.empty() ? "Clip on " + QString::fromStdString(track.name).toHtmlEscaped() : "Text on " + QString::fromStdString(track.name).toHtmlEscaped());
        pages_->setCurrentIndex(1); clipStart_->setValue(seconds(clip->start)); clipDuration_->setValue(seconds(clip->duration)); clipOffset_->setValue(seconds(clip->offset)); clipLoop_->setChecked(clip->loop);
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
        heading(theme::cueColor(marker->hold), QString::fromStdString(marker->name), marker->hold ? "Hold cue" : "Cue");
        pages_->setCurrentIndex(2); markerName_->setText(QString::fromStdString(marker->name)); markerTime_->setValue(seconds(marker->time)); markerHold_->setChecked(marker->hold);
        cueTiming_->setCurrentIndex(!marker->hold || marker->timing == CueTiming::Arrival ? 0 : 1);
        cueTiming_->setEnabled(marker->hold);
        cueTiming_->setToolTip(marker->hold ? "MIDI, HTTP and OSC share this timing." : "Timed cues send all outputs on arrival.");
        midiEditor_->setMessage(marker->message);
        httpEditor_->setRequests(marker->id, marker->http);
        oscEditor_->setAction(marker->id, marker->osc);
    } else {
        pages_->setCurrentIndex(0); const auto& track = c_.project.show.tracks[timeline_.selectedTrack];
        heading(kindColor(track), QString::fromStdString(track.name), track.visual ? (track.async ? "Async picture track" : "Picture track") : track.async ? "Async audio track" : "Audio track");
        trackName_->setText(QString::fromStdString(track.name)); trackMute_->setChecked(track.muted); trackAudio_->setVisible(!track.visual);
        trackAsync_->setChecked(track.async); trackGain_->setValue(track.gain); trackPan_->setValue(track.pan); trackLeft_->setValue(track.left + 1); trackRight_->setValue(track.right + 1);
    }
    refreshing_ = false; pages_->setEnabled(c_.canEdit(false));
}

void Inspector::updatePlayback() {
    updateRoutingPresets();
    midiDestination_->setText(c_.midi.connected() ? "→ " + c_.midi.name() : c_.midiDestination().isEmpty() ? "No MIDI device chosen" : "Reconnects to " + c_.midiDestination() + " on Play");
    midiDestination_->setToolTip("Choose a MIDI device once in Outputs; Play reconnects it automatically.");
    pages_->setEnabled(c_.canEdit(false));
}

void Inspector::updateRoutingPresets() {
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

void Inspector::updateCurve() {
    curveTable_->setRowCount(0); timeline_.setCurveProperty(curveProperty_->currentIndex()); auto* clip = selectedClip(); if (!clip) return;
    const auto* e = envelope(*clip, curveProperty_->currentIndex());
    for (const auto& point : e->points) addCurveRow(point);
}

void Inspector::addCurveRow(const Keyframe& point) {
    const int row = curveTable_->rowCount(); curveTable_->insertRow(row);
    curveTable_->setItem(row, 0, new QTableWidgetItem(QString::number(seconds(point.time), 'f', 3)));
    curveTable_->setItem(row, 1, new QTableWidgetItem(QString::number(point.value, 'f', 3)));
    auto* shape = new QComboBox; shape->addItems({"Linear", "Hold", "Curve", "S-curve"}); shape->setCurrentIndex(static_cast<int>(point.shape));
    shape->setToolTip("Shape of the segment from this point to the next");
    curveTable_->setCellWidget(row, 2, shape);
    curveTable_->setItem(row, 3, new QTableWidgetItem(QString::number(point.bend, 'f', 2)));
}
void Inspector::showCurve(int property) { curveProperty_->setCurrentIndex(property); }

namespace {
// Untouched fields keep their exact model value instead of the spin box's rounded display.
double kept(const QDoubleSpinBox* spin, double model) { return std::abs(spin->value() - model) < .5 * std::pow(10., -spin->decimals()) ? model : spin->value(); }
Frame kept(const QDoubleSpinBox* spin, Frame model) { return std::abs(spin->value() - seconds(model)) < .5 * std::pow(10., -spin->decimals()) ? model : frames(spin->value()); }
}

void Inspector::applyTrack() {
    dirty_ = false;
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

void Inspector::applyClip() {
    dirty_ = false;
    const Clip* clip = c_.project.show.clip(inspectedClip_);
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
        auto* it = p.show.clip(edited.id);
        if (!it) return;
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

void Inspector::applyMarker() {
    dirty_ = false;
    const Marker* marker = c_.project.show.marker(inspectedMarker_);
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
    if (use(oscEditor_)) {
        const auto problem = oscEditor_->error();
        if (problem.isEmpty()) edited.osc = oscEditor_->action();
        else {
            if (!error.isEmpty()) error += " ";
            error += problem + " OSC changes were not saved.";
        }
    }
    if (edited != *marker)
        c_.edit([=](Project& p) { if (auto* m = p.show.marker(edited.id)) *m = edited; });
    if (!error.isEmpty()) c_.report(error);
}

void Inspector::commit() {
    if (refreshing_) return;
    if (!c_.canEdit(false)) { dirty_ = false; return; }
    // Spin boxes disable keyboard tracking, so typing without Enter or focus-out leaves
    // dirty_ false until interpretText() parses the pending line-edit text.
    if (pages_) {
        QWidget* focused = QApplication::focusWidget();
        if (!focused) focused = window()->focusWidget();
        for (QWidget* w = focused; w && pages_->isAncestorOf(w); w = w->parentWidget()) {
            if (auto* spin = qobject_cast<QAbstractSpinBox*>(w)) {
                spin->interpretText();
                break;
            }
        }
    }
    if (!dirty_) return;
    if (!inspectedClip_.empty()) applyClip(); else if (!inspectedMarker_.empty()) applyMarker(); else applyTrack();
    touched_.clear();
}

void Inspector::fieldEdited(QWidget* field) {
    if (refreshing_) return;
    dirty_ = true; touched_.insert(field);
}

void Inspector::autoApply(QWidget* field) {
    const auto dirty = [this, field] { fieldEdited(field); };
    const auto apply = [this, field] { fieldEdited(field); commit(); };
    if (auto* edit = qobject_cast<QLineEdit*>(field)) { connect(edit, &QLineEdit::textEdited, this, dirty); connect(edit, &QLineEdit::editingFinished, this, &Inspector::commit); }
    else if (auto* spin = qobject_cast<QDoubleSpinBox*>(field)) { connect(spin, &QDoubleSpinBox::valueChanged, this, dirty); connect(spin, &QDoubleSpinBox::editingFinished, this, &Inspector::commit); }
    else if (auto* spin = qobject_cast<QSpinBox*>(field)) { connect(spin, &QSpinBox::valueChanged, this, dirty); connect(spin, &QSpinBox::editingFinished, this, &Inspector::commit); }
    else if (auto* box = qobject_cast<QCheckBox*>(field)) connect(box, &QCheckBox::toggled, this, apply);
    else if (auto* combo = qobject_cast<QComboBox*>(field)) connect(combo, &QComboBox::activated, this, apply);
    else if (auto* text = qobject_cast<QTextEdit*>(field)) connect(text, &QTextEdit::textChanged, this, dirty);
}

void Inspector::applyCurve() {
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
    c_.edit([=](Project& p) { if (auto* c = p.show.clip(id)) *envelope(*c, property) = curve; });
}

bool Inspector::eventFilter(QObject* object, QEvent* event) {
    // Multiline text has no editingFinished; like the other inspector fields it applies when left.
    // A context menu takes focus only briefly; committing then would reset the text and lose the selection it acts on.
    if (object == clipText_ && event->type() == QEvent::FocusOut && static_cast<QFocusEvent*>(event)->reason() != Qt::PopupFocusReason) commit();
    return QScrollArea::eventFilter(object, event);
}
}
