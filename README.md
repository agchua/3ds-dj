# DJ3
DJ player, mixer, synth, sampler, sequencer and light show for the Nintendo 3DS. Software only, written from scratch in C without the usual homebrew libraries.

**State: an earlier version runs on a real Old 3DS. The current one was tested on a PC, in a browser build and in an emulator.** The MIDI bridges have not run on real hardware yet.

## Try it without a console
`python tools/build_page.py` makes `out/player.html` (the whole player with both screens) and `out/viewer.html` (all visuals). After it, `python tools/build_guide.py` makes `out/guide.html`, the animated user guide; `node tests/guide.mjs` checks its lessons.

## Put it on a 3DS (normal app, start with this one)
Needs a console with custom firmware and the Homebrew Launcher.
1. Prepare music on the PC: `python tools/djprep.py "D:/my music" out/music`. This finds tempo, beats and key in advance, so tracks load faster. MP3 and WAV files also work directly.
2. Copy the contents of `release/SD card/` to the SD card (`3ds/dj3/dj3.3dsx`) and the music to `music/`.
3. Start it from the Homebrew Launcher. Sound needs no extra files.
`out/ctr/dj3.cxi` is the same program for a home menu icon: open it in GodMode9, NCCH image options, install.

## Starting straight from the SD card (experimental)
`out/dj3.firm` replaces the console's system until you switch off. Copy it to `sdmc:/luma/payloads/` and hold START while switching on. It only uses the SD card; the build refuses to finish if the code touches the internal memory's controller. **Back up the SD card first, and never install this file to the internal memory.** It cannot start Nintendo games itself: leaving it restarts into the normal system.

## External synths
OUTPUT page: stereo, headphone cue, clock pulses (Volca, Pocket Operator, EP-133), or MIDI over the headphone cable. The FM-1 page controls voices, effects and tone of an M-VAVE FM-1. MIDI needs the small bridge: [ESP32-C3 dongle](bridge/esp32c3/README.md) with a printable case and a mixer that puts the player and an FM-1 on one headphone, or a [Raspberry Pi Pico](bridge/README.md).

## Layout
| Folder | What |
|---|---|
| `core/` | everything that makes sound and pictures; no system calls |
| `platform/ctr` | the app: own start-up code and system calls |
| `platform/bare` | the SD card version with its own drivers |
| `platform/web`, `platform/demo` | browser build, generated demo music |
| `bridge/` | MIDI bridges and dongle case |
| `tools/`, `tests/` | builds, music preparation, film, tests |

Visuals named after Fernando Zobel, H.R. Ocampo, Nena Saguil and Juvenal Sanso are new drawings by code in the spirit of their work, not copies of paintings. No visual shows more than three flashes a second in `tests/flash.mjs`.
