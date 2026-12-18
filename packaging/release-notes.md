SimpleAVShow 0.8.0 adds ripple editing across all tracks. This is a development prerelease.

## Adjust the timing of a show

- Hold **Shift** and drag the right edge of a clip to trim or extend it and move everything that follows. Later media, automation, hold and MIDI cues, and the show end shift together.
- **Shift-drag the ruler** to move everything from that point onward, or right-click it for **Insert time**, **Remove time** and **Close gap**. The Edit menu offers the same commands at the playhead.
- Preview the timing changes before applying them. One Undo restores the whole edit.

See [Ripple editing across all tracks](https://github.com/SimpleAVL/simpleAVshow/blob/v0.8.0/docs/editing-a-show.md#ripple-editing-across-all-tracks) for a rehearsal example and guidance on loops and fades.

## Downloads and source

| Platform | Package | Launch |
| --- | --- | --- |
| Windows 11 x64 | `SimpleAVShow-windows-x86_64.zip` | Extract the whole ZIP and run `bin/simpleavshow.exe` |
| macOS 15+ Apple Silicon | `SimpleAVShow-macos-arm64.zip` | Extract and move `simpleavshow.app` to Applications |
| Linux x64 | `SimpleAVShow-linux-x86_64.AppImage` | `chmod +x`, then run on Ubuntu 24.04 / glibc 2.39 or newer |

Runtime dependencies and the [user manual](https://github.com/SimpleAVL/simpleAVshow/blob/v0.8.0/docs/README.md) are bundled. `SHA256SUMS.txt` contains package and source checksums. If FUSE is unavailable on Linux, set `APPIMAGE_EXTRACT_AND_RUN=1`.

SimpleAVShow is free software under the GNU GPL, version 3 or later. Every package includes `LICENSE`, third-party notices and an About dialog license notice. The release includes `SimpleAVShow-0.8.0-source.tar.gz`. Windows ASIO support uses Steinberg's ASIO SDK 2.3.4 under its GPLv3 option.

These builds are unsigned. macOS uses ad-hoc signing without notarization. Rehearse complete shows on the actual show hardware. See [hardware validation](https://github.com/SimpleAVL/simpleAVshow/blob/v0.8.0/docs/hardware-validation.md).
