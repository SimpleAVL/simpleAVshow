#include "media/AudioDevice.h"

namespace sav {
namespace {
std::vector<DeviceDescription> outputDevices(RtAudio& audio) {
    std::vector<DeviceDescription> result;
    for (unsigned id : audio.getDeviceIds()) {
        const auto info = audio.getDeviceInfo(id);
        if (info.outputChannels) result.push_back({id, QString::fromStdString(info.name), info.outputChannels, info.isDefaultOutput});
    }
    return result;
}
}
std::optional<DeviceDescription> deviceNamed(const std::vector<DeviceDescription>& devices, const QString& name) {
    std::vector<DeviceDescription> exact, otherCase;
    for (const auto& device : devices) {
        if (device.name == name) exact.push_back(device);
        else if (device.name.compare(name, Qt::CaseInsensitive) == 0) otherCase.push_back(device);
    }
    const auto& matches = !exact.empty() ? exact : otherCase;
    if (matches.size() > 1)
        throw std::runtime_error(QString("Multiple audio devices share the name “%1”; choose the interface manually in Outputs").arg(name).toStdString());
    return matches.empty() ? std::nullopt : std::optional<DeviceDescription>(matches.front());
}
std::optional<DeviceDescription> playbackDevice(const std::vector<DeviceDescription>& devices, const QString& rememberedName) {
    if (!rememberedName.isEmpty()) {
        for (const auto& device : devices) if (device.name == rememberedName) return device;
        return std::nullopt;
    }
    for (const auto& device : devices) if (device.isDefault) return device;
    return devices.empty() ? std::nullopt : std::optional<DeviceDescription>(devices.front());
}
std::vector<std::pair<RtAudio::Api, QString>> AudioDevice::apis() const {
    std::vector<RtAudio::Api> compiled; RtAudio::getCompiledApi(compiled);
    std::vector<std::pair<RtAudio::Api, QString>> result;
    for (auto api : compiled) result.emplace_back(api, QString::fromStdString(RtAudio::getApiDisplayName(api)));
    return result;
}
std::vector<DeviceDescription> AudioDevice::devices(RtAudio::Api api) {
#ifdef Q_OS_WIN
    // RtAudio's ASIO backend refuses to probe a second instance while any ASIO
    // stream is open. The stream owner already has a cached device inventory,
    // including while paused; use it so Outputs does not report a missing device.
    if (audio_ && audio_->getCurrentApi() == RtAudio::WINDOWS_ASIO && audio_->isStreamOpen() &&
        (api == RtAudio::WINDOWS_ASIO || api == RtAudio::UNSPECIFIED)) return outputDevices(*audio_);
#endif
    RtAudio probe(api); return outputDevices(probe);
}
void AudioDevice::create(RtAudio::Api api) {
    failed_.store(false); { std::lock_guard lock(errorMutex_); error_.clear(); }
    // Called from driver threads; warnings are informational, errors mean the stream is unusable.
    audio_ = std::make_unique<RtAudio>(api, [this](RtAudioErrorType type, const std::string& text) {
        if (type == RTAUDIO_NO_ERROR || type == RTAUDIO_WARNING) return;
        { std::lock_guard lock(errorMutex_); error_ = QString::fromStdString(text); }
        failed_.store(true);
    });
}
void AudioDevice::start(unsigned device, unsigned channels, unsigned buffer) {
    RtAudio::StreamParameters output; output.deviceId = device; output.nChannels = channels; output.firstChannel = 0;
    RtAudio::StreamOptions options; options.streamName = "SimpleAVShow"; options.flags = RTAUDIO_SCHEDULE_REALTIME;
    channels_ = channels; buffer_ = buffer; underruns_.store(0);
    if (audio_->openStream(&output, nullptr, RTAUDIO_FLOAT32, sampleRate, &buffer_, callback, this, &options) != RTAUDIO_NO_ERROR)
        throw std::runtime_error(audio_->getErrorText());
    if (audio_->startStream() != RTAUDIO_NO_ERROR) throw std::runtime_error(audio_->getErrorText());
}
bool AudioDevice::open(RtAudio::Api api, unsigned device, unsigned channels, unsigned buffer, QString& error) {
    close();
    try { create(api); start(device, channels, buffer); return true; }
    catch (const std::exception& e) { error = QString::fromUtf8(e.what()); close(); return false; }
}
bool AudioDevice::openByName(RtAudio::Api api, const QString& wantedName, const QString& fallbackRemembered,
                             unsigned channels, unsigned buffer, QString& resolvedName, QString& error,
                             unsigned* resolvedId) {
    close();
    try {
        create(api);
        const auto list = outputDevices(*audio_);
        const QString lookupName = wantedName.isEmpty() ? fallbackRemembered : wantedName;
        const auto chosen = lookupName.isEmpty() ? playbackDevice(list, {}) : deviceNamed(list, lookupName);
        if (!chosen && !wantedName.isEmpty()) throw std::runtime_error(("Audio device not found: " + wantedName).toStdString());
        if (!chosen) throw std::runtime_error("No available audio output device found");
        if (channels < 1 || channels > chosen->channels)
            throw std::runtime_error(QString("Requested %1 channels, but %2 provides %3 outputs").arg(channels).arg(chosen->name).arg(chosen->channels).toStdString());
        start(chosen->id, channels, buffer);
        resolvedName = chosen->name;
        if (resolvedId) *resolvedId = chosen->id;
        return true;
    } catch (const std::exception& e) { error = QString::fromUtf8(e.what()); close(); return false; }
}
void AudioDevice::close() {
    preview.set({});
    if (audio_) {
        if (audio_->isStreamRunning()) audio_->stopStream();
        if (audio_->isStreamOpen()) audio_->closeStream();
        audio_.reset();
    }
    channels_ = 0;
    preview.collect();
}
int AudioDevice::callback(void* output, void*, unsigned frames, double, RtAudioStreamStatus status, void* context) {
    auto& device = *static_cast<AudioDevice*>(context);
    device.callbacks_.fetch_add(1, std::memory_order_relaxed);
    if (status) device.underruns_.fetch_add(1, std::memory_order_relaxed);
    device.transport_.render(static_cast<float*>(output), frames, device.channels_);
    device.preview.render(device.transport_, static_cast<float*>(output), frames, device.channels_);
    return 0;
}
}
