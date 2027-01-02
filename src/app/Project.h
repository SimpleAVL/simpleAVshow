#pragma once
#include "core/Model.h"
#include "media/Media.h"
#include <QMap>
#include <QJsonObject>
#include <QString>
#include <QTemporaryDir>
#include <functional>
#include <memory>
#include <optional>

namespace sav {
struct MediaBin {
    QString name, parentId;
    bool operator==(const MediaBin&) const = default;
};
struct Project {
    int width = 1920, height = 1080;
    double fps = 24;
    // Shared by undo snapshots so extracted sources remain available until their last user closes.
    // Declared before the media, so it is destroyed after them: open files are released before the
    // extraction is removed (Windows cannot remove a folder whose files are still open).
    std::shared_ptr<QTemporaryDir> packageDirectory;
    Show show;
    QMap<QString, MediaAsset> assets;
    QMap<QString, MediaBin> bins;
};
QString newId();
Project newProject();
Project demoProject();
inline const QString demoName = "The opening scene";
// Empty for a complete, sendable request. Shared by the inspector, test sends and project validation.
QString httpRequestError(const HttpRequest& request);
void validate(const Project& project);
void bindAudio(Project& project);
// Dissolve one folder, moving its media and immediate subfolders into its parent.
void removeMediaBin(Project& project, QString id);
// Type-checks a manifest without touching media; asset paths resolve against directory.
// Optional aliasDirectory preserves legacy origin/main symlink resolution for manifests without pathBase.
Project parseProject(const QByteArray& json, const QString& directory, const QString& aliasDirectory = {});
// Loads each asset source, then binds and validates the complete project.
void loadProjectMedia(Project& project, const std::function<bool()>& isCancelled = {});
Project readProject(const QString& path, const std::function<bool()>& isCancelled = {});
// Shared manifest representation; an empty directory keeps absolute source paths.
QJsonObject projectJson(const Project& project, const QString& directory = {});
// A show is named after its file: the file name without the show, package or autosave extension.
QString showName(const QString& path);
// The manifest still carries the name as its title, by default taken from path, because versions up to 1.5
// need one to open the show. Reading ignores it.
void writeProject(const Project& project, const QString& path, bool allowOverwrite = true, const QString& name = {});
// Whether both paths name one file, following links to files that exist.
bool sameFile(const QString& a, const QString& b);
// Throws when path is a media file of the show.
void refuseMediaTarget(const Project& p, const QString& path);
// Where a show opened or saved at path really is, when path is a symbolic link to it. Opening ignores a link
// to anything but a show; saving throws, so that it never replaces another kind of file.
QString openTarget(const QString& path);
QString saveTarget(const QString& path);
bool isProjectPackage(const QString& path);
Project readProjectPackage(const QString& path, const std::function<bool()>& isCancelled = {});
void writeProjectPackage(const Project& project, const QString& path,
                         const std::function<bool()>& isCancelled = {},
                         const QString& finalTargetPath = {});
void materializeProjectMedia(Project& project, const QString& directory,
                             const std::function<bool()>& isCancelled = {});
// Two-phase media materialization: stages copies/exports and pre-builds rebound audio metadata off the GUI thread,
// then moves files into targetDirectory in O(1) only after GUI-thread authorization succeeds.
struct StagedProjectMedia {
    QMap<QString, QString> assetFileNames; // asset id -> file name inside stagingDirectory
    QMap<QString, std::shared_ptr<const AudioData>> reboundAudio; // pre-built on worker thread
};
struct PublishedMediaRollback {
    QStringList movedFiles;
    QString targetDirectory;
    bool directoryCreated = false;
    void rollback() const;
};
StagedProjectMedia stageProjectMedia(const Project& project, const QString& stagingDirectory,
                                     const QString& finalTargetDirectory,
                                     const std::function<bool()>& isCancelled = {});
PublishedMediaRollback publishStagedProjectMedia(Project& project, const QString& stagingDirectory,
                                                 const QString& targetDirectory, const StagedProjectMedia& staged);
// Removes package extractions abandoned by crashed instances; call once at startup.
void removeStalePackageDirectories();
// Retries removing extractions that were still in use when their project closed; call periodically.
// The retry runs on a worker unless wait (tests).
void retryPackageRemovals(bool wait = false);
QString timecode(Frame position, double fps = 24);
// Whole seconds remaining, rounded up: M:SS, or H:MM:SS from an hour.
QString countdown(Frame duration);
// "1 clip", "3 clips"
QString counted(qsizetype count, const QString& what);
std::optional<double> parseTime(QString text, double fps);
Frame sourceLength(const Project& project, const Clip& clip);
// A move consumes available space without deleting a cue at the destination.
enum class RippleMode { Cut, Move };
// Positive delta opens space at 'at'. Negative delta removes [at, at - delta).
// Apply to a working copy. A right-edge trim also extends the chosen clip and its link on insertion.
void rippleTime(Project& project, Frame at, Frame delta, RippleMode mode = RippleMode::Cut, const std::string& trimId = {});
// Clip properties with automation, by index: volume, balance, horizontal and vertical position, size, opacity.
inline constexpr int propertyCount = 6;
Envelope* envelope(Clip& clip, int property);
// Sets a clip's timing; a left trim (start and offset moving together) shifts its automation.
void retime(Clip& clip, Frame start, Frame duration, Frame offset);
// Retimes a clip and applies the same start/duration/offset change to clips linked with it.
void retimeLinked(Project& project, const std::string& id, Frame start, Frame duration, Frame offset);
// Share the loop switch and overlap settings between picture and linked sound.
void setLinkedLoop(Project& project, const Clip& settings);
// The clip's own media length whether or not it loops: the video for a picture, the audio for sound; zero if unlimited.
Frame ownSourceLength(const Project& project, const Clip& clip);
// Shortens linked clips to what the shortest of their sources holds. True if any changed.
bool fitLinkedToSource(Project& project, const std::string& id);
// The latest clip end or cue time; zero for an empty show.
Frame contentEnd(const Show& show);
// Lengthens the show so every clip and cue fits (a cue past the end gets one sample after it); never shortens it.
void fitDuration(Project& project);
// Moves a track to another position in the list; clips follow their tracks.
void moveTrack(Show& show, int from, int to);
// The position of the track with this id, or -1.
int trackIndex(const Show& show, const std::string& id);
// Removes a track and its clips. Linked partners on other tracks stay; one left alone loses its link.
void deleteTrack(Show& show, int index);
// What the timeline and the phone remote call a clip: its media, or the first line of its text.
QString clipName(const Project& project, const Clip& clip);
// The media a clip plays; null for a text clip, or when the show no longer has it.
const MediaAsset* clipAsset(const Project& project, const Clip& clip);
// Cues by time; cues at the same time keep their order in the show.
std::vector<const Marker*> cuesInOrder(const Show& show);
// Removes a clip and its linked partners. False when there is no such clip.
bool deleteLinked(Project& project, const std::string& id);
// The clip followed by its linked partners.
std::vector<std::string> linkedClips(const Project& project, const std::string& id);
// Splits a clip and any linked partner at timeline frame time, preserving automation across the cut.
// When rejectShapedCut is true, refuses cuts strictly inside shaped Curve/SCurve segments whose shape would change.
// Returns the primary right-half clip ID.
std::string splitLinked(Project& project, const std::string& id, Frame time, const std::string& tailId = {}, bool rejectShapedCut = false);
// Splits every clip that spans time, on all tracks. Looping clips and their linked partners stay whole.
// Throws, leaving the project unchanged, when nothing can be split.
// reshaped counts the split clips whose curved fades were cut mid-segment and so change shape.
struct SplitCount { int split = 0, looping = 0, reshaped = 0; };
SplitCount splitAllClips(Project& project, Frame time);
const Envelope* envelope(const Clip& clip, int property);
double propertyValue(const Clip& clip, int property);
// Valid automation values for a property (the same ranges as its base value).
std::pair<double, double> propertyRange(int property);
// A keyframe at time carrying the value and segment shape there, for cutting a curve.
Keyframe cutPoint(const Envelope& envelope, Frame time, double fallback);
QString shapeName(CurveShape shape);
}
