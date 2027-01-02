#include "app/FilePublish.h"
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <stdexcept>
#ifdef Q_OS_WIN
#include <windows.h>
#else
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <unistd.h>
#ifdef Q_OS_LINUX
#include <linux/fs.h>
#include <sys/syscall.h>
#endif
#endif

namespace sav {
namespace {
[[noreturn]] void failExists() { throw std::runtime_error("Destination file already exists; pass overwrite: true to replace it"); }
[[noreturn]] void failRename(const QString& target, const QString& reason) {
    throw std::runtime_error(("Cannot write " + QFileInfo(target).fileName() + ": " + reason).toStdString());
}
}
void publishFile(const QString& file, const QString& target, bool overwrite) {
    if (const QFileInfo existing(target); overwrite && existing.exists()) {
        if (!existing.isWritable()) throw std::runtime_error("Destination file is read-only");
        // Replacing a private (e.g. 0600) file never widens access.
        QFile::setPermissions(file, existing.permissions());
    }
#ifdef Q_OS_WIN
    const std::wstring source = QDir::toNativeSeparators(file).toStdWString();
    const std::wstring destination = QDir::toNativeSeparators(target).toStdWString();
    // Never MOVEFILE_COPY_ALLOWED: a copy to another volume would block the GUI thread and could stop halfway.
    const DWORD flags = MOVEFILE_WRITE_THROUGH | (overwrite ? MOVEFILE_REPLACE_EXISTING : 0);
    for (int attempt = 0; !MoveFileExW(source.c_str(), destination.c_str(), flags); ++attempt) {
        const DWORD error = GetLastError();
        if (!overwrite && (error == ERROR_ALREADY_EXISTS || error == ERROR_FILE_EXISTS)) failExists();
        // A scanner or indexer briefly opening the new file makes the rename fail with a sharing violation; retry.
        const bool inUse = error == ERROR_SHARING_VIOLATION || error == ERROR_LOCK_VIOLATION || error == ERROR_ACCESS_DENIED;
        if (!inUse || attempt >= 40) failRename(target, QString("Win32 error %1").arg(error));
        Sleep(50);
    }
#else
    const QByteArray source = QFile::encodeName(file), destination = QFile::encodeName(target);
    const auto reason = [] { return QString::fromLocal8Bit(std::strerror(errno)); };
    if (overwrite) {
        // Replaces the entry itself: a symlink created there since the caller's checks is not followed.
        if (::rename(source.constData(), destination.constData()) != 0) failRename(target, reason());
        return;
    }
#ifdef Q_OS_MACOS
    if (::renamex_np(source.constData(), destination.constData(), RENAME_EXCL) == 0) return;
    if (errno == EEXIST) failExists();
#elif defined(Q_OS_LINUX) && defined(SYS_renameat2) && defined(RENAME_NOREPLACE)
    if (::syscall(SYS_renameat2, AT_FDCWD, source.constData(), AT_FDCWD, destination.constData(), RENAME_NOREPLACE) == 0) return;
    if (errno == EEXIST) failExists();
#endif
    if (::link(source.constData(), destination.constData()) == 0) { ::unlink(source.constData()); return; }
    if (errno == EEXIST) failExists();
    // Never fall back to copying, which could take minutes or leave a partial file.
    if (errno == EPERM || errno == EOPNOTSUPP || errno == ENOTSUP || errno == EXDEV || errno == ENOSYS || errno == EINVAL)
        throw std::runtime_error("This filesystem cannot save without risking an existing file; choose another location or pass overwrite: true");
    failRename(target, reason());
#endif
}
}
