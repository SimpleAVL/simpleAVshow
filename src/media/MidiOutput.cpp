#include "media/MidiOutput.h"
#include <chrono>
#include <cstddef>
#include <mutex>
#ifdef Q_OS_MACOS
#include <CoreFoundation/CoreFoundation.h>
#include <CoreMIDI/CoreMIDI.h>
#elif defined(Q_OS_WIN)
#include <windows.h>
#include <mmsystem.h>
#endif

namespace sav {
namespace {
// The ports that fit a wanted name best: its exact name, then in any case, then an alias of it, exact and in
// any case. Several ports can tie, such as two of the same model. aliases is only called when it matters.
struct PortMatches {
    struct Port { unsigned id; QString name; };
    const QString wanted;
    static constexpr int none = 4;
    std::vector<Port> best{};
    int rank = none;
    template <class Aliases> void add(unsigned id, const QString& name, Aliases aliases) {
        const int fit = [&] {
            if (name == wanted) return 0;
            if (name.compare(wanted, Qt::CaseInsensitive) == 0) return 1;
            const QStringList others = aliases();
            return others.contains(wanted) ? 2 : others.contains(wanted, Qt::CaseInsensitive) ? 3 : none;
        }();
        if (fit == none || fit > rank) return;
        if (fit < rank) { rank = fit; best.clear(); }
        best.push_back({id, name});
    }
};
}
#ifdef Q_OS_MACOS
namespace {
// Apple documents that disposing an app's last CoreMIDI client can cause the MIDI server to
// shut down and subsequent MIDIClientCreate calls in the same process to fail. Keep one shared
// client for the process lifetime (matching RtMidi's design) and only dispose individual ports.
MIDIClientRef sharedCoreMidiClient(QString& error) {
    static std::mutex mutex;
    static MIDIClientRef client = 0;
    std::lock_guard lock(mutex);
    if (!client) {
        const OSStatus status = MIDIClientCreate(CFSTR("SimpleAVShow"), nullptr, nullptr, &client);
        if (status != noErr || !client) {
            client = 0;
            error = QString("Cannot create CoreMIDI client (OSStatus %1)").arg(static_cast<int>(status));
            return 0;
        }
    }
    return client;
}

QString cfStringProperty(MIDIObjectRef obj, CFStringRef prop) {
    if (!obj) return {};
    CFStringRef cf = nullptr;
    if (MIDIObjectGetStringProperty(obj, prop, &cf) != noErr || !cf) return {};
    const QString result = QString::fromCFString(cf);
    CFRelease(cf);
    return result;
}

QString coreMidiEndpointName(MIDIEndpointRef ep) {
    if (!ep) return {};
    QString name = cfStringProperty(ep, kMIDIPropertyDisplayName);
    if (name.isEmpty()) name = cfStringProperty(ep, kMIDIPropertyName);
    return name;
}

// Legacy RtMidi-style candidate names (local endpoint/device names AND connected external
// Audio MIDI Setup devices via kMIDIPropertyConnectionUniqueID) so saved preferences created
// by older RtMidi-based releases continue to resolve after upgrade.
QStringList coreMidiEndpointAliases(MIDIEndpointRef ep) {
    QStringList names;
    auto add = [&](const QString& s) { if (!s.isEmpty() && !names.contains(s)) names << s; };
    const QString display = cfStringProperty(ep, kMIDIPropertyDisplayName);
    const QString raw = cfStringProperty(ep, kMIDIPropertyName);
    add(display);
    add(raw);
    MIDIEntityRef entity = 0;
    if (MIDIEndpointGetEntity(ep, &entity) == noErr && entity) {
        MIDIDeviceRef device = 0;
        if (MIDIEntityGetDevice(entity, &device) == noErr && device) {
            const QString devName = cfStringProperty(device, kMIDIPropertyName);
            const QString entName = cfStringProperty(entity, kMIDIPropertyName);
            if (!devName.isEmpty() && !raw.isEmpty()) add(devName + " " + raw);
            if (!devName.isEmpty() && !entName.isEmpty()) add(devName + " " + entName);
        }
    }
    auto addExternalUid = [&](MIDIUniqueID uid) {
        if (!uid) return;
        MIDIObjectRef connObj = 0;
        MIDIObjectType connType = kMIDIObjectType_Other;
        if (MIDIObjectFindByUniqueID(uid, &connObj, &connType) != noErr || !connObj) return;
        add(cfStringProperty(connObj, kMIDIPropertyDisplayName));
        const QString objName = cfStringProperty(connObj, kMIDIPropertyName);
        add(objName);
        MIDIEntityRef extEntity = 0;
        if (connType == kMIDIObjectType_ExternalEntity || connType == kMIDIObjectType_Entity) {
            extEntity = static_cast<MIDIEntityRef>(connObj);
        } else if (connType == kMIDIObjectType_ExternalDestination || connType == kMIDIObjectType_ExternalSource ||
                   connType == kMIDIObjectType_Destination || connType == kMIDIObjectType_Source) {
            MIDIEndpointGetEntity(static_cast<MIDIEndpointRef>(connObj), &extEntity);
        }
        if (extEntity) {
            const QString entName = cfStringProperty(extEntity, kMIDIPropertyName);
            add(entName);
            MIDIDeviceRef extDev = 0;
            if (MIDIEntityGetDevice(extEntity, &extDev) == noErr && extDev) {
                const QString devName = cfStringProperty(extDev, kMIDIPropertyName);
                add(devName);
                if (!devName.isEmpty() && !objName.isEmpty() && !objName.startsWith(devName))
                    add(devName + " " + objName);
                if (!devName.isEmpty() && !entName.isEmpty() && !entName.startsWith(devName))
                    add(devName + " " + entName);
            }
        }
    };
    CFDataRef connData = nullptr;
    if (MIDIObjectGetDataProperty(ep, kMIDIPropertyConnectionUniqueID, &connData) == noErr && connData) {
        const CFIndex count = CFDataGetLength(connData) / static_cast<CFIndex>(sizeof(MIDIUniqueID));
        const auto* rawIds = reinterpret_cast<const SInt32*>(CFDataGetBytePtr(connData));
        for (CFIndex i = 0; i < count; ++i)
            addExternalUid(static_cast<MIDIUniqueID>(CFSwapInt32BigToHost(static_cast<uint32_t>(rawIds[i]))));
        CFRelease(connData);
    } else {
        SInt32 singleUid = 0;
        if (MIDIObjectGetIntegerProperty(ep, kMIDIPropertyConnectionUniqueID, &singleUid) == noErr && singleUid)
            addExternalUid(static_cast<MIDIUniqueID>(singleUid));
    }
    return names;
}

bool coreMidiEndpointExists(MIDIEndpointRef target) {
    if (!target) return false;
    const ItemCount count = MIDIGetNumberOfDestinations();
    for (ItemCount i = 0; i < count; ++i) {
        if (MIDIGetDestination(i) == target) return true;
    }
    return false;
}

PortMatches matchPorts(const QString& wanted) {
    PortMatches matches{wanted};
    const ItemCount count = MIDIGetNumberOfDestinations();
    for (ItemCount i = 0; i < count; ++i) {
        const MIDIEndpointRef ep = MIDIGetDestination(i);
        matches.add(ep, coreMidiEndpointName(ep), [&] { return coreMidiEndpointAliases(ep); });
    }
    return matches;
}
}

struct MidiOutput::CoreMidiState {
    MIDIPortRef outPort = 0;
    MIDIEndpointRef endpoint = 0;
    ~CoreMidiState() {
        if (outPort) MIDIPortDispose(outPort);
    }
    static std::unique_ptr<CoreMidiState> open(MIDIEndpointRef target, QString& error) {
        if (!target) {
            error = "MIDI port is no longer available";
            return nullptr;
        }
        const MIDIClientRef client = sharedCoreMidiClient(error);
        if (!client) return nullptr;
        auto state = std::make_unique<CoreMidiState>();
        const OSStatus status = MIDIOutputPortCreate(client, CFSTR("SimpleAVShow Output"), &state->outPort);
        if (status != noErr || !state->outPort) {
            error = QString("Cannot create CoreMIDI output port (OSStatus %1)").arg(static_cast<int>(status));
            return nullptr;
        }
        state->endpoint = target;
        return state;
    }
};
#else
struct MidiOutput::CoreMidiState {};
#endif

#ifdef Q_OS_WIN
namespace {
QString winMmPortName(UINT devId, const MIDIOUTCAPSW& caps) {
    // Match RtMidi 6.0's Windows port naming ("<szPname> <portNumber>") so saved preferences from
    // earlier releases continue to resolve and same-model ports remain distinguishable by name.
    return QString("%1 %2").arg(QString::fromWCharArray(caps.szPname)).arg(devId);
}

PortMatches matchPorts(const QString& wanted) {
    PortMatches matches{wanted};
    const UINT count = midiOutGetNumDevs();
    for (UINT i = 0; i < count; ++i) {
        MIDIOUTCAPSW caps{};
        if (midiOutGetDevCapsW(i, &caps, sizeof(caps)) != MMSYSERR_NOERROR) continue;
        matches.add(i, winMmPortName(i, caps), [&] { return QStringList{QString::fromWCharArray(caps.szPname)}; });
    }
    return matches;
}
}

struct MidiOutput::WinMmState {
    HMIDIOUT handle = nullptr;
    UINT devId = 0;
    ~WinMmState() {
        // Do not call midiOutReset() on routine close: external synths should keep sustained notes
        // and controller state unless a SysEx wait explicitly timed out or aborted.
        if (handle) midiOutClose(handle);
    }
    static std::unique_ptr<WinMmState> open(UINT devId, QString& error) {
        auto state = std::make_unique<WinMmState>();
        state->devId = devId;
        const MMRESULT res = midiOutOpen(&state->handle, devId, 0, 0, CALLBACK_NULL);
        if (res != MMSYSERR_NOERROR || !state->handle) {
            error = QString("Cannot open MIDI port (WinMM error %1)").arg(static_cast<unsigned>(res));
            state->handle = nullptr;
            return nullptr;
        }
        return state;
    }
};
#else
struct MidiOutput::WinMmState {};
#endif

#if !defined(Q_OS_MACOS) && !defined(Q_OS_WIN)
namespace {
PortMatches matchPorts(const QString& wanted, RtMidiOut& midi) {
    PortMatches matches{wanted};
    const unsigned count = midi.getPortCount();
    for (unsigned i = 0; i < count; ++i) matches.add(i, QString::fromStdString(midi.getPortName(i)), [] { return QStringList(); });
    return matches;
}
}
#endif

MidiOutput::MidiOutput() = default;

MidiOutput::~MidiOutput() {
    close();
}

bool MidiOutput::connected() const {
#ifdef Q_OS_MACOS
    return coreMidi_ && coreMidi_->outPort && coreMidi_->endpoint && !lost_.load();
#elif defined(Q_OS_WIN)
    return winMm_ && winMm_->handle && !lost_.load();
#else
    return output_ && output_->isPortOpen() && !lost_.load();
#endif
}

QStringList MidiOutput::ports() {
    QStringList result;
#ifdef Q_OS_MACOS
    const ItemCount count = MIDIGetNumberOfDestinations();
    for (ItemCount i = 0; i < count; ++i) {
        result << coreMidiEndpointName(MIDIGetDestination(i));
    }
#elif defined(Q_OS_WIN)
    const UINT count = midiOutGetNumDevs();
    for (UINT i = 0; i < count; ++i) {
        MIDIOUTCAPSW caps{};
        if (midiOutGetDevCapsW(i, &caps, sizeof(caps)) == MMSYSERR_NOERROR)
            result << winMmPortName(i, caps);
        else
            result << QString();
    }
#else
    try {
        RtMidiOut probe;
        for (unsigned i = 0; i < probe.getPortCount(); ++i) result << QString::fromStdString(probe.getPortName(i));
    } catch (const RtMidiError&) {}
#endif
    return result;
}

void MidiOutput::onError(RtMidiError::Type type, const std::string& text, void* self) {
    if (type != RtMidiError::DEBUG_WARNING) static_cast<MidiOutput*>(self)->error_ = text;
}

bool MidiOutput::open(int port, QString& error) {
    close();
    if (port < 0) return true;
#ifdef Q_OS_MACOS
    const ItemCount count = MIDIGetNumberOfDestinations();
    if (static_cast<ItemCount>(port) >= count) { error = "MIDI port is no longer available"; return false; }
    const MIDIEndpointRef ep = MIDIGetDestination(static_cast<ItemCount>(port));
    const QString epName = coreMidiEndpointName(ep);
    auto state = CoreMidiState::open(ep, error);
    if (!state) return false;
    coreMidi_ = std::move(state);
    name_ = epName;
    lost_.store(false);
    return true;
#elif defined(Q_OS_WIN)
    const UINT count = midiOutGetNumDevs();
    if (static_cast<UINT>(port) >= count) { error = "MIDI port is no longer available"; return false; }
    MIDIOUTCAPSW caps{};
    if (midiOutGetDevCapsW(static_cast<UINT>(port), &caps, sizeof(caps)) != MMSYSERR_NOERROR) {
        error = "MIDI port is no longer available";
        return false;
    }
    const QString portName = winMmPortName(static_cast<UINT>(port), caps);
    auto state = WinMmState::open(static_cast<UINT>(port), error);
    if (!state) return false;
    winMm_ = std::move(state);
    name_ = portName;
    lost_.store(false);
    abortSend_.store(false, std::memory_order_release);
    return true;
#else
    try {
        output_ = std::make_unique<RtMidiOut>();
        // Without a callback RtMidi only prints send warnings, so a vanished device would fail silently.
        output_->setErrorCallback(&MidiOutput::onError, this);
        if (static_cast<unsigned>(port) >= output_->getPortCount()) { error = "MIDI port is no longer available"; close(); return false; }
        name_ = QString::fromStdString(output_->getPortName(port));
        output_->openPort(port, "SimpleAVShow");
        if (!error_.empty() || !output_->isPortOpen()) { error = error_.empty() ? "Cannot open MIDI port" : QString::fromStdString(error_); close(); return false; }
        return true;
    } catch (const RtMidiError& e) { error = QString::fromStdString(e.getMessage()); close(); return false; }
#endif
}

bool MidiOutput::hasPortByName(const QString& wanted) const {
    if (wanted.isEmpty()) return false;
    // A name several ports share is only good for the connection that is already open.
#ifdef Q_OS_MACOS
    const auto matches = matchPorts(wanted).best.size();
    return matches == 1 || (matches > 1 && connected() && coreMidi_ && coreMidiEndpointExists(coreMidi_->endpoint));
#elif defined(Q_OS_WIN)
    const auto matches = matchPorts(wanted).best.size();
    return matches == 1 || (matches > 1 && connected());
#else
    try {
        RtMidiOut probe;
        const auto matches = matchPorts(wanted, probe).best.size();
        return matches == 1 || (matches > 1 && connected());
    } catch (...) { return false; }
#endif
}

bool MidiOutput::openByName(const QString& wanted, QString& error) {
#ifdef Q_OS_MACOS
    // If multiple endpoints tie, keep the currently connected endpoint when it is among the ties;
    // otherwise reject the ambiguous name.
    const auto matches = matchPorts(wanted).best;
    if (matches.empty()) { error = "MIDI port not found: " + wanted; return false; }
    // Reuse the open connection if the currently connected endpoint is among the winning matches.
    if (connected() && coreMidiEndpointExists(coreMidi_->endpoint)) {
        for (const auto& port : matches) {
            if (port.id == coreMidi_->endpoint) {
                name_ = port.name;
                return true;
            }
        }
    }
    if (matches.size() > 1) {
        error = "Multiple MIDI destinations share the name “" + wanted + "”; choose the port manually in Outputs";
        return false;
    }
    const MIDIEndpointRef matchedEp = matches.front().id;
    const QString matchedName = matches.front().name;
    // Verify the endpoint's own display name directly on the MIDIEndpointRef before binding.
    if (coreMidiEndpointName(matchedEp) != matchedName) {
        error = "MIDI destination changed while opening " + matchedName;
        return false;
    }
    auto candidate = CoreMidiState::open(matchedEp, error);
    if (!candidate) return false;
    close();
    coreMidi_ = std::move(candidate);
    name_ = matchedName;
    lost_.store(false);
    return true;
#elif defined(Q_OS_WIN)
    const auto matches = matchPorts(wanted).best;
    if (matches.empty()) { error = "MIDI port not found: " + wanted; return false; }
    if (connected()) {
        for (const auto& port : matches) {
            if (port.name == name_) return true;
        }
    }
    if (matches.size() > 1) {
        error = "Multiple MIDI ports share the name “" + wanted + "”; choose the port manually in Outputs";
        return false;
    }
    const UINT matchedId = matches.front().id;
    const QString matchedName = matches.front().name;
    MIDIOUTCAPSW verifyCaps{};
    if (matchedId >= midiOutGetNumDevs() ||
        midiOutGetDevCapsW(matchedId, &verifyCaps, sizeof(verifyCaps)) != MMSYSERR_NOERROR ||
        winMmPortName(matchedId, verifyCaps) != matchedName) {
        error = "MIDI port list changed before opening " + matchedName;
        return false;
    }
    // Release an already-lost handle before reopening so single-client WinMM ports do not fail with MMSYSERR_ALLOCATED.
    if (winMm_ && lost_.load()) close();
    auto candidate = WinMmState::open(matchedId, error);
    if (!candidate) return false;
    close();
    winMm_ = std::move(candidate);
    name_ = matchedName;
    lost_.store(false);
    abortSend_.store(false, std::memory_order_release);
    return true;
#else
    // Resolve the target port across all destinations first, preferring exact name over case-insensitive
    // match, rejecting ambiguous duplicate names, and reusing the live connection when matched.
    std::string candidateError;
    try {
        auto candidate = std::make_unique<RtMidiOut>();
        candidate->setErrorCallback([](RtMidiError::Type type, const std::string& text, void* ctx) {
            if (type != RtMidiError::DEBUG_WARNING) *static_cast<std::string*>(ctx) = text;
        }, &candidateError);
        const auto matches = matchPorts(wanted, *candidate).best;
        if (matches.empty()) { error = "MIDI port not found: " + wanted; return false; }
        // On single-client drivers (such as WinMM on Windows), opening a second handle to the
        // already-connected port fails with MMSYSERR_ALLOCATED. Reuse when the connected port matches.
        if (connected()) {
            for (const auto& port : matches) {
                if (port.name == name_) return true;
            }
        }
        if (matches.size() > 1) {
            error = "Multiple MIDI ports share the name “" + wanted + "”; choose the port manually in Outputs";
            return false;
        }
        const unsigned matched = matches.front().id;
        const QString matchedName = matches.front().name;
        if (matched >= candidate->getPortCount() ||
            QString::fromStdString(candidate->getPortName(matched)) != matchedName) {
            error = "MIDI port list changed before opening " + matchedName;
            return false;
        }
        candidate->openPort(matched, "SimpleAVShow");
        // Re-verify port list stability immediately after openPort for backends with live index lookup.
        if (!candidateError.empty() || !candidate->isPortOpen() ||
            matched >= candidate->getPortCount() ||
            QString::fromStdString(candidate->getPortName(matched)) != matchedName) {
            error = !candidateError.empty() ? QString::fromStdString(candidateError)
                : (!candidate->isPortOpen() ? QString("Cannot open MIDI port")
                                            : QString("MIDI port list changed while opening %1").arg(matchedName));
            return false;
        }
        close();
        output_ = std::move(candidate);
        output_->setErrorCallback(&MidiOutput::onError, this);
        name_ = matchedName;
        return true;
    } catch (const RtMidiError& e) { error = QString::fromStdString(e.getMessage()); return false; }
#endif
}

bool MidiOutput::send(const std::vector<unsigned char>& message, QString& error,
                      const std::function<bool()>& allowSubmit) {
    if (message.empty()) return true;
    if (allowSubmit && !allowSubmit()) return true;
    if (!connected()) { error = "MIDI cue not sent: no output port is connected"; return false; }
    if (!validMidi(message)) { error = "Invalid MIDI message"; return false; }
#ifdef Q_OS_MACOS
    alignas(MIDIPacketList) std::byte storage[4096 + 256];
    auto* packetList = reinterpret_cast<MIDIPacketList*>(storage);
    MIDIPacket* packet = MIDIPacketListInit(packetList);
    packet = MIDIPacketListAdd(packetList, sizeof(storage), packet, 0, message.size(),
        reinterpret_cast<const Byte*>(message.data()));
    if (!packet) {
        error = "MIDI message exceeds CoreMIDI packet buffer";
        return false;
    }
    if (allowSubmit && !allowSubmit()) return true;
    const OSStatus status = MIDISend(coreMidi_->outPort, coreMidi_->endpoint, packetList);
    if (status == noErr) return true;
    error = QString("MIDI cue not sent to %1 (OSStatus %2)").arg(name_).arg(static_cast<int>(status));
    lost_.store(true);
    return false;
#elif defined(Q_OS_WIN)
    if (message[0] != 0xf0 && message.size() <= 3) {
        DWORD packet = 0;
        for (std::size_t i = 0; i < message.size(); ++i)
            packet |= static_cast<DWORD>(message[i]) << (8 * i);
        if (allowSubmit && !allowSubmit()) return true;
        const MMRESULT res = midiOutShortMsg(winMm_->handle, packet);
        if (res == MMSYSERR_NOERROR) return true;
        error = QString("MIDI cue not sent to %1 (WinMM error %2)").arg(name_).arg(static_cast<unsigned>(res));
        lost_.store(true);
        return false;
    }
    // Heap-allocate MIDIHDR + SysEx payload so if a broken driver still holds the header after
    // timeout + midiOutReset, we can safely leak the <=4 KiB buffer instead of freeing live DMA memory.
    struct SysexBuffer {
        MIDIHDR hdr{};
        std::vector<char> data;
    };
    auto sysex = std::make_unique<SysexBuffer>();
    sysex->data.assign(reinterpret_cast<const char*>(message.data()),
                       reinterpret_cast<const char*>(message.data() + message.size()));
    sysex->hdr.lpData = sysex->data.data();
    sysex->hdr.dwBufferLength = static_cast<DWORD>(sysex->data.size());
    sysex->hdr.dwBytesRecorded = sysex->hdr.dwBufferLength;
    if (allowSubmit && !allowSubmit()) return true;
    MMRESULT res = midiOutPrepareHeader(winMm_->handle, &sysex->hdr, sizeof(MIDIHDR));
    if (res != MMSYSERR_NOERROR) {
        error = QString("MIDI SysEx prepare failed on %1 (WinMM error %2)").arg(name_).arg(static_cast<unsigned>(res));
        lost_.store(true);
        return false;
    }
    if (allowSubmit && !allowSubmit()) {
        midiOutUnprepareHeader(winMm_->handle, &sysex->hdr, sizeof(MIDIHDR));
        return true;
    }
    res = midiOutLongMsg(winMm_->handle, &sysex->hdr, sizeof(MIDIHDR));
    if (res != MMSYSERR_NOERROR) {
        if (midiOutUnprepareHeader(winMm_->handle, &sysex->hdr, sizeof(MIDIHDR)) == MIDIERR_STILLPLAYING)
            sysex.release();
        error = QString("MIDI SysEx not sent to %1 (WinMM error %2)").arg(name_).arg(static_cast<unsigned>(res));
        lost_.store(true);
        return false;
    }
    // Scale the SysEx deadline for 31.25 kbps DIN MIDI (~3.125 bytes/ms, so 4096 bytes needs >1.31 s)
    // plus margin, while still honoring abortSend_ within ~1 ms on shutdown/close.
    const auto timeoutMs = std::max<std::int64_t>(1500, static_cast<std::int64_t>(message.size()) + 1500);
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
    while ((res = midiOutUnprepareHeader(winMm_->handle, &sysex->hdr, sizeof(MIDIHDR))) == MIDIERR_STILLPLAYING) {
        const bool aborted = abortSend_.load(std::memory_order_acquire);
        if (aborted || std::chrono::steady_clock::now() >= deadline) {
            midiOutReset(winMm_->handle);
            for (int tries = 0; tries < 50; ++tries) {
                res = midiOutUnprepareHeader(winMm_->handle, &sysex->hdr, sizeof(MIDIHDR));
                if (res != MIDIERR_STILLPLAYING) break;
                Sleep(1);
            }
            if (res == MIDIERR_STILLPLAYING) sysex.release();
            error = aborted
                ? QString("MIDI SysEx cancelled while closing %1").arg(name_)
                : QString("MIDI SysEx timed out on %1").arg(name_);
            if (!aborted) lost_.store(true);
            return false;
        }
        Sleep(1);
    }
    if (res == MMSYSERR_NOERROR) return true;
    error = QString("MIDI SysEx unprepare failed on %1 (WinMM error %2)").arg(name_).arg(static_cast<unsigned>(res));
    lost_.store(true);
    return false;
#else
    if (allowSubmit && !allowSubmit()) return true;
    try {
        error_.clear(); output_->sendMessage(&message);
        if (error_.empty()) return true;
        error = "MIDI cue not sent to " + name_ + ": " + QString::fromStdString(error_);
    } catch (const RtMidiError& e) { error = QString::fromStdString(e.getMessage()); }
    lost_.store(true); return false;
#endif
}

void MidiOutput::close() {
    abortSend_.store(true, std::memory_order_release);
    coreMidi_.reset();
    winMm_.reset();
    output_.reset();
    name_.clear();
    error_.clear();
    lost_.store(false);
}

bool validMidi(const std::vector<unsigned char>& message) {
    if (message.empty()) return true;
    if (message.size() > 4096 || message[0] < 0x80) return false;
    const unsigned status = message[0];
    if (status == 0xf0) {
        if (message.size() < 2 || message.back() != 0xf7) return false;
        for (std::size_t i = 1; i + 1 < message.size(); ++i) if (message[i] >= 0x80) return false;
        return true;
    }
    std::size_t length = 0;
    if (status < 0xf0) length = ((status & 0xf0) == 0xc0 || (status & 0xf0) == 0xd0) ? 2 : 3;
    else if (status == 0xf1 || status == 0xf3) length = 2;
    else if (status == 0xf2) length = 3;
    else if (status == 0xf6 || status == 0xf8 || status == 0xfa || status == 0xfb || status == 0xfc || status == 0xfe || status == 0xff) length = 1;
    if (message.size() != length) return false;
    for (std::size_t i = 1; i < length; ++i) if (message[i] >= 0x80) return false;
    return true;
}
}
