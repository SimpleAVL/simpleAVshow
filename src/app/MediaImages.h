#pragma once
#include "media/Media.h"

namespace sav {
// Derived from the importer's peak index or resident demo samples, never a disk read.
QImage audioWaveform(const AudioData& audio, QSize size);
// Runs off the GUI thread. Returns an empty image if a poster frame isn't available.
QImage mediaThumbnail(const MediaAsset& asset, const std::function<bool()>& cancelled);
}
