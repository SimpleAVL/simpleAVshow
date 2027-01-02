#include "app/Relink.h"
#include "media/AudioSources.h"
#include <QDirIterator>
#include <QFileInfo>
#include <QMap>
#include <QSet>

namespace sav {
namespace {
QString fileKey(const QString& path) { return QFileInfo(path).fileName().toLower(); }
int matchingParents(const QString& a, const QString& b) {
    const auto parts = [](QString path) { return path.replace('\\', '/').toLower().split('/', Qt::SkipEmptyParts); };
    const QStringList left = parts(a), right = parts(b);
    int n = 0;
    while (n < left.size() && n < right.size() && left[left.size() - 1 - n] == right[right.size() - 1 - n]) ++n;
    return n;
}
QStringList bestMatches(const QString& original, const QStringList& files) {
    QStringList best; int bestScore = -1;
    for (const auto& file : files) {
        const int score = matchingParents(original, file);
        if (score > bestScore) { bestScore = score; best.clear(); }
        if (score == bestScore) best << file;
    }
    return best;
}
}
bool needsRelink(const MediaAsset& a) {
    const bool readsSource = a.audio && a.audio->storage && a.audio->storage->readsSource();
    return a.offline || ((a.video || readsSource) && !a.path.isEmpty() && !detail::present(a.path));
}
RelinkSearch findMissingMedia(const QString& folder, const std::vector<MediaAsset>& assets, int scanLimit,
                              const std::function<bool()>& isCancelled) {
    const auto cancelled = [&] { return isCancelled && isCancelled(); };
    RelinkSearch result;
    std::vector<MediaAsset> missing;
    for (const auto& asset : assets) {
        if (cancelled()) return result;
        if (needsRelink(asset)) missing.push_back(asset);
    }
    result.missing = missing.size();
    if (missing.empty()) return result;
    QSet<QString> wanted;
    for (const auto& asset : missing) wanted.insert(fileKey(asset.path));
    QMap<QString, QStringList> files;
    int scanned = 0;
    for (QDirIterator it(folder, QDir::Files | QDir::Dirs | QDir::NoDotAndDotDot, QDirIterator::Subdirectories); it.hasNext();) {
        if (cancelled()) return result;
        const QFileInfo info(it.next());
        if (scanLimit && ++scanned > scanLimit) { result.truncated = true; break; }
        const auto key = info.fileName().toLower();
        if (wanted.contains(key) && info.isFile()) files[key] << info.absoluteFilePath();
    }
    for (const auto& asset : missing) {
        if (cancelled()) return result;
        const auto candidates = files.value(fileKey(asset.path));
        if (candidates.isEmpty()) continue;
        if (result.truncated) { result.partial.push_back({asset.id, asset.name, asset.path, candidates}); continue; }
        const auto best = bestMatches(asset.path, candidates);
        if (best.size() > 1) { result.ambiguous.push_back({asset.id, asset.name, asset.path, best}); continue; }
        try {
            auto loaded = loadMedia(best.front(), isCancelled);
            loaded.id = asset.id; loaded.name = asset.name; loaded.binId = asset.binId;
            result.found.push_back(std::move(loaded));
        } catch (const std::exception& e) {
            if (!cancelled()) result.errors << QFileInfo(best.front()).fileName() + ": " + QString::fromUtf8(e.what());
        }
    }
    return result;
}
}
