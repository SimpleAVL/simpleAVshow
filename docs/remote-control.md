# 6. Phone remote

[Manual contents](README.md) · Previous: [5. Running a show](running-a-show.md) · Next: [7. Saving and recovery](saving-and-recovery.md)

The phone remote lets you run playback from any phone or tablet browser on the same local network—no app to install. It displays the live show clock, transport state, next cue, time remaining, a progress bar marked with a tick for every cue (amber for holds; replaced by the full timeline on tablets), active hold name, and any playback warnings. Two large buttons handle **Play / Pause / Continue** and **Stop All**, and outside Show mode you can jump to the previous, next, or any specific cue. You can also turn **Show mode** itself on and off. Tablets also show the [timeline](#follow-and-scrub-the-timeline-on-a-tablet).

---

## Connect a phone or tablet

1. Open **Project → Phone remote…**, or click **Remote** in the top bar.
2. Check **Enable phone remote**.
   - The first time you turn it on, Windows or macOS may ask whether SimpleAVShow can accept incoming network connections—allow it for your show network.
3. Under **Open on the phone**, open one of the listed links in your phone's browser (for example, `http://192.168.1.20:48124/k7m2-x9pq-4hnt/`).
   - Click **Copy link** to copy the first link and send it to your device.
   - If your computer has multiple network interfaces (such as Wi-Fi and Ethernet), SimpleAVShow lists one link per address—use the one on the same network as the phone.
4. Bookmark the page or add it to your phone's home screen. While the page is open, the editor's **Remote** button shows a green dot and reads **Remote · 1** (one phone connected).

> **Good to know:** Your link and port stay the same across restarts so your phone bookmark keeps working. For safety, the remote always starts **off** when you launch SimpleAVShow until you turn it back on. If port `48124` is already taken by another program, pick a different port before enabling.

---

## Run the show from your phone

- **Smart primary button:** The main button mirrors the editor—showing **Play** when stopped or paused, **Pause** while playing, and **Continue** at a hold. Every tap sends your *intended action* rather than a blind toggle, so network lag can't invert what you meant: pressing **Pause** a split second after a hold arrives won't accidentally **Continue** past the hold, and double-tapping **Play** won't pause the show.
- **Two-tap Stop All:** Stopping requires **two taps within three seconds**—the first arms the button, the second silences all internal audio and video (including async tracks), matching the double-Escape safeguard in Show mode.
- **Works inside Show mode:** The remote stays active in Show mode just like **Space** and the **Stop All** button, and obeys the exact same safety rules. Like the timeline, cue jumps are locked in Show mode. The remote can never edit, save, or change outputs. If a missing file, audio device, or MIDI port blocks **Play**, both the phone and the editor report the error. The bottom line on the phone briefly confirms each tap or says why it was refused. Every tap is also logged in the editor's status bar along with the phone's IP address.
- **Drop-out protection:** If the phone loses Wi-Fi or the link drops, the page dims, shows **Connection lost**, and disables its buttons until the connection returns.

> **Show-day tip:** Keep the phone plugged in or fully charged, turn off its auto-lock screen timer during the performance, and keep the show computer's keyboard and mouse within easy reach as your primary control.

### Jump between cues

Use these while rehearsing, with Show mode off:

- **Previous / Next** jump to the closest cue before or after the playhead. Each button names the cue it will jump to and sends that exact cue's ID, so a delayed or repeated tap can never overshoot to another cue.
- **Cues** opens the full cue list with times. An amber pause symbol marks a hold and a blue play symbol marks a timed cue. Solid [symbols](cues-and-midi.md#cue-symbols) send an action; outlined ones send nothing. A key at the top of the list explains them. The **MIDI**, **HTTP** and **OSC** badges show which outputs the cue triggers. The remote receives no request details, OSC addresses or arguments. Tap any cue to jump to it, or tap **Start of show** to rewind. The list highlights the upcoming cue and any active hold, and scrolls along with the show. On a tablet or a phone held sideways, it stays open beside the transport.
- **Two taps while running:** While the show is playing, holding, or has async tracks running, a jump needs a second tap within three seconds (enforced on the server too). The first tap locks in the target cue so a cue passing in between cannot change where the second tap jumps. When stopped or paused, one tap is enough.

A jump behaves like a seek in the editor. A stopped or paused show stays parked at the cue until you press **Play**. A playing show continues from there and sends any [MIDI, HTTP and OSC actions](cues-and-midi.md#choose-when-the-outputs-fire) set for arrival immediately.

In **Show mode**, the cue list still follows the show, but jumping is locked. To jump during a performance, turn Show mode off first, on the phone or the computer.

### Follow and scrub the timeline on a tablet

On a tablet-sized screen (at least 700 × 600 pixels, such as an iPad or a laptop browser), the page also shows the timeline: every track with its clips and waveforms, the cues with the same [symbols](cues-and-midi.md#cue-symbols) as on the computer, and the live playhead. It updates automatically whenever you edit the show on the computer.

![Phone remote on a tablet showing the demonstration timeline, cue list with symbols, and transport controls](screenshots/14-remote-tablet.png)

- **Scrub:** While the show is stopped or paused, drag across the timeline to move the playhead, or tap to jump. It snaps to project frames and cues close to your finger, so you can park cleanly on a cue. The program picture on the computer follows.
- **Confirm while running:** While the show is playing, holding, or has async tracks running, dragging only chooses where to jump. A white line marks the spot and a **Tap again** button appears under your finger. Tap it within three seconds to jump, or leave it and the show carries on undisturbed.
- **Zoom and pan:** Pinch with two fingers, or use the **−**, **Fit**, and **+** buttons (which also work without multi-touch gestures). Drag two fingers sideways to pan, and tap **Fit** to see the whole show again. In a desktop browser, scroll to pan and hold **Ctrl** while scrolling to zoom. A zoomed timeline follows the playhead while the show runs.

In **Show mode**, the timeline still follows the show and can be zoomed, but scrubbing is locked. The timeline is hidden on phones and narrow windows, and while the Show mode preflight review is open. The timeline shares the names of your tracks, clips, and cues, but not where media files are stored on disk—only warnings about missing media, during playback or in the Show mode check, can include a file's location.

### Turn Show mode on or off

When Show mode is active, the top button reads **Show mode on** and turns amber. Switching it never interrupts playback; it only locks or unlocks editing and jumping, on the phone and the computer alike.

- **Turning it on** runs the same preflight check as the editor. Anything that needs attention appears in a review panel on the phone (replacing the clock readout while keeping **Play / Pause / Continue** and **Stop All** reachable): tap **Cancel** to fix it, or choose **Enter Show mode anyway**. If a modal dialog is open on the computer, close it first.
- **Turning it off** takes **two taps within three seconds** (the button changes to **Tap to unlock** after the first tap), so a stray touch can't unlock the show. No confirmation appears on the computer, even while the show is running.

---

## Security and network safety

Because the remote uses plain **HTTP** over your local network, **anyone on the same network who has the URL can control playback and turn Show mode off**. Only enable it on a private, trusted show network—never on public or venue-guest Wi-Fi.

- **Revoke an old link:** Click **Change link…** to generate a brand-new URL. Any phone holding the old link immediately shows **This link is no longer valid** until it opens the new one.
- **Shut it off immediately:** Uncheck **Enable phone remote** to stop accepting connections right away.

---

## Troubleshooting the remote

| Problem | What to check |
| --- | --- |
| **Page won't load on the phone** | Make sure the phone is on the **same local network** as the computer—not cellular data or a guest Wi-Fi with client isolation enabled. Confirm the remote is enabled and your OS firewall allows SimpleAVShow. |
| **"No network connection found"** | Connect the computer to Wi-Fi or Ethernet, then reopen the Phone remote dialog. |
| **"Cannot start the phone remote"** | Another program is using the configured port. Uncheck **Enable phone remote**, choose a different port number, re-enable it, and update your phone's bookmark. |
| **Previous, Next, the cue list, and scrubbing don't respond** | Show mode is on (the top button reads **Show mode on** and turns amber). Tap it twice within three seconds to unlock, then jump. |
| **"A dialog is open on the computer. Close it first."** | A modal dialog (such as Project settings, Outputs, or Save) is open on the show computer. Close that dialog before turning Show mode on from the phone. |
| **No timeline on a tablet** | The browser window is smaller than 700 × 600 pixels (for example, in Split View or on a phone). Use the browser full screen or rotate to landscape. |
| **"This link is no longer valid"** | The link was rotated with **Change link…**. Open the new URL shown in the Phone remote dialog. |
