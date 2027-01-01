SimpleAVShow 1.8.0 brings an interactive timeline to the tablet phone remote, clearer cue symbols across the app and remote, faster grandMA3 cue entry, and smoother clip splitting.

## Follow and scrub the timeline on a tablet

On tablet-sized screens (700 × 600 pixels and larger), the phone remote now shows every track, clip, waveform, cue flag, and live playhead alongside the cue list and transport controls.

- Drag or tap the timeline to scrub while stopped or paused, snapping cleanly to project frames and nearby cues.
- While playing, holding, or running async tracks, dragging picks a jump target that requires a second tap within three seconds to confirm.
- Pinch to zoom or use the **−**, **Fit**, and **+** buttons. In **Show mode**, the timeline still follows playback while scrubbing stays locked.

## Clearer cue symbols everywhere

The timeline, **Cues** tab, **Next** readout, and phone remote now share the same symbols:

- **Amber pause** marks a hold; **blue play** marks a timed cue that continues without stopping.
- **Solid** flags send MIDI, HTTP, or OSC; **outlined** flags send nothing.
- Point at any timeline flag for a summary of what it does (including stacked cues at the same time), with matching screen-reader announcements.

## Faster lighting cues and cleaner audio splits

- **Auto-incrementing grandMA3 cues:** Choosing **OSC → grandMA3 · Goto cue** on a new cue keeps the previous grandMA3 cue's sequence and adds one to its cue number (for example, `4.5` in sequence `6` suggests `5.5` in sequence `6`).
- **Right-click to split:** Right-click any clip on the timeline to choose **Split at playhead**, and pressing **Ctrl+B** / **Command+B** with no clip selected now explains what to do in the status bar.
- **Seamless split audio:** Playing straight across an unedited audio split no longer doubles the level at the cut; abutting halves now hand off seamlessly, or crossfade if you edit one half.

Existing shows open and play unchanged. See [tablet remote timeline](https://github.com/SimpleAVL/simpleAVshow/blob/v1.8.0/docs/remote-control.md#follow-and-scrub-the-timeline-on-a-tablet), [cue symbols](https://github.com/SimpleAVL/simpleAVshow/blob/v1.8.0/docs/cues-and-midi.md#cue-symbols), and [grandMA3 setup](https://github.com/SimpleAVL/simpleAVshow/blob/v1.8.0/docs/cues-and-midi.md#trigger-grandma3) in the manual.

## Downloads and source

| Platform | Package | Launch |
| --- | --- | --- |
| Windows 11 x64 | `SimpleAVShow-windows-x86_64-setup.exe` | Run it and follow the wizard |
| Windows 11 x64, portable | `SimpleAVShow-windows-x86_64-portable.zip` | Extract the whole ZIP and run `SimpleAVShow.exe` |
| macOS 15+ Apple Silicon | `SimpleAVShow-macos-arm64.zip` | Extract and move `simpleavshow.app` to Applications |
| Linux x64 | `SimpleAVShow-linux-x86_64.AppImage` | `chmod +x`, then run on Ubuntu 24.04 / glibc 2.39 or newer |

Runtime dependencies and the [user manual](https://github.com/SimpleAVL/simpleAVshow/blob/v1.8.0/docs/README.md) are bundled. `SHA256SUMS.txt` contains package and source checksums. If FUSE is unavailable on Linux, set `APPIMAGE_EXTRACT_AND_RUN=1`.

SimpleAVShow is free software under the GNU GPL, version 3 or later. Every package includes `LICENSE`, third-party notices and an About dialog license notice. The release includes `SimpleAVShow-1.8.0-source.tar.gz`. Windows ASIO support uses Steinberg's ASIO SDK 2.3.4 under its GPLv3 option.

These builds are unsigned. macOS uses ad-hoc signing without notarization. Rehearse complete shows on the actual show hardware. See [hardware validation](https://github.com/SimpleAVL/simpleAVshow/blob/v1.8.0/docs/hardware-validation.md).
