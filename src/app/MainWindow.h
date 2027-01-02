#pragma once
#include "app/Controller.h"
#include "app/McpServer.h"
#include "app/RemoteServer.h"
#include "app/Timeline.h"
#include "app/ProgramView.h"
#include "app/UpdateChecker.h"
#include <QMainWindow>
#include <QElapsedTimer>
#include <QPointer>
#include <functional>
#include <optional>
#include <set>
#include <type_traits>

class QListWidget; class QLabel; class QPushButton; class QToolButton; class QComboBox; class QDoubleSpinBox;
class QSpinBox; class QLineEdit; class QCheckBox; class QTextEdit; class QTableWidget;
class QDialog; class QStackedWidget; class QGroupBox; class QScrollArea; class QAction; class QSplitter; class QScreen;

namespace sav {
class AgentChatPanel;
class MediaPool;
class SourceMonitor;
class MidiMessageEditor;
class HttpCueEditor;
class OscCueEditor;
class MainWindow : public QMainWindow {
    Q_OBJECT
public:
    explicit MainWindow(QWidget* parent = nullptr, const QUrl& releases = latestRelease);
    ~MainWindow() override;
    Controller& controller() { return c_; }
    McpServer& mcpServer() { return mcp_; }
    RemoteServer& remoteServer() { return remote_; }
    AgentChatPanel* agentChatPanel() { return agentChat_; }
    UpdateChecker& updates() { return updates_; }
    // The setup program to start once this window is gone, after the operator chose to install an update.
    const QString& pendingInstaller() const { return pendingInstaller_; }
    // A show is on: Show mode, playback, a hold, or async voices. Nothing may interrupt it.
    bool isLive() const;
    void openPath(const QString& path, bool discardPreviousAutosave = false);
    // Offers the untitled-show sidecar left by a crash; call once after startup.
    void offerUntitledRecovery();
protected:
    void closeEvent(QCloseEvent* event) override;
    void dragEnterEvent(QDragEnterEvent* event) override;
    void dropEvent(QDropEvent* event) override;
    bool eventFilter(QObject* object, QEvent* event) override;
private:
    Controller c_;
    McpServer mcp_;
    RemoteServer remote_;
    UpdateChecker updates_;
    QString pendingInstaller_;
    bool manualUpdateCheck_ = false;
    Timeline* timeline_ = nullptr;
    ProgramView* preview_ = nullptr;
    QStackedWidget* monitors_ = nullptr;
    SourceMonitor* source_ = nullptr;
    QPushButton *programButton_ = nullptr, *sourceButton_ = nullptr;
    QLabel* sourceName_ = nullptr;
    ProgramView* output_ = nullptr;
    QWidget* outputWindow_ = nullptr;
    QListWidget* cues_ = nullptr;
    MediaPool* mediaPool_ = nullptr;
    QLabel *clock_ = nullptr, *state_ = nullptr, *next_ = nullptr, *health_ = nullptr, *hint_ = nullptr, *projectLabel_ = nullptr;
    QPushButton *play_ = nullptr, *showButton_ = nullptr, *outputsButton_ = nullptr, *showOutputButton_ = nullptr, *showOutputMenuButton_ = nullptr, *agentButton_ = nullptr, *agentChatButton_ = nullptr, *remoteButton_ = nullptr, *updateButton_ = nullptr;
    QAction* outputsAction_ = nullptr;
    QAction* exportPackageAction_ = nullptr;
    QAction* updateAction_ = nullptr;
    QMenu* recentMenu_ = nullptr;
    QAction *addPictureTrack_ = nullptr, *addAudioTrack_ = nullptr, *moveTrackUp_ = nullptr, *moveTrackDown_ = nullptr, *deleteTrack_ = nullptr;
    QPushButton* deleteTrackButton_ = nullptr;
    QString recentRecorded_;
    void addRecentProject(const QString& path);
    void rebuildRecentMenu();
    QAction* agentChatAction_ = nullptr;
    AgentChatPanel* agentChat_ = nullptr;
    QSplitter* workspaceSplit_ = nullptr;
    QStackedWidget* inspector_ = nullptr;
    QScrollArea* inspectorScroll_ = nullptr;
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
    QPushButton* midiTest_ = nullptr;
    QLabel* midiDestination_ = nullptr;
    QLabel* inspectorTitle_ = nullptr;
    QTextEdit* clipText_ = nullptr;
    QTableWidget* curveTable_ = nullptr;
    QGroupBox *audioTransform_ = nullptr, *videoTransform_ = nullptr, *trackAudio_ = nullptr;
    bool refreshing_ = false, outputLost_ = false, inspectorDirty_ = false, openingOutput_ = false, outputWasNonEditor_ = false;
    // Fields changed since the inspector last showed the model; automatic commits apply only these.
    std::set<QWidget*> touched_;
    std::optional<Clip> clipboard_;
    bool clipboardVisual_ = false;
    QElapsedTimer escape_;
    bool use(QWidget* field) const { return touched_.contains(field); }
    std::string inspectedClip_, inspectedMarker_;
    int inspectedTrack_ = -1;
    QPointer<QScreen> outputTargetScreen_;
    QVector<QPointer<QScreen>> outputTwinScreens_;
    QMetaObject::Connection outputScreenConn_;
    struct ScreenIdentity {
        QString name, manufacturer, model, serial;
        static ScreenIdentity of(const QScreen& screen);
        bool operator==(const ScreenIdentity&) const = default;
    };
    ScreenIdentity outputScreen_; // Starts with only the remembered name.
    void buildInspector();
    void refresh();
    void showSource(const QString& id = {});
    void updatePlayback();
    void updateRoutingPresets();
    void updateInspector();
    void updateCurve();
    void addCurveRow(const Keyframe& point);
    void applyTrack();
    void applyClip();
    void applyMarker();
    void commitInspector();
    void fieldEdited(QWidget* field);
    void autoApply(QWidget* field);
    void applyCurve();
    void importMedia();
    void importPaths(const QStringList& paths);
    void splitClip();
    void splitAtCue();
    // Moves the selected clip or cue by ±1 frame (step ±1) or by step milliseconds.
    void nudge(int step);
    void jumpToCue(bool forward);
    // Finds offline sources by file name below a chosen folder; after opening, asks first.
    void relinkMedia(bool afterOpening = false);
    // Reloads the show's audio after the preparation preference changed from previous; a reload the
    // show rejects restores it.
    void reloadAudio(AudioPreparation previous);
    void placeAsset(QString id, int track, Frame time);
    void addText();
    void addMarker();
    void addTrack(bool visual);
    void deleteTrack();
    // The track commands at a position; the move and delete commands act on the selected track.
    void showTrackMenu(QPoint globalPos, bool onTrack);
    void deleteSelection();
    void projectSettings();
    void agentSettings();
    void setAgentChatVisible(bool visible);
    void remoteSettings();
    void refreshUpdate();
    void updateChecked(const QString& error);
    void showUpdate();
    // Playback or Show mode, possibly started from the phone, closes the dialog so Space reaches the transport.
    void closeWhenLive(QDialog& dialog);
    enum class OutputSection { General, SimpleAUHost, GrandMA3 };
    void outputSettings() { showOutputs(OutputSection::General); }
    void showOutputs(OutputSection focus);
    void openOutput(int screen, bool confirmEditorCover = true);
    QString screenLabel(const QScreen* target) const;
    bool outputOpen() const;
    void closeOutput();
    void confirmCloseOutput();
    void toggleOutput();
    void showOutputMenu();
    int defaultOutputScreen() const;
    void onOutputWindowScreenChanged(QScreen* screen);
    void screensChanged();
    void requestShowMode(bool enabled);
    // What preflight and the editor's own checks (an open program output) find before Show mode.
    QStringList showModeProblems();
    void save(bool as = false);
    void exportPackage();
    void writePackage(const QString& path);
    // Asks about unsaved changes, then calls replace unless the operator cancelled or editing was locked.
    void replaceShow(const std::function<void(bool discardAutosave)>& replace);
    bool checkDiscard(bool& discardAutosave);
    // False, with a message, when the show changed or was locked while the operator was in a dialog.
    bool unchangedSince(quint64 revision, const QString& action);
    // Runs work on another thread behind a progress dialog, then passes its result to done. Editing is
    // locked meanwhile. False, with a message, when another file operation is running.
    template <class Work, class Done> bool runBusy(const QString& label, Work work, Done done);
    // The same, but returns only when the work is done.
    template <class Work> auto waitBusy(const QString& title, const QString& label, Work work) -> std::optional<std::invoke_result_t<Work&>>;
    Clip* selectedClip();
    Marker* selectedMarker();
};
}
