#pragma once
#include "media/Media.h"
#include <functional>
#include <vector>

namespace sav {
// Whether an asset needs relinking: offline since opening, or its file is gone though playback
// needs it (a video, or audio read from its original rather than a prepared cache). Looks at the disk.
bool needsRelink(const MediaAsset& asset);
// The outcome of looking for missing media by file name.
struct RelinkSearch {
    struct Candidates { QString id, name, originalPath; QStringList files; };
    std::size_t missing = 0; // How many of the assets needed relinking.
    std::vector<MediaAsset> found; // Loaded, with the id, name and bin of the asset each one replaces.
    std::vector<Candidates> ambiguous; // Several files fit equally well, so none was chosen.
    std::vector<Candidates> partial; // What a truncated scan had found; nothing is loaded from it.
    QStringList errors;
    bool truncated = false;
};
// Searches folder and its subfolders for a file named like each asset that needs relinking. Among several, the
// one whose parent folders match the original path best wins. Runs on a worker thread: loading can take a while,
// and looking for the assets' own files can stall on a network share.
// scanLimit bounds the entries visited (0 for no limit).
RelinkSearch findMissingMedia(const QString& folder, const std::vector<MediaAsset>& assets, int scanLimit = 0,
                              const std::function<bool()>& isCancelled = {});
}
