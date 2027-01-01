# 1. Getting started

[Manual contents](README.md) · Next: [2. Editing a show](editing-a-show.md)

This chapter gets SimpleAVShow running on your computer, gives you a quick tour of the interface, walks you through the built-in demonstration, and guides you through building a short show from scratch.

---

## Install and launch

Download the package for your platform from the [Downloads section of the README](../README.md#downloads). Always keep the bundled libraries and third-party notices alongside the app—no extra SDKs or package managers are needed.

| Platform | Steps |
| --- | --- |
| **Windows 11 (x64)** | Run `SimpleAVShow-windows-x86_64-setup.exe` and follow the wizard, then start SimpleAVShow from the Start menu. It installs for your Windows account without administrator rights, and double-clicking a `.savshow` or `.savpack` file opens it. |
| **Windows 11 (x64), portable** | For a USB stick or a computer where nothing may be installed: extract the entire `SimpleAVShow-windows-x86_64-portable.zip` into a folder, then run `SimpleAVShow.exe` in it. Keep the `.exe` together with the other extracted files. |
| **macOS 15+ (Apple Silicon)** | Extract the ZIP and drag `simpleavshow.app` into **Applications**. Intel Macs are not supported. |
| **Linux (x64)** | Make the AppImage executable (`chmod +x`) and run it. Built for Ubuntu 24.04 (glibc 2.39+). If FUSE is unavailable, launch with `APPIMAGE_EXTRACT_AND_RUN=1`. |

> **Note:** Packages are unsigned (macOS builds use ad-hoc signing without notarization), so Windows or macOS may show a standard downloaded-app prompt on first launch (on Windows, choose **More info → Run anyway**). Check the `README.txt` included in your package if needed. To build from source instead, see [CONTRIBUTING.md](https://github.com/SimpleAVL/simpleAVshow/blob/main/CONTRIBUTING.md).

When SimpleAVShow opens, it starts with a fresh, empty project. If an untitled autosave was left behind from an earlier session, it offers to recover it. To open an existing `.savshow` project or `.savpack` package, use **File → Open…** or drop the file straight onto the window. **File → Open recent** lists the last 10 shows and packages you opened or saved.

### Updates

When a new version is out, **Update to …** appears in the top bar. Click it to read what changed, then choose:

- **Install and restart** *(installed on Windows)*: downloads the update, checks it, closes SimpleAVShow (asking about unsaved changes as usual), and opens the new version.
- **Open download page** *(portable ZIP, macOS, Linux)*: opens the release in your browser. Replace your old copy with the new download.
- **Skip this version** hides the notice until the next release; **Later** keeps it.

Shows and settings stay in place. Do not update right before a performance: rehearse with the new version first.

SimpleAVShow asks GitHub for the latest version shortly after it starts and then once a day. The request contains nothing about you or your shows. While a show is running or in **Show mode**, it neither checks nor shows the notice. Without an internet connection nothing happens. To turn this off, clear **Help → Check for updates automatically**; **Help → Check for updates…** still checks on demand.

To remove the installed Windows app, use **Settings → Apps → Installed apps**. Your shows, settings and autosaves stay; the audio cache is deleted.

---

## Tour the workspace

![SimpleAVShow workspace with media library, program preview, inspector, timeline, and transport](screenshots/01-editor-overview.png)

| Area | What it does |
| --- | --- |
| **Top bar** | Shows the show name, resolution, and frame rate (click those to open **Project settings…**), plus buttons for **Outputs**, **Remote**, **Agent**, **Agent chat**, and **Show mode**. Status dots pair with tooltips and screen-reader labels to report connection and lock states. A dot beside the name (and an `*` in the window title) means you have unsaved changes. |
| **Media tab** *(upper left)* | Browse thumbnails and waveforms, [organize bins](editing-a-show.md#organize-media-in-bins), and search or filter by type and usage. Click an item to preview it. Drag it to a track or double-click to place it. |
| **Cues tab** *(upper left)* | Lists holds, MIDI, HTTP and OSC actions in show-time order. Click a [cue](cues-and-midi.md) to select it or double-click to jump there in edit mode. |
| **Program** *(center)* | Live preview of the composed audience picture. Click **Open show output** to put it fullscreen on the audience display (the button switches to **Close show output** and its screen icon turns green while open); click the display menu (**▾**) to pick another display or open output settings. |
| **Source** *(center)* | [Preview the selected file](editing-a-show.md#preview-a-source) with its own Play, Stop, seek, and output controls (or press **Enter** in **Media**). Click **Program** to return to the timeline picture. **Space** still controls the show. |
| **Inspector** *(right)* | Settings for whatever you have selected—a track, a clip, or a cue. The header names the selection type and label in its track color. Fields apply as soon as you leave them. Scroll down to reach automation and lower controls. |
| **Timeline toolbar** | **+ Cue**, **+ Text**, **+ Track**, the **Snap** and **Follow** toggles (highlighted while on), the zoom slider, and the **Zoom to fit** button at the far right. |
| **Timeline** *(lower pane)* | Track headers on the left (drag a header to reorder tracks), clips and cue flags ([color and symbol show what each cue does](cues-and-midi.md#cue-symbols)) in the middle, time ruler across the top, and the playhead line. Scroll horizontally for time and vertically for tracks. |
| **Transport bar** *(bottom)* | **Play / Pause / Continue**, **Stop All**, main timecode clock, playback state, next cue countdown, remaining show time, and system health indicators. |
| **Status bar** *(very bottom)* | Confirms imports and saves, and explains why an edit or action was blocked. Playback warnings also appear directly below the **Program** preview. |

> **Tip:** Drag the dividers between panels to give the preview, inspector, or timeline more breathing room. The window has a minimum size of 1100 × 720; on smaller laptops, collapse unused panel space and scroll inside the inspector.

---

## Run the built-in demonstration

The fastest way to see how holds and async ambience feel is to play the built-in 70-second demo.

1. Choose **File → Open demonstration**. It loads a generated stage backdrop, fading title text, a looping ambient bed, a click track, and three stage holds.
2. Click the **Zoom to fit** button at the right of the timeline toolbar to see the whole 70 seconds at once. **Follow** is on by default so the timeline scrolls with the playhead when zoomed in.
3. Click any empty spot in the timeline (or the **Program** preview) so keyboard focus is outside text fields.
4. Click **Play** or press **Space**. On first launch, SimpleAVShow prepares your system's default audio output; later launches remember whichever device you chose.
5. Watch what happens at **00:00:12:00**: playback pauses itself at the hold cue **Wait for the actor**. The clock and picture freeze, while the ambient bed keeps looping smoothly underneath.
6. Press **Space** or click **Continue**. Show time resumes, and the ambient bed fades out over the next four seconds. Two more holds wait at 38 and 60 seconds.
7. Click **Stop All** when you're done. (If you switched into Show mode, leave it before editing.)

Two details worth noticing in the demo:
- **The Click track is silent on the timeline.** Both of its outputs start set to **Off**. If you preview its original audio in **Source**, check the preview output first.
- **Demo media is generated in memory** and only turns into real PNG and WAV files (stored in a sibling `.media` folder) if you save the project.

If **Play** fails, check the banner under **Program** and the status bar, then see [Connect an audio output](audio-and-outputs.md#connect-an-audio-output) or [Troubleshooting](reference-and-troubleshooting.md#troubleshooting). Remember that if a previously used audio device is unplugged, SimpleAVShow blocks playback on purpose instead of silently switching to your laptop speakers.

---

## Build your first show

Let's put together a short scene with a picture, sound, a title, and a stage hold.

### 1. Configure project settings

Choose **File → New show**, then open **Project → Project settings…**.

![Project settings dialog showing resolution, frame rate, and duration](screenshots/02-project-settings.png)

Set your **Width**, **Height**, **Frames / second**, and **Duration (s)**, then click **OK**. A new show starts at 1920 × 1080, 24 fps, and 60 seconds. It is called **Untitled show** until you save it; after that, the show is named after its file.

- **Pick resolution and frame rate early**, before doing frame-accurate timing.
- **Duration is entered in seconds** here, even though the transport and clip/cue inspectors display `HH:MM:SS:FF` timecode.
- **You don't have to get the duration right up front.** The show grows on its own when you place, move, or trim a clip or cue past the end. Setting a duration shorter than your last clip or cue keeps it at that clip or cue; trim or move items near the end first to shorten the show.
- Audio always runs at **48 kHz**, regardless of your picture frame rate.

### 2. Arrange a simple scene

Every new show starts with six tracks ready to use: **Overlay** and **Background** (picture layers; the upper track is in front), **Main audio** and **Ambience** (async audio), plus **Guide** and **Click** (disconnected/silent by default).

1. Click **+** at the top right of the **Media** list, select an image and an audio file, and wait for preparation to finish.
2. Drag the image from the **Media** tab onto the **Background** track at the start of the show.
3. Drag the audio file onto **Main audio** where you want it to begin.
4. Click the **Overlay** track header, click the timeline ruler where a title should appear, and click **+ Text**.
5. Select the new text clip, replace **Your text** in the inspector, then click the timeline or the **Program** preview to apply it. Adjust its **Start** and **Length** if needed.
6. Click the ruler where you want the show to wait for a performer, then click **+ Cue**. Name it something unmistakable—like *"Wait for performer ready"*—and leave **Hold until Space** checked.
7. Save your work with **File → Save** to create a `.savshow` file.
8. Click the start of the ruler, press **Space**, and practice releasing the hold with **Continue**.

> **Note:** Dropping media or adding text that ends within five seconds of the end—or past it—extends the show to five seconds after the new clip. Moving, trimming, or nudging past the end extends it exactly to the item. Playback stops at the shaded end of the timeline, so check **Project settings…** before rehearsing your ending.

Ready to go deeper? Continue to [Chapter 2: Editing a show](editing-a-show.md) for precision trimming, linked video/audio, and automation curves.
