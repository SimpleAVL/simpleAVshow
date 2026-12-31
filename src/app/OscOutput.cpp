#include "app/OscOutput.h"
#include <QNetworkProxy>
#include <QUdpSocket>

namespace sav {
namespace {
QString sendPacket(QUdpSocket& socket, const osc::Packet& packet) {
    if (!packet.error.isEmpty()) return packet.error;
    if (socket.writeDatagram(packet.bytes, packet.host, packet.port) != packet.bytes.size())
        return "UDP send failed · " + socket.errorString();
    return {};
}
}

void OscOutput::arm(const Show& show, const osc::Console& console) {
    stop();
    for (std::size_t i = 0; i < show.markers.size(); ++i) {
        const auto& m = show.markers[i];
        if (m.hasOsc()) cues_.emplace(static_cast<int>(i), Cue{QString::fromStdString(m.name), osc::prepare(m.osc, console)});
    }
    if (!cues_.empty()) start();
}
void OscOutput::stop() {
    requestInterruption();
    wait();
    cues_.clear();
}
void OscOutput::run() {
    QUdpSocket ipv4, ipv6;
    ipv4.setProxy(QNetworkProxy::NoProxy);
    ipv6.setProxy(QNetworkProxy::NoProxy);
    while (!isInterruptionRequested()) {
        CueEvent event;
        while (!isInterruptionRequested() && transport_.takeOsc(event)) {
            const auto it = cues_.find(event.marker);
            if (it == cues_.end()) continue;
            const auto& packet = it->second.packet;
            auto& socket = packet.host.protocol() == QAbstractSocket::IPv6Protocol ? ipv6 : ipv4;
            if (event.epoch != transport_.epoch() || transport_.stopAllPending() || isInterruptionRequested()) continue;
            const auto error = sendPacket(socket, packet);
            if (!error.isEmpty()) {
                const auto text = "OSC cue “" + it->second.name + "” · " + error;
                QMetaObject::invokeMethod(this, [this, text, epoch = event.epoch] {
                    if (epoch == transport_.epoch()) emit message(text);
                }, Qt::QueuedConnection);
            }
        }
        msleep(1);
    }
}
QString OscOutput::test(const OscAction& action, const osc::Console& console) {
    // A single, non-blocking datagram to a literal IP. No test can linger into Play.
    QUdpSocket socket;
    socket.setProxy(QNetworkProxy::NoProxy);
    return sendPacket(socket, osc::prepare(action, console));
}
}
