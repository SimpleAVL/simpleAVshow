#include "app/Timeline.h"
#include "app/Theme.h"
#include <QPainter>
#include <QMouseEvent>
#include <QScrollBar>
#include <QStyle>
#include <QMimeData>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QPainterPath>
#include <QWheelEvent>
#include <QApplication>
#include <QContextMenuEvent>
#include <QMenu>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QHelpEvent>
#include <QToolTip>
#include <QMessageBox>
#include <QPushButton>
#include <cmath>
#include <limits>
#include <map>

namespace sav {
namespace {
int clipDragMode(const QRectF& rect, double x) {
    return x < rect.left() + 7 ? 1 : x > rect.right() - 7 ? 2 : 0;
}
QColor trackColor(const Track& track) {
    if (track.visual) return theme::picture;
    if (track.async) return theme::asyncAudio;
    return theme::audio;
}
}
Timeline::Timeline(Controller& c, QWidget* parent) : QAbstractScrollArea(parent), c_(c) {
    setFocusPolicy(Qt::StrongFocus); setAccessibleName("Timeline");
    connect(this, &Timeline::selectionChanged, this, [this] { setAccessibleDescription(describe()); });
    // Overlay scrollbars occupy part of the viewport margin on macOS.
    auto* bar = horizontalScrollBar();
    const int overlap = bar->style()->pixelMetric(QStyle::PM_ScrollView_ScrollBarOverlap, nullptr, bar);
    setViewportMargins(0, 0, 0, 20 + overlap);
    setMinimumHeight(240); setFrameShape(QFrame::NoFrame); setAcceptDrops(true); setMouseTracking(true);
    viewport()->setAcceptDrops(true); viewport()->setMouseTracking(true);
    connect(&c, &Controller::changed, this, &Timeline::refresh);
    connect(&c, &Controller::tick, this, &Timeline::onTick);
    connect(horizontalScrollBar(), &QScrollBar::valueChanged, this, [this] { if (!autoScroll_) manual_.start(); viewport()->update(); });
    connect(verticalScrollBar(), &QScrollBar::valueChanged, this, [this] {
        if (dragHeader_ >= 0 && dragging_) updateDropGap(); // Scrolling moves other rows under a still pointer.
        viewport()->update();
    });
    refresh();
}
void Timeline::setZoom(double value) {
    const double x = xAt(c_.position());
    zoomAround(value, x >= header && x <= viewport()->width() ? x : (header + viewport()->width()) / 2.);
}
void Timeline::zoomAround(double value, double x) {
    value = std::clamp(value, .01, 1000.); if (value == zoom_) return;
    const double time = (x - header + offset()) / zoom_;
    zoom_ = value; refresh(); setOffset(time * zoom_ - (x - header)); manual_.start();
}
void Timeline::zoomToFit() {
    zoomAround(std::max(1., viewport()->width() - header - tail()) / std::max(.001, seconds(c_.project.show.duration)), header);
    setOffset(0); emit zoomChanged(zoom_);
}
void Timeline::wheelEvent(QWheelEvent* event) {
    if (!(event->modifiers() & Qt::ControlModifier)) { QAbstractScrollArea::wheelEvent(event); return; }
    zoomAround(zoom_ * std::pow(1.0015, event->angleDelta().y()), std::max<double>(header, event->position().x()));
    emit zoomChanged(zoom_); event->accept();
}
// Open space past the end gives clips somewhere to land; placing one there lengthens the show.
double Timeline::tail() const { return std::max(80., (viewport()->width() - header) * .15); }
double Timeline::offset() const { return horizontalScrollBar()->value() * scrollScale_; }
void Timeline::setOffset(double pixels) {
    const bool was = std::exchange(autoScroll_, true);
    horizontalScrollBar()->setValue(static_cast<int>(std::lround(std::clamp(pixels / scrollScale_, 0., static_cast<double>(horizontalScrollBar()->maximum())))));
    autoScroll_ = was;
}
// Clamped before the int conversion: a playhead parked far past the end can sit billions of pixels away.
QRect Timeline::strip(Frame time) const {
    const double x = std::clamp(std::floor(xAt(time)), -16., viewport()->width() + 16.);
    return QRect(static_cast<int>(x) - 7, 0, 15, viewport()->height());
}
// Playhead-only ticks repaint two narrow strips; follow pages while playing unless the user just scrolled.
void Timeline::onTick() {
    if ((rippleTrim_ || moveAfter_ || dragHeader_ >= 0) && !c_.canEdit(false)) { cancelDrag(); viewport()->update(); }
    const Frame now = c_.position(); const State state = c_.transport.state();
    if (follow && (state == State::Playing || state == State::Held) && !dragging_ && !(manual_.isValid() && !manual_.hasExpired(3000))) {
        const double x = xAt(now), width = viewport()->width() - header; const int before = horizontalScrollBar()->value();
        if (width > 0 && (x < header || x > header + width * .85)) setOffset(seconds(now) * zoom_ - width * .15);
        if (horizontalScrollBar()->value() != before) { playhead_ = now; drawnState_ = state; return; }
    }
    if (now == playhead_ && state == drawnState_) return;
    // The scroll range follows a playhead parked past the end, out and back.
    if ((now > c_.project.show.duration || playhead_ > c_.project.show.duration) && now != playhead_) { refresh(); return; }
    viewport()->update(strip(playhead_)); viewport()->update(strip(now)); playhead_ = now; drawnState_ = state;
}
void Timeline::previewRipple(Frame at, Frame delta, RippleMode mode) {
    ripplePreview_.reset();
    rippleError_.clear();
    rippleAt_ = at;
    rippleDelta_ = delta;
    if (delta) {
        try {
            Project next = c_.project;
            rippleTime(next, at, delta, mode, rippleTrim_ ? dragClipId_ : std::string{});
            validate(next);
            ripplePreview_ = std::move(next.show);
        } catch (const std::exception& e) {
            rippleError_ = QString::fromUtf8(e.what());
        }
    }
    viewport()->update();
}
QString Timeline::removalWarning() const {
    if (!ripplePreview_) return {};
    const auto clips = c_.project.show.clips.size() - ripplePreview_->clips.size();
    const auto cues = c_.project.show.markers.size() - ripplePreview_->markers.size();
    if (!clips && !cues) return {};
    QStringList items;
    if (clips) items << (clips == 1 ? "1 clip" : QString("%1 clips").arg(clips));
    if (cues) items << (cues == 1 ? "1 cue" : QString("%1 cues").arg(cues));
    return "This cut deletes " + items.join(" and ") + ".";
}
void Timeline::finishRipple(bool confirmRemoval) {
    const QString warning = removalWarning(), error = rippleError_;
    const auto revision = c_.projectRevision();
    auto result = std::move(ripplePreview_);
    cancelDrag();
    viewport()->update();
    if (!error.isEmpty()) { c_.report(error); return; }
    if (!result || !c_.canEdit()) return;
    if (confirmRemoval && !warning.isEmpty() &&
        QMessageBox::warning(this, "Ripple trim", warning + " Apply the trim across all tracks?",
            QMessageBox::Apply | QMessageBox::Cancel, QMessageBox::Cancel) != QMessageBox::Apply) return;
    if (revision != c_.projectRevision()) { c_.report("Ripple edit cancelled because the show changed."); return; }
    if (c_.edit([&](Project& p) { p.show = std::move(*result); })) emit selectionChanged();
}
void Timeline::editTime(TimeEdit action, Frame at) {
    if (!c_.canEdit()) return;
    cancelDrag();
    const auto revision = c_.projectRevision();
    const auto& show = c_.project.show;
    if (at > show.duration) { c_.report("Choose a position within the show."); return; }
    const bool insert = action == TimeEdit::Insert, gap = action == TimeEdit::CloseGap;
    Frame gapLength = 0;
    if (gap) {
        Frame start = 0, end = maxFrame;
        for (const auto& clip : show.clips) {
            if (clip.end() <= at) start = std::max(start, clip.end());
            else end = std::min(end, clip.start);
        }
        for (const auto& cue : show.markers) {
            if (cue.time < at) start = std::max(start, cue.time);
            else end = std::min(end, cue.time);
        }
        if (end <= at || end == maxFrame) { c_.report("Choose a gap across all tracks before a clip or cue."); return; }
        gapLength = end - start;
        at = start;
    }
    const auto fps = c_.project.fps;
    const QString title = insert ? "Insert time" : gap ? "Close gap" : "Remove time";
    QDialog dialog(this);
    dialog.setWindowTitle(title);
    auto* layout = new QFormLayout(&dialog);
    layout->addRow("Start", new QLabel(timecode(at, fps)));
    auto* duration = new QLineEdit(gap ? QString::number(seconds(gapLength), 'f', 6) : "1");
    duration->setReadOnly(gap);
    duration->selectAll();
    layout->addRow(gap ? "Seconds" : "Seconds or timecode", duration);
    auto* summary = new QLabel;
    summary->setWordWrap(true);
    summary->setMinimumWidth(360);
    layout->addRow(summary);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    auto* ok = buttons->button(QDialogButtonBox::Ok);
    ok->setText(title);
    layout->addRow(buttons);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    const auto preview = [&] {
        const double value = parseTime(duration->text(), fps).value_or(0);
        const Frame length = gap ? gapLength : value > 0 && value <= maxSeconds ? frames(value) : 0;
        previewRipple(at, insert ? length : -length, gap ? RippleMode::Move : RippleMode::Cut);
        ok->setEnabled(ripplePreview_.has_value());
        if (!length) summary->setText("Enter a positive duration in seconds or HH:MM:SS:FF.");
        else if (!ripplePreview_) summary->setText(rippleError_);
        else {
            QString text = insert ? "All tracks shift later from %1.\nShow ends at %2."
                                  : "Cut all tracks up to %1.\nShow ends at %2.";
            summary->setText(text.arg(timecode(insert ? at : at + length, fps), timecode(ripplePreview_->duration, fps))
                             + "\n" + removalWarning());
        }
    };
    connect(duration, &QLineEdit::textChanged, &dialog, preview);
    const auto cancelIfLocked = [&] {
        if (revision != c_.projectRevision() || !c_.canEdit(false)) dialog.reject();
    };
    connect(&c_, &Controller::changed, &dialog, cancelIfLocked);
    connect(&c_, &Controller::tick, &dialog, cancelIfLocked);
    preview();
    const bool accepted = dialog.exec() == QDialog::Accepted;
    if (revision != c_.projectRevision()) c_.report("Time edit cancelled because the show changed.");
    else if (accepted && c_.canEdit()) {
        preview(); // A viewport resize can clear the painted preview while the dialog is open.
        finishRipple(false);
        return;
    }
    cancelDrag();
    viewport()->update();
}
void Timeline::cancelDrag() {
    rippleTrim_ = moveAfter_ = false;
    ripplePreview_.reset();
    rippleError_.clear();
    rippleDelta_ = 0;
    dragging_ = false; scrubbing_ = false; scrubTarget_ = -1;
    dragClip_ = -1;
    dragMarker_ = -1;
    dragHeader_ = dropGap_ = -1;
    dragClipId_.clear();
    dragMarkerId_.clear();
    curveDrag_ = CurveDrag::None;
    curveClip_ = -1;
    curvePoint_ = -1;
    curveClipId_.clear();
}
void Timeline::refresh() {
    // Any external model change (including MCP edits) invalidates in-progress index-based drags.
    cancelDrag();
    const bool was = std::exchange(autoScroll_, true);
        // A playhead parked past the end stays reachable.
    const double width = std::max(0., seconds(std::max(c_.project.show.duration, c_.position())) * zoom_ + tail() - (viewport()->width() - header));
    const double oldOffset = offset();
    scrollScale_ = std::max(1., width / (std::numeric_limits<int>::max() - 1.));
    horizontalScrollBar()->setRange(0, static_cast<int>(width / scrollScale_));
    setOffset(std::min(width, oldOffset));
    horizontalScrollBar()->setPageStep(std::max(1, static_cast<int>((viewport()->width() - header) / scrollScale_)));
    const auto height = static_cast<std::int64_t>(c_.project.show.tracks.size()) * row + ruler - viewport()->height();
    verticalScrollBar()->setRange(0, static_cast<int>(std::clamp(height, std::int64_t{0}, static_cast<std::int64_t>(std::numeric_limits<int>::max()))));
    verticalScrollBar()->setPageStep(std::max(1, viewport()->height() - ruler)); autoScroll_ = was;
    playhead_ = c_.position(); drawnState_ = c_.transport.state();
    if (scrubbing_ && (c_.showMode || c_.busy)) { scrubbing_ = false; dragging_ = false; }
    if (curveClip_ >= 0 && static_cast<std::size_t>(curveClip_) >= c_.project.show.clips.size()) { curveDrag_ = CurveDrag::None; curveClip_ = -1; dragging_ = false; }
    if (selectedTrack == lastTrackedIndex_ && !selectedTrackId_.empty()) {
        for (std::size_t i = 0; i < c_.project.show.tracks.size(); ++i) {
            if (c_.project.show.tracks[i].id == selectedTrackId_) {
                selectedTrack = static_cast<int>(i);
                break;
            }
        }
    }
    selectedTrack = std::clamp(selectedTrack, 0, static_cast<int>(c_.project.show.tracks.size()) - 1);
    lastTrackedIndex_ = selectedTrack;
    if (!c_.project.show.tracks.empty()) selectedTrackId_ = c_.project.show.tracks[selectedTrack].id;
    if (!selectedClip.isEmpty()) {
        const auto it = std::find_if(c_.project.show.clips.begin(), c_.project.show.clips.end(),
            [this](const Clip& clip) { return clip.id == selectedClip.toStdString(); });
        if (it == c_.project.show.clips.end()) {
            selectedClip.clear();
        } else if (it->track >= 0 && static_cast<std::size_t>(it->track) < c_.project.show.tracks.size()) {
            selectedTrack = it->track;
            lastTrackedIndex_ = selectedTrack;
            selectedTrackId_ = c_.project.show.tracks[selectedTrack].id;
        }
    }
    if (!selectedMarker.isEmpty() && std::none_of(c_.project.show.markers.begin(), c_.project.show.markers.end(), [this](const Marker& m) { return m.id == selectedMarker.toStdString(); })) selectedMarker.clear();
    // Edits can change what the description says about the selection.
    if (const auto text = describe(); text != accessibleDescription()) setAccessibleDescription(text);
    viewport()->update();
}
void Timeline::setCurveProperty(int property) { if (property != curveProperty_) { curveProperty_ = property; viewport()->update(); } }
int Timeline::curvePropertyFor(const Clip& clip) const {
    const auto& clips = c_.project.show.clips;
    if (curveDrag_ != CurveDrag::None && curveClip_ >= 0 && static_cast<std::size_t>(curveClip_) < clips.size() && &clips[curveClip_] == &clip) return curveEdit_;
    const bool visual = c_.project.show.tracks[clip.track].visual;
    if (clip.id == selectedClip.toStdString() && curveProperty_ >= 0 && (curveProperty_ >= 2) == visual) return curveProperty_;
    return visual ? 5 : 0;
}
std::pair<double, double> Timeline::curveRange(const Clip& clip, int property) const {
    auto range = propertyRange(property);
    // Volume and scale show zero to unity, extended to fit larger values.
    if (property == 0 || property == 4) {
        range = {0, std::max(1., propertyValue(clip, property))};
        for (const auto& k : envelope(clip, property)->points) range.second = std::max(range.second, k.value);
    }
    return range;
}
double Timeline::curveY(const QRectF& band, double low, double high, double value) const {
    return band.bottom() - (value - low) / (high - low) * band.height();
}
Timeline::CurveHit Timeline::curveHit(const Clip& clip, QPointF pos) const {
    CurveHit hit; const QRectF rect = clipRect(clip); if (!rect.contains(pos)) return hit;
    const int property = curvePropertyFor(clip); const auto& points = envelope(clip, property)->points;
    const auto [low, high] = curveRange(clip, property); const QRectF band = curveBand(rect);
    double best = 7;
    for (std::size_t i = 0; i < points.size(); ++i) {
        const double d = std::hypot(rect.left() + seconds(points[i].time) * zoom_ - pos.x(), curveY(band, low, high, points[i].value) - pos.y());
        if (d < best) { best = d; hit.point = static_cast<int>(i); }
    }
    if (hit.point >= 0) return hit;
    const Frame local = frames((pos.x() - rect.left()) / zoom_);
    hit.segment = static_cast<int>(std::upper_bound(points.begin(), points.end(), local, [](Frame t, const Keyframe& k) { return t < k.time; }) - points.begin()) - 1;
    hit.line = std::abs(curveY(band, low, high, envelope(clip, property)->at(local, propertyValue(clip, property))) - pos.y()) <= 5;
    return hit;
}
int Timeline::clipAt(QPointF pos) const {
    for (int i = static_cast<int>(c_.project.show.clips.size()) - 1; i >= 0; --i) if (clipRect(c_.project.show.clips[i]).contains(pos)) return i;
    return -1;
}
void Timeline::commitCurve(const std::string& id, int property, const Envelope& curve) {
    c_.edit([=](Project& p) { for (auto& c : p.show.clips) if (c.id == id) *envelope(c, property) = curve; });
}
void Timeline::resizeEvent(QResizeEvent* event) { QAbstractScrollArea::resizeEvent(event); refresh(); }
double Timeline::xAt(Frame t) const { return header + seconds(t) * zoom_ - horizontalScrollBar()->value() * scrollScale_; }
Frame Timeline::timeAt(double x) const { return std::clamp(frames((x - header + horizontalScrollBar()->value() * scrollScale_) / zoom_), Frame{0}, maxFrame); }
int Timeline::trackAt(double y) const { return static_cast<int>(std::floor((y - ruler + verticalScrollBar()->value()) / row)); }
QRectF Timeline::clipRect(const Clip& clip) const {
    return QRectF(xAt(clip.start), ruler + clip.track * row - verticalScrollBar()->value() + 5, seconds(clip.duration) * zoom_, row - 10);
}
Frame Timeline::snap(Frame time, const std::string& ignore, bool snapToPlayhead) const {
    if (!snapping) return time;
    Frame snapped = frames(std::round(seconds(time) * c_.project.fps) / c_.project.fps);
    Frame distance = frames(8 / zoom_);
    auto consider = [&](Frame t) { const Frame d = std::abs(t - time); if (d < distance) { distance = d; snapped = t; } };
    if (snapToPlayhead) consider(c_.position());
    consider(0); consider(c_.project.show.duration);
    for (const auto& m : c_.project.show.markers) if (m.id != ignore) consider(m.time);
    for (const auto& clip : c_.project.show.clips) if (clip.id != ignore) { consider(clip.start); consider(clip.end()); }
    return std::clamp(snapped, Frame{0}, maxFrame);
}
QString Timeline::describe() const {
    // Screen readers announce the selection; the painted timeline has no child widgets to inspect.
    const auto& show = c_.project.show;
    for (const auto& c : show.clips) if (c.id == selectedClip.toStdString()) {
        const QString name = c.text.empty() ? c_.project.assets.value(QString::fromStdString(c.assetId)).name : QString::fromStdString(c.text).section('\n', 0, 0);
        return QString("Clip %1 on %2, starts %3, length %4%5").arg(name, QString::fromStdString(show.tracks[c.track].name), timecode(c.start, c_.project.fps),
            timecode(c.duration, c_.project.fps), c.link.empty() ? "" : ", linked");
    }
    for (const auto& m : show.markers) if (m.id == selectedMarker.toStdString())
        return QString("Cue %1 at %2, %3").arg(QString::fromStdString(m.name), timecode(m.time, c_.project.fps), cueSummary(m));
    if (selectedTrack >= 0 && static_cast<std::size_t>(selectedTrack) < show.tracks.size())
        return QString("Track %1 of %2: %3").arg(selectedTrack + 1).arg(show.tracks.size()).arg(QString::fromStdString(show.tracks[selectedTrack].name));
    return "Timeline";
}
void Timeline::reveal(Frame time) {
    const double x = xAt(time);
    if (x < header || x > viewport()->width() - 40) { setOffset(offset() + x - header - 60); manual_.restart(); viewport()->update(); }
}
void Timeline::keyPressEvent(QKeyEvent* event) {
    // Up/Down choose a track (with Alt: move it), Left/Right step through its clips, Home/End move the playhead.
    const auto& show = c_.project.show;
    if ((event->modifiers() & ~Qt::KeypadModifier) == Qt::AltModifier && (event->key() == Qt::Key_Up || event->key() == Qt::Key_Down)) {
        moveSelectedTrack(selectedTrack + (event->key() == Qt::Key_Down ? 1 : -1));
        event->accept(); return;
    }
    if (event->modifiers() & ~Qt::KeypadModifier) { QAbstractScrollArea::keyPressEvent(event); return; }
    switch (event->key()) {
    case Qt::Key_Up: case Qt::Key_Down: {
        const int next = std::clamp(selectedTrack + (event->key() == Qt::Key_Down ? 1 : -1), 0, static_cast<int>(show.tracks.size()) - 1);
        selectedTrack = next; lastTrackedIndex_ = next;
        if (!show.tracks.empty()) selectedTrackId_ = show.tracks[next].id;
        selectedClip.clear(); selectedMarker.clear();
        revealTrack(next);
        emit selectionChanged(); viewport()->update(); break;
    }
    case Qt::Key_Left: case Qt::Key_Right: {
        const bool forward = event->key() == Qt::Key_Right; Frame from = c_.position(); const Clip* best = nullptr;
        for (const auto& c : show.clips) if (c.id == selectedClip.toStdString()) from = c.start;
        for (const auto& c : show.clips) {
            if (c.track != selectedTrack || c.id == selectedClip.toStdString()) continue;
            if (forward ? c.start >= from && (!best || c.start < best->start) : c.start <= from && (!best || c.start > best->start)) best = &c;
        }
        if (best) { reveal(best->start); selectClip(QString::fromStdString(best->id)); }
        break;
    }
    case Qt::Key_Home: c_.seek(0); reveal(0); break;
    case Qt::Key_End: c_.seek(show.duration); reveal(show.duration); break;
    default: QAbstractScrollArea::keyPressEvent(event); return;
    }
    event->accept();
}
void Timeline::focusInEvent(QFocusEvent* event) { QAbstractScrollArea::focusInEvent(event); viewport()->update(); }
void Timeline::focusOutEvent(QFocusEvent* event) { QAbstractScrollArea::focusOutEvent(event); viewport()->update(); }
void Timeline::selectClip(QString id) {
    selectedClip = std::move(id); selectedMarker.clear();
    for (const auto& c : c_.project.show.clips) if (c.id == selectedClip.toStdString()) {
        selectedTrack = c.track;
        lastTrackedIndex_ = selectedTrack;
        if (selectedTrack >= 0 && static_cast<std::size_t>(selectedTrack) < c_.project.show.tracks.size())
            selectedTrackId_ = c_.project.show.tracks[selectedTrack].id;
    }
    emit selectionChanged(); viewport()->update();
}
void Timeline::selectMarker(QString id) { selectedMarker = std::move(id); selectedClip.clear(); emit selectionChanged(); viewport()->update(); }
void Timeline::selectTrack(int index) {
    if (c_.project.show.tracks.empty()) return;
    selectedTrack = std::clamp(index, 0, static_cast<int>(c_.project.show.tracks.size()) - 1);
    lastTrackedIndex_ = selectedTrack;
    selectedTrackId_ = c_.project.show.tracks[selectedTrack].id;
    selectedClip.clear(); selectedMarker.clear();
    revealTrack(selectedTrack);
    emit selectionChanged(); viewport()->update();
}
void Timeline::revealTrack(int index) {
    // Not clamp: a viewport too short for one row would invert its bounds.
    verticalScrollBar()->setValue(std::min(std::max(verticalScrollBar()->value(), (index + 1) * row - viewport()->height() + ruler), index * row));
}
void Timeline::updateDropGap() {
    // A pointer past the visible rows means the nearest visible gap, where the drop line is drawn.
    const double y = std::min(std::max<double>(dragY_, ruler), static_cast<double>(viewport()->height()));
    dropGap_ = std::clamp(trackAt(y + row / 2.), 0, static_cast<int>(c_.project.show.tracks.size()));
}
void Timeline::moveSelectedTrack(int to) {
    const int from = selectedTrack, count = static_cast<int>(c_.project.show.tracks.size());
    if (from < 0 || from >= count) return;
    to = std::clamp(to, 0, count - 1);
    if (to == from || !c_.edit([=](Project& p) { moveTrack(p.show, from, to); })) return;
    selectedTrack = lastTrackedIndex_ = to; selectedTrackId_ = c_.project.show.tracks[to].id;
    revealTrack(to);
    emit selectionChanged(); viewport()->update();
}
void Timeline::paintEvent(QPaintEvent* event) {
    QPainter p(viewport()); p.setRenderHint(QPainter::Antialiasing);
    p.fillRect(viewport()->rect(), theme::background);
    const auto& show = ripplePreview_ ? *ripplePreview_ : c_.project.show; const QRect area = event->rect();
    // 1-2-5 seconds/minutes spacing keeps ruler labels at least 70 px apart.
    double interval = 1;
    for (double step : {1., 2., 5., 10., 20., 30., 60., 120., 300., 600., 1200., 1800., 3600.}) if ((interval = step) * zoom_ >= 70) break;
    while (interval * zoom_ < 70) interval *= 2;
    const double first = std::floor(seconds(timeAt(header)) / interval) * interval;
    p.setClipRect(QRect(header, ruler, viewport()->width() - header, viewport()->height() - ruler));
    for (std::size_t i = 0; i < show.tracks.size(); ++i) {
        const int y = ruler + static_cast<int>(i) * row - verticalScrollBar()->value();
        if (static_cast<int>(i) == selectedTrack) p.fillRect(header, y, viewport()->width() - header, row, QColor(255, 255, 255, 6));
        p.setPen(theme::hairline); p.drawLine(header, y + row - 1, viewport()->width(), y + row - 1);
    }
    // Past the end of the show: still editable, shaded so the operator sees where playback stops.
    if (const double end = xAt(show.duration); end < viewport()->width()) {
        p.fillRect(QRectF(end, ruler, viewport()->width() - end, viewport()->height() - ruler), QColor(0, 0, 0, 70));
        p.setPen(QColor("#3a3c40")); p.drawLine(QPointF(end, ruler), QPointF(end, viewport()->height()));
    }
    for (double t = first; xAt(frames(t)) < viewport()->width(); t += interval) {
        p.setPen(QColor("#1b1d20")); p.drawLine(QPointF(xAt(frames(t)), ruler), QPointF(xAt(frames(t)), viewport()->height()));
    }
    for (const auto& marker : show.markers) {
        QColor line = theme::cueColor(marker.hold); line.setAlpha(80); p.setPen(QPen(line, 1, Qt::DashLine));
        p.drawLine(QPointF(xAt(marker.time), ruler), QPointF(xAt(marker.time), viewport()->height()));
    }
    for (std::size_t index = 0; index < show.clips.size(); ++index) {
        const auto& original = show.clips[index]; std::optional<Clip> ghost;
        // Retimed as on release, so a start trim uncovers later source and leaves the rest of the clip in place.
        if (!rippleTrim_ && dragging_ && dragClip_ == static_cast<int>(index)) {
            ghost = original; ghost->track = dragTrack_; retime(*ghost, dragStart_, dragDuration_, dragOffset_);
        } else if (!rippleTrim_ && dragging_ && dragClip_ >= 0 && !original.link.empty() && original.link == show.clips[dragClip_].link) {
            // Linked partners follow the drag on their own tracks.
            const auto& dragged = show.clips[dragClip_];
            ghost = original; retime(*ghost, original.start + dragStart_ - dragged.start, original.duration + dragDuration_ - dragged.duration,
                                     original.offset + dragOffset_ - dragged.offset);
        }
        const auto& clip = ghost ? *ghost : original; const QRectF rect = clipRect(clip);
        if (!rect.intersects(QRectF(header, ruler, viewport()->width() - header, viewport()->height() - ruler) & QRectF(area))) continue;
        const auto& track = show.tracks[original.track]; const QColor color = trackColor(track);
        const bool selected = clip.id == selectedClip.toStdString();
        p.setPen(selected ? QPen(theme::text, 1.5) : Qt::NoPen);
        p.setBrush(track.muted ? QColor("#222428") : color.darker(260)); p.drawRoundedRect(rect.adjusted(.5, .5, -.5, -.5), 4, 4);
        // A thin top edge in the track color reads as the clip's kind without a heavy outline.
        if (!track.muted) { p.save(); p.setClipRect(rect.adjusted(0, 0, 0, -rect.height() + 3)); p.setPen(Qt::NoPen); p.setBrush(color); p.drawRoundedRect(rect.adjusted(.5, .5, -.5, -.5), 4, 4); p.restore(); }
        p.save(); p.setClipRect(rect.adjusted(2, 2, -2, -2));
        QString name = clip.text.empty() ? c_.project.assets.value(QString::fromStdString(clip.assetId)).name : QString::fromStdString(clip.text).section('\n', 0, 0);
        p.setPen(track.muted ? theme::muted : theme::text); QFont font = p.font(); font.setPixelSize(12); font.setWeight(QFont::DemiBold); p.setFont(font);
        p.drawText(rect.adjusted(9, 5, -10, -3), Qt::AlignTop | Qt::AlignLeft, (clip.loop ? "↻  " : "") + name + (clip.link.empty() ? "" : "  · linked"));
        if (clip.audio) {
            const auto range = clip.sourceRange(clip.audio->length());
            p.setPen(QPen(QColor(color.red(), color.green(), color.blue(), 150), 1));
            const int base = static_cast<int>(std::max(static_cast<double>(header), rect.left() + 6));
            const int left = base + std::max(0, (area.left() - base - 1) / 3) * 3;
            const int right = static_cast<int>(std::min({static_cast<double>(viewport()->width()), rect.right() - 6, area.right() + 3.}));
            for (int x = left; x < right; x += 3) {
                const Frame sample = range.wrap(clip.offset + frames((x - rect.left()) / zoom_));
                float amplitude = clip.audio->peakAt(sample);
                if (sample >= range.fadeStart())
                    amplitude = std::lerp(amplitude, clip.audio->peakAt(range.head(sample)), static_cast<float>(range.mix(sample)));
                const double height = std::min(10., 1.5 + amplitude * 18.);
                p.drawLine(QPointF(x, rect.bottom() - 14 - height), QPointF(x, rect.bottom() - 14 + height));
            }
        }
        const int property = curvePropertyFor(clip);
        const bool editing = curveDrag_ != CurveDrag::None && curveClip_ == static_cast<int>(index);
        const auto& curve = editing ? curve_ : *envelope(clip, property);
        if (!curve.points.empty() || (selected && c_.canEdit(false))) {
            const auto [low, high] = editing ? std::pair{curveLow_, curveHigh_} : curveRange(clip, property);
            const QRectF band = curveBand(rect);
            const auto x = [&](Frame t) { return rect.left() + seconds(t) * zoom_; };
            const auto y = [&](double v) { return curveY(band, low, high, v); };
            const double left = std::max<double>(header, area.left()) - 2, right = std::min<double>(viewport()->width(), area.right()) + 2;
            const auto& points = curve.points; QPainterPath path;
            if (points.empty()) {
                // The base value, so a first keyframe can be clicked onto the line.
                p.setPen(QPen(QColor(231, 201, 130, 120), 1, Qt::DashLine));
                p.drawLine(QPointF(rect.left(), y(propertyValue(clip, property))), QPointF(rect.right(), y(propertyValue(clip, property))));
            } else {
                path.moveTo(std::min(rect.left(), x(points.front().time)), y(points.front().value)); path.lineTo(x(points.front().time), y(points.front().value));
                for (std::size_t i = 0; i + 1 < points.size(); ++i) {
                    const auto& a = points[i]; const auto& b = points[i + 1]; const double xa = x(a.time), xb = x(b.time);
                    if (a.shape == CurveShape::Hold) path.lineTo(xb, y(a.value));
                    else if (a.shape != CurveShape::Linear && xb > left && xa < right)
                        for (double px = std::max(xa, left); px < std::min(xb, right); px += 2) path.lineTo(px, y(segment(a, b, a.time + frames((px - xa) / zoom_))));
                    path.lineTo(xb, y(b.value));
                }
                path.lineTo(std::max(rect.right(), x(points.back().time)), y(points.back().value));
                p.setPen(QPen(QColor("#e7c982"), 1.5)); p.setBrush(Qt::NoBrush); p.drawPath(path);
                p.setPen(selected ? QPen(QColor("#1b2330"), 1) : Qt::NoPen);
                for (std::size_t i = 0; i < points.size(); ++i) {
                    const bool active = editing && curvePoint_ == static_cast<int>(i);
                    p.setBrush(active ? QColor("#fff1cc") : QColor("#e7c982")); p.drawEllipse(QPointF(x(points[i].time), y(points[i].value)), selected ? 3.5 : 2.5, selected ? 3.5 : 2.5);
                }
                if (editing && dragging_ && curvePoint_ >= 0 && static_cast<std::size_t>(curvePoint_) < points.size()) {
                    const auto& k = points[curvePoint_];
                    const QString label = curveDrag_ == CurveDrag::Bend ? QString("bend %1").arg(k.bend, 0, 'f', 2)
                        : QString("%1 s · %2").arg(seconds(k.time), 0, 'f', 2).arg(k.value, 0, 'f', 2);
                    QFont small = p.font(); small.setPointSize(9); small.setBold(false); p.setFont(small); p.setPen(QColor("#fff1cc"));
                    const double lx = std::min(x(k.time) + 8, rect.right() - 110);
                    p.drawText(QRectF(lx, rect.top() + 2, 110, 16), Qt::AlignRight | Qt::AlignVCenter, label);
                }
            }
        }
        p.restore();
    }
    p.setClipping(false);
    // Fixed headers, independent of horizontal scrolling.
    p.fillRect(0, 0, header, viewport()->height(), theme::surface);
    p.fillRect(0, 0, viewport()->width(), ruler, theme::background);
    p.setPen(theme::hairline); p.drawLine(0, ruler - 1, viewport()->width(), ruler - 1); p.drawLine(header - 1, 0, header - 1, viewport()->height());
    p.save(); p.setClipRect(QRect(0, ruler, header, viewport()->height() - ruler));
    for (std::size_t i = 0; i < show.tracks.size(); ++i) {
        const auto& track = show.tracks[i]; const int y = ruler + static_cast<int>(i) * row - verticalScrollBar()->value();
        const bool current = static_cast<int>(i) == selectedTrack;
        if (current) { p.fillRect(0, y, header - 1, row, theme::selection); p.fillRect(0, y, 2, row, theme::accent); }
        p.setPen(Qt::NoPen); p.setBrush(track.muted ? theme::muted : trackColor(track)); p.drawEllipse(QPointF(18, y + 19), 3.5, 3.5);
        p.setPen(track.muted ? theme::muted : theme::text);
        QFont font = p.font(); font.setWeight(QFont::DemiBold); font.setPixelSize(13); p.setFont(font);
        const QRect name(30, y + 8, header - 54, 22);
        p.drawText(name, Qt::AlignLeft | Qt::AlignVCenter, p.fontMetrics().elidedText(QString::fromStdString(track.name), Qt::ElideRight, name.width()));
        if (show.tracks.size() > 1 && !c_.showMode) {
            // A grip marks the header as draggable.
            p.setPen(Qt::NoPen); p.setBrush(theme::muted);
            for (int dot = 0; dot < 6; ++dot) p.drawEllipse(QPointF(header - 17 + dot % 2 * 4, y + 15 + dot / 2 * 4), 1, 1);
        }
        font.setWeight(QFont::Normal); font.setPixelSize(11); p.setFont(font); p.setPen(theme::muted);
        const QString route = track.visual ? "Picture" : track.left < 0 && track.right < 0 ? "Output off" :
            QString("Out %1 / %2").arg(track.left < 0 ? "—" : QString::number(track.left + 1)).arg(track.right < 0 ? "—" : QString::number(track.right + 1));
        p.drawText(QRect(30, y + 28, header - 40, 18), Qt::AlignLeft | Qt::AlignVCenter, (track.async ? "Async  ·  " : "") + route + (track.muted ? "  ·  Muted" : ""));
        p.setPen(theme::hairline); p.drawLine(0, y + row - 1, header, y + row - 1);
        if (dropGap_ >= 0 && static_cast<int>(i) == dragHeader_) p.fillRect(0, y, header - 1, row - 1, QColor(theme::surface.red(), theme::surface.green(), theme::surface.blue(), 150));
    }
    p.restore(); p.save(); p.setClipRect(QRect(header, 0, viewport()->width() - header, ruler));
    QFont font = p.font(); font.setPixelSize(11); font.setWeight(QFont::Normal); p.setFont(font);
    for (double t = first; xAt(frames(t)) < viewport()->width(); t += interval) {
        const double x = xAt(frames(t)); p.setPen(theme::muted);
        p.drawText(QRectF(x + 5, 2, 80, 22), Qt::AlignLeft | Qt::AlignVCenter, QString("%1:%2").arg(static_cast<qint64>(t) / 60, 2, 10, QChar('0')).arg(static_cast<qint64>(t) % 60, 2, 10, QChar('0')));
        p.setPen(QColor("#3a3c40")); p.drawLine(QPointF(x, 22), QPointF(x, 29));
    }
    // Cues at the same time act as one group, so their stacked flags all show what the group does.
    const auto shownTime = [&](std::size_t i) { return dragging_ && dragMarker_ == static_cast<int>(i) ? dragStart_ : show.markers[i].time; };
    struct Group { bool hold = false, sends = false; };
    std::map<Frame, Group> groups;
    for (std::size_t i = 0; i < show.markers.size(); ++i) {
        auto& group = groups[shownTime(i)]; group.hold |= show.markers[i].hold; group.sends |= show.markers[i].sends();
    }
    // Labels first, so a neighbour's name never runs across a symbol.
    for (const bool labels : {true, false}) for (std::size_t i = 0; i < show.markers.size(); ++i) {
        const auto& marker = show.markers[i]; const auto [hold, sends] = groups[shownTime(i)];
        const double x = xAt(shownTime(i)); const bool selected = marker.id == selectedMarker.toStdString();
        const QColor color = selected ? theme::cueColor(hold).lighter(125) : theme::cueColor(hold);
        if (labels) { p.setPen(color); p.drawText(QRectF(x + 18, 29, 150, 22), Qt::AlignLeft | Qt::AlignVCenter, QString::fromStdString(marker.name)); continue; }
        // The flag's left edge runs down as a pole at the exact time.
        p.fillRect(QRectF(x - .7, 34, 1.4, ruler - 34), color);
        p.fillRect(QRectF(x, 34, 12, 12), theme::background); // Nothing behind may show through the symbol.
        theme::paintCue(p, QRectF(x - 1, 33, 14, 14), hold, sends, color);
    }
    p.restore();
    const double playhead = xAt(playhead_);
    if (playhead >= header && playhead <= viewport()->width()) {
        const QColor color = drawnState_ == State::Held ? QColor("#e7c982") : QColor("#f3a285");
        p.setPen(QPen(color, 1.5)); p.drawLine(QPointF(playhead, 0), QPointF(playhead, viewport()->height()));
        p.setBrush(color); p.drawPolygon(QPolygonF{QPointF(playhead - 5, 0), QPointF(playhead + 5, 0), QPointF(playhead, 7)});
    }
    if (rippleDelta_ != 0) {
        p.save();
        p.setClipRect(QRect(header, 0, viewport()->width() - header, viewport()->height()));
        const double x = xAt(rippleAt_), width = seconds(std::abs(rippleDelta_)) * zoom_;
        const QColor color = rippleDelta_ > 0 && ripplePreview_ ? QColor("#65d9bf") : QColor("#ffac91");
        p.fillRect(QRectF(x, 0, width, viewport()->height()), QColor(color.red(), color.green(), color.blue(), 35));
        p.setPen(QPen(color, 1, Qt::DashLine));
        for (double edge : {x, x + width}) p.drawLine(QPointF(edge, 0), QPointF(edge, viewport()->height()));
        const QString label = !rippleError_.isEmpty() ? rippleError_ :
            QString("Ripple  %1%2 s   %3").arg(rippleDelta_ > 0 ? "+" : "").arg(seconds(rippleDelta_), 0, 'f', 3).arg(removalWarning()).trimmed();
        const int space = std::max(0, viewport()->width() - header - 8);
        const auto text = p.fontMetrics().elidedText(label, Qt::ElideRight, std::max(0, space - 16));
        const int w = std::min(space, p.fontMetrics().horizontalAdvance(text) + 16);
        const QRectF box(std::clamp(x, header + 4., header + 4. + space - w), 3, w, 24);
        p.fillRect(box, theme::background);
        p.setPen(color);
        p.drawText(box, Qt::AlignCenter, text);
        p.restore();
    }
    // Where a dragged track would land; no line while it would stay in place.
    if (dropGap_ >= 0 && dropGap_ != dragHeader_ && dropGap_ != dragHeader_ + 1) {
        const int y = std::clamp(ruler + dropGap_ * row - verticalScrollBar()->value() - 1, ruler, viewport()->height() - 2);
        p.fillRect(0, y - 1, viewport()->width(), 3, theme::accent);
    }
    // Keyboard focus is visible, so arrow-key navigation has an obvious target.
    if (hasFocus()) { p.setPen(QPen(theme::accent, 1.5)); p.setBrush(Qt::NoBrush); p.drawRect(QRectF(viewport()->rect()).adjusted(1, 1, -1, -1)); }
}
int Timeline::markerAt(QPointF pos) const {
    if (pos.x() < header || pos.y() < 29 || pos.y() >= ruler) return -1;
    // Flags extend 13 px to the right of their time; among close neighbours the nearest flag wins.
    const auto& markers = c_.project.show.markers; int found = -1; double nearest = 0;
    for (std::size_t i = 0; i < markers.size(); ++i) {
        const double x = xAt(markers[i].time), distance = std::abs(x + 6 - pos.x());
        if (pos.x() > x - 10 && pos.x() < x + 15 && (found < 0 || distance < nearest)) { found = static_cast<int>(i); nearest = distance; }
    }
    return found;
}
QString Timeline::cueSummary(const Marker& marker) {
    QStringList outputs;
    if (!marker.message.empty()) outputs << "MIDI";
    if (!marker.http.empty()) outputs << "HTTP";
    if (marker.hasOsc()) outputs << "OSC";
    return QString(marker.hold ? "holds" : "does not hold") + ", " + (outputs.isEmpty() ? "sends nothing" : "sends " + outputs.join(", ") +
        (marker.hold && marker.timing == CueTiming::Resume ? " after continuing" : ""));
}
bool Timeline::viewportEvent(QEvent* event) {
    if (event->type() == QEvent::ToolTip) {
        auto* help = static_cast<QHelpEvent*>(event);
        if (const int index = markerAt(help->pos()); index >= 0) {
            const auto& markers = c_.project.show.markers; QStringList lines;
            for (const auto& marker : markers) if (marker.time == markers[index].time)
                lines << QString("<b>%1</b><br>%2").arg(QString::fromStdString(marker.name).toHtmlEscaped(), cueSummary(marker));
            QToolTip::showText(help->globalPos(), lines.join("<br>"), viewport());
        } else QToolTip::hideText();
        return true;
    }
    return QAbstractScrollArea::viewportEvent(event);
}
void Timeline::mousePressEvent(QMouseEvent* event) {
    if (event->button() != Qt::LeftButton) return;
    cancelDrag();
    press_ = event->position().toPoint(); dragTime_ = timeAt(press_.x());
    if (press_.x() < header) {
        const int track = trackAt(press_.y()), count = static_cast<int>(c_.project.show.tracks.size());
        if (press_.y() >= ruler && track >= 0 && track < count) {
            selectTrack(track); // Applies pending inspector edits, which refreshes and would cancel a drag begun earlier.
            if (count > 1 && c_.canEdit(false)) dragHeader_ = track;
        }
        return;
    }
    if (press_.y() < ruler && (event->modifiers() & Qt::ShiftModifier) && c_.canEdit(false)) {
        dragTime_ = snap(dragTime_);
        const auto& show = c_.project.show;
        if (dragTime_ > show.duration) return;
        moveAfter_ = true;
        // Moving earlier may consume space but never erase earlier events.
        moveLimit_ = 0;
        for (const auto& m : show.markers) if (m.time < dragTime_) moveLimit_ = std::max(moveLimit_, m.time);
        for (const auto& clip : show.clips) {
            if (clip.start >= dragTime_) continue;
            if (clip.end() <= dragTime_) { moveLimit_ = std::max(moveLimit_, clip.end()); continue; }
            moveLimit_ = std::max(moveLimit_, clip.start + 1);
            for (int i = 0; i < 6; ++i) for (const auto& k : envelope(clip, i)->points)
                if (clip.start + k.time < dragTime_) moveLimit_ = std::max(moveLimit_, clip.start + k.time + 1);
        }
        return;
    }
    if (const int index = markerAt(press_); index >= 0) {
        const auto& marker = c_.project.show.markers[index];
        selectMarker(QString::fromStdString(marker.id));
        if (c_.canEdit(false)) { dragMarker_ = index; dragMarkerId_ = marker.id; dragStart_ = marker.time; }
        return;
    }
    if (press_.y() < ruler) {
        const Frame target = snap(dragTime_, {}, false);
        c_.seek(target);
        if (!c_.showMode && !c_.busy) { scrubbing_ = true; dragging_ = true; scrubTarget_ = target; onTick(); }
        return;
    }
    // Keyframes: grab a point on any clip; on the selected clip, click its line to add one or Alt-drag a segment to bend it.
    if (const int index = clipAt(press_); index >= 0 && c_.canEdit(false)) {
        const auto hit = curveHit(c_.project.show.clips[index], press_);
        const bool selected = c_.project.show.clips[index].id == selectedClip.toStdString();
        if (hit.point >= 0 || (selected && hit.line)) {
            const int property = curvePropertyFor(c_.project.show.clips[index]);
            if (!selected) { selectClip(QString::fromStdString(c_.project.show.clips[index].id)); emit curvePropertyRequested(property); }
            const auto& clip = c_.project.show.clips[index];
            curveClip_ = index; curveClipId_ = clip.id; curveEdit_ = property; curve_ = *envelope(clip, property); std::tie(curveLow_, curveHigh_) = curveRange(clip, property);
            curveInserted_ = false; curveDrag_ = CurveDrag::Point; auto& points = curve_.points;
            if (hit.point >= 0) curvePoint_ = hit.point;
            else if ((event->modifiers() & Qt::AltModifier) && hit.segment >= 0 && static_cast<std::size_t>(hit.segment) + 1 < points.size()) {
                auto& k = points[hit.segment]; if (k.shape == CurveShape::Linear || k.shape == CurveShape::Hold) k.shape = CurveShape::Curve;
                curveDrag_ = CurveDrag::Bend; curvePoint_ = hit.segment; curveBend_ = k.bend;
            } else {
                const Frame local = std::clamp(snap(dragTime_) - clip.start, Frame{0}, clip.duration);
                const auto at = std::lower_bound(points.begin(), points.end(), local, [](const Keyframe& k, Frame t) { return k.time < t; });
                curvePoint_ = static_cast<int>(at - points.begin());
                if (at == points.end() || at->time != local) { points.insert(at, cutPoint(curve_, local, propertyValue(clip, property))); curveInserted_ = true; }
            }
            curveOrigin_ = points[curvePoint_].time; viewport()->update(); return;
        }
    }
    for (int i = static_cast<int>(c_.project.show.clips.size()) - 1; i >= 0; --i) {
        const auto& clip = c_.project.show.clips[i]; const QRectF rect = clipRect(clip);
        if (!rect.contains(press_)) continue;
        selectClip(QString::fromStdString(clip.id));
        if (!c_.canEdit(false)) return;
        dragClip_ = i; dragClipId_ = clip.id; dragStart_ = clip.start; dragDuration_ = clip.duration; dragOffset_ = clip.offset; dragTrack_ = clip.track;
        dragMode_ = clipDragMode(rect, press_.x());
        rippleTrim_ = dragMode_ == 2 && (event->modifiers() & Qt::ShiftModifier);
        return;
    }
    const int track = trackAt(press_.y());
    if (track >= 0 && static_cast<std::size_t>(track) < c_.project.show.tracks.size()) { selectedTrack = track; lastTrackedIndex_ = track; selectedTrackId_ = c_.project.show.tracks[track].id; }
    selectedClip.clear(); selectedMarker.clear(); emit selectionChanged(); c_.seek(snap(dragTime_, {}, false));
}
void Timeline::mouseMoveEvent(QMouseEvent* event) {
    const QPointF pos = event->position();
    if ((rippleTrim_ || moveAfter_ || dragHeader_ >= 0) && !c_.canEdit(false)) { cancelDrag(); viewport()->update(); return; }
    if (dragHeader_ >= 0 && (event->buttons() & Qt::LeftButton)) {
        if (!dragging_ && std::abs(pos.y() - press_.y()) < 4) return;
        if (!dragging_) viewport()->setCursor(Qt::ClosedHandCursor);
        dragging_ = true; dragY_ = pos.y();
        // Dragging near an edge brings tracks beyond it into view.
        auto* bar = verticalScrollBar();
        if (pos.y() < ruler + 12) bar->setValue(bar->value() - 12);
        else if (pos.y() > viewport()->height() - 12) bar->setValue(bar->value() + 12);
        updateDropGap();
        viewport()->update(); return;
    }
    if (moveAfter_ && (event->buttons() & Qt::LeftButton)) {
        if (!dragging_ && std::abs(pos.x() - press_.x()) < 4) return;
        dragging_ = true;
        const Frame target = std::max(moveLimit_, snap(dragTime_ + timeAt(pos.x()) - timeAt(press_.x())));
        previewRipple(std::min(target, dragTime_), target - dragTime_, RippleMode::Move);
        return;
    }
    if (scrubbing_) {
        if (!(event->buttons() & Qt::LeftButton) || c_.showMode || c_.busy) { scrubbing_ = false; dragging_ = false; return; }
        const Frame target = snap(timeAt(pos.x()), {}, false);
        if (target != scrubTarget_) { scrubTarget_ = target; c_.seek(target); onTick(); }
        return;
    }
    if (curveDrag_ != CurveDrag::None && (event->buttons() & Qt::LeftButton)) {
        if ((pos.toPoint() - press_).manhattanLength() < 3 && !dragging_) return;
        if (!c_.canEdit(false) || static_cast<std::size_t>(curveClip_) >= c_.project.show.clips.size()) return;
        dragging_ = true; const auto& clip = c_.project.show.clips[curveClip_]; auto& points = curve_.points; auto& k = points[curvePoint_];
        if (curveDrag_ == CurveDrag::Bend) {
            // Dragging up bows the segment upwards, whichever way it runs.
            const double direction = points[curvePoint_ + 1].value < k.value ? -1 : 1;
            k.bend = std::clamp(curveBend_ + (press_.y() - pos.y()) / 60. * direction, -1., 1.);
        } else {
            const Frame moved = timeAt(pos.x()) - dragTime_;
            if (!(event->modifiers() & Qt::ShiftModifier) && moved != 0) {
                const Frame low = curvePoint_ > 0 ? points[curvePoint_ - 1].time + 1 : 0;
                const Frame high = static_cast<std::size_t>(curvePoint_) + 1 < points.size() ? points[curvePoint_ + 1].time - 1 : clip.duration;
                k.time = std::clamp(snap(clip.start + curveOrigin_ + moved) - clip.start, low, std::max(low, high));
            } else if (event->modifiers() & Qt::ShiftModifier) k.time = curveOrigin_;
            const auto [minimum, maximum] = propertyRange(curveEdit_); const QRectF band = curveBand(clipRect(clip));
            k.value = std::clamp(curveLow_ + (band.bottom() - pos.y()) / band.height() * (curveHigh_ - curveLow_), minimum, maximum);
        }
        viewport()->update(); return;
    }
    if (!event->buttons()) {
        // Show what a press would grab.
        Qt::CursorShape shape = Qt::ArrowCursor;
        if (pos.x() >= header && pos.y() < ruler && (event->modifiers() & Qt::ShiftModifier) && c_.canEdit(false))
            shape = Qt::SizeHorCursor;
        else if (const int track = trackAt(pos.y()); pos.x() < header && pos.y() >= ruler && track >= 0 &&
                 c_.project.show.tracks.size() > 1 && static_cast<std::size_t>(track) < c_.project.show.tracks.size() && c_.canEdit(false))
            shape = Qt::OpenHandCursor;
        else if (const int index = clipAt(pos); pos.x() >= header && pos.y() >= ruler && index >= 0 && c_.canEdit(false)) {
            const auto& clip = c_.project.show.clips[index]; const auto hit = curveHit(clip, pos);
            if (hit.point >= 0) shape = Qt::SizeAllCursor;
            else if (hit.line && clip.id == selectedClip.toStdString()) shape = event->modifiers() & Qt::AltModifier ? Qt::SizeVerCursor : Qt::CrossCursor;
            else if (clipDragMode(clipRect(clip), pos.x())) shape = Qt::SizeHorCursor;
        }
        if (viewport()->cursor().shape() != shape) viewport()->setCursor(shape);
        return;
    }
    if ((event->buttons() & Qt::LeftButton) && dragMarker_ >= 0 && c_.canEdit(false)) {
        if (static_cast<std::size_t>(dragMarker_) >= c_.project.show.markers.size() ||
            c_.project.show.markers[dragMarker_].id != dragMarkerId_) { cancelDrag(); viewport()->update(); return; }
        if ((event->position().toPoint() - press_).manhattanLength() < 4 && !dragging_) return;
        dragging_ = true; const auto& marker = c_.project.show.markers[dragMarker_];
        dragStart_ = std::clamp(snap(marker.time + timeAt(event->position().x()) - dragTime_, marker.id), Frame{0}, maxFrame);
        viewport()->update(); return;
    }
    if (!(event->buttons() & Qt::LeftButton) || dragClip_ < 0 || !c_.canEdit(false)) return;
    if (static_cast<std::size_t>(dragClip_) >= c_.project.show.clips.size() ||
        c_.project.show.clips[dragClip_].id != dragClipId_) { cancelDrag(); viewport()->update(); return; }
    if ((event->position().toPoint() - press_).manhattanLength() < 4 && !dragging_) return;
    dragging_ = true; const auto& original = c_.project.show.clips[dragClip_];
    const Frame delta = timeAt(event->position().x()) - dragTime_;
    const Frame minimum = std::min(original.duration, frames(1. / c_.project.fps));
    if (dragMode_ == 1) {
        // A loop repeats from its source in however far its start is pulled, so it is not limited by the source.
        const auto linked = linkedClips(c_.project, original.id);
        const bool loops = std::all_of(c_.project.show.clips.begin(), c_.project.show.clips.end(),
            [&](const Clip& c) { return c.loop || std::find(linked.begin(), linked.end(), c.id) == linked.end(); });
        const Frame earliest = loops ? 0 : std::max(Frame{0}, original.start - original.offset);
        dragStart_ = std::clamp(snap(original.start + delta, original.id), earliest, original.end() - minimum);
        dragDuration_ = original.end() - dragStart_; dragOffset_ = original.offset + (loops ? 0 : dragStart_ - original.start);
    } else if (dragMode_ == 2) {
        // Non-looping media cannot run past its source end.
        const Frame limit = std::min(maxFrame - original.start, sourceLength(c_.project, original) - original.offset);
        dragDuration_ = std::clamp(snap(original.end() + delta, original.id) - original.start, minimum, std::max(minimum, limit));
        if (rippleTrim_) {
            const Frame change = dragDuration_ - original.duration;
            previewRipple(original.end() + std::min<Frame>(0, change), change, RippleMode::Cut);
            return;
        }
    }
    else {
        dragStart_ = std::clamp(snap(original.start + delta, original.id), Frame{0}, maxFrame - original.duration);
        const int nextTrack = trackAt(event->position().y());
        if (nextTrack >= 0 && static_cast<std::size_t>(nextTrack) < c_.project.show.tracks.size() &&
            c_.project.show.tracks[nextTrack].visual == c_.project.show.tracks[original.track].visual) dragTrack_ = nextTrack;
    }
    viewport()->update();
}
void Timeline::mouseReleaseEvent(QMouseEvent*) {
    if (rippleTrim_ || moveAfter_) { finishRipple(true); return; }
    if (dragHeader_ >= 0) {
        const int from = dragHeader_, gap = dropGap_;
        cancelDrag();
        if (gap >= 0) {
            viewport()->setCursor(Qt::OpenHandCursor);
            if (selectedTrack != from) selectTrack(from); // A key or an agent selected something else meanwhile.
            moveSelectedTrack(gap > from ? gap - 1 : gap);
        }
        viewport()->update(); return;
    }
    if (scrubbing_) { scrubbing_ = false; dragging_ = false; return; }
    if (curveDrag_ != CurveDrag::None) {
        const bool valid = curveClip_ >= 0 && static_cast<std::size_t>(curveClip_) < c_.project.show.clips.size() &&
            c_.project.show.clips[curveClip_].id == curveClipId_;
        const bool changed = (dragging_ || curveInserted_) && valid;
        const auto id = changed ? c_.project.show.clips[curveClip_].id : std::string();
        if (curveInserted_ && valid && curvePoint_ >= 0 && static_cast<std::size_t>(curvePoint_) < curve_.points.size()) {
            lastInsertedClip_ = id; lastInsertedTime_ = curve_.points[curvePoint_].time; inserted_.start();
        }
        cancelDrag();
        if (changed) commitCurve(id, curveEdit_, curve_);
        viewport()->update(); return;
    }
    if (dragging_ && dragMarker_ >= 0) {
        const auto markerId = dragMarkerId_; const Frame time = dragStart_;
        cancelDrag();
        c_.edit([=](Project& p) {
            for (auto& m : p.show.markers) if (m.id == markerId) { m.time = time; break; }
        }); emit selectionChanged();
    }
    if (dragging_ && dragClip_ >= 0) {
        const auto clipId = dragClipId_; const Frame start = dragStart_, duration = dragDuration_, offset = dragOffset_; const int track = dragTrack_;
        cancelDrag();
        c_.edit([=](Project& p) {
            for (auto& c : p.show.clips) {
                if (c.id == clipId) {
                    if (track >= 0 && static_cast<std::size_t>(track) < p.show.tracks.size()) c.track = track;
                    retimeLinked(p, clipId, start, duration, offset);
                    break;
                }
            }
        }); emit selectionChanged();
    }
    cancelDrag(); viewport()->update();
}
void Timeline::mouseDoubleClickEvent(QMouseEvent* event) {
    if (const int index = clipAt(event->position()); index >= 0 && event->button() == Qt::LeftButton && c_.canEdit(false)) {
        const auto& clip = c_.project.show.clips[index];
        if (const auto hit = curveHit(clip, event->position()); hit.point >= 0) {
            const int property = curvePropertyFor(clip); Envelope curve = *envelope(clip, property);
            // The first click of a double-click on the line added this point; keep it.
            const bool justAdded = clip.id == lastInsertedClip_ && curve.points[hit.point].time == lastInsertedTime_ &&
                inserted_.isValid() && !inserted_.hasExpired(QApplication::doubleClickInterval());
            lastInsertedClip_.clear();
            if (!justAdded) { curve.points.erase(curve.points.begin() + hit.point); commitCurve(clip.id, property, curve); }
            return;
        }
    }
    if (event->position().x() >= header && !c_.showMode) c_.seek(snap(timeAt(event->position().x()), {}, false));
}
void Timeline::contextMenuEvent(QContextMenuEvent* event) {
    if (event->pos().x() < header) {
        const int track = trackAt(event->pos().y());
        if (event->pos().y() < ruler || !c_.canEdit(false)) return;
        const bool onTrack = track >= 0 && static_cast<std::size_t>(track) < c_.project.show.tracks.size();
        if (onTrack) selectTrack(track);
        emit trackMenuRequested(event->globalPos(), onTrack);
        return;
    }
    if (event->pos().x() >= header && event->pos().y() < ruler && c_.canEdit(false)) {
        const Frame raw = timeAt(event->pos().x()), at = snap(raw);
        const auto rev = c_.projectRevision();
        QMenu menu(this);
        menu.addSection(timecode(at, c_.project.fps));
        auto* insert = menu.addAction("Insert time…");
        auto* remove = menu.addAction("Remove time…");
        auto* gap = menu.addAction("Close gap…");
        QAction* split = nullptr; QString cue;
        if (const int index = markerAt(event->pos()); index >= 0) {
            const auto& marker = c_.project.show.markers[index]; cue = QString::fromStdString(marker.id);
            menu.addSection(QString::fromStdString(marker.name).replace('&', "&&"));
            split = menu.addAction("Split clips at this cue");
        }
        auto* chosen = menu.exec(event->globalPos());
        if (!chosen || c_.projectRevision() != rev) return;
        // A click inside a narrow gap may snap onto the clip just outside it.
        if (chosen == split) { selectMarker(cue); emit splitAtCueRequested(); }
        else if (chosen == gap) editTime(TimeEdit::CloseGap, raw);
        else if (chosen == insert || chosen == remove) editTime(chosen == insert ? TimeEdit::Insert : TimeEdit::Remove, at);
        return;
    }
    const int index = clipAt(event->pos()); if (index < 0 || !c_.canEdit(false)) return;
    const auto& clip = c_.project.show.clips[index]; const auto hit = curveHit(clip, event->pos());
    const bool onCurve = hit.point >= 0 || (hit.line && clip.id == selectedClip.toStdString());
    const auto id = clip.id; const int property = curvePropertyFor(clip); Envelope curve = *envelope(clip, property);
    const int segment = hit.point >= 0 ? hit.point : hit.segment;
    QMenu menu(this); QAction* remove = hit.point >= 0 ? menu.addAction("Delete point") : nullptr;
    std::vector<std::pair<QAction*, CurveShape>> shapes; QAction* straighten = nullptr;
    if (onCurve && segment >= 0 && static_cast<std::size_t>(segment) + 1 < curve.points.size()) {
        const auto& k = curve.points[segment]; menu.addSection("Segment to next point");
        for (const auto& [shape, name] : {std::pair{CurveShape::Linear, "Linear"}, {CurveShape::Hold, "Hold"}, {CurveShape::Curve, "Curve"}, {CurveShape::SCurve, "S-curve"}}) {
            auto* action = menu.addAction(name); action->setCheckable(true); action->setChecked(k.shape == shape); shapes.push_back({action, shape});
        }
        if (k.bend != 0 && (k.shape == CurveShape::Curve || k.shape == CurveShape::SCurve)) straighten = menu.addAction("Reset bend");
    }
    if (!menu.isEmpty()) menu.addSeparator();
    auto* split = menu.addAction("Split at playhead"); menu.setToolTipsVisible(true);
    const auto linked = linkedClips(c_.project, id); const Frame playhead = c_.position();
    const bool looping = std::any_of(c_.project.show.clips.begin(), c_.project.show.clips.end(),
        [&](const Clip& c) { return c.loop && std::find(linked.begin(), linked.end(), c.id) != linked.end(); });
    split->setEnabled(!looping && playhead > clip.start && playhead < clip.end());
    if (!split->isEnabled()) split->setToolTip(looping ? "Looping clips and clips linked to them cannot be split" : "Move the playhead over this clip first");
    const quint64 rev = c_.projectRevision();
    auto* chosen = menu.exec(event->globalPos()); if (!chosen || !c_.canEdit(false) || c_.projectRevision() != rev) return;
    if (chosen == split) { selectClip(QString::fromStdString(id)); emit splitAtPlayheadRequested(); return; }
    if (chosen == remove) curve.points.erase(curve.points.begin() + hit.point);
    else if (chosen == straighten) curve.points[segment].bend = 0;
    else for (const auto& [action, shape] : shapes) if (action == chosen) {
        auto& k = curve.points[segment]; k.shape = shape;
        if (shape == CurveShape::Linear || shape == CurveShape::Hold) k.bend = 0; else if (k.bend == 0) k.bend = .5;
    }
    commitCurve(id, property, curve);
}
void Timeline::dragEnterEvent(QDragEnterEvent* event) { if (event->mimeData()->hasFormat("application/x-simpleavshow-asset") && c_.canEdit(false)) event->acceptProposedAction(); }
void Timeline::dragMoveEvent(QDragMoveEvent* event) { if (event->mimeData()->hasFormat("application/x-simpleavshow-asset") && c_.canEdit(false)) event->acceptProposedAction(); }
void Timeline::dropEvent(QDropEvent* event) {
    const int track = trackAt(event->position().y());
    if (event->position().x() < header || track < 0 || static_cast<std::size_t>(track) >= c_.project.show.tracks.size() || !c_.canEdit()) return;
    emit assetDropped(QString::fromUtf8(event->mimeData()->data("application/x-simpleavshow-asset")), track, snap(timeAt(event->position().x())));
    event->acceptProposedAction();
}
}
