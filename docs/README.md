# SimpleAVShow User Manual

SimpleAVShow lets you build a stage show on a timeline—combining sound, video, still images, text, holds, MIDI, HTTP and OSC cues—and run it reliably in front of a live audience. This manual walks you through setting up, editing, rehearsing, operating, and moving shows between computers.

*This manual follows the current source tree. For a released build, use the manual bundled with that version. Screenshots show the native macOS editor. Windows and Linux share the same layout and controls, though device names, fonts, decimal separators, and platform shortcuts can differ.*

![SimpleAVShow editor with the demonstration show at six seconds](screenshots/01-editor-overview.png)

> **Before a show:** Always complete a full rehearsal on your actual show machine before going live—see the [Show-machine validation checklist](hardware-validation.md).

## Where to start

- **New to SimpleAVShow?** Start with [Chapter 1: Getting started](getting-started.md) and run the built-in demonstration.
- **Preparing for a performance?** Review the checklist in [Chapter 5: Running a show](running-a-show.md) and [Show-machine validation](hardware-validation.md).
- **Stuck on a problem right now?** Jump straight to [Chapter 9: Reference and troubleshooting](reference-and-troubleshooting.md).

## Contents

| Chapter | What you will learn |
| --- | --- |
| [1. Getting started](getting-started.md) | Install the app, tour the interface, run the demo show, and build your first scene. |
| [2. Editing a show](editing-a-show.md) | Import media, [organize bins and preview sources](editing-a-show.md#import-and-place-media), arrange and reorder tracks, trim, split, link, and [crossfade loops](editing-a-show.md#crossfade-a-loop), [shift the rest of the show](editing-a-show.md#ripple-editing-across-all-tracks), add text, and shape automation curves. |
| [3. Audio and outputs](audio-and-outputs.md) | Connect audio interfaces, route audience/guide/click channels, use async playback, and open the audience display. |
| [4. Cues, MIDI, HTTP and OSC](cues-and-midi.md) | Combine holds, MIDI, JSON and OSC messages. Set up SimpleAUHost and grandMA3 presets. |
| [5. Running a show](running-a-show.md) | Rehearse, pass the Show mode preflight, run holds and pauses, and handle faults calmly. |
| [6. Phone remote](remote-control.md) | Control playback, jump between cues, and toggle Show mode from a phone or tablet browser on the same network. |
| [7. Saving and recovery](saving-and-recovery.md) | Understand `.savshow` vs. `.savpack`, transfer shows, recover autosaves, and relink missing media. |
| [8. Agent collaboration](agent-collaboration.md) | Use the built-in Agent chat (ACP) or connect a local MCP agent to co-edit the live show alongside you. |
| [9. Reference and troubleshooting](reference-and-troubleshooting.md) | Keyboard shortcuts, accessibility notes, command-line options, numeric ranges, health readouts, troubleshooting, cache behavior, and v1 limits. |

## Seven rules worth knowing upfront

Keep these core behaviors in mind as you learn the app—they explain almost everything SimpleAVShow does during rehearsal and performance:

1. **Space is your main transport key.** Outside text and number fields, **Space** plays, pauses, or continues a hold.
2. **Holds and pauses freeze show time, not async media.** Regular audio stops and the picture holds still, while already-running **async** audio and video (like room ambience or looping projections) keep playing. Their automation curves stay frozen until show time resumes.
3. **Stop All silences everything inside the app without rewinding.** In edit mode, press **Escape** (or click **Stop All**). In Show mode, press **Escape twice within 600 ms** (clicking the button always takes one click).
4. **Stop All and leave Show mode before making changes.** You cannot edit the timeline or switch audio/MIDI devices while Show mode is locked or any audio—including async beds—is still running.
5. **Seeking alone sends no cues.** Playback fires arrival actions when you land on a cue while playing or press Play at the cue.
6. **Guide and Click start silent on the timeline.** Route them explicitly when you need them. The **Source** preview has its own output selector. Check the destination before listening to a private feed.
7. **Normal saves reference external files; packages bundle everything.** Saving a `.savshow` project leaves imported media where it lives on disk. Use **File → Export package…** to create a portable `.savpack` that includes every media file.

## Related resources

- **[Show-machine validation](hardware-validation.md)** — A structured pre-show checklist for verifying ASIO routing, MIDI bridges, displays, and failure recovery on real hardware.
- **[Project README](../README.md)** — Downloads, feature overview, and licensing details.
- **[CONTRIBUTING.md](https://github.com/SimpleAVL/simpleAVshow/blob/main/CONTRIBUTING.md)** — Building from source, running tests, and developer docs in the GitHub repository.
