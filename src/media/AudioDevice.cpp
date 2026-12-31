#include "media/AudioDevice.h"

namespace sav {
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
    auto describe = [](RtAudio& audio) {
        std::vector<DeviceDescription> result;
        for (unsigned id : audio.getDeviceIds()) {
            const auto info = audio.getDeviceInfo(id);
            if (info.outputChannels) result.push_back({id, QString::fromStdString(info.name), info.outputChannels, info.isDefaultOutput});
        }
        return result;
    };
#ifdef Q_OS_WIN
    // RtAudio's ASIO backend refuses to probe a second instance while any ASIO
    // stream is open. The stream owner already has a cached device inventory,
    // including while paused; use it so Outputs does not report a missing device.
    if (audio_ && audio_->getCurrentApi() == RtAudio::WINDOWS_ASIO && audio_->isStreamOpen() &&
        (api == RtAudio::WINDOWS_ASIO || api == RtAudio::UNSPECIFIED)) return describe(*audio_);
#endif
    RtAudio probe(api); return describe(probe);
}
bool AudioDevice::open(RtAudio::Api api, unsigned device, unsigned channels, unsigned buffer, QString& error) {
    close();
    try {
        failed_.store(false); { std::lock_guard lock(errorMutex_); error_.clear(); }
        // Called from driver threads; warnings are informational, errors mean the stream is unusable.
        audio_ = std::make_unique<RtAudio>(api, [this](RtAudioErrorType type, const std::string& text) {
            if (type == RTAUDIO_NO_ERROR || type == RTAUDIO_WARNING) return;
            { std::lock_guard lock(errorMutex_); error_ = QString::fromStdString(text); }
            failed_.store(true);
        });
        RtAudio::StreamParameters output; output.deviceId = device; output.nChannels = channels; output.firstChannel = 0;
        RtAudio::StreamOptions options; options.streamName = "SimpleAVShow"; options.flags = RTAUDIO_SCHEDULE_REALTIME;
        channels_ = channels; buffer_ = buffer; underruns_.store(0);
        if (audio_->openStream(&output, nullptr, RTAUDIO_FLOAT32, sampleRate, &buffer_, callback, this, &options) != RTAUDIO_NO_ERROR)
            throw std::runtime_error(audio_->getErrorText());
        if (audio_->startStream() != RTAUDIO_NO_ERROR) throw std::runtime_error(audio_->getErrorText());
        return true;
    } catch (const std::exception& e) { error = QString::fromUtf8(e.what()); close(); return false; }
}
bool AudioDevice::openByName(RtAudio::Api api, const QString& wantedName, const QString& fallbackRemembered,
                             unsigned channels, unsigned buffer, QString& resolvedName, QString& error,
                             unsigned* resolvedId) {
    close();
    try {
        failed_.store(false); { std::lock_guard lock(errorMutex_); error_.clear(); }
        audio_ = std::make_unique<RtAudio>(api, [this](RtAudioErrorType type, const std::string& text) {
            if (type == RTAUDIO_NO_ERROR || type == RTAUDIO_WARNING) return;
            { std::lock_guard lock(errorMutex_); error_ = QString::fromStdString(text); }
            failed_.store(true);
        });
        std::vector<DeviceDescription> list;
        for (unsigned id : audio_->getDeviceIds()) {
            const auto info = audio_->getDeviceInfo(id);
            if (info.outputChannels) list.push_back({id, QString::fromStdString(info.name), info.outputChannels, info.isDefaultOutput});
        }
        std::optional<DeviceDescription> chosen;
        const QString lookupName = wantedName.isEmpty() ? fallbackRemembered : wantedName;
        if (lookupName.isEmpty()) {
            chosen = playbackDevice(list, {});
        } else {
            // RtAudio assigns device IDs per-instance, so duplicate display names cannot be distinguished
            // reliably across probe/open cycles. Refuse ambiguous names instead of guessing the wrong output.
            std::vector<DeviceDescription> exactMatches, ciMatches;
            for (const auto& d : list) {
                if (d.name == lookupName) exactMatches.push_back(d);
                else if (d.name.compare(lookupName, Qt::CaseInsensitive) == 0) ciMatches.push_back(d);
            }
            const auto& matches = !exactMatches.empty() ? exactMatches : ciMatches;
            if (matches.size() > 1)
                throw std::runtime_error(QString("Multiple audio devices share the name “%1”; choose the interface manually in Outputs").arg(lookupName).toStdString());
            if (matches.size() == 1) chosen = matches.front();
            else if (!wantedName.isEmpty()) throw std::runtime_error(("Audio device not found: " + wantedName).toStdString());
        }
        if (!chosen) throw std::runtime_error("No available audio output device found");
        if (channels < 1 || channels > chosen->channels)
            throw std::runtime_error(QString("Requested %1 channels, but %2 provides %3 outputs").arg(channels).arg(chosen->name).arg(chosen->channels).toStdString());
        RtAudio::StreamParameters output; output.deviceId = chosen->id; output.nChannels = channels; output.firstChannel = 0;
        RtAudio::StreamOptions options; options.streamName = "SimpleAVShow"; options.flags = RTAUDIO_SCHEDULE_REALTIME;
        channels_ = channels; buffer_ = buffer; underruns_.store(0);
        if (audio_->openStream(&output, nullptr, RTAUDIO_FLOAT32, sampleRate, &buffer_, callback, this, &options) != RTAUDIO_NO_ERROR)
            throw std::runtime_error(audio_->getErrorText());
        if (audio_->startStream() != RTAUDIO_NO_ERROR) throw std::runtime_error(audio_->getErrorText());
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
