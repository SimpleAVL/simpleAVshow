With SimpleAVShow 1.3.0, one press of **Continue** can switch a keyboard patch over MIDI and set the vocal tuning key in SimpleAUHost. You can also send JSON requests to lighting software or another controller.

## MIDI and HTTP on one cue

- Choose **At this cue** to send on arrival or **After continuing the hold** to send when you press **Continue**.
- Under **HTTP**, choose **Custom JSON** to send a POST, PUT or PATCH request. Add steps to run them in order. A failed request stops the sequence while MIDI and playback continue.
- The phone remote now shows MIDI and HTTP badges for each cue without sharing the request URLs or bodies.
- **Test HTTP** sends the real requests. **Test MIDI** sends just the MIDI message. Review destinations before playing a shared show. Custom URLs and JSON bodies travel with the show. Keep credentials out of them.

Existing MIDI cues keep their settings. Use 1.3.0 or later when editing shows with HTTP cues. Earlier versions can drop the HTTP requests when saving.

## SimpleAUHost Tune presets

Choose **SimpleAUHost** in the cue inspector to change key, bypass or enable tuning, use Chromatic mode or step through the setlist. **Set key now** stages the key and applies it only after staging succeeds.

On the same Mac, the default address works without a token. For a second computer, enable network access in SimpleAUHost 1.7 or later under **Setup → Companion**. In SimpleAVShow, click **Host…** on a SimpleAUHost cue, enter the selected IP address and access token, then click **Test connection** and **Apply connection**. Use a trusted show network because HTTP sends the token in clear text.

The connection applies to all presets on this computer. The token stays out of project files and packages. You can keep it for the session or remember it in the system credential store where available.

See [Cues, MIDI and HTTP](https://github.com/SimpleAVL/simpleAVshow/blob/v1.3.0/docs/cues-and-midi.md) for a combined cue example and [LAN setup](https://github.com/SimpleAVL/simpleAVshow/blob/v1.3.0/docs/cues-and-midi.md#connect-over-a-lan) for the network settings.

## Downloads and source

| Platform | Package | Launch |
| --- | --- | --- |
| Windows 11 x64 | `SimpleAVShow-windows-x86_64-setup.exe` | Run it and follow the wizard |
| Windows 11 x64, portable | `SimpleAVShow-windows-x86_64-portable.zip` | Extract the whole ZIP and run `SimpleAVShow.exe` |
| macOS 15+ Apple Silicon | `SimpleAVShow-macos-arm64.zip` | Extract and move `simpleavshow.app` to Applications |
| Linux x64 | `SimpleAVShow-linux-x86_64.AppImage` | `chmod +x`, then run on Ubuntu 24.04 / glibc 2.39 or newer |

Runtime dependencies and the [user manual](https://github.com/SimpleAVL/simpleAVshow/blob/v1.3.0/docs/README.md) are bundled. `SHA256SUMS.txt` contains package and source checksums. If FUSE is unavailable on Linux, set `APPIMAGE_EXTRACT_AND_RUN=1`.

SimpleAVShow is free software under the GNU GPL, version 3 or later. Every package includes `LICENSE`, third-party notices and an About dialog license notice. The release includes `SimpleAVShow-1.3.0-source.tar.gz`. Windows ASIO support uses Steinberg's ASIO SDK 2.3.4 under its GPLv3 option.

These builds are unsigned. macOS uses ad-hoc signing without notarization. Rehearse complete shows on the actual show hardware. See [hardware validation](https://github.com/SimpleAVL/simpleAVshow/blob/v1.3.0/docs/hardware-validation.md).
