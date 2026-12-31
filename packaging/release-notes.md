SimpleAVShow 1.7.0 adds OSC over UDP. One cue can now change a keyboard patch over MIDI, send an HTTP request and trigger a lighting cue on grandMA3.

## Jump to a grandMA3 cue

In the cue inspector, choose **OSC → grandMA3 · Goto cue**, then enter the cue and sequence numbers. For example, cue `4.5` in sequence `6` sends `Goto Cue 4.5 Sequence 6`.

Use **Console…** to set the IP address, UDP port and optional prefix once for all grandMA3 presets on this computer. On grandMA3, enable OSC input and set **Receive Command** to **Yes** on the matching UDP line.

## Send custom OSC messages

- Choose **Custom OSC** to enter a destination and OSC address. Send a trigger with no arguments, or add integers, floats, quoted strings and booleans.
- Choose **At this cue** or **After continuing the hold**. MIDI, HTTP and OSC share that timing and run independently.
- **Test OSC** sends the real message without moving the playhead or firing the other outputs. Check the result on the receiver because UDP does not confirm delivery.

Existing shows keep their settings. Review custom OSC destinations before playing a shared show. Use 1.7.0 or later to edit shows with OSC cues because earlier versions can drop those actions on save.

See [grandMA3 setup](https://github.com/SimpleAVL/simpleAVshow/blob/v1.7.0/docs/cues-and-midi.md#trigger-grandma3) and [custom OSC examples](https://github.com/SimpleAVL/simpleAVshow/blob/v1.7.0/docs/cues-and-midi.md#send-custom-osc) in the manual.

## Downloads and source

| Platform | Package | Launch |
| --- | --- | --- |
| Windows 11 x64 | `SimpleAVShow-windows-x86_64-setup.exe` | Run it and follow the wizard |
| Windows 11 x64, portable | `SimpleAVShow-windows-x86_64-portable.zip` | Extract the whole ZIP and run `SimpleAVShow.exe` |
| macOS 15+ Apple Silicon | `SimpleAVShow-macos-arm64.zip` | Extract and move `simpleavshow.app` to Applications |
| Linux x64 | `SimpleAVShow-linux-x86_64.AppImage` | `chmod +x`, then run on Ubuntu 24.04 / glibc 2.39 or newer |

Runtime dependencies and the [user manual](https://github.com/SimpleAVL/simpleAVshow/blob/v1.7.0/docs/README.md) are bundled. `SHA256SUMS.txt` contains package and source checksums. If FUSE is unavailable on Linux, set `APPIMAGE_EXTRACT_AND_RUN=1`.

SimpleAVShow is free software under the GNU GPL, version 3 or later. Every package includes `LICENSE`, third-party notices and an About dialog license notice. The release includes `SimpleAVShow-1.7.0-source.tar.gz`. Windows ASIO support uses Steinberg's ASIO SDK 2.3.4 under its GPLv3 option.

These builds are unsigned. macOS uses ad-hoc signing without notarization. Rehearse complete shows on the actual show hardware. See [hardware validation](https://github.com/SimpleAVL/simpleAVshow/blob/v1.7.0/docs/hardware-validation.md).
