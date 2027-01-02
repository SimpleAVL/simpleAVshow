#pragma once
#include "app/Controller.h"
#include <QScrollArea>
#include <set>

class QLabel; class QPushButton; class QComboBox; class QDoubleSpinBox; class QSpinBox; class QLineEdit;
class QCheckBox; class QTextEdit; class QTableWidget; class QStackedWidget; class QGroupBox;

namespace sav {
class Timeline;
class MidiMessageEditor;
class HttpCueEditor;
class OscCueEditor;
// Edits what is selected in the timeline: a clip, a cue, or else the track.
class Inspector : public QScrollArea {
    Q_OBJECT
public:
    Inspector(Controller& c, Timeline& timeline, QWidget* parent = nullptr);
    ~Inspector() override;
    // Saves what is typed in a field that was not left yet. Editing commands and dialogs call it first.
    void commit();
    // Commits, then shows the current selection.
    void refresh();
    // What depends on the devices and on whether editing is locked.
    void updatePlayback();
    void showCurve(int property);
signals:
    void deleteTrackRequested();
    void outputSettingsRequested();
    void simpleAUHostSettingsRequested();
    void consoleSettingsRequested();
protected:
    bool eventFilter(QObject* object, QEvent* event) override;
private:
    Controller& c_;
    Timeline& timeline_;
    QStackedWidget* pages_ = nullptr;
    QLabel* title_ = nullptr;
    QLineEdit *trackName_ = nullptr, *markerName_ = nullptr;
    QDoubleSpinBox *trackGain_ = nullptr, *trackPan_ = nullptr, *clipStart_ = nullptr, *clipDuration_ = nullptr, *clipOffset_ = nullptr, *clipCrossfadeLength_ = nullptr,
        *clipGain_ = nullptr, *clipPan_ = nullptr, *clipX_ = nullptr, *clipY_ = nullptr, *clipScale_ = nullptr, *clipOpacity_ = nullptr, *markerTime_ = nullptr;
    QSpinBox *trackLeft_ = nullptr, *trackRight_ = nullptr;
    QCheckBox *trackMute_ = nullptr, *trackAsync_ = nullptr, *clipLoop_ = nullptr, *clipCrossfade_ = nullptr, *markerHold_ = nullptr;
    QComboBox *curveProperty_ = nullptr, *cueTiming_ = nullptr, *trackRouting_ = nullptr;
    unsigned routingChannels_ = 0;
    MidiMessageEditor* midiEditor_ = nullptr;
    HttpCueEditor* httpEditor_ = nullptr;
    OscCueEditor* oscEditor_ = nullptr;
    QPushButton *midiTest_ = nullptr, *deleteTrackButton_ = nullptr;
    QLabel* midiDestination_ = nullptr;
    QTextEdit* clipText_ = nullptr;
    QTableWidget* curveTable_ = nullptr;
    QGroupBox *audioTransform_ = nullptr, *videoTransform_ = nullptr, *trackAudio_ = nullptr;
    bool refreshing_ = false, dirty_ = false;
    // Fields changed since the inspector last showed the model; automatic commits apply only these.
    std::set<QWidget*> touched_;
    bool use(QWidget* field) const { return touched_.contains(field); }
    std::string inspectedClip_, inspectedMarker_;
    int inspectedTrack_ = -1;
    QWidget* buildTrackPage();
    QWidget* buildClipPage();
    QWidget* buildCuePage();
    void updateRoutingPresets();
    void updateCurve();
    void addCurveRow(const Keyframe& point);
    void applyTrack();
    void applyClip();
    void applyMarker();
    void applyCurve();
    void fieldEdited(QWidget* field);
    void autoApply(QWidget* field);
    Clip* selectedClip();
    Marker* selectedMarker();
};
}
