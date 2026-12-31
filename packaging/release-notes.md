SimpleAVShow 1.5.0 adds splitting all crossing clips at the selected cue, fixes the live start-trim preview on the timeline, and updates the show title when saving under a new filename.

## Split all clips at the selected cue

- Choose **Edit → Split clips at selected cue** (**Ctrl+Shift+B** / **Command+Shift+B** on macOS), or right-click a cue flag on the ruler and choose **Split clips at this cue**, to cut every non-looping clip crossing that cue across all tracks—including muted and hidden tracks—in one **Undo** step.
- Looping clips and their linked partners stay whole. The status bar summarizes how many clips were split and flags any skipped loops or curved fades whose shape changed at the cut.
- Clicking between closely spaced cue flags on the ruler now picks the nearest flag.

## Accurate start-trim preview

- Dragging a clip's left edge now keeps its waveform and automation curves anchored to the clip content while dragging (including linked partners), matching the committed edit on release instead of sliding until mouse-up.

## Show title follows Save as…

- Saving a show under a new filename with **File → Save as…** (or the MCP `project_action` `save_as` command) updates the show title to match the new filename and keeps it consistent across **Undo / Redo** history.
- On a first save, an untouched **Untitled show** takes the chosen filename as its title, while any custom title set beforehand in **Project settings…** is preserved.

Existing shows open and play unchanged.

See [Copy, duplicate, split, and delete](https://github.com/SimpleAVL/simpleAVshow/blob/v1.5.0/docs/editing-a-show.md#copy-duplicate-split-and-delete), [Navigating and managing cues](https://github.com/SimpleAVL/simpleAVshow/blob/v1.5.0/docs/cues-and-midi.md#navigating-and-managing-cues), and [Save a working project](https://github.com/SimpleAVL/simpleAVshow/blob/v1.5.0/docs/saving-and-recovery.md#save-a-working-project-savshow) in the manual.

## Downloads and source

| Platform | Package | Launch |
| --- | --- | --- |
| Windows 11 x64 | `SimpleAVShow-windows-x86_64-setup.exe` | Run it and follow the wizard |
| Windows 11 x64, portable | `SimpleAVShow-windows-x86_64-portable.zip` | Extract the whole ZIP and run `SimpleAVShow.exe` |
| macOS 15+ Apple Silicon | `SimpleAVShow-macos-arm64.zip` | Extract and move `simpleavshow.app` to Applications |
| Linux x64 | `SimpleAVShow-linux-x86_64.AppImage` | `chmod +x`, then run on Ubuntu 24.04 / glibc 2.39 or newer |

Runtime dependencies and the [user manual](https://github.com/SimpleAVL/simpleAVshow/blob/v1.5.0/docs/README.md) are bundled. `SHA256SUMS.txt` contains package and source checksums. If FUSE is unavailable on Linux, set `APPIMAGE_EXTRACT_AND_RUN=1`.

SimpleAVShow is free software under the GNU GPL, version 3 or later. Every package includes `LICENSE`, third-party notices and an About dialog license notice. The release includes `SimpleAVShow-1.5.0-source.tar.gz`. Windows ASIO support uses Steinberg's ASIO SDK 2.3.4 under its GPLv3 option.

These builds are unsigned. macOS uses ad-hoc signing without notarization. Rehearse complete shows on the actual show hardware. See [hardware validation](https://github.com/SimpleAVL/simpleAVshow/blob/v1.5.0/docs/hardware-validation.md).
