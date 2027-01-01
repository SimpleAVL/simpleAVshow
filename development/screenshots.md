# Manual screenshots

Developer notes for the [user manual](../docs/README.md) screenshots in `docs/screenshots/`.

The original set was recaptured on 24 December 2026 from the native Qt widgets of the flat 1.0 editor design (SimpleAVShow 1.0.0). The capture used macOS, the application's theme (`src/app/Theme.cpp`), an isolated settings directory, and Qt's offscreen platform, driving the editor into each state below programmatically. The desktop editor images are 1600 × 1100, except for the taller combined cue example. Dialog, control and timeline images use their own dimensions. The HTTP detail images were captured on 27 December 2026 with the same setup. Images 06 (combined cue, OSC and grandMA3) and 07 were captured on 31 December 2026. Images 05 and 13 were captured on 31 December 2026 for loop crossfades. Images 01 (editor overview), 03, 04, 05, 06 (combined cue and cue symbols), 09, 10 and 12 were captured on 1 January 2027 for the cue symbols. Image 14 (tablet phone remote) was captured on 1 January 2027 at 1100 × 760 in macOS WebKit from `src/app/remote.html`. These captures used no audio playback or MIDI, HTTP or OSC sends.

Image 02 was recaptured on 31 December 2026 without the former Title field. The full editor views, the Source monitor, and image 12 (with track reorder handles) were captured on 31 December 2026 with the same setup. The Source view uses a temporary copy of the bundled Lighthouse demo. Its bins exist only in the example capture.

Offscreen capture exposes a virtual 800 × 800 display in Outputs. The audio list comes from the capture host. These images illustrate controls and state, not validation of physical routing or fullscreen display behavior. Menus, fonts, decimal separators, device names, and shortcut labels can differ on another platform.

| File | State illustrated |
| --- | --- |
| [01-editor-overview.png](../docs/screenshots/01-editor-overview.png) | Built-in demo at 6 s, Fit enabled, Media and track inspector visible. |
| [01-source-monitor.png](../docs/screenshots/01-source-monitor.png) | Upper Media and Source panes from The Last Lighthouse. Group the numbered channels, performer feeds and sound effects into bins. Select `signal.mp4` at 63% with the show playhead at 7 s. |
| [02-project-settings.png](../docs/screenshots/02-project-settings.png) | Demo project settings: 1920 × 1080, 24 fps, 70 s. |
| [03-track-routing.png](../docs/screenshots/03-track-routing.png) | Guide selected and routed through the mono-output-3 preset; right leg Off. This is an example edit, not the default route. |
| [04-picture-and-text.png](../docs/screenshots/04-picture-and-text.png) | Demo title clip selected, timing/text/picture properties visible. |
| [05-audio-automation.png](../docs/screenshots/05-audio-automation.png) | Unmodified demo at 6 s, ambience selected, Fit enabled, inspector scrolled to Volume with Time, Value, Shape, and Bend visible. |
| [06-midi-cue.png](../docs/screenshots/06-midi-cue.png) | First demo hold edited to send Program 5 on channel 1, set SimpleAUHost to F♯ minor and trigger grandMA3 cue 4.5 in sequence 6 after Continue. At 1920 × 1240, select Cues, Fit at 6 s and expand the upper pane to 824 pixels high. The stock demo has no cue outputs configured. |
| [06-cue-symbols.png](../docs/screenshots/06-cue-symbols.png) | Top 169 pixels of the demo timeline at 35 pixels/s, playhead at 6 s. Replace the demo cues with a hold that sends MIDI at 3 s, a plain hold at 12 s, a timed cue that sends MIDI at 21 s and a timed cue without outputs at 30 s. |
| [06-http-json.png](../docs/screenshots/06-http-json.png) | Native HTTP group from the same inspector with a custom POST to `https://lighting.example/cue`. Enter scene 4 and fadeMs 600. |
| [06-simpleauhost.png](../docs/screenshots/06-simpleauhost.png) | Open **Host…** from the preset shown in 06-midi-cue. Apply the documentation address `192.0.2.34` with a masked dummy token for this session. Leave **Remember token** off and skip **Test connection**. |
| [06-grandma3.png](../docs/screenshots/06-grandma3.png) | In Outputs, set grandMA3 to `192.0.2.34`, UDP port `8000`, prefix `gma3` and apply. |
| [06-osc-goto.png](../docs/screenshots/06-osc-goto.png) | Capture the OSC group on the first demo hold with the above console and cue settings. |
| [06-osc-custom.png](../docs/screenshots/06-osc-custom.png) | Set Custom OSC to `192.0.2.35`, UDP port `9000`, address `/scene/go` and arguments `7 0.5 "Front wash"`. |
| [07-outputs.png](../docs/screenshots/07-outputs.png) | Resize Outputs to 700 × 1400, expand driver/latency controls and show the default local SimpleAUHost and grandMA3 connections. |
| [08-agent-collaboration.png](../docs/screenshots/08-agent-collaboration.png) | Agent collaboration dialog with the local MCP server and agent edits enabled; the bearer token is masked. |
| [08-show-preflight.png](../docs/screenshots/08-show-preflight.png) | Unsaved example show with MIDI unconfigured and program output closed. |
| [09-hold-playback.png](../docs/screenshots/09-hold-playback.png) | Unmodified demo rendered to its 12 s hold through the transport without a physical device; one async voice remains active. |
| [10-show-mode.png](../docs/screenshots/10-show-mode.png) | Same held transport with Show mode locked. |
| [11-automation-controls.png](../docs/screenshots/11-automation-controls.png) | Entire native automation group, including Apply curve and fade helpers normally reached by inspector scrolling. |
| [12-timeline-keyframes.png](../docs/screenshots/12-timeline-keyframes.png) | Timeline at 35 pixels/s during an example drag of the ambience's 12 s Volume point to 10 s and 0.75. The in-progress label uses clip-relative seconds; the clip stays in place. |
| [13-loop-crossfade.png](../docs/screenshots/13-loop-crossfade.png) | Top of the demo ambience inspector with Crossfade enabled at its default 0.5 s. |
| [14-remote-tablet.png](../docs/screenshots/14-remote-tablet.png) | Tablet phone remote (`1100 × 760`) showing the demo show paused at 6 s with the first hold edited to send MIDI, HTTP, and OSC, illustrating the interactive timeline, cue list with shared symbols, and transport controls. |

## Refreshing the screenshots

Rebuild the current app before capturing. For a basic overview, the app has a built-in screenshot mode:

```sh
# macOS, from the repository root:
QT_QPA_PLATFORM=offscreen build/simpleavshow.app/Contents/MacOS/simpleavshow \
  --demo --preview-time 6 --screenshot manual-overview.png

# Linux: substitute build/simpleavshow for the executable.
# Windows: run build\Release\simpleavshow.exe with the same arguments;
# set QT_QPA_PLATFORM=offscreen in the shell if a headless render is wanted.
```

This command captures the editor at its default size and exits. For the other states, open **File → Open demonstration**, follow the states listed above, and capture the native editor/dialog. Resize the editor and move splitters for readable panels; scroll the inspector/Outputs to include lower controls. Use a separate temporary demo copy and leave real equipment disconnected when capturing example MIDI edits.

For the automation images, use a 1600 × 1100 editor and widen the inspector to about 500 pixels so all four table columns fit. Select the **Ambient bed (generated)** clip on **Ambience**, seek to 6 s, use **Fit**, and scroll the inspector to the complete automation group for images 05 and 11. The stock demo has an S-curve fade-in (bend 0.5) from 0–2 s and a Curve fade-out (bend 0.5) from 12–16 s. For image 12, zoom to 35 pixels/s with the timeline scrolled fully left, then capture the timeline during the 12 s point's drag to 10 s / 0.75. Capture before releasing the mouse so the native value label is visible; undo the example edit afterwards.

When updating images, check every label at readable resolution, keep the same filenames/relative Markdown links, and update the capture date above. Review captures for user paths/private device names before committing. Do not use a hold screenshot to claim physical playback validation; use the [hardware-validation procedure](../docs/hardware-validation.md) for that.
