SimpleAVShow 1.6.0 names every show after its file and removes the separate title.

## The filename is the show name

- The window title, top bar, phone remote and agent tools now show the filename without `.savshow`. It can no longer drift from a separate title when you use **Save as…** or rename the file outside the app.
- **Project settings…** no longer has a **Title** field. An opened `.savpack` goes by its own filename, and a new show is called **Untitled show**, until you save it.
- Agents still read the name from `get_show` and `get_preflight`, but can no longer set a title with `apply_edits`. Use `project_action` `save_as` to rename a show.

Existing shows open and play unchanged. If you gave a show a title that differs from its filename, you now see the filename; rename the file to change it. Shows saved in this version still open in older ones.

See [Save a working project](https://github.com/SimpleAVL/simpleAVshow/blob/v1.6.0/docs/saving-and-recovery.md#save-a-working-project-savshow) in the manual.

## Downloads and source

| Platform | Package | Launch |
| --- | --- | --- |
| Windows 11 x64 | `SimpleAVShow-windows-x86_64-setup.exe` | Run it and follow the wizard |
| Windows 11 x64, portable | `SimpleAVShow-windows-x86_64-portable.zip` | Extract the whole ZIP and run `SimpleAVShow.exe` |
| macOS 15+ Apple Silicon | `SimpleAVShow-macos-arm64.zip` | Extract and move `simpleavshow.app` to Applications |
| Linux x64 | `SimpleAVShow-linux-x86_64.AppImage` | `chmod +x`, then run on Ubuntu 24.04 / glibc 2.39 or newer |

Runtime dependencies and the [user manual](https://github.com/SimpleAVL/simpleAVshow/blob/v1.6.0/docs/README.md) are bundled. `SHA256SUMS.txt` contains package and source checksums. If FUSE is unavailable on Linux, set `APPIMAGE_EXTRACT_AND_RUN=1`.

SimpleAVShow is free software under the GNU GPL, version 3 or later. Every package includes `LICENSE`, third-party notices and an About dialog license notice. The release includes `SimpleAVShow-1.6.0-source.tar.gz`. Windows ASIO support uses Steinberg's ASIO SDK 2.3.4 under its GPLv3 option.

These builds are unsigned. macOS uses ad-hoc signing without notarization. Rehearse complete shows on the actual show hardware. See [hardware validation](https://github.com/SimpleAVL/simpleAVshow/blob/v1.6.0/docs/hardware-validation.md).
