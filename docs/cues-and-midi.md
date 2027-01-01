# 4. Cues, MIDI, HTTP and OSC

[Manual contents](README.md) · Previous: [3. Audio and outputs](audio-and-outputs.md) · Next: [5. Running a show](running-a-show.md)

A cue can pause for a performer and trigger any combination of MIDI, HTTP and OSC. A single **Continue** can switch a keyboard to Program 5, set SimpleAUHost to F♯ minor and jump to cue 4.5 in sequence 6 on grandMA3.

![The first demo hold edited to send MIDI, a SimpleAUHost key change and a grandMA3 lighting cue after Continue](screenshots/06-midi-cue.png)

## Create a hold or timed cue

1. Click **Stop All** and leave **Show mode**. Position the playhead and click **+ Cue** above the timeline.
2. Give the cue a name the operator can act on, such as *Wait for the actor*. Adjust **Time** in seconds or `HH:MM:SS:FF`.
3. Leave **Hold until Space** checked to wait for **Space** or **Continue**. Uncheck it to send the cue without stopping playback.
4. Choose **Send** once for all outputs. Scroll down the inspector to choose a [MIDI action](#build-midi-messages-with-the-guided-editor), [SimpleAUHost](#control-simpleauhost), [custom JSON](#send-custom-json), [grandMA3](#trigger-grandma3) or [custom OSC](#send-custom-osc).

Each output is independent. Choose **No message** under MIDI or OSC, or **No request** under HTTP, to clear that output. An OSC-only or HTTP-only show needs no MIDI port. With all outputs off, the cue is a hold or a bookmark.

Checkboxes and dropdowns save to the cue immediately. Press **Enter** or leave a single-line field to commit typed values. In **JSON body**, **Enter** inserts a line break and **Tab** leaves the field. **Play**, **Save** and **Export** also commit valid edits. Each change can be undone.

### Cue symbols

The timeline, the **Cues** tab, the **Next** readout and the [phone remote](remote-control.md#jump-between-cues) use the same symbols. The symbol and color show whether a cue holds. The fill shows whether it sends anything.

![Four cue flags on the timeline: solid amber pause, outlined amber pause, solid blue play and outlined blue play](screenshots/06-cue-symbols.png)

| Symbol | Holds | Sends MIDI, HTTP or OSC |
| --- | --- | --- |
| Solid amber flag with a pause symbol | Yes | Yes |
| Outlined amber flag with a pause symbol | Yes | No |
| Solid blue flag with a play symbol | No | Yes |
| Outlined blue flag with a play symbol | No | No |

On the timeline, the left edge of the flag marks the cue's exact time. Point at a flag to see what the cue does and which outputs it uses. Cues at the same time share one flag position, which shows a hold if any of them holds and a solid symbol if any of them sends. Tooltips and screen-reader announcements list every cue stacked at that time together.

### Navigating and managing cues

- Click a flag on the timeline or an entry in the **Cues** tab to select it.
- Drag a flag (or press **Alt+Left / Right**, or **Option+Left / Right** on macOS) to adjust its time.
- Double-click a cue in the **Cues** tab to seek straight to it in edit mode.
- Use **Playback → Previous cue** (**Ctrl+Left** / **Command+Left**) and **Next cue** (**Ctrl+Right** / **Command+Right**) in edit mode to step between cues, or jump to any cue from the [Phone remote](remote-control.md#jump-between-cues).
- Right-click a flag and choose **Split clips at this cue** (or select it and press **Ctrl+Shift+B** / **Command+Shift+B**) to [cut every clip that crosses it](editing-a-show.md#copy-duplicate-split-and-delete).
- Select a cue and press **Delete** or **Backspace** (outside editing fields) to remove it.

---

## Choose when the outputs fire

| **Send** setting | On a Hold cue | On a non-hold (timed) cue |
| --- | --- | --- |
| **At this cue** | Fires once on arrival, right before holding. | Fires once as playback crosses the cue. |
| **After continuing the hold** | Fires once when the operator presses **Continue**. | Not available (timed cues always fire on arrival). |

SimpleAVShow schedules all three outputs at the same show frame. Each runs independently, so a slow HTTP response won't hold up the lighting cue. The time each device takes to respond can differ.

- **Seeking alone sends nothing.** If you land on a cue while stopped, pressing **Play** fires its arrival actions. A seek during playback continues playing from the new position. Going back rearms cues for another pass.
- **Cues at the same time form a group.** All arrival actions fire, any hold in the group pauses the show, and **Continue** triggers the group's remaining actions.
- **Stop All** cancels pending requests and future cues. It cannot reverse a message or request that a receiver has already acted on.

---

## Trigger grandMA3

1. On the console or grandMA3 onPC, open **In & Out → OSC**. Turn on **Enable Input**. On the receiving line, select **UDP** and set **Receive Command** to **Yes**. This setting is independent of **Receive**. Check the interface, port and prefix. Use a trusted show network because this input can execute console commands. See [MA Lighting's OSC settings](https://help.malighting.com/grandMA3/2.5/HTML/remote_inputs_osc.html).
2. In the SimpleAVShow cue inspector choose **OSC → grandMA3 · Goto cue**, then **Console…**. This opens **Outputs → grandMA3 · OSC**.
3. Enter the console's IP address and UDP port. The defaults are `127.0.0.1` for onPC on this computer and port `8000`. Leave **Prefix** empty for `/cmd`. If the receiving line uses `gma3`, enter `gma3` to send to `/gma3/cmd`. Click **Apply connection** after changes, then close Outputs.
4. Check **Cue** and **Sequence** and edit them if needed. Cue numbers can range from `0.001` to `999999.999`. Use a decimal point and up to three decimal places. Sequence is a positive whole number. Check the preview below the fields.
5. When it's safe to change the lights, click **Test OSC**. Check the active cue on the console. To rehearse the timing, play from just before the cue and press **Continue** if you chose **After continuing the hold**.

**Adding several lighting cues?** Click **+ Cue** and choose **grandMA3 · Goto cue** on each new cue. SimpleAVShow finds the previous grandMA3 preset in the **Cues** list, keeps its sequence and adds one to its cue number. For example, `4.5` in sequence `6` becomes `5.5` in sequence `6`, even with other kinds of cues in between. You can override either field. Existing cues keep their numbers.

The first preset starts at cue `1` in sequence `1`. If adding one would exceed the maximum, enter a cue number manually. New cues leave OSC off until you choose an action.

![grandMA3 settings with an example console IP address, port 8000 and prefix gma3](screenshots/06-grandma3.png)

For cue `4.5` in sequence `6`, the preset sends one string argument, `Goto Cue 4.5 Sequence 6`. The console uses the specified sequence even if a different one is selected. See MA Lighting's [OSC setup](https://help.malighting.com/grandMA3/2.5/HTML/osc_qlab.html), [cue numbers](https://help.malighting.com/grandMA3/2.4/HTML/cue_store.html) and [playback syntax](https://help.malighting.com/grandMA3/2.5/HTML/cue_playback.html).

![grandMA3 preset showing cue 4.5, sequence 6 and the outgoing command](screenshots/06-osc-goto.png)

The cue and sequence travel with the show. The IP address, port and prefix apply to every grandMA3 preset on this computer. Set them once when you move to another machine or venue.

## Send custom OSC

Choose **OSC → Custom OSC**. Enter the receiver's numeric **IP address**, **UDP port** and **Address**. Use one literal OSC path starting with `/`, such as `/scene/go`. Leave **Arguments** blank for an address-only trigger or separate values with spaces. The preview shows the [OSC type tags](https://opensoundcontrol.stanford.edu/spec-1_0.html).

| Arguments | What the receiver gets |
| --- | --- |
| `7` | One 32-bit integer (`,i`) |
| `1.0` | One 32-bit float (`,f`) |
| `"Front wash"` | One string (`,s`). Use double quotes around text. |
| `7 0.5 "Front wash"` | An integer, a float and a string (`,ifs`) |
| `true false` | Two boolean tags (`,TF`) if supported by the receiver |

![Custom OSC address and mixed arguments with the resulting type tags](screenshots/06-osc-custom.png)

One cue sends one OSC message. For more messages at the same time, place multiple cues at the same position. UDP can lose or reorder packets. SimpleAVShow sends each message once without retries. A successful send confirms only that the local system accepted the packet.

**Test OSC sends the real message** with playback stopped and Show mode off. It leaves MIDI, HTTP and the playhead alone. Invalid entries disable testing. Until you correct them, playback keeps the last saved OSC action shown in **Cues**.

**Check shared shows before playing.** Custom OSC destinations and arguments are stored in the show and visible to connected agents. Opening a show, editing a cue and running preflight send no OSC messages.

---

## Control SimpleAUHost

All **SimpleAUHost** presets use one connection on the computer running SimpleAVShow. You can move a show from your rehearsal Mac to a show PC and change the destination once for every cue.

**On the same Mac**, check **Setup → Companion** in SimpleAUHost for **Listening**. The default `http://127.0.0.1:52719` works without a token. To return to it after using a remote host, click **Use local** and **Apply connection**.

### Connect over a LAN

1. In SimpleAUHost 1.7 or later, go to **Setup → Companion** and enable **Allow access from other computers**. Under **Available on**, select the network shared with the show computer. Check for **Listening**.
2. In SimpleAVShow, stop playback, leave Show mode and open **Outputs → SimpleAUHost · Tune presets**. The **Host…** button in a SimpleAUHost cue takes you straight there.
3. Enter the Mac's selected IP address or base URL in **Host URL**. For example, entering `192.0.2.34` gives `http://192.0.2.34:52719`. Use your Mac's actual address. Leave off the API path.
4. Paste the **Access token** from SimpleAUHost without a `Bearer` prefix. SimpleAVShow adds the authorization header to every preset request. Use a trusted production network because plain HTTP exposes the token to anyone who can capture traffic.
5. Click **Test connection** to check the address and token without changing the key. Once connected, click **Apply connection**. Closing Outputs discards unapplied changes.

![The SimpleAUHost connection in Outputs with an example LAN address and a masked token](screenshots/06-simpleauhost.png)

The URL is remembered on this computer. By default, paste the token again after restarting SimpleAVShow. To retain it, check **Remember token** before applying. This uses macOS Keychain, Windows Credential Manager or a supported Linux keyring. Neither the connection nor its token travels in the show or package. Changing the host address clears the token field. After **Reset…** in SimpleAUHost, paste the replacement token on each show computer.

### Change the key with a cue

For audible tuning, enable a track with a supported tuner, such as Simple Live Tune or Waves Tune Real-Time, and run the host's audio engine.

Select **HTTP → SimpleAUHost** and choose a preset. To follow the example above, select **Set key now**, **Root → F♯**, and **Scale → Minor**. Set **MIDI → Select a program**, **Channel → 1**, **Program → 5** and **Send → After continuing the hold**. Connect the MIDI device in **Outputs**. Rehearse from just before the hold. The patch and key should stay unchanged until you press **Continue**.

| Preset | What happens when the cue fires |
| --- | --- |
| **Set key now** | Stages a root and a Major, Minor or Chromatic scale. Applies it only if staging succeeds. |
| **Stage key only** | Prepares the root and scale. Use a later cue to apply them. |
| **Apply staged key** | Applies the key currently staged in SimpleAUHost. |
| **Tune on**, **Tune off**, **Toggle tune** | Enables, bypasses or toggles the recognized tuners. Use an explicit on or off state for repeatable rehearsals. |
| **Panic · Chromatic** | Immediately switches active tuners to Chromatic. |
| **Next song**, **Previous song** | Steps through the host's setlist and applies the selected song's key. Stops at either end of the list. |
| **Stage scale**, **Stage note**, **Stage accidental** | Changes one part of the staged key. The accidental must be valid for the staged note. Follow with **Apply staged key** when ready. |

Tune cues run in timeline order so a second key change cannot interrupt the first between stage and apply. Hover over the HTTP hint to inspect the outgoing POSTs. Switching **Set key now** to **Custom JSON** reveals both steps. Editing a step's URL, method or JSON turns that step into a custom request with a fixed destination. Custom requests never receive the SimpleAUHost token, even at the same address.

## Send custom JSON

1. Choose **HTTP → Custom JSON**. Select **POST**, **PUT** or **PATCH**.
2. Enter the receiver's full **URL**, including `http://` or `https://`. Leave out embedded usernames, passwords and URL fragments.
3. Enter one valid JSON value in **JSON body**. Use `{}` for an empty object. For example, a lighting controller might accept `{"scene":4,"fadeMs":600}`. SimpleAVShow sends UTF-8 JSON with `Content-Type: application/json`.
4. To chain actions, click **Add request** and choose another preset or enter another request. Use **Step** to inspect each action. Choose **Remove this request** to delete the selected step, or **No request** to remove the last one.

![Custom JSON request with a lighting scene and a fade duration](screenshots/06-http-json.png)

An incomplete URL or invalid JSON disables **Test HTTP**. Correct the inline warning before leaving the cue. Until then, playback uses the last valid HTTP settings shown in **Cues**.

### Test and troubleshoot HTTP

With playback stopped and Show mode off, **Test HTTP** sends the cue's entire HTTP sequence immediately. It leaves MIDI, OSC and the playhead alone.

Each request needs a 2xx response before the next request in that cue can run. A network error, redirect, non-2xx response or three-second timeout ends that sequence and reports the problem in the status bar. Playback, MIDI and OSC keep going. SimpleAVShow does not follow redirects or schedule retries. Check the receiver's state before testing again.

> **Review shared shows before pressing Play.** Connected agents can read custom URLs and JSON bodies saved in the project. Keep secrets out of shows. A literal `127.0.0.1` always refers to the computer playing the show. SimpleAUHost presets use its configured connection.

---

## Connect a MIDI destination

Open **Outputs** (or click **Device…** right inside the cue inspector) and look under **MIDI · control lights, instruments or other apps**.

1. Plug in your MIDI interface or start your MIDI bridge/receiving software, then click **Refresh devices**.
2. Pick your port under **Send cues to**—selecting a destination connects immediately.
3. Click **Reconnect MIDI device** if you need to retry a port, or choose **No MIDI device** to disconnect.

SimpleAVShow sends to native OS MIDI output ports (including virtual ports and bridges like loopMIDI or IAC). It does not configure the receiving app or console—set up the matching input port and MIDI channel there.

Just like audio outputs, your MIDI destination is remembered by name on this computer and reconnects automatically when you press **Play**. If the remembered port is missing, SimpleAVShow refuses to silently pick a different port. Starting a show that contains MIDI cues requires an available destination; if a MIDI problem happens mid-show while resuming from a hold or pause, SimpleAVShow warns you and lets the rest of the show continue.

---

## Build MIDI messages with the guided editor

Choose an **Action**, fill in the fields that appear, and review the plain-English summary line; the cue saves as you go. Hover over the summary line to inspect the exact outgoing hexadecimal bytes.

| Action | Fields & notes |
| --- | --- |
| **No message** | Disables MIDI. HTTP and OSC stay available. |
| **Play a note** | Channel `1–16`, Note `0–127`, Velocity `1–127` (`0` means note-off). |
| **Stop a note** | Match the Channel and Note of the earlier Note On; Release velocity `0–127`. |
| **Change a control (CC)** | Channel, named or numbered Control `0–127` (includes Volume, Pan, Expression, Sustain, and All notes off), Value `0–127`. |
| **Select a program** | Channel and Program **`1–128`**. *(Standard MIDI transmits zero-based `0–127` on the wire.)* |
| **Note pressure** | Polyphonic aftertouch: Channel, Note, Pressure `0–127`. |
| **Channel pressure** | Channel aftertouch: Channel, Pressure `0–127`. |
| **Pitch bend** | Channel and Bend `−8192…+8191` (`0` is center; pitch range in semitones is set on your receiver). |
| **Raw MIDI / SysEx (advanced)** | One complete message written as space-separated hex bytes. |

> **Watch out for octave naming and Sustain:** SimpleAVShow labels MIDI note 60 as **C4 · 60**, while some synths and DAWs call note 60 **C3**—always check the note number (`0–127`). For Sustain (CC 64), values below `64` are off and `64` or above are on.

### Walkthrough: switch an instrument patch after a stage wait

1. Add a hold cue and name it *"Performer ready"*.
2. Set **Send** to **After continuing the hold**.
3. Set **Action** to **Select a program**, **Channel** `1`, **Program** `5`.
4. Hover the summary to verify the outgoing bytes are `C0 04` (remembering programs are displayed 1–128 and sent 0–127).
5. Play from a few seconds before the cue: arrival holds silently without changing the patch, and pressing **Continue** sends `C0 04` as show time resumes.

### Raw MIDI and SysEx

If your lighting console or hardware expects custom bytes, pick **Raw MIDI / SysEx (advanced)** and enter one complete message separated by spaces:

- `90 3C 64` — Note On, channel 1, note 60, velocity 100
- `80 3C 00` — matching Note Off
- `B0 07 64` — CC 7 (Volume), channel 1, value 100
- `F0 ... F7` — SysEx (must start with `F0`, end with `F7`, and follow your device's protocol)

Enter one message per cue rather than chaining multiple commands. The bytes save when you press Enter or leave the field. Invalid hex, missing bytes, or incomplete SysEx show an inline warning, cannot be test-sent, and are not saved: the cue keeps its previous message until the bytes form one complete message. Any previously saved Note On message with velocity `0` opens in Raw mode to preserve its exact bytes.

---

## Test MIDI cues safely

With playback stopped and Show mode off, click **Test MIDI** to transmit whatever message is currently shown in the cue editor (reconnecting to the remembered MIDI port if needed).

Keep three safety habits in mind:
1. **Test MIDI only transmits.** It sends whatever the editor shows and does not change the cue. Your edits save to the cue as you make them; typed numbers and raw bytes save when you press Enter or leave the field (Play and Save also store them). An incomplete raw message is never saved, so check the summary line before saving the show.
2. **Stop notes you start.** Sending a test Note On won't automatically send a Note Off. Follow up with **Stop a note** on the same channel and note, or hit panic on the receiver.
3. **Stop All does not silence external MIDI gear.** **Stop All** only stops SimpleAVShow's internal audio and future cue scheduling. If your external synths or lighting rig need a blackout or all-notes-off message on abort or at the end of a show, build explicit cleanup cues or keep your receiver's panic button within reach.

> **Timing note:** MIDI cues run on a dedicated worker thread rather than sample-timestamped hardware clocks. Always measure your real bridge and receiver latency during [hardware validation](hardware-validation.md).
