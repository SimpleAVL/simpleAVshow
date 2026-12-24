SimpleAVShow 1.0.0 is the first stable release. It brings a redesigned editor, simpler output and cue handling, and a searchable media library. The release candidate has run a complete live show without issues.

## A calmer, more compact editor

- One flat dark canvas divided by hairlines replaces the nested boxes, so the program preview, inspector and timeline get more room.
- Controls show their state instead of describing it. **Outputs**, **Remote** and **Agent** carry a colored dot (green when connected or editing, amber when something needs attention), **Show mode** turns amber with a lock, and the transport shows **PLAYING / PAUSED / HOLDING** with a matching dot.
- The inspector header names what is selected in its track color. Guidance that used to sit in paragraphs is in tooltips, and the banner under the program preview only appears for holds, problems, an empty show and Show mode.

## Fewer buttons to remember

- **Open show output** above the preview puts the program fullscreen on the audience display in one click; the **▾** beside it picks another display or opens the output settings.
- Track, clip and cue settings save as you edit them; **Apply track**, **Apply clip** and **Apply cue** are gone. Multiline text applies when you click the timeline or the program preview, and Play, Save, Export, Show mode and closing the window store anything still being typed. **Apply curve** stays for the automation table.

## Find media faster

- The **Media** tab has a text filter, type and status filters (**Audio**, **Video**, **Image**, **Used**, **Unused**, **Offline**), and sorting by name, type, duration, timeline order or usage. The sort order is remembered.
- Each media item shows how many clips use it.

See [Getting started](https://github.com/SimpleAVL/simpleAVshow/blob/v1.0.0/docs/getting-started.md) for the updated tour of the editor.

## Downloads and source

| Platform | Package | Launch |
| --- | --- | --- |
| Windows 11 x64 | `SimpleAVShow-windows-x86_64.zip` | Extract the whole ZIP and run `bin/simpleavshow.exe` |
| macOS 15+ Apple Silicon | `SimpleAVShow-macos-arm64.zip` | Extract and move `simpleavshow.app` to Applications |
| Linux x64 | `SimpleAVShow-linux-x86_64.AppImage` | `chmod +x`, then run on Ubuntu 24.04 / glibc 2.39 or newer |

Runtime dependencies and the [user manual](https://github.com/SimpleAVL/simpleAVshow/blob/v1.0.0/docs/README.md) are bundled. `SHA256SUMS.txt` contains package and source checksums. If FUSE is unavailable on Linux, set `APPIMAGE_EXTRACT_AND_RUN=1`.

SimpleAVShow is free software under the GNU GPL, version 3 or later. Every package includes `LICENSE`, third-party notices and an About dialog license notice. The release includes `SimpleAVShow-1.0.0-source.tar.gz`. Windows ASIO support uses Steinberg's ASIO SDK 2.3.4 under its GPLv3 option.

These builds are unsigned. macOS uses ad-hoc signing without notarization. Rehearse complete shows on the actual show hardware. See [hardware validation](https://github.com/SimpleAVL/simpleAVshow/blob/v1.0.0/docs/hardware-validation.md).
