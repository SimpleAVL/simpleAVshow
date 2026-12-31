SimpleAVShow 1.4.0 adds media thumbnails, nested bins and an independent **Source** monitor, configurable loop crossfades for audio and video clips, and simpler track management in the timeline.

## Media bins, thumbnails and Source monitor

- Media items now show image/video thumbnails and audio waveforms in the **Media** library.
- Group show files into nested **bins** inside the project using **New bin…**, drag-and-drop, right-click or the **•••** menu. Switch between a bin and **All media**, and search or filter across sub-bins. Bins travel in `.savshow` and `.savpack` files and support Undo.
- Click a single item in **Media** to preview the original file in the **Source** monitor—with its own Play/Pause (**Enter** in Media), Stop, seek bar and waveform scrubbing—without moving the show playhead, triggering cues or changing the fullscreen **Program** output. **Space** always controls the show.
- Check the **Source** output selector before auditioning private guide or click feeds (it defaults to **Out 1 + 2** on stereo devices and can be routed to another pair or **Muted**).

## Configurable loop crossfades

- Enable **Crossfade** on looping audio or video clips to blend the end of each pass with the start of the next pass from **Source in**. Set the overlap in seconds (default `0.5 s`, up to half the remaining material after **Source in**).
- Linked picture and sound share loop and crossfade settings to stay aligned. Disk-backed audio blends prepare off the real-time audio callback, and trimmed long-GOP video loops preroll upcoming passes for smooth dissolves.
- Loop crossfades are also exposed over MCP (`crossfade` and `crossfadeLength`).

## Simpler track management

- Click **+ Track** above the timeline to add a picture or audio track (replacing the four-way Project submenu). Async playback remains the **Keep playing through pauses / holds** checkbox in the track inspector.
- Drag any track header, press **Alt+Up / Alt+Down** (**Option+Up / Option+Down** on macOS) or use the header context menu or **Project** menu to reorder tracks in one Undo step.
- Delete a track directly from the track inspector (**Delete track**) or its header context menu. Pending inspector edits commit before track positions change.

Existing shows open and play unchanged. Use 1.4.0 or later when editing shows with media bins or loop crossfades, because earlier versions can drop those settings when saving.

See [Organize media in bins](https://github.com/SimpleAVL/simpleAVshow/blob/v1.4.0/docs/editing-a-show.md#organize-media-in-bins), [Crossfade a loop](https://github.com/SimpleAVL/simpleAVshow/blob/v1.4.0/docs/editing-a-show.md#crossfade-a-loop) and [Work with tracks](https://github.com/SimpleAVL/simpleAVshow/blob/v1.4.0/docs/editing-a-show.md#work-with-tracks) in the manual.

## Downloads and source

| Platform | Package | Launch |
| --- | --- | --- |
| Windows 11 x64 | `SimpleAVShow-windows-x86_64-setup.exe` | Run it and follow the wizard |
| Windows 11 x64, portable | `SimpleAVShow-windows-x86_64-portable.zip` | Extract the whole ZIP and run `SimpleAVShow.exe` |
| macOS 15+ Apple Silicon | `SimpleAVShow-macos-arm64.zip` | Extract and move `simpleavshow.app` to Applications |
| Linux x64 | `SimpleAVShow-linux-x86_64.AppImage` | `chmod +x`, then run on Ubuntu 24.04 / glibc 2.39 or newer |

Runtime dependencies and the [user manual](https://github.com/SimpleAVL/simpleAVshow/blob/v1.4.0/docs/README.md) are bundled. `SHA256SUMS.txt` contains package and source checksums. If FUSE is unavailable on Linux, set `APPIMAGE_EXTRACT_AND_RUN=1`.

SimpleAVShow is free software under the GNU GPL, version 3 or later. Every package includes `LICENSE`, third-party notices and an About dialog license notice. The release includes `SimpleAVShow-1.4.0-source.tar.gz`. Windows ASIO support uses Steinberg's ASIO SDK 2.3.4 under its GPLv3 option.

These builds are unsigned. macOS uses ad-hoc signing without notarization. Rehearse complete shows on the actual show hardware. See [hardware validation](https://github.com/SimpleAVL/simpleAVshow/blob/v1.4.0/docs/hardware-validation.md).
