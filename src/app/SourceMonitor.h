#pragma once
#include "media/Media.h"
#include <QElapsedTimer>
#include <QWidget>

class QComboBox;
class QLabel;
class QPushButton;
class QSlider;

namespace sav {
class Controller;
class SourceCanvas;
class Transport;

// An editor-only viewer. Its position, audio voices and video reader never belong to the show.
class SourceMonitor : public QWidget {
    Q_OBJECT
public:
    explicit SourceMonitor(Controller& controller, QWidget* parent = nullptr);
    ~SourceMonitor() override;
    void setSource(const QString& id);
    void togglePlayback() { setPlaying(!playing_); }
    bool active() const { return !asset_.id.isEmpty(); }
    const QString& sourceId() const { return asset_.id; }
    Frame position() const { return position_; }
    bool playing() const { return playing_; }
private:
    Controller& c_;
    SourceCanvas* canvas_;
    QPushButton* play_;
    QPushButton* stop_;
    QSlider* seek_;
    QComboBox* route_;
    QLabel *time_, *durationLabel_, *notice_;
    QWidget* controls_;
    MediaAsset asset_;
    std::shared_ptr<VideoReader> video_;
    std::shared_ptr<Transport> player_;
    QElapsedTimer clock_;
    Frame duration_ = 0, position_ = 0, anchor_ = 0;
    quint64 generation_ = 0, sent_ = 0;
    bool playing_ = false, preparing_ = false, resume_ = false, waitingForFrame_ = false;
    void tick();
    void setPlaying(bool on);
    void seek(Frame position);
    void displayPosition();
    void loadAudio();
    void releaseAudio();
    void audioUnavailable(const QString& reason);
    void refreshRoutes();
    void setNotice(const QString& message);
};
}
