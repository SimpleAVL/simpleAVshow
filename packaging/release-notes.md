SimpleAVShow 1.1.0 adds cue navigation and a Show mode toggle to the phone remote, and improves looping for linked video/audio clips and left-edge trims.

## Cue navigation and Show mode on the phone remote

- Jump to the **Previous**, **Next**, or any specific cue from a scrollable **Cues** list (or **Start of show** to rewind) while rehearsing outside Show mode. **Previous** and **Next** show the name of the cue they will jump to, and the progress bar marks every cue with a tick. On tablets and landscape phones, the cue list stays open beside the transport.
- Each jump sends the displayed cue's ID so a delayed or repeated tap cannot skip further. While the show is playing, holding, or running async tracks, jumps require a second tap within three seconds (enforced on the server too). In Show mode, the cue list still follows playback while jumping stays locked.
- Turn **Show mode** on or off from the phone without interrupting playback. Preflight warnings appear directly on the phone while keeping **Play / Pause / Continue** and **Stop All** reachable, and unlocking takes two taps within three seconds.
- The bottom line on the phone now confirms remote taps or explains why an action was refused, instead of mirroring the editor's status bar.

See [Phone remote](https://github.com/SimpleAVL/simpleAVshow/blob/v1.1.0/docs/remote-control.md) for the updated guide.

## Linked looping and left-edge loop extension

- Enabling or disabling **Loop source** on either clip in a linked video/audio pair now updates both clips together, both in the inspector and through agent edits, so linked sound no longer stops early while the video loops.
- Drag a looping clip's **left edge** out past its source length—it keeps its **Source in** and holds automation curves at their show time.
- Turning **Loop source** off, or typing new **Length** or **Source in** values on a non-looping linked pair, fits the pair to its shortest source.

See [Editing a show](https://github.com/SimpleAVL/simpleAVshow/blob/v1.1.0/docs/editing-a-show.md#move-trim-zoom-and-seek) for details on trimming and linked clips.

## Downloads and source

| Platform | Package | Launch |
| --- | --- | --- |
| Windows 11 x64 | `SimpleAVShow-windows-x86_64-setup.exe` | Run it and follow the wizard |
| Windows 11 x64, portable | `SimpleAVShow-windows-x86_64-portable.zip` | Extract the whole ZIP and run `SimpleAVShow.exe` |
| macOS 15+ Apple Silicon | `SimpleAVShow-macos-arm64.zip` | Extract and move `simpleavshow.app` to Applications |
| Linux x64 | `SimpleAVShow-linux-x86_64.AppImage` | `chmod +x`, then run on Ubuntu 24.04 / glibc 2.39 or newer |

Runtime dependencies and the [user manual](https://github.com/SimpleAVL/simpleAVshow/blob/v1.1.0/docs/README.md) are bundled. `SHA256SUMS.txt` contains package and source checksums. If FUSE is unavailable on Linux, set `APPIMAGE_EXTRACT_AND_RUN=1`.

SimpleAVShow is free software under the GNU GPL, version 3 or later. Every package includes `LICENSE`, third-party notices and an About dialog license notice. The release includes `SimpleAVShow-1.1.0-source.tar.gz`. Windows ASIO support uses Steinberg's ASIO SDK 2.3.4 under its GPLv3 option.

These builds are unsigned. macOS uses ad-hoc signing without notarization. Rehearse complete shows on the actual show hardware. See [hardware validation](https://github.com/SimpleAVL/simpleAVshow/blob/v1.1.0/docs/hardware-validation.md).
