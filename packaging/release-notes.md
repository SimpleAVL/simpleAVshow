SimpleAVShow 0.7.1 is a bug-fix release that also adds an app icon. This is a development prerelease.

## Fixes

- **Audio**: one-shot audio files no longer click when they reach their end; playback ramps to silence over the usual short release tail instead of stopping dead.
- **Saving packages**: opening a `.savpack` and saving it as a `.savshow` no longer breaks playback of streamed audio (compressed files, video soundtracks, non-48 kHz WAV) until the show is reopened.
- **Agent chat**: long agent replies and thinking text are no longer cut off with `… [truncated]`, and long chats no longer slow down the editor.

## App icon

SimpleAVShow now has its own icon on Windows, macOS, Linux and in the app window.

## Downloads and source

| Platform | Package | Launch |
| --- | --- | --- |
| Windows 11 x64 | `SimpleAVShow-windows-x86_64.zip` | Extract the whole ZIP; run `bin/simpleavshow.exe` |
| macOS 15+ Apple Silicon | `SimpleAVShow-macos-arm64.zip` | Extract; move `simpleavshow.app` to Applications |
| Linux x64 | `SimpleAVShow-linux-x86_64.AppImage` | `chmod +x`, then run; Ubuntu 24.04 / glibc 2.39 or newer |

Runtime dependencies and the [user manual](https://github.com/SimpleAVL/simpleAVshow/blob/v0.7.1/docs/README.md) are bundled. `SHA256SUMS.txt` contains package and source checksums. If FUSE is unavailable on Linux, set `APPIMAGE_EXTRACT_AND_RUN=1`.

SimpleAVShow is free software under the GNU GPL, version 3 or later. Every package includes `LICENSE`, third-party notices and an About dialog license notice. The release includes `SimpleAVShow-0.7.1-source.tar.gz`. Windows ASIO support uses Steinberg's ASIO SDK 2.3.4 under its GPLv3 option.

These builds are unsigned; macOS uses ad-hoc signing without notarization. Rehearse complete shows on the actual show hardware. See [hardware validation](https://github.com/SimpleAVL/simpleAVshow/blob/v0.7.1/docs/hardware-validation.md).
