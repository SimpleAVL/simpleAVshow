SimpleAVShow 1.2.0 adds a Windows installer, makes the portable ZIP easier to start, and tells you when a new version is out.

## Windows installer

- Run `SimpleAVShow-windows-x86_64-setup.exe` and follow the wizard. It adds a Start menu entry and, if you like, a desktop shortcut, and opens `.savshow` and `.savpack` files with a double-click. It needs no administrator rights.
- To update, run a newer setup over the installed version. Setup never closes a running show: it asks you to close SimpleAVShow first.
- Remove it under **Settings → Apps → Installed apps**. Your shows, settings, and autosaves stay.

## Portable ZIP

- The ZIP is still available, now named `SimpleAVShow-windows-x86_64-portable.zip`. After extracting it, run `SimpleAVShow.exe` right in the main folder instead of looking for the program in `bin`.

## Update notices

- When a new version is out, **Update to …** appears in the top bar on Windows, macOS, and Linux. Click it to read what changed, install, skip that version, or decide later.
- The installed Windows app can download the update, verify it, and restart into the new version. The portable ZIP, macOS, and Linux open the download page.
- SimpleAVShow neither checks nor shows the notice while a show is running or in **Show mode**. Turn it off with **Help → Check for updates automatically**.

**Coming from 1.1.0 or older?** Those versions cannot notify you, so install this one by hand. On Windows, run the setup, then delete the old extracted folder once you have moved any shows or media you saved inside it. Your settings carry over.

See [Getting started](https://github.com/SimpleAVL/simpleAVshow/blob/v1.2.0/docs/getting-started.md#updates) for details.

## Downloads and source

| Platform | Package | Launch |
| --- | --- | --- |
| Windows 11 x64 | `SimpleAVShow-windows-x86_64-setup.exe` | Run it and follow the wizard |
| Windows 11 x64, portable | `SimpleAVShow-windows-x86_64-portable.zip` | Extract the whole ZIP and run `SimpleAVShow.exe` |
| macOS 15+ Apple Silicon | `SimpleAVShow-macos-arm64.zip` | Extract and move `simpleavshow.app` to Applications |
| Linux x64 | `SimpleAVShow-linux-x86_64.AppImage` | `chmod +x`, then run on Ubuntu 24.04 / glibc 2.39 or newer |

Runtime dependencies and the [user manual](https://github.com/SimpleAVL/simpleAVshow/blob/v1.2.0/docs/README.md) are bundled. `SHA256SUMS.txt` contains package and source checksums. If FUSE is unavailable on Linux, set `APPIMAGE_EXTRACT_AND_RUN=1`.

SimpleAVShow is free software under the GNU GPL, version 3 or later. Every package includes `LICENSE`, third-party notices and an About dialog license notice. The release includes `SimpleAVShow-1.2.0-source.tar.gz`. Windows ASIO support uses Steinberg's ASIO SDK 2.3.4 under its GPLv3 option.

These builds are unsigned. macOS uses ad-hoc signing without notarization. Rehearse complete shows on the actual show hardware. See [hardware validation](https://github.com/SimpleAVL/simpleAVshow/blob/v1.2.0/docs/hardware-validation.md).
