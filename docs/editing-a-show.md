# 2. Editing a show

[Manual contents](README.md) · Previous: [1. Getting started](getting-started.md) · Next: [3. Audio and outputs](audio-and-outputs.md)

This chapter covers everything you do while building and refining a show: importing media, managing tracks, trimming and splitting clips, adding titles, and sculpting volume and picture automation.

---

## When editing is allowed

To protect live playback, SimpleAVShow locks editing whenever the show is running or busy. Before making changes:

- Click **Stop All** (not just Pause—a paused show may still have async audio or video running).
- Make sure **Show mode** is turned off.
- Wait for any media import or save progress dialog to finish.

When editing is locked, the inspector dims out so you can tell at a glance. Once unlocked, every accepted edit adds an undo step. **Edit → Undo** and **Edit → Redo** remember up to **32 steps**; opening or replacing a show clears history. If an edit isn't allowed (such as overlapping two pictures on one layer), SimpleAVShow leaves the project untouched and tells you why in the status bar.

---

## Import and place media

Bring files into the **Media** library in any of three ways: **File → Import media…**, the **+** button above the **Media** list, or dragging files straight from Finder or File Explorer onto the window.

The file chooser accepts **WAV, AIFF/AIF, FLAC, MP3, OGG, Opus, M4A, AAC, WMA, MP4, M4V, MOV, MKV, WEBM, AVI, MPG/MPEG, PNG, JPG/JPEG, and BMP** (actual decoding depends on the bundled libraries and the file's codec). It also offers **WebP** and **TIFF** when your copy of the app can read them. While files prepare, a progress dialog appears. Hover over any imported item to see its source path; missing files show **Offline · relink from File**.

To keep larger shows tidy, use the controls at the top of the **Media** tab: type in **Filter media…** to narrow by name, file name, or type (press **Escape** to clear), pick a sort order (**Name**, **Type**, **Duration**, **Timeline**, or **Usage**) with the **↑ / ↓** direction button, or filter by **All**, **Audio**, **Video**, **Image**, **Used**, **Unused**, or **Offline** items. Each media item also shows how many clips currently use it. Your chosen sort order and direction are remembered across sessions. In Show mode the text filter is locked so **Space** always stays Play / Pause.

### Organize media in bins

Bins are folders inside the show. Moving an item between bins leaves its file on disk and all of its timeline clips in place.

1. Click **New bin…** (the folder-with-plus button beside the bin selector). Enter a name and choose **Create bin**. The new bin opens. Repeat inside it to create a sub-bin. Sibling bins in the same folder need unique names.
2. Import files directly into the open bin. To organize existing items, drag them onto a bin, right-click them, or click **•••** (**Move media or manage bins**) and choose **Move to bin** (or **Move to bin → New bin…** to create a bin around your selection in one step). Use **Shift** for a range or **Ctrl** (**Command** on macOS) for separate items. Choose **Media pool** as the destination to move items back to the top level.
3. Double-click a bin (or press **Enter** on it) to open it. Use **Go up one bin** (the up-arrow button) to go up one level or the bin selector to jump straight to a bin. **All media** shows files from every bin in a single list. Searches and type filters include sub-bins.
4. Right-click a bin—or select it and click **•••** (**Move media or manage bins**)—to rename, move, or remove it. Removing a bin moves its contents, including sub-bins, up one level. **Undo** restores the bin.

### Preview a source

Click a single item in **Media**. The center monitor switches to **Source** and opens the original file paused. Stills show the whole picture. Audio files show a waveform. Video files show their own picture and can play their embedded sound.

![Media bins, thumbnails and a selected video in the Source monitor](screenshots/01-source-monitor.png)

**Check the output before listening.** Source audio starts on **Out 1 + 2** on a stereo device. Those channels may feed house speakers. Choose a headphone pair or **Muted** for a private guide or click. Source uses the audio device in **Outputs** and bypasses timeline routing, mutes and automation. The fullscreen audience display always shows **Program**.

Use the **Play** button beneath the source to play or pause it, or press **Enter** with the item selected in the Media list. Drag the slider or click the waveform to seek. The square **Stop** button rewinds the source. These controls leave the show playhead and cues alone.

Click **Program** or select a timeline clip to return to the show. **Space** and the bottom **Play** button always control the show outside editing fields. Starting or seeking the show, using **Stop All**, or entering **Show mode** closes the preview. If Source is unavailable, stop the show and leave Show mode first.

### Place media on the timeline

**Drag an item from Media onto a compatible track**, or select a track header, place the playhead, and **double-click** the item. Previewing partway through a file leaves its starting point unchanged.

| Media type | Where it goes |
| --- | --- |
| **Still image or video** | Any picture layer. |
| **Audio file** | Any audio or async audio track. |
| **Video with embedded audio** | Dropping on a picture layer creates a linked picture + audio pair (using the first matching synchronous or async audio track, if one exists). Dropping it directly on an audio track uses just its sound. |
| **Text** | Created directly on the timeline with **+ Text** (not imported into Media). |

Two placement rules to keep in mind:
- **Picture clips cannot overlap on the same layer.** To show two images together or crossfade between them, place them on separate picture layers.
- **Audio clips can overlap freely** on the same track; their levels simply sum together.

The end of the show is a dimmed area on the timeline, and you can still edit there. Dropping media or adding text past the end extends the duration to five seconds after the new clip. Moving, trimming, nudging, pasting, or duplicating a clip or cue past the end extends it just far enough to fit (one audio sample past a cue, so the cue still fires before the show ends). You can also click the ruler past the end to park the playhead there and add or paste items at that point. Playback won't start from past the end, and a seek past the end during playback jumps to the end.

---

## Work with tracks

Click any track header on the left of the timeline to inspect and configure it:

- **Name:** Label tracks clearly so you can scan them fast during rehearsal.
- **Mute / hide track:** Silences an audio track or hides a picture layer.
- **Keep playing through pauses / holds:** Turns a track into an **async** track (see [Synchronous vs. async audio and video](audio-and-outputs.md#synchronous-and-async-audio-and-video)).
- **Audio routing, volume, and pan:** Covered in [Chapter 3: Audio and outputs](audio-and-outputs.md).

To add a track, click **+ Track** above the timeline and choose **Add picture track** or **Add audio track** (also in the **Project** menu). A new picture track goes in front of the others; a new audio track goes to the bottom. For an async track, turn on **Keep playing through pauses / holds** in the inspector.

To reorder tracks, drag a track header up or down; a line shows where it will land. You can also press **Alt+Up / Down** (**Option+Up / Down** on macOS) with the timeline focused, right-click the header, or use the **Project** menu to choose **Move track up** or **Move track down**. Clips move with their track, and each move is one Undo step.

> **Warning:** Newly added audio tracks route to outputs **1 and 2** by default. Re-route private tracks (like extra guide or click feeds) immediately so they cannot reach audience speakers.

Reordering audio tracks does not change how existing clips sound, but a video placed on a picture layer sends its sound to the first matching audio track from the top. Picture layers stack like in other timeline editors: the topmost picture track is in front, and each track below it sits further back. **Overlay** draws over **Background**. To crossfade or layer graphics, put the incoming image on a picture track above the outgoing one and animate its opacity. (Shows saved by older versions, which drew the top track at the back, have their picture tracks reordered when opened so they look the same.)

To remove a track, select it and click **Delete track** in the inspector, or right-click its header and choose **Delete selected track…** (also in the **Project** menu). The confirmation dialog tells you the track name and how many clips it contains. Linked clips on other tracks stay; one left without a partner is unlinked. At least one track must remain in the project, and Undo brings a deleted track right back.

---

## Move, trim, zoom, and seek

- **Move a clip:** Drag its body left or right in time, or vertically onto another compatible track.
- **Trim the start:** Drag the clip's left edge. This adjusts **Start** and **Source in** together while keeping the clip's end anchored in place, with the waveform and automation staying locked to the clip content while you drag. A looping clip keeps its **Source in** instead, so its start can be pulled out as far as you like. In a linked pair, both clips must be looping—if only one loops (which can happen in shows saved by older versions), select the other and enable **Loop source**.
- **Trim the end:** Drag the clip's right edge to change **Length**. Non-looping audio and video stop at the end of their source file; enable **Loop source** and you can drag as far as you like—for example, across a hold and the entire song after it. One long looping clip keeps playing smoothly without the jump a duplicate placed after it would cause.
- **Move a cue:** Drag its flag along the ruler, or nudge it with the keyboard.
- **Nudge selection:** Press **Alt+Left / Right** (**Option+Left / Right** on macOS) to nudge a selected clip or cue by one project frame, or **Alt+Shift+Left / Right** (**Option+Shift+Left / Right** on macOS) for one full second. Nudges stop cleanly at project boundaries.
- **Seek the playhead:** Click or drag in the ruler, click empty space in a track (which also selects that track), or double-click a clip in edit mode.

Timeline navigation tools on the toolbar:
- **Snap** *(on by default)* aligns drags to project frames, nearby clip edges, cue flags, the playhead, and `00:00:00:00`. Turn it off for freehand placement.
- The zoom slider and **Ctrl+mouse wheel** (**Command+mouse wheel** on macOS) magnify around the cursor; the **Zoom to fit** button next to it frames the whole show.
- **Follow** *(on by default)* keeps the playhead in view during playback. Manually scrolling horizontally temporarily pauses Follow so it doesn't fight you.

> **Note:** In edit mode, you can seek even while the show is playing—and seeking alone sends no cues. Playback from a cue triggers its arrival actions. Switch to **Show mode** during a performance to prevent accidental timeline clicks.

---

## Ripple editing across all tracks

Use **Stop All** and leave **Show mode** first. A ripple edit shifts later clips, their automation, all cues and the show end together. It includes muted and hidden tracks. **Undo** reverses the whole edit in one step.

**Example** — A speech ends at 01:30 and needs to finish five seconds earlier. Hold **Shift** and drag the right edge of its clip to 01:25. A lighting cue at 01:30 moves to 01:25, and music starting at 01:42 moves to 01:37. The twelve seconds between them stay intact. Drag without Shift to trim just the clip and its linked partner.

| What you want to do | How to do it |
| --- | --- |
| Shorten or extend a clip and shift the rest of the show | Hold **Shift** before grabbing the clip’s **right edge**. Drag near the top of the clip to avoid grabbing a keyframe. Release to apply. |
| Move everything from a point onward | **Shift-drag the ruler** right to make room or left to take up space. Moving left stops before it would erase earlier material, cues or keyframes. |
| Make room for a new section | Right-click the ruler and choose **Insert time…**. Enter seconds or [timecode](#entering-timecode). Clips and cues exactly at that position move later too. |
| Cut a section across all tracks | Right-click at the start and choose **Remove time…**. Enter the length to cut. Clips entirely inside the cut disappear. Cues at the start or inside the cut disappear too. Items at the far edge move to the start of the cut. |
| Close an empty gap | Right-click inside the gap and choose **Close gap…**. Check the proposed range. The gap must be clear across all tracks, and cues count as boundaries. |

The **Edit** menu offers the same three commands at the playhead. The timeline previews the new positions and highlights the affected range. Check the duration and any deletion warning before applying. If a Shift-trim would delete a whole clip or cue, the editor asks before committing it.

### Clips and fades that cross the edit

A clip spanning both sides of the edit keeps playing from its original start. Its end and later keyframes shift with the show. An insertion holds a fade at the edit point and then resumes it. A cut joins the automation values on either side, which can create a jump or change a curved fade. Rehearse the transition.

- To leave a silent or blank gap **inside** a non-looping clip, **split it at the playhead first**, then insert time there. This also works when the source has no extra material to play.
- If a cut removes the beginning of a clip, the surviving part starts at the cut. A one-shot advances **Source in** past the removed material. A loop restarts from its existing **Source in**.

---

## Clip timing and properties

Select any clip to inspect its timing and appearance on the right.

![Text clip inspector showing timing, text box, and picture transform controls](screenshots/04-picture-and-text.png)

| Field | What it controls |
| --- | --- |
| **Start** | Show time when the clip begins. |
| **Length** | How long the clip lasts on the timeline. |
| **Source in** | Where inside the source file playback begins. |
| **Loop source** | Repeats from **Source in** to the end of the source file until the clip finishes. |
| **Crossfade** | Blends the end of looping audio or video with the start of the next pass. Set the overlap in seconds. |
| **Gain / Pan** *(audio)* | Base volume and pan when no automation curve is active for that property. |
| **X / Y** *(picture)* | Offset from frame center in frame widths/heights (`+X` moves right, `+Y` moves down; `0.5` is half a screen). |
| **Scale** *(picture)* | Size multiplier (`1` fits the source cleanly inside the project frame). |
| **Opacity** *(picture)* | `0` is completely transparent; `1` is fully visible. |

### Crossfade a loop

Select an audio or video clip and enable **Loop source**. Check **Crossfade** and enter the overlap in seconds. Press **Enter** or leave the field to apply it. Extend **Length** past the source end to preview a full repeat.

![Loop source and Crossfade enabled for the ambient bed with a half-second overlap](screenshots/13-loop-crossfade.png)

For example, with 8 seconds of material after **Source in** and a 0.5-second crossfade, the next pass starts at 7.5 seconds. When the first pass ends, the next one is already half a second in. Each repeat takes 7.5 seconds. The clip's **Length**, automation and cue times stay where you set them.

**Crossfade** is off by default. The initial overlap is 0.5 seconds, limited to half the available material after **Source in**. Linked picture and sound share the setting and use the shorter source for the repeat. Uncheck **Crossfade** to restore the full repeat period and keep the length for later.

Video crossfades decode two parts of the file at once. A trimmed loop with little time between fades may use a third reader to prepare the next pass. Rehearse high-resolution loops on your show computer.

Existing shows without crossfades load unchanged. Use SimpleAVShow 1.4.0 or later when editing shows with loop crossfades, because earlier versions can drop crossfade settings when saving.

### Entering timecode

**Start**, **Length**, **Source in**, and cue **Time** display `HH:MM:SS:FF` (at 24 fps, `00:00:12:12` is 12.5 seconds). When typing, you can also enter:
- Plain seconds: `12.5`
- Minutes and seconds: `01:30`
- Minutes, seconds, and frames: `01:30:12`

Keep in mind that the last number in a three- or four-part entry is a **frame count**, not decimal seconds, so it must be smaller than the project's frame rate.

### When edits take effect

- **Single-line numbers and names** apply as soon as you press **Enter** or leave the field.
- **Checkboxes and routing presets** apply immediately.
- **Multiline text** applies when the text box loses focus: click the timeline or the **Program** preview (buttons do not take focus).
- **[Cue edits](cues-and-midi.md)** save as you work. Choices such as **Hold**, MIDI **Action**, HTTP **Preset** and OSC **Action** apply immediately. Leave the field to commit typed values, including the JSON body. Play, Save and Export also store valid pending edits.
- **Inspector automation table edits** require clicking **Apply curve** *(whereas dragging keyframes directly on the timeline applies as soon as you release the mouse)*.

Moving a clip carries its automation along with it. Left-trimming keeps automation at its place in show time, so the curve value and segment shape at the new start stay seamless. This also applies to looping clips, whose source restarts from **Source in** at the new start. Note that edits and device changes rebuild playback state, so async source positions reset afterward.

---

## Linked video and audio

When you place a video that contains embedded audio onto a picture layer, SimpleAVShow automatically places its audio on the first matching audio track (synchronous for a regular picture layer, async for an async picture layer) and links the two clips together.

- **Timing and looping stay locked together:** Moving, nudging, editing timing, trimming, changing **Loop source** or **Crossfade**, splitting, or deleting either clip updates its linked partner too. Turning **Loop source** off—or typing new **Length** or **Source in** values on a non-looping pair—clamps both clips to the shorter source so sound and picture stay aligned.
- **Properties stay independent:** Select the video clip to adjust picture transforms and opacity; select the audio clip to adjust gain, pan, and volume automation.
- **Separating them:** Select either clip and choose **Edit → Unlink clip** to break the link.

> **Note:** **Copy / Paste** and **Duplicate** only copy the single selected clip and clear its link. To duplicate both video and sound together, copy each clip and verify their alignment.

---

## Copy, duplicate, split, and delete

| Menu action | What it does |
| --- | --- |
| **Edit → Copy clip** | Copies the selected clip to the app's clip clipboard. |
| **Edit → Paste clip at playhead** | Pastes the copied clip at the playhead onto the selected compatible track. |
| **Edit → Duplicate clip** | Places an unlinked copy right after the selected clip (requires open space on picture layers; the show extends if the copy runs past the end). |
| **Edit → Split clip at playhead** | Cuts the selected non-looping clip when the playhead sits strictly inside it. You can also right-click any clip under the playhead and choose **Split at playhead**, or press **Ctrl+B** (**Command+B** on macOS). Linked partners split together at the same time, and automation flows seamlessly across the cut. |
| **Edit → Split clips at selected cue** | Cuts every non-looping clip that crosses the selected cue, on all tracks at once, including muted and hidden ones. Select a cue on the timeline or in the **Cues** tab and press **Ctrl+Shift+B** (**Command+Shift+B** on macOS), or right-click its flag on the ruler and choose **Split clips at this cue**. The status bar summarizes how many clips were split and flags any skipped loops or curved fades whose shape changed. One **Undo** reverses the whole split. |
| **Edit → Unlink clip** | Detaches all clips sharing a link. |
| **Edit → Delete selected clip / cue** | Removes the selection (and any linked partners). |

Looping clips—and any clip linked to a looping partner—cannot be split, because loops always wrap back to **Source in**. Splitting at a cue leaves them whole and splits the rest.

Until you change either half, a split audio clip plays straight across the cut just like the original (without a click or level jump). If you edit one half's gain or automation, playback crossfades smoothly across the cut instead. When playback starts exactly on the cut—for example, after **Continue** from a hold there—the second half fades in over 2.5 ms to avoid a click, just like any clip resuming partway. On an async track, a hold or pause before the cut lets the first half run ahead; the second half still begins at its own **Source in**.

---

## Text and picture layers

To add a title or surtitle, select an open picture layer, move the playhead to where it should appear, and click **+ Text**. SimpleAVShow inserts a 10-second clip containing **Your text**. (If an audio track is selected when you click **+ Text**, the clip lands on the first picture layer—select your target layer first to avoid overlaps.)

Current text rendering is intentionally simple: centered, white, word-wrapped **Arial** sized proportionally to your project height. There is no font, color, or alignment picker yet, and system Arial can look slightly different across operating systems. Use **X/Y**, **Scale**, **Opacity**, and automation to place and animate text.

Still images and videos always keep their original aspect ratio and fit inside the project frame before any X/Y or Scale transforms are applied. On the audience display, the project frame itself scales to fit the monitor, adding black bars if the screen's aspect ratio differs.

---

## Automation and fade helpers

Automation lets a clip's volume, pan, position, scale, or opacity change smoothly over time.

![Looping ambience clip with shaped volume automation on the timeline and its keyframe table in the inspector](screenshots/05-audio-automation.png)

Three important rules to understand before drawing curves:
1. **Curves follow show time**, measured in seconds from the clip's **Start**—not from a looping audio file's internal position. During a hold or pause, all curves freeze with show time (even on async tracks whose audio or video keeps running).
2. **A curve replaces the clip's base value** for that property (it does not multiply it). Track volume still multiplies clip volume on top. Clear all points on a curve to return to the clip's base value.
3. **Flat ends:** Before the first keyframe, the clip holds the first keyframe's value; after the last keyframe, it holds the last keyframe's value.

### Edit keyframes directly on the timeline

Any clip with automation draws its **Volume** curve (audio) or **Opacity** curve (picture) right on the clip. Whichever clip you select displays the property currently chosen in the inspector—drawn as a dashed line at its base value if it has no keyframes yet.

1. Select a clip and pick a property under **Automation** in the inspector (**Volume** or **Pan** for audio; **Position X**, **Position Y**, **Scale**, or **Opacity** for picture).
2. Click the automation curve (the gold line on the clip, or the dashed base line when no keyframes exist yet) to add a keyframe, and drag it into place. A live readout shows clip-relative seconds and value as you drag.
3. Release the mouse to commit the change immediately as one undo step—no **Apply curve** button needed.

![Dragging a Volume keyframe on the timeline to 10 seconds and value 0.75](screenshots/12-timeline-keyframes.png)

| Mouse gesture | Effect |
| --- | --- |
| **Click the selected clip's line** | Adds a new keyframe and lets you drag it right away. |
| **Drag a keyframe point** | Moves it in time and value, constrained between neighboring points and inside the clip (respects **Snap**). Hold **Shift** to lock time and adjust value only. |
| **Double-click a point** | Deletes that keyframe. |
| **Alt / Option-drag a segment** | Bends the segment between two points. Dragging up bows the curve upward; bending a Linear or Hold segment converts it to **Curve**. |
| **Right-click a point** | Delete the point or pick the shape of the segment leading to the next point. |
| **Right-click a segment** | Pick that segment's shape, or choose **Reset bend** to straighten a Curve or S-curve. |

You can even grab a visible point on an unselected clip to select and drag it in one motion. To move or trim the clip itself instead of editing its curve, grab away from the points and line (zoom in if points are crowded).

### Segment shapes

Every keyframe controls the shape of the segment running from itself to the **next** keyframe (so the final keyframe's shape and bend have no effect):

| Shape | How it moves |
| --- | --- |
| **Linear** | Constant straight-line change. |
| **Hold** | Stays flat at the keyframe's value, then steps abruptly at the next keyframe. |
| **Curve** | Exponential-style bend. Positive bend moves fast at first and eases in (great for natural audio fade-outs); negative bend starts gently and accelerates. |
| **S-curve** | Smooth ease-out and ease-in at both ends with positive bend; negative bend moves quickly at both ends and lingers in the middle. |

**Bend** ranges from **−1** to **+1** (`0` is straight). Switching a segment to **Curve** or **S-curve** from the timeline right-click menu nudges a `0` bend to `0.5` so you see the curve immediately; switching to **Linear** or **Hold** resets bend to `0`.

### Precision editing in the inspector table

For exact numbers, scroll to **Automation** in the inspector:

![Complete inspector automation controls showing Time, Value, Shape, Bend, Apply curve, and fade helpers](screenshots/11-automation-controls.png)

1. Choose the property you want to edit.
2. Position the playhead where you want a keyframe and click **+** next to the property menu to insert a row at the current interpolated value (clamped inside the clip).
3. Edit **Time (s)**, **Value**, **Shape**, and **Bend**. Note that table times are **clip-relative seconds** (not timecode) and always use a period (`.`) for decimals.
4. Select a row and click **−** to remove it.
5. Click **Apply curve** to commit the whole table as a single undo step. *(Always click **Apply curve** before switching clips, changing properties, or dragging points on the timeline.)*

### One-click fade helpers

Both helpers apply immediately as undoable edits:

- **Fade in:** Replaces the clip's **Volume** curve (audio) or **Opacity** curve (picture) with a 2-second linear fade from `0` up to the clip's base value (shortened automatically if the clip is under 2 seconds).
- **After hold:** Finds the next hold cue inside the selected clip at or after the playhead, keeps any earlier keyframes intact, anchors the current value at the hold, and ramps smoothly to `0` over 4 seconds after the hold (shortened if the clip ends sooner). While the show waits at the hold, the level stays steady; as soon as the operator presses **Continue**, the fade begins.

> **Tip for picture crossfades:** Place the outgoing image on **Background** and the incoming image overlapping it on **Overlay**, then fade **Overlay**'s opacity from `0` to `1`. Scrub the start and end of the crossfade to verify both layers look right in **Program**.
