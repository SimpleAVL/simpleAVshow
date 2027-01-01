SimpleAVShow 1.8.0 — native show editor and playback engine

Windows: run SimpleAVShow-windows-x86_64-setup.exe, or extract the entire
       portable ZIP and run SimpleAVShow.exe in the extracted folder.
macOS 15 or newer, Apple Silicon: extract the ZIP, then drag simpleavshow.app
       to Applications. Intel Macs are not a supported target.
Linux: chmod +x SimpleAVShow-*.AppImage, then run it. Built on Ubuntu 24.04
       (x86_64, glibc 2.39 or newer). If FUSE is unavailable, run with
       APPIMAGE_EXTRACT_AND_RUN=1.

The packages include their runtime dependencies. No development SDK is needed.
These builds are unsigned; macOS is ad-hoc signed, without notarization.
Windows and macOS may display their usual downloaded-app security prompts.

Press Play to prepare the remembered audio output, or default speakers on first
use. Choose show equipment in Outputs; selecting a device connects it immediately.
Choose a MIDI destination once if your show sends MIDI cues; Play reconnects it.
Missing remembered devices block playback. Use the track inspector routing
presets for speakers, mono feeds, or silence. Guide and Click start silent.
Use --demo to open the demonstration, or create a fresh project in the editor.
Organize files in Media bins and preview sources in the Source monitor without
moving the show playhead (check the Source output pair before listening to a
private feed). Enable Crossfade on looping audio or video clips to smooth wraps.
File > Export package collects the show and all media into a portable .savpack.
Open it on another computer, then Save to keep an editable project/media folder.
Check audio, MIDI, the program display, SimpleAUHost and grandMA3 in Outputs
on each show computer. A cue can send MIDI, HTTP and OSC together. Review
custom destinations and messages before playing a shared show.

For SimpleAUHost, use the local default or enter the host URL and access token
under Outputs on a trusted LAN. Test connection checks the host. Test HTTP
sends the cue's requests. See docs/cues-and-midi.md for setup and examples.

For grandMA3, match the console IP, UDP port and optional OSC prefix in
Outputs. Enable OSC input and Receive Command on the console. Choose
grandMA3 under OSC in the cue, then enter the cue and sequence numbers.
Test OSC sends the real command. Check the result on the console.

Project > Agent collaboration enables a local MCP connection so an agent can
build the open show alongside you. Copy its connection configuration into your
agent client and allow editing when ready. Agent batches share Undo history and
respect playback and Show mode locks. See docs/agent-collaboration.md.

Rehearse before every performance. Automated transport, media, persistence, and
UI tests pass, but ASIO routing, MIDI equipment, and full shows still require
rehearsal testing on the actual hardware. See docs/hardware-validation.md.

License
-------
SimpleAVShow is free software, licensed under the GNU General Public License,
version 3 or (at your option) any later version. See LICENSE. It comes with
ABSOLUTELY NO WARRANTY.

Source code
-----------
Complete source and build instructions for this version:
https://github.com/SimpleAVL/simpleAVshow (tag matching this release).
Each release also attaches SimpleAVShow-<version>-source.tar.gz.

Third-party components keep their own licenses. The macOS and Linux packages
bundle FFmpeg built with GPL options; Windows bundles an LGPL FFmpeg. The
Windows build includes Steinberg's ASIO SDK 2.3.4 under its GPLv3 option
(licenses/vcpkg/rtaudio). Corresponding sources are available from the
locations below at the versions recorded in licenses/. For three years after
receiving this package, you may also request the complete corresponding source
of any bundled component through the project repository's issue tracker.

Third-party library notices and license texts are included in licenses/.
Qt: https://code.qt.io/cgit/qt/qtbase.git/ (LGPLv3 / GPL options)
FFmpeg: https://ffmpeg.org/download.html (LGPL/GPL, according to build options)
RtAudio: https://github.com/thestk/rtaudio (MIT, additional backend notices)
RtMidi: https://github.com/thestk/rtmidi (MIT)
libarchive: https://www.libarchive.org (BSD, additional dependency notices)
Inno Setup, by Jordan Russell and Martijn Laan, builds the Windows installer:
https://jrsoftware.org/isinfo.php (Inno Setup License)
Linux libraries: distribution source packages corresponding to licenses/.
The Windows manifest, ffmpeg-windows.json, and CI workflow record versions and
build recipes. Windows uses BtbN's LGPL shared FFmpeg SDK:
https://github.com/BtbN/FFmpeg-Builds
The macOS package records Homebrew versions in licenses/homebrew.json.

The bundled shared libraries can be replaced with compatible builds. No signing
key is required: modified macOS bundles can be re-signed ad-hoc with codesign.
