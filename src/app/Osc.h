#pragma once
#include "core/Model.h"
#include <QHostAddress>

namespace sav::osc {
struct Console {
    QString host = "127.0.0.1";
    int port = 8000;
    QString prefix;
    bool operator==(const Console&) const = default;
    QString error() const;
    QString address() const { return prefix.isEmpty() ? "/cmd" : "/" + prefix + "/cmd"; }
};
Console loadConsole();
QString saveConsole(const Console& console);
QString command(const GrandMA3Goto& action);
QString summary(const OscAction& action);

struct Packet {
    QHostAddress host;
    quint16 port = 0;
    QByteArray bytes, tags;
    QString error;
};
Packet prepare(const OscAction& action, const Console& console = {});
}
