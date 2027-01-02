#pragma once
#include <QSettings>
#include <QStringList>
#include <RtAudio.h>

// What this computer remembers and more than one part of the app reads. The keys and defaults are here only,
// so every reader agrees. Settings with a single owner stay with it.
namespace sav::settings {
struct Audio {
    RtAudio::Api api = RtAudio::UNSPECIFIED;
    QString device; // Empty until one was chosen or used.
    unsigned channels = 2, buffer = 512;
    // Without a remembered device any driver will do.
    RtAudio::Api lookupApi() const { return device.isEmpty() ? RtAudio::UNSPECIFIED : api; }
};
inline Audio audio() {
    const QSettings s; const Audio defaults;
    return {static_cast<RtAudio::Api>(s.value("audio/api", static_cast<int>(defaults.api)).toInt()), s.value("audio/device").toString(),
        s.value("audio/channels", defaults.channels).toUInt(), s.value("audio/buffer", defaults.buffer).toUInt()};
}
inline void setAudio(const Audio& audio) {
    QSettings s;
    s.setValue("audio/api", static_cast<int>(audio.api)); s.setValue("audio/device", audio.device);
    s.setValue("audio/channels", audio.channels); s.setValue("audio/buffer", audio.buffer);
}
inline QString midiPort() { return QSettings().value("midi/port").toString(); }
inline void setMidiPort(const QString& name) { QSettings().setValue("midi/port", name); }
// The name of the display the show output was last opened on.
inline QString outputScreen() { return QSettings().value("display/screen").toString(); }
inline void setOutputScreen(const QString& name) { QSettings().setValue("display/screen", name); }
inline int remotePort() { return QSettings().value("remote/port", 48124).toInt(); }
inline void setRemotePort(int port) { QSettings().setValue("remote/port", port); }
inline QStringList recentProjects() { return QSettings().value("recent/projects").toStringList(); }
inline void setRecentProjects(const QStringList& paths) { QSettings().setValue("recent/projects", paths); }
}
