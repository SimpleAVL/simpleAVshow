#include "app/SourceMonitor.h"
#include "app/Settings.h"
#include "app/Controller.h"
#include "app/MediaImages.h"
#include "app/ProgramView.h"
#include "app/Theme.h"
#include <QComboBox>
#include <QFutureWatcher>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <QSlider>
#include <QStyle>
#include <utility>
#include <QVBoxLayout>
#include <QtConcurrent>

namespace sav {
namespace {
// Joining either player's worker may have to wait for a disk or network read. Keep an
// opened package extracted until the last reader has actually closed its file.
template<class T> auto retireOnWorker(std::shared_ptr<QTemporaryDir> directory) {
    return [directory](T* reader) {
        QThreadPool::globalInstance()->start([reader, directory] { delete reader; });
    };
}

class Scrubber : public QSlider {
public:
    Scrubber() : QSlider(Qt::Horizontal) {
        setRange(0, 1000000);
        setObjectName("sourceSeek"); setAccessibleName("Source position");
        setCursor(Qt::PointingHandCursor);
    }
protected:
    void mousePressEvent(QMouseEvent* e) override {
        if (e->button() != Qt::LeftButton) return QSlider::mousePressEvent(e);
        setSliderDown(true);
        moveHandle(e);
    }
    void mouseMoveEvent(QMouseEvent* e) override {
        if (isSliderDown()) moveHandle(e);
    }
    void mouseReleaseEvent(QMouseEvent* e) override {
        if (e->button() != Qt::LeftButton) return QSlider::mouseReleaseEvent(e);
        if (isSliderDown()) { moveHandle(e); setSliderDown(false); }
    }
private:
    void moveHandle(QMouseEvent* e) {
        const int half = style()->pixelMetric(QStyle::PM_SliderLength, nullptr, this) / 2;
        setValue(QStyle::sliderValueFromPosition(minimum(), maximum(), qRound(e->position().x()) - half,
                                                std::max(1, width() - 2 * half)));
        e->accept();
    }
};

QPushButton* control(const QString& name, const QString& label, theme::Icon icon) {
    auto* button = new QPushButton(theme::icon(icon), {});
    button->setObjectName(name); button->setAccessibleName(label); button->setToolTip(label);
    button->setFixedWidth(30); button->setStyleSheet("padding: 4px 0;");
    button->setFocusPolicy(Qt::TabFocus); button->setCursor(Qt::PointingHandCursor);
    return button;
}
}

class SourceCanvas : public ProgramView {
public:
    SourceCanvas() {
        setObjectName("sourceCanvas"); setFocusPolicy(Qt::ClickFocus);
        setAccessibleName("Source preview");
    }
    void setWaveform(QImage waveform) {
        waveform_ = std::move(waveform);
        setCursor(waveform_.isNull() ? Qt::ArrowCursor : Qt::PointingHandCursor);
        update();
    }
    void setProgress(double progress) {
        if (progress_ == progress) return;
        progress_ = progress;
        if (!waveform_.isNull()) update();
    }
    std::function<void(double)> scrub;
protected:
    void paintEvent(QPaintEvent* e) override {
        if (waveform_.isNull()) return ProgramView::paintEvent(e);
        QPainter p(this);
        p.setRenderHint(QPainter::SmoothPixmapTransform);
        p.fillRect(rect(), theme::background);
        const auto band = rect().adjusted(0, height() / 5, 0, -height() / 5);
        p.drawImage(band, waveform_);
        const int x = qRound(progress_ * (width() - 1));
        p.fillRect(0, 0, x, height(), QColor(125, 179, 230, 28));
        p.setPen(QPen(theme::accent, 2)); p.drawLine(x, 0, x, height());
    }
    void mousePressEvent(QMouseEvent* e) override {
        if (e->button() == Qt::LeftButton && !waveform_.isNull()) scrub(e->position().x() / (width() - 1));
        else ProgramView::mousePressEvent(e);
    }
    void mouseMoveEvent(QMouseEvent* e) override {
        if ((e->buttons() & Qt::LeftButton) && !waveform_.isNull()) scrub(e->position().x() / (width() - 1));
    }
private:
    QImage waveform_;
    double progress_ = 0;
};

SourceMonitor::SourceMonitor(Controller& controller, QWidget* parent) : QWidget(parent), c_(controller) {
    setObjectName("sourceMonitor");
    auto* layout = new QVBoxLayout(this); layout->setContentsMargins(0, 0, 0, 0); layout->setSpacing(6);
    canvas_ = new SourceCanvas;
    layout->addWidget(canvas_, 1);
    notice_ = new QLabel;
    notice_->setObjectName("sourceNotice"); notice_->setTextFormat(Qt::PlainText);
    notice_->setWordWrap(true); notice_->setStyleSheet("color: " + theme::css(theme::warning));
    notice_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    layout->addWidget(notice_);
    controls_ = new QWidget;
    auto* bar = new QHBoxLayout(controls_); bar->setContentsMargins(0, 0, 0, 0); bar->setSpacing(6);
    play_ = control("sourcePlay", "Play source", theme::Icon::Play);
    stop_ = control("sourceStop", "Stop source and rewind", theme::Icon::Stop);
    time_ = new QLabel; time_->setObjectName("sourceTime");
    durationLabel_ = new QLabel; durationLabel_->setObjectName("sourceDuration");
    for (auto* label : {time_, durationLabel_}) label->setStyleSheet("font-family: 'Menlo', 'Consolas', monospace; font-size: 11px;");
    durationLabel_->setProperty("tone", "secondary");
    seek_ = new Scrubber;
    seek_->setStyleSheet("QSlider::sub-page:horizontal { background: " + theme::css(theme::accent) + "; }");
    route_ = new QComboBox; route_->setObjectName("sourceOutput"); route_->setAccessibleName("Source audio output");
    route_->setToolTip("Audition through these channels on the device in Outputs. Check the destination before pressing Play.");
    route_->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    route_->setMinimumContentsLength(8);
    bar->addWidget(play_); bar->addWidget(stop_);
    bar->addWidget(time_); bar->addWidget(seek_, 1); bar->addWidget(durationLabel_); bar->addWidget(route_);
    layout->addWidget(controls_);
    connect(play_, &QPushButton::clicked, this, &SourceMonitor::togglePlayback);
    connect(stop_, &QPushButton::clicked, this, [this] { setPlaying(false); seek(0); });
    connect(seek_, &QSlider::sliderPressed, this, [this] { resume_ = playing_; setPlaying(false); });
    connect(seek_, &QSlider::sliderReleased, this, [this] {
        if (std::exchange(resume_, false) && position_ < duration_) setPlaying(true);
    });
    connect(seek_, &QSlider::valueChanged, this, [this](int value) {
        seek(qRound64(double(value) / seek_->maximum() * duration_));
    });
    canvas_->scrub = [this](double fraction) { seek(qRound64(std::clamp(fraction, 0., 1.) * duration_)); };
    connect(route_, &QComboBox::currentIndexChanged, this, [this] {
        const bool resume = playing_;
        setPlaying(false); releaseAudio(); setNotice({});
        if (resume) setPlaying(true);
    });
    connect(&c_, &Controller::tick, this, &SourceMonitor::tick);
}

SourceMonitor::~SourceMonitor() { releaseAudio(); }

void SourceMonitor::setSource(const QString& id) {
    const auto it = c_.project.assets.constFind(id);
    const bool found = !id.isEmpty() && it != c_.project.assets.cend() && c_.canEdit(false) && !c_.preflightLock;
    if (!found && !active()) return;
    if (found && asset_.id == id && asset_.path == it->path && asset_.offline == it->offline &&
        asset_.audio == it->audio && asset_.still.cacheKey() == it->still.cacheKey()) return;
    setPlaying(false); releaseAudio(); video_.reset(); waitingForFrame_ = false;
    resume_ = false; seek_->setSliderDown(false);
    asset_ = found ? *it : MediaAsset{};
    canvas_->setPicture({}); canvas_->setWaveform({}); setNotice({});
    duration_ = position_ = 0;
    if (!found) return;
    const bool timed = !asset_.offline && !asset_.image && (asset_.audio || asset_.video);
    controls_->setVisible(timed);
    if (asset_.offline) {
        setNotice("Offline · Use File → Relink missing media… to locate this source.");
        return;
    }
    if (asset_.image) {
        canvas_->setPicture(asset_.still);
        return;
    }
    if (!timed) { setNotice("No picture or audio available for this source."); return; }
    duration_ = std::max<Frame>(1, asset_.video ? frames(asset_.duration) : asset_.audio->length());
    const double fps = asset_.video && asset_.fps > 0 ? asset_.fps : c_.project.fps;
    durationLabel_->setText(timecode(duration_, fps));
    seek_->setSingleStep(std::max(1, qRound(seek_->maximum() / std::max(1., seconds(duration_) * fps))));
    seek_->setPageStep(std::max(1, qRound(seek_->maximum() / std::max(1., seconds(duration_)))));
    route_->setVisible(bool(asset_.audio));
    refreshRoutes();
    if (asset_.video) {
        try {
            video_ = std::shared_ptr<VideoReader>(new VideoReader(asset_.path, {1280, 720}), retireOnWorker<VideoReader>(c_.project.packageDirectory));
        } catch (const std::exception& e) { setNotice(QString::fromUtf8(e.what())); }
    } else {
        auto* watcher = new QFutureWatcher<QImage>(this);
        connect(watcher, &QFutureWatcher<QImage>::finished, this, [this, watcher, audio = asset_.audio] {
            watcher->deleteLater();
            if (!asset_.video && audio == asset_.audio) canvas_->setWaveform(watcher->result());
        });
        watcher->setFuture(QtConcurrent::run([audio = asset_.audio] { return audioWaveform(*audio, {1920, 320}); }));
    }
    displayPosition();
}

void SourceMonitor::refreshRoutes() {
    const QSignalBlocker block(route_);
    const int selected = route_->count() ? route_->currentData().toInt() : 0;
    route_->clear();
    const int channels = c_.device.running() ? int(c_.device.channels()) : int(settings::audio().channels);
    for (int i = 0; i < std::clamp(channels, 1, 256); i += 2)
        route_->addItem(i + 1 < channels ? QString("Out %1 + %2").arg(i + 1).arg(i + 2) : QString("Out %1").arg(i + 1), i);
    route_->addItem("Muted", -1);
    // A disconnected or smaller interface must never redirect an audition to another pair.
    route_->setCurrentIndex(route_->findData(selected) >= 0 ? route_->findData(selected) : route_->findData(-1));
}

void SourceMonitor::releaseAudio() {
    ++generation_;
    preparing_ = false;
    c_.device.preview.set({});
    player_.reset();
    sent_ = 0;
}

void SourceMonitor::loadAudio() {
    // A native driver can pump events while opening. Recheck the selection and
    // the operator's intent before starting work for it.
    const auto requested = generation_;
    const bool ready = c_.preparePreviewAudio();
    if (requested != generation_ || !playing_ || !c_.canEdit(false) || c_.preflightLock) return;
    if (!ready) { audioUnavailable(c_.status); return; }
    refreshRoutes();
    const int left = route_->currentData().toInt();
    if (left < 0) { audioUnavailable("The selected source outputs are unavailable."); return; }
    const int right = left + 1 < int(c_.device.channels()) ? left + 1 : -1;
    preparing_ = true;
    const auto generation = ++generation_;
    struct Prepared { std::shared_ptr<Transport> player; QString error; };
    auto* watcher = new QFutureWatcher<Prepared>(this);
    connect(watcher, &QFutureWatcher<Prepared>::finished, this, [this, watcher, generation] {
        watcher->deleteLater();
        if (generation != generation_) return;
        preparing_ = false;
        if (!c_.canEdit(false) || c_.preflightLock || !c_.device.running()) { setPlaying(false); return; }
        auto result = watcher->result();
        if (!result.error.isEmpty()) { audioUnavailable(result.error); return; }
        player_ = std::move(result.player);
        if (playing_) {
            player_->command({Action::Seek, position_});
            player_->command({Action::Play});
            sent_ = 2;
        }
        c_.device.preview.set(player_);
    });
    // The usual prebuffer can read from disk, including a network share. Do it only on
    // an explicit Play, with an independent, cue-free snapshot and no timeline edits.
    watcher->setFuture(QtConcurrent::run([audio = asset_.audio, at = position_, duration = duration_,
                                          directory = c_.project.packageDirectory, left, right] {
        Prepared result;
        try {
            auto show = std::make_shared<Show>();
            show->duration = duration;
            show->tracks.push_back({"source", "Source", false, false, false, 1, 0, left, right});
            Clip clip; clip.id = "preview"; clip.duration = duration; clip.audio = audio;
            show->clips.push_back(std::move(clip));
            result.player = std::shared_ptr<Transport>(new Transport, retireOnWorker<Transport>(directory));
            result.player->configure(show, at);
            if (result.player->audioReadFailed()) result.error = "Source audio could not be read.";
        } catch (const std::exception& e) { result.error = QString::fromUtf8(e.what()); }
        return result;
    }));
}

void SourceMonitor::audioUnavailable(const QString& reason) {
    releaseAudio();
    setNotice("Preview muted · " + reason);
    anchor_ = position_; clock_.restart();
}

void SourceMonitor::setPlaying(bool on) {
    if (on && (!duration_ || !c_.canEdit(false) || c_.preflightLock)) return;
    if (playing_ == on) return;
    playing_ = on;
    play_->setIcon(theme::icon(on ? theme::Icon::Pause : theme::Icon::Play, on ? theme::accent : theme::text));
    const auto label = on ? "Pause source" : "Play source";
    play_->setToolTip(label); play_->setAccessibleName(label);
    if (!on) {
        if (player_) {
            if (player_->command({Action::Pause})) ++sent_;
            else releaseAudio();
        }
        return;
    }
    if (position_ >= duration_) seek(0);
    anchor_ = position_;
    clock_.restart();
    if (!asset_.audio || route_->currentData().toInt() < 0) return;
    setNotice({});
    if (player_) {
        if (player_->command({Action::Seek, position_}) && player_->command({Action::Play})) sent_ += 2;
        else audioUnavailable("Source audio is busy. Press Play again to retry.");
    } else if (!preparing_) loadAudio();
}

void SourceMonitor::seek(Frame position) {
    if (!duration_) return;
    position_ = anchor_ = std::clamp(position, Frame{0}, duration_);
    clock_.restart();
    if (position_ == duration_) setPlaying(false);
    if (player_ && playing_) {
        if (player_->command({Action::Seek, position_})) ++sent_;
        else audioUnavailable("Source audio is busy. Press Play again to retry.");
    }
    displayPosition();
}

void SourceMonitor::tick() {
    if (!active()) return;
    if (!c_.canEdit(false) || c_.preflightLock) { setPlaying(false); return; }
    if (player_ && (!c_.device.running() || player_->audioReadFailed()))
        audioUnavailable(c_.device.running() ? "Source audio could not be read." : "Audio output disconnected.");
    if (playing_ && !preparing_) {
        if (player_) {
            if (player_->commandsApplied() >= sent_) position_ = player_->position();
        } else position_ = std::min(duration_, anchor_ + frames(clock_.nsecsElapsed() / 1e9));
        if (position_ >= duration_) setPlaying(false);
        displayPosition();
    } else if (waitingForFrame_) displayPosition(); // A seek or the opening frame can still be decoding.
}

void SourceMonitor::displayPosition() {
    const double progress = duration_ ? double(position_) / duration_ : 0.;
    const QSignalBlocker block(seek_);
    seek_->setValue(qRound(progress * seek_->maximum()));
    time_->setText(timecode(position_, asset_.video && asset_.fps > 0 ? asset_.fps : c_.project.fps));
    canvas_->setProgress(progress);
    if (video_) {
        auto frame = video_->imageAt(seconds(std::min(position_, duration_ - 1)));
        waitingForFrame_ = frame.isNull();
        if (!frame.isNull()) canvas_->setPicture(std::move(frame));
        if (auto error = video_->error(); !error.isEmpty()) {
            setNotice("Video preview unavailable · " + error);
            video_.reset(); waitingForFrame_ = false;
            if (!asset_.audio) { setPlaying(false); duration_ = 0; controls_->hide(); }
        }
    }
}

void SourceMonitor::setNotice(const QString& message) {
    notice_->setText(message);
    notice_->setVisible(!message.isEmpty());
}
}
