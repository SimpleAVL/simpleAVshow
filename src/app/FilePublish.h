#pragma once
#include <QString>

namespace sav {
// Renames a finished, closed file onto target in one step, so target never holds a partial file.
// Both must be on one filesystem. Throws without touching target when that fails.
// With overwrite, an existing target is replaced and passes on its permissions; without it, any file
// already at target (even one created at the last moment) makes this fail.
void publishFile(const QString& file, const QString& target, bool overwrite);
}
