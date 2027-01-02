#include "app/MainWindow.h"
#include "app/Inspector.h"
#include <QMenu>
#include <QMessageBox>
#include <algorithm>
#include <cmath>

namespace sav {
namespace {
// Keeps five seconds after the end for what is added there.
void addWithRoom(Show& show, const Clip& clip) {
    show.duration = std::max(show.duration, clip.end() + std::min(frames(5), maxFrame - clip.end()));
    show.clips.push_back(clip);
}
// Numbers after the highest existing name, so that names stay unique after deletions.
template <class Items> std::string nextName(const Items& items, const std::string& kind) {
    int number = 0;
    for (const auto& item : items) if (item.name.starts_with(kind)) number = std::max(number, QString::fromStdString(item.name.substr(kind.size())).toInt());
    return kind + std::to_string(number + 1);
}
}

void MainWindow::splitClip() {
    if (!c_.canEdit()) return;
    const auto* clip = selectedClip(); if (!clip) { c_.report("Select a clip to split it at the playhead"); return; }
    const Frame time = c_.position();
    if (time <= clip->start || time >= clip->end()) { c_.report("Place the playhead inside the selected clip to split it"); return; }
    const std::string id = clip->id;
    std::string second;
    if (c_.edit([&](Project& p) { second = splitLinked(p, id, time); })) timeline_->selectClip(QString::fromStdString(second));
}

void MainWindow::splitAtCue() {
    if (!c_.canEdit()) return;
    inspector_->commit(); // A cue time still being typed decides where to cut.
    const auto* marker = selectedMarker(); if (!marker) { c_.report("Select a cue to split the clips that cross it"); return; }
    const Frame time = marker->time; const auto name = QString::fromStdString(marker->name);
    SplitCount count;
    if (!c_.edit([&](Project& p) { count = splitAllClips(p, time); })) return;
    auto message = QString("Split %1 at “%2”.").arg(counted(count.split, "clip"), name);
    if (count.looping) message += " Left " + counted(count.looping, "looping or linked clip") + " whole.";
    if (count.reshaped) message += " Curved fades changed shape on " + counted(count.reshaped, "clip") + "; check them or undo.";
    c_.report(message);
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
        c_.edit([=](Project& p) { if (auto* m = p.show.marker(id)) m->time = time; });
    }
}

void MainWindow::jumpToCue(bool forward) {
    const Marker* target = c_.adjacentCue(forward);
    if (!target) { c_.report(forward ? "No later cue" : "No earlier cue"); return; }
    timeline_->selectMarker(QString::fromStdString(target->id)); c_.seek(target->time);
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
    if (c_.edit([=](Project& p) { addWithRoom(p.show, clip);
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
    if (c_.edit([=](Project& p) { addWithRoom(p.show, clip); })) timeline_->selectClip(QString::fromStdString(clip.id));
}

void MainWindow::addMarker() {
    inspector_->commit(); // Finish the previous cue before creating the next undo step.
    Marker marker; marker.id = newId().toStdString(); marker.name = nextName(c_.project.show.markers, "Hold "); marker.time = c_.position();
    if (c_.edit([=](Project& p) { p.show.markers.push_back(marker); })) timeline_->selectMarker(QString::fromStdString(marker.id));
}

void MainWindow::addTrack(bool visual) {
    if (!c_.canEdit()) return;
    inspector_->commit(); // Pending fields belong to the current track positions.
    const auto& tracks = c_.project.show.tracks;
    Track track; track.id = newId().toStdString(); track.name = nextName(tracks, visual ? "Picture " : "Audio "); track.visual = visual;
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
    inspector_->commit(); // Pending fields belong to the current track positions.
    const int index = timeline_->selectedTrack;
    if (index < 0 || static_cast<std::size_t>(index) >= c_.project.show.tracks.size()) return;
    const std::string trackId = c_.project.show.tracks[index].id;
    const quint64 rev = c_.projectRevision();
    const auto clips = std::count_if(c_.project.show.clips.begin(), c_.project.show.clips.end(), [=](const Clip& clip) { return clip.track == index; });
    if (QMessageBox::question(this, "Delete track", QString("Delete the track “%1” and its %2?").arg(QString::fromStdString(c_.project.show.tracks[index].name), counted(clips, "clip")), QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel) != QMessageBox::Yes) return;
    if (!unchangedSince(rev, "Track deletion")) return;
    c_.edit([=](Project& p) {
        if (const int current = trackIndex(p.show, trackId); current >= 0) sav::deleteTrack(p.show, current);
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
    if (auto* clip = selectedClip()) c_.edit([id = clip->id](Project& p) { deleteLinked(p, id); });
    else if (auto* marker = selectedMarker()) { const auto id = marker->id; c_.edit([=](Project& p) { std::erase_if(p.show.markers, [=](const Marker& m) { return m.id == id; }); }); }
}
}
