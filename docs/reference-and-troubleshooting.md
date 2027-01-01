# 9. Reference and troubleshooting

[Manual contents](README.md) · Previous: [8. Agent collaboration](agent-collaboration.md)

Use this chapter as a quick desk reference for shortcuts, accessibility and keyboard operation, command-line options, exact numeric limits, health indicator meanings, troubleshooting, media caching, and current v1 boundaries.

---

## Keyboard shortcuts

Shortcuts below use Windows and Linux naming. On macOS, **Ctrl** in menu shortcuts is generally **Command (⌘)** and **Alt** is **Option (⌥)**—the shortcut shown in your platform's menu bar is always authoritative (especially for **Redo** and **Save as…**).

### Playback & cues

| Shortcut | Action |
| --- | --- |
| **Space** | Play, Pause, or Continue a hold *(when focus is outside text/number/dropdown/table editors)*. |
| **Escape** | **Stop All** in edit mode *(outside editing controls)*. |
| **Escape × 2** *(within 600 ms)* | **Stop All** in Show mode. |
| **Ctrl+Left / Ctrl+Right** | Jump to previous / next cue *(edit mode)*. |
| **Home / End** *(timeline focused)* | Seek to project start / end *(edit mode)*. |

### Editing & timeline

| Shortcut | Action |
| --- | --- |
| **Ctrl+Z** / **Edit → Redo** | Undo (up to 32 steps) / Redo. |
| **Ctrl+C / Ctrl+V** | Copy selected clip / paste at playhead on selected compatible track *(normal text clipboard inside fields)*. |
| **Ctrl+D** | Duplicate selected clip immediately after its end. |
| **Ctrl+B** | Split selected non-looping clip at the playhead. |
| **Ctrl+Shift+B** | Split all non-looping clips that cross the selected cue. |
| **Delete** or **Backspace** | Delete the selected clip or cue and its linked partners. Focus the timeline first. The Media list and source viewer protect the timeline selection. |
| **Alt+Left / Alt+Right** | Nudge selected clip or cue by 1 project frame. |
| **Alt+Shift+Left / Right** | Nudge selected clip or cue by 1 second. |
| **Up / Down** *(timeline focused)* | Select previous / next track. |
| **Alt+Up / Alt+Down** *(timeline focused)* | Move the selected track up / down. |
| **Drag a track header** | Reorder tracks. **Right-click** a header for more track commands. |
| **Left / Right** *(timeline focused)* | Select previous / next clip on the current track. |
| **Shift-drag a clip’s right edge** | [Ripple trim](editing-a-show.md#ripple-editing-across-all-tracks) and shift later clips and cues across all tracks. |
| **Shift-drag the ruler** | Move everything from that point onward. Drag left to take up space or right to add time. |
| **Right-click a clip** | Split it at the playhead. On an automation point or the selected clip's automation line, also edit the curve. |
| **Right-click the ruler** | Insert time, remove time or close a gap. On a cue flag, also split the clips that cross it. The **Edit** menu uses the playhead. |
| **Ctrl+mouse wheel** | Zoom timeline around the cursor. |

### Files & windows

| Shortcut | Action |
| --- | --- |
| **Ctrl+N / Ctrl+O / Ctrl+S** | New show / Open / Save. |
| **File → Save as…** | Save under a new filename, which is also the new show name *(platform shortcut)*. |
| **Ctrl+I** | Import media into the open bin. |
| **Up / Down** *(Media list focused)* | Select an item and preview it in **Source**. |
| **Enter** *(Media list focused)* | Open the selected bin, view a still, or play and pause the selected source. |
| **Ctrl+Shift+A** | Show or hide the built-in **Agent chat** panel (`Project → Agent chat`). |
| **Escape** *(in Filter media…)* | Clear the media search text, or move focus to the Media list when empty. |
| **Tab / Shift+Tab** | Move keyboard focus across controls. |
| **Ctrl+W / Command+W** *(program window focused)* | Hide the fullscreen audience display window. |

You can also open **Help → Keyboard and playback rules** inside the app for a quick summary of live transport rules.

---

## Accessibility and keyboard operation

SimpleAVShow is designed so core rehearsal and live-show states remain clear without relying on color or a mouse alone:

- **Keyboard focus and screen readers:** Interactive buttons accept keyboard focus via **Tab / Shift+Tab**, and icon-only controls—including **Import media**, **Go up one bin**, **New bin…**, **Move media or manage bins** (`•••`), the sort-direction toggle, **Play / Pause source**, **Stop source and rewind**, **Source position**, **Source audio output**, **Loop crossfade length in seconds**, **Zoom to fit**, and **Choose the audience display**—expose descriptive accessible names and tooltips. The timeline draws a clear focus outline and announces the selected track, clip, or cue to assistive technologies as you navigate with arrow keys.
- **Keyboard alternatives to pointer gestures:** Reorder tracks without dragging using **Alt+Up / Alt+Down** (**Option+Up / Option+Down** on macOS) or **Project → Move track up / Move track down**. Split a clip at the playhead without right-clicking by selecting it and pressing **Ctrl+B** (**Command+B** on macOS) or choosing **Edit → Split clip at playhead**. Split all clips crossing a cue without right-clicking its flag by selecting the cue in the **Cues** tab (or timeline) and pressing **Ctrl+Shift+B** (**Command+Shift+B** on macOS) or choosing **Edit → Split clips at selected cue**. Organize media bins without right-clicking via the **•••** (**Move media or manage bins**) button. Browse and preview media with **Up / Down** and **Enter** in the Media list. On the tablet phone remote, use the **−**, **Fit**, and **+** buttons instead of two-finger pinch gestures to zoom the timeline.
- **Safe focus boundaries:** **Space** and **Delete** / **Backspace** never trigger live playback or delete timeline items while focus is inside text fields, spin boxes, tables, or the **Agent chat** panel. Focusing the **Media** list or **Source** viewer also protects the timeline selection from **Delete** / **Backspace**. In **Show mode**, the **Filter media…** box is locked so **Space** stays available for playback, and double-**Escape** always triggers **Stop All** even if focus is inside Agent chat.
- **Non-color state cues:** Top-bar status dots pair with text states in tooltips and accessible labels (such as *Outputs · audio connected*, *Remote · 1 connected*, or *Agent · read only*). **Cue symbols** pair color with distinct shapes and fills across the timeline, **Cues** tab, **Next** readout, and phone remote: a **pause** symbol (amber) marks a hold, a **play** symbol (blue) marks a timed cue, **solid** means it sends MIDI, HTTP, or OSC, and **outlined** means it sends nothing; tooltips and screen-reader labels also spell out each cue's hold state and outputs (including cues stacked at the same time). **Show mode** combines its amber highlight with a lock icon (and reads **Show mode on** on the phone remote), **Open show output** switches its label to **Close show output** when active, unsaved changes add `*` to the window title alongside the header dot, and health faults display named labels alongside their highlight color.

---

## Command-line options

You can launch SimpleAVShow directly from a terminal, shortcut, or script:

| Option | Effect |
| --- | --- |
| `<path>` | Open an existing `.savshow` project or `.savpack` package on startup. |
| `--demo` | Open the built-in 70-second demonstration show. |
| `--version` | Print the SimpleAVShow version and exit. |
| `--help` | Print available command-line options and exit. |
| `--screenshot <path>` | Render an editor screenshot to `<path>` and exit (pair with `--preview-time <seconds>` to seek first). |
| `--mcp-proxy <url>` | Run the headless stdio-to-HTTP MCP bridge used automatically by built-in ACP agent sessions. |

---

## Numeric ranges and units

| Setting | Valid range / unit |
| --- | --- |
| **Project width × height** | `320–7680` × `240–4320` pixels. |
| **Project frame rate** | `1–120` fps (default `24`). |
| **Project duration** | Positive seconds in Project settings (no fixed 24-hour cap; extends automatically to contain all clips and cues). |
| **Clip and cue times** | Display `HH:MM:SS:FF`. Enter timecode, seconds (`12.5`), `MM:SS`, or `MM:SS:FF`. |
| **Loop crossfade** | `0.001 s` up to half the remaining source after **Source in** (default `0.5 s`; linked pairs use the shorter source). |
| **Ripple duration** | Defaults to seconds. Insert and Remove also accept `MM:SS`, `MM:SS:FF`, or `HH:MM:SS:FF`. Close gap shows the calculated duration in seconds. |
| **Automation time** | Nonnegative seconds relative to clip **Start**; no duplicate times. |
| **Automation shape & bend** | `Linear`, `Hold`, `Curve`, or `S-curve` per segment; bend `−1…+1` (`0` = straight). |
| **Track & clip volume** | `0–4` linear gain (`1` = unity; same range for Volume automation). |
| **Track & clip pan** | `−1…+1` *(ignored on single-leg mono routes)*. |
| **Picture X / Y** | `−2…+2` project frame widths / heights from center. |
| **Picture scale** | `0.01–8` (`1` = normal fit). |
| **Picture opacity** | `0–1`. |
| **Audio output channels** | 1-based physical channel numbers, or **Off**; capped by open interface channels. |
| **MIDI channels** | `1–16`. |
| **MIDI notes / CC / velocity / pressure** | `0–127` *(Note On velocity `0` acts as note-off)*. |
| **MIDI program numbers** | Displayed `1–128`; transmitted on the wire as `0–127`. |
| **MIDI pitch bend** | `−8192…+8191` (`0` = centered). |
| **OSC output** | One UDP message per cue. Use an IP address, port 1–65535 and a literal OSC path. Supported arguments are 32-bit integers, 32-bit floats, strings and booleans. |
| **grandMA3 · Goto cue** | Cue 0.001–999999.999 and a positive integer sequence. The default destination is `127.0.0.1:8000` with no prefix. |

Inspector spin boxes respect your operating system's decimal separator. Use a period (`.`) in automation table cells, OSC arguments and grandMA3 cue numbers. Timecode counts frames of **show time**—it pauses during holds and does not track wall-clock elapsed time.

---

## Health indicators

The bottom-right readout summarizes engine status and highlights in **orange** alongside named fault labels whenever a counter increments.

| Indicator | What it means & what to do |
| --- | --- |
| **Audio · connects on Play** | Idle—pressing **Play** will open the remembered (or default) audio device. |
| **N ch · 48 kHz** | Audio engine is running with `N` open physical channels. *(Verify cabling separately.)* |
| **N async playing** | Async voices are active. Pause won't silence them—use **Stop All** before editing or switching devices. |
| **MIDI needs a device** | The show contains MIDI cues, but no MIDI destination is selected. Pick one in **Outputs**. |
| **MIDI reconnects on Play** | A destination is remembered and will reconnect automatically on **Play**—check that it's plugged in/running. |
| **CLIPPING** | Summed audio exceeded full scale (or hit invalid samples) and was clamped. Lower gains and click **Stop All** to clear. |
| **underruns** | The audio driver missed a buffer deadline. Try a larger buffer size and check CPU/driver load. |
| **audio waits** | Audio wasn't ready in time while **If audio is late** is set to **Freeze**; audio and show time waited together instead of skipping frames. Choose **Prepared cache** audio sources, check disk speed, and reduce simultaneous sources. |
| **audio gaps** | Audio wasn't ready in time while **If audio is late** is set to **Gap**; show time kept running while the late sound dropped out briefly and faded back in. Choose **Prepared cache** audio sources, check disk speed, and reduce simultaneous sources. |
| **disk retries** | Source file reads had to retry. Check drive stability, cables, or other apps locking the files. |
| **video waits** | A video frame decoded late; the previous frame stayed on screen. Lower decode/layer load and rehearse with final media. |

*Counters track software events and may reset when playback or devices rebuild—watch for increments during a full rehearsal rather than assuming zero guarantees physical alignment. Brief misses right after jumping on the timeline are normal and are not counted as audio waits or gaps.*

---

## Troubleshooting

### Playback & audio

| Symptom | Likely cause & fix |
| --- | --- |
| **Play does nothing or shows a warning** | Check the banner under **Program** and the status bar: wait for media preparation, relink missing timeline media, select a MIDI destination if cues need one, or check audio device/routing. |
| **A source preview has no sound** | Check the output pair beside the [Source controls](editing-a-show.md#preview-a-source). Select a connected pair instead of **Muted**. If you see a device warning, reconnect the remembered device or choose another one in **Outputs**, then retry. |
| **Source preview won't open** | Click **Stop All** and leave **Show mode** first. Selecting multiple items in **Media** closes the Source monitor—select a single file to preview it. |
| **Remembered audio device is missing** | SimpleAVShow won't silently fall back to built-in speakers. Reconnect your interface, click **Refresh devices**, and retry **Play**—or **Stop All**, leave Show mode, and explicitly choose another device in **Outputs**. |
| **"A track needs more output channels"** | Open enough channels in **Outputs**, reroute the track to an open channel, or mute the unused track. |
| **No sound from Guide or Click** | Both tracks start with outputs **Off**. Route them to physical outputs, open enough channels in Outputs, check mute/gain/clip timing, and verify your cabling. |
| **Stereo audio loses one side on a mono feed** | With one connected leg, stereo sums automatically as `(L + R) / 2`. Check that the other leg is truly **Off**, and check whether your stereo file has phase-inverted channels canceling out. |
| **Audio or video keeps playing after Pause or at a hold** | Normal behavior for **async** tracks (**Keep playing through pauses / holds**). Check the `async playing` indicator and click **Stop All** to silence everything. |
| **Health readout counts audio waits or gaps** | A source was not read in time. Choose **Prepared cache** audio sources in **Outputs**, use fast local storage, and reduce simultaneous long sources. **Freeze** counts waits; **Gap** counts gaps. |
| **Audio crackles or video stutters** | Increase the audio buffer size in Outputs, reduce overlapping layers/voices, run media from fast local storage, and inspect the health counters on the actual show PC. For looping video with **Crossfade** enabled (especially trimmed high-resolution files), leave enough room between dissolves and rehearse on the show machine. |
| **Audio source changed or unreadable** | Restore any disconnected drive/file and retry **Play**. If the file was modified on disk or its cache was damaged, reopen the show to reload/rebuild and rehearse again. |

### Editing, timeline & automation

| Symptom | Likely cause & fix |
| --- | --- |
| **Can't edit, save, or test MIDI, HTTP or OSC** | Click **Stop All**, leave **Show mode**, and wait for media preparation. Even a paused show with active async voices locks editing. |
| **Outputs button or Output settings… is greyed out** | Leave **Show mode** or wait for preparation. During edit-mode playback, Outputs opens read-only with a **Stop All to change connections** button inside. |
| **Space types a space or triggers a control** | Focus is inside a text box, number field, dropdown, or table cell. Click the timeline, preview, or a transport button first. |
| **Escape didn't stop playback in Show mode** | Show mode requires **Escape twice within 600 ms** (or one click on **Stop All**). |
| **Copy / Paste / Duplicate won't place a clip** | Make sure a clip and a compatible destination track are selected, and picture layers have room without overlapping. *(Copies are always unlinked.)* |
| **Split is rejected** | Put the playhead strictly *inside* the selected clip, or choose a cue that at least one non-looping clip crosses. Looping clips—and clips linked to a looping partner—cannot be split. (Right-clicking a clip shows **Split at playhead** disabled with a tooltip explaining why.) |
| **Can't overlap two picture clips** | Picture clips can't overlap on the same track. Add another picture layer and animate the upper layer's opacity to crossfade. |
| **Left-trimming a linked looping clip stops at source start** | Both clips in a linked video/audio pair must have **Loop source** enabled to extend past the start of the source (older projects may have only one clip looping). Select the non-looping partner and enable **Loop source**. |
| **Crossfade isn't shown or caps at a smaller number** | **Crossfade** only appears for audio and video clips with **Loop source** checked. Its maximum overlap is half the remaining material after **Source in** (or the shorter source in a linked pair). |
| **An insertion would run past the source** | Split the non-looping clip at the insertion point first, insert less time or enable **Loop source** if the material should repeat. |
| **After hold does nothing** | The selected clip must contain a hold cue at or after the current playhead position. |
| **Changing clip Gain or Opacity has no effect** | A non-empty automation curve overrides the clip's base value. Edit the curve, or remove all its points and click **Apply curve**. |

### Cues, MIDI, HTTP and OSC

| Symptom | Likely cause & fix |
| --- | --- |
| **Test MIDI works, but the cue doesn't fire in the show** | Make sure the summary line shows no warning (an incomplete raw message is not saved into the cue), check **Send** timing (arrival vs. after hold), verify the port/channel, and play *across* the cue (seeking never sends MIDI). |
| **Program number is off by one** | SimpleAVShow displays programs as **1–128** and transmits **0–127** on the wire. Check whether your synth or console numbers from 0 or 1. |
| **Test OSC is disabled** | Stop playback, leave Show mode and fix the warning under the OSC fields. Use a decimal point in cue numbers. |
| **OSC sends but nothing happens** | UDP gives no delivery confirmation. Verify the receiver's interface, IP, UDP port, firewall, OSC address and argument types. For a float of one, use `1.0`. On [grandMA3](cues-and-midi.md#trigger-grandma3), check **Enable Input**, **Receive Command**, the prefix and the target sequence and cue. |
| **Test HTTP is disabled** | Leave Show mode and stop playback. Check the URL and JSON warning on each step. For a LAN preset, check for a missing token under **Host…**. |
| **HTTP request fails or times out** | Check the status bar for the cue and request number. Verify the destination, method and body. Use the final URL directly. A redirect or error stops later requests in that cue. |
| **SimpleAUHost is unreachable** | In **Setup → Companion** on the host Mac, check **Listening**, network access and the selected interface. Verify its IP and port in **Host…**. Check firewall and local network permissions, then use **Test connection**. See [Connect over a LAN](cues-and-midi.md#connect-over-a-lan). |
| **Access token missing or HTTP 401** | In **Host…**, paste the current token from **Setup → Companion**, click **Test connection**, then **Apply connection**. Changing the address clears the field. Tokens expire from memory on quit unless remembered. **Reset…** in SimpleAUHost invalidates old tokens. Use a built-in preset for authenticated calls. |
| **SimpleAUHost accepts a cue but the key stays the same** | Select **Set key now**, or follow a staged change with **Apply staged key**. Check the audio engine, enabled track and tuner bypass state. **Test connection** only checks the host. **Test HTTP** sends the actual cue. See [SimpleAUHost presets](cues-and-midi.md#control-simpleauhost). |
| **External synth note or light stays on after Stop All** | **Stop All** never sends external MIDI stop/panic commands. Send a matching Note Off / cleanup cue, or use your receiver's own panic button. |

### Picture & displays

| Symptom | Likely cause & fix |
| --- | --- |
| **Picture is black** | Check clip timing, whether the picture layer is hidden, opacity/automation curves, offline media, and which screen is chosen in Outputs. *(Letterbox/pillarbox black bars are normal when aspect ratios differ.)* |
| **Fullscreen output covered the editor** | Focus the output window and press **Ctrl+W** (Windows/Linux) or **Command+W** (macOS) to hide it, then reopen it on a separate audience monitor. |
| **Audience display disconnected** | Reconnect the cable. SimpleAVShow hides the window on disconnect and tries to reopen automatically if the same named display returns on a screen other than the editor—always verify physically. |
| **Fatal video warning with frozen picture** | Audio and cues continue. After stopping, check the video file and reopen/reprepare the show. |

### Files, packages & recovery

| Symptom | Likely cause & fix |
| --- | --- |
| **Files go missing after moving a project** | **Save** / **Save as…** keeps external media in place. Move the full media folder tree with the `.savshow`, use **File → Relink missing media…**, or transfer a `.savpack` package instead. |
| **Package export or open fails** | All Media library items (even unused ones) must be online to export, and the drive needs enough free space. Don't open manually modified/re-zipped archives. |
| **Edits to an opened package disappeared after restart** | Opened `.savpack` files live in temporary storage and don't autosave until your first normal **File → Save**. Always save a permanent `.savshow` copy after opening a package. |
| **"SimpleAVShow needs the other files from its ZIP"** | You opened the portable app inside the ZIP. Right-click the ZIP, choose **Extract All…**, and start `SimpleAVShow.exe` from the extracted folder. |
| **Setup says SimpleAVShow is running** | Setup never closes a show for you. Close every SimpleAVShow window, then continue. |
| **An update cannot be downloaded** | Check the internet connection and retry, or get the new version from the [releases page](https://github.com/SimpleAVL/simpleAVshow/releases). Your current version keeps working. |
| **Prompted about a newer autosave on open** | Choose **Recover autosave** to inspect your recovered changes, then **Save** (to update the project) or **Save as…** (to keep a separate copy). |

---

## Media preparation and audio cache

- **Direct streaming WAVs:** 48 kHz mono or stereo PCM WAV files (8/16/24/32-bit integer or 32-bit float, including standard extensible headers) always stream directly from their source with zero conversion.
- **Other formats and sample rates:** Controlled by **Audio sources** in **Outputs** (see [Playback reliability](audio-and-outputs.md#playback-reliability)). Multichannel source files must still be split into separate mono/stereo stems beforehand.
  - **Stream from media files:** Decodes the original file during playback. Import still decodes each source once to draw its waveform and measure its exact length, then keeps only a small waveform file (~**1.5 MB per source hour**). Originals must stay available while the show plays. You can still re-export or replace a streamed file while the show is open; SimpleAVShow then reports it as changed or missing until you reopen or relink it. (On Windows, a video that is playing stays locked until it stops.)
  - **Prepared cache:** Decodes into a reusable 48 kHz stereo float PCM cache (~**1.29 GiB per source hour**).
- **Cache location and cleanup:** Caches and waveform files share Qt's application cache directory under `audio-pcm-v1-le` (or `audio-pcm-v1-be`). They are local, never packed into `.savpack` files, and reused automatically when identical source content moves or arrives in a package (even a reused prepared cache can take time to validate for large files; missing or damaged entries rebuild). SimpleAVShow trims old unused caches on startup and after conversions (targeting at most 20 GiB, or less on tighter drives) while retaining in-use entries. To reclaim disk space, use **Clear audio cache** in **Outputs**, or—with the app closed—remove that cache folder; sources needing preparation will prepare again next time you open them. Keep your originals and saved projects.
- **Memory usage:** Playback streams through bounded read-ahead buffers instead of loading entire audio files into RAM. There is no hard cap on audio bytes, tracks, clips, cues, or 24-hour duration—practical limits depend on your show computer's disk speed, memory, simultaneous voice count, and video decoding load.

---

## Current limitations

Keep these v1 scope boundaries in mind when planning a production:

- **Hardware validation required:** Windows 11 is the primary stage target. ASIO routing, MIDI bridge latency, multi-display behavior, and real-world show stability must be verified on your actual show PC.
- **Single audio output device:** One audio interface at a time. NDI, MIDI input, Wings import, audio plugins, and advanced video effects are not included in v1.
- **Mono/stereo audio files only:** Split multichannel audio files into separate mono or stereo stems before importing.
- **Software video decoding and compositing:** Picture clips cannot overlap on the same layer, and video decoding/compositing currently runs on the CPU via FFmpeg and QPainter (hardware acceleration is future work). Always stress-test multi-layer 1080p24 shows on your real show PC.
- **No automatic latency compensation:** All audio outputs share one callback, but physical driver buffering, projector lag, and MIDI bridge latency are not automatically compensated—measure alignment during rehearsal.
- **Fixed text styling:** Text uses centered, white system Arial; appearance can vary slightly between operating systems.
- **Async state resets on edits:** Async media positions survive seeks inside an active clip, but reset on **Stop All**, project end, edits, or device changes.

For a structured test run on your stage machine, see the [Show-machine validation checklist](hardware-validation.md).
