#include "app/Osc.h"
#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QSettings>
#include <QtEndian>
#include <bit>

namespace sav::osc {
namespace {
constexpr int maxPacket = 65507; // Maximum IPv4 UDP payload.
QString destinationError(const QString& host, int port) {
    // Use literal addresses so no lookup is necessary on the cue boundary.
    const QHostAddress ip(host);
    if (ip.isNull() || ip == QHostAddress::AnyIPv4 || ip == QHostAddress::AnyIPv6 ||
        (ip.protocol() == QAbstractSocket::IPv4Protocol && ip.toString() != host))
        return "Enter the receiver’s IP address, for example 192.0.2.34.";
    if (port < 1 || port > 65535) return "Enter a UDP port from 1 to 65535.";
    return {};
}
bool validAddress(const QString& address) {
    // Send to one OSC method. Reject empty path components and pattern syntax.
    static const QRegularExpression invalid(R"([^!-~]|[ #*,?\[\]{}]|//)");
    return address.startsWith('/') && !address.endsWith('/') && !address.contains(invalid);
}
void appendString(QByteArray& data, const QByteArray& value) {
    data += value;
    data.append(4 - value.size() % 4, char(0));
}
void appendWord(QByteArray& data, quint32 word) {
    const auto big = qToBigEndian(word);
    data.append(reinterpret_cast<const char*>(&big), sizeof(big));
}
QString arguments(const QString& text, QByteArray& tags, QByteArray& data) {
    // Space-separated values. Quoted strings use JSON escapes. Keep the lexical
    // distinction between integral floats and integers, even after save/reopen.
    if (text.contains('\n') || text.contains('\r') || text.contains(QChar::Null))
        return "Enter OSC arguments on one line without null characters.";
    qsizetype i = 0;
    while (i < text.size()) {
        if (text[i].isSpace()) { ++i; continue; }
        const auto start = i;
        if (text[i] == '"') {
            ++i;
            while (i < text.size() && text[i] != '"') {
                // Qt's JSON reader also accepts unknown escapes and literal controls.
                if (text[i].unicode() < 0x20) return "Escape control characters inside quoted OSC strings.";
                if (text[i] == '\\' && (++i >= text.size() || !QStringLiteral("\"\\/bfnrtu").contains(text[i])))
                    return "Check the escapes inside the quoted OSC string.";
                ++i;
            }
            if (i >= text.size() || (i + 1 < text.size() && !text[i + 1].isSpace()))
                return "Close each string with a double quote and separate arguments with spaces.";
            ++i;
            const auto json = QJsonDocument::fromJson("[" + text.mid(start, i - start).toUtf8() + "]");
            if (!json.isArray()) return "Check the escapes inside the quoted OSC string.";
            const auto value = json.array().at(0);
            if (!value.isString() || value.toString().contains(QChar::Null))
                return "Use a double-quoted string without null characters.";
            tags += 's';
            appendString(data, value.toString().toUtf8());
        } else {
            while (i < text.size() && !text[i].isSpace()) ++i;
            const auto token = text.mid(start, i - start);
            bool ok;
            if (token == "true" || token == "false") {
                tags += token == "true" ? 'T' : 'F';
            } else if (token.contains('.') || token.contains('e', Qt::CaseInsensitive)) {
                const float f = token.toFloat(&ok);
                if (!ok || !std::isfinite(f)) return "Use a finite 32-bit float or put text in double quotes.";
                tags += 'f';
                appendWord(data, std::bit_cast<quint32>(f));
            } else {
                const int n = token.toInt(&ok);
                if (!ok) return "Use 32-bit integers, decimal floats, true, false or double-quoted text.";
                tags += 'i';
                appendWord(data, static_cast<quint32>(n));
            }
        }
        if (data.size() + tags.size() > maxPacket) return "OSC message is too large for UDP.";
    }
    return {};
}
}

QString Console::error() const {
    if (const auto error = destinationError(host, port); !error.isEmpty()) return "grandMA3 · " + error;
    if (!prefix.isEmpty() && (prefix.contains('/') || !validAddress(address()))) return "Enter a grandMA3 prefix without slashes or spaces, or leave it empty.";
    if (address().size() > maxPacket - 64) return "The grandMA3 prefix is too long.";
    return {};
}
Console loadConsole() {
    QSettings settings;
    return {settings.value("grandMA3/host", "127.0.0.1").toString(), settings.value("grandMA3/port", 8000).toInt(),
            settings.value("grandMA3/prefix").toString()};
}
QString saveConsole(const Console& console) {
    if (const auto error = console.error(); !error.isEmpty()) return error;
    QSettings settings;
    settings.setValue("grandMA3/host", console.host);
    settings.setValue("grandMA3/port", console.port);
    settings.setValue("grandMA3/prefix", console.prefix);
    settings.sync();
    return settings.status() == QSettings::NoError ? QString() : "Could not save the grandMA3 connection.";
}
QString command(const GrandMA3Goto& action) {
    return QString("Goto Cue %1 Sequence %2").arg(QString::fromStdString(action.cue)).arg(action.sequence);
}
QString summary(const OscAction& action) {
    if (const auto* go = std::get_if<GrandMA3Goto>(&action)) return "OSC · grandMA3 · " + command(*go);
    if (const auto* message = std::get_if<OscMessage>(&action)) return "OSC · " + QString::fromStdString(message->address);
    return {};
}

Packet prepare(const OscAction& action, const Console& console) {
    Packet packet;
    QByteArray data;
    packet.tags = ",";
    if (const auto* go = std::get_if<GrandMA3Goto>(&action)) {
        static const QRegularExpression cueNumber(R"(\A[0-9]{1,6}(?:\.[0-9]{1,3})?\z)");
        const auto cue = QString::fromStdString(go->cue);
        if (!cueNumber.match(cue).hasMatch() || cue.toDouble() <= 0)
            packet.error = "Enter a cue from 0.001 to 999999.999, using a decimal point.";
        else if (go->sequence < 1) packet.error = "Enter a positive sequence number.";
        else packet.error = console.error();
        if (!packet.error.isEmpty()) return packet;
        packet.host = QHostAddress(console.host);
        packet.port = static_cast<quint16>(console.port);
        appendString(packet.bytes, console.address().toLatin1());
        packet.tags += 's';
        appendString(data, command(*go).toLatin1());
    } else if (const auto* message = std::get_if<OscMessage>(&action)) {
        const auto host = QString::fromStdString(message->host), address = QString::fromStdString(message->address);
        packet.error = destinationError(host, message->port);
        if (packet.error.isEmpty() && !validAddress(address)) packet.error = "Enter an OSC address such as /scene/go, without spaces or wildcards.";
        if (packet.error.isEmpty()) packet.error = arguments(QString::fromStdString(message->arguments), packet.tags, data);
        if (!packet.error.isEmpty()) return packet;
        packet.host = QHostAddress(host);
        packet.port = static_cast<quint16>(message->port);
        appendString(packet.bytes, address.toLatin1());
    } else {
        packet.error = "Choose an OSC message before testing it.";
        return packet;
    }
    appendString(packet.bytes, packet.tags);
    packet.bytes += data;
    if (packet.bytes.size() > maxPacket) packet.error = "OSC message is too large for UDP.";
    return packet;
}
}
