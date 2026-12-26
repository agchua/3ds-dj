# DJ3 user guide
The first version runs on a real Old 3DS. The beat machine functions below (banks, kits, KEEP, CHOP, WARP, REPEAT, long patterns, new effects) were checked on a PC, in the browser build and in an emulator, not on a console yet. Installing is in the [README](../README.md).

## First mix in five steps
1. Put music in `sdmc:/music`, start DJ3, tap **MUSIC**, choose a track, load it on deck A. Load another one on deck B.
2. D-pad **down** plays deck A.
3. Press **X** (sync), then **B** (play). Deck B takes the tempo of A and starts on the beat.
4. Move the crossfader with the circle pad, left to right.
5. Or tap **AUTO DJ** and let it choose and mix by itself.

## Buttons
The D-pad belongs to deck A, the A B X Y buttons to deck B.

| | Deck A | Deck B | with L held (A) or R held (B) |
|---|---|---|---|
| Sync | up | X | hot cue 1 |
| Loop, 4 beats | right | A | faster while held |
| Play, pause | down | B | roll while held |
| Cue | left | Y | slower while held |

| Control | Does |
|---|---|
| Circle pad | left and right: crossfader; up and down: filter. A short brush does nothing; let go near the middle and the crossfader goes to the exact middle |
| Circle pad with L or R | scratch and filter of that deck |
| ZL, ZR (New 3DS) | effect 1 and 2 while held; with L or R: censor |
| SELECT | tap tempo; with L or R: tap the beat grid of that deck |
| START | menu, back |
| In lists | D-pad up and down move, right opens a folder, left goes back up; on MUSIC **Y** loads deck A, **A** deck B, **X** changes the order |

## Pages
| Group | Pages |
|---|---|
| DJ | **DECKS** platters (SCR = scratch), pitch, waveforms, **MIXER** faders, three-band EQ, filter, CUE preview, RECORD, **LOOPS** hot cues, loops, beat jump, rolls, **TRICKS** key lock, key shift, slip, reverse, brake, who leads the tempo, **FX** two effect units with an XY pad; MORE shows the other eight of 16 effects, **MUSIC** files, auto DJ |
| Play | **KEYS** and **XY** play the synths, **SOUND** shapes them, **DRUMS** 16 drum pads, **SAMPLE** 8 banks of 16 sampler pads, **SEQ** step sequencer for all parts, **PUNCH** effects to hold |
| More | **VISUAL** picture for the top screen, **APPS**, **POWER** |
| Settings | **OUTPUT** what the headphone socket carries, **SETUP**, **GRID** repair a wrong beat grid, **CLOCK** tempo without a deck, **MIDI** channels, **FM-1** controls for the M-VAVE FM-1, **HELP** |

- The sampler can take beats from a deck, the microphone, or the whole mix, and cut a take into parts.
- **PANIC** on the OUTPUT page ends every synth note, pad and effect that hangs, stops the sequencer and sets EQ and filters to the middle. The decks play on.
- **Record keys:** SEQ, **REC**, then open KEYS and play. The notes go into the current pattern of the part you play, again and again; REC once more ends it. Forgot REC? SEQ, TOOLS, **KEEP** writes down what you just played.
- **Patterns:** there are 16. On SEQ tap the pattern number (**P1**, "list") to see them all: tap one to go there, **NEW** for the next empty one, **COPY** to go on with a copy, **DELETE** to empty the one you are in. ALL PARTS does this for drums, synths and pads together, ONLY for the part shown. Patterns 1 to 12 start with factory beats; **DELETE ALL** empties all 16.
- Patterns are kept only if you save them: SEQ, **TOOLS** (or the list), SAVE. LOAD brings them back after a restart.
- While **SYNC** is lit the tempo follows the other deck and the pitch fader does nothing. Switch SYNC off and the fader goes on from the tempo you hear.
- If sync sounds wrong, the track's beat grid is wrong: on GRID, tap the tempo and press **BEAT 1** on the first beat of a bar.

## Beat machine functions

- **Banks:** SAMPLE, **BANK A**. 8 banks, A to H, of 16 pads each. One pattern can use 16 different pads from any banks; DJ3 says so if you play one more.
- **Kits:** SAMPLE, **KIT**: 13 built-in kits, put into the bank you see. All are calculated, none are recordings. A kit takes a few seconds to build.
- **Keep what just played:** SAMPLE, choose a pad, **KEEP**. DJ3 always remembers the last 20 seconds of its own sound. 1 to 8 BARS cuts exactly in time, 5 or 10 SEC takes the end as it is. NOTES INTO PATTERN writes what you just played on keys, drums and pads into the pattern, although REC was off.
- **Chop by hand:** SAMPLE, choose a pad, **CHOP**. Tap the picture to add a cut, drag a number to move it, `+` zooms in, dragging beside the numbers scrolls. EQUAL and BY HITS cut by themselves. TAP CUTS plays the sound and you tap CUT NOW in time. MAKE PADS puts up to 64 parts on pads, in the next empty bank or over this one.
- **Stretch a loop to the tempo:** SHAPE, PAGE 3, **WARP**. The button beside it says how many beats the sound lasts. The pitch stays, and PITCH still works. Best for drums and short loops.
- **Loops together:** pads in the same group cut each other off, and loops start in group 1. On SHAPE page 3 give each loop its own group or `off` to hear them together.
- **Level, pan, attack, release:** SHAPE, PAGE 2.
- **Note repeat:** **REPEAT** on DRUMS or SAMPLE, 1/4 to 1/64 and triplets. Hold a pad; with REC on it is written into the pattern. Tap REPEAT again to switch it off.
- **Long patterns:** SEQ, tap the number of steps: up to 128 (8 bars). DOUBLE copies the first half. The button beside it turns the pages.
- **Looser timing:** same box, **TIMING**: 0 % puts recorded notes on the grid, 100 % keeps them as you played them. **CLICK** is a metronome, heard but not recorded.
- **Record knobs:** with the pattern and REC running, turn a knob or fader of a synth, the drums, the pads or the effects. The pattern repeats it. TOOLS, **KNOBS** forgets all of them.
- **Undo:** pads: BANK, KIT, KEEP or CHOP, **UNDO**. Patterns: TOOLS, **UNDO**. One step each; again = forward.
- **More effects:** compressor, drive, chorus, tremolo/pan, wah, ping-pong echo, tape.
- Samples share about two minutes of memory (mono; stereo counts double). A built-in kit takes 8 to 24 seconds of it. When it is full, erase pads you do not need.

## Pocket sampler functions

- **Trim and filter a pad:** SAMPLE, tap the pad, **SHAPE**. START and END cut the take, FILTER to the left removes highs, to the right lows. Double tap a slider to reset it.
- **Play one pad as notes:** SAMPLE, SHAPE, **KEYS**. The 16 pads become 16 pitches of the chosen SCALE; `0` is the take as recorded. With REC on, the notes go into the pattern.
- **Change one step only:** SEQ, hold a step. The sliders PITCH, START and FILTER lock a value for that step; **OWN** removes the lock. Pads have all three, drums pitch and filter, synths filter. Locked steps carry a small white mark.
- **Effects:** PUNCH, hold one of the 15 fields. They act on synths and pads, not on the decks. With REC on they are written into the current pattern of the pads, one per step; ERASE held with REC on removes them.
- **Chain patterns:** SEQ, choose the patterns, **CHAIN**, ADD. Repeat, up to 128 lines of 1 to 8 bars each, then CHAIN IS ON. SONG SAVE in TOOLS stores patterns, chain, effects and pad settings, but not the sounds themselves.
- **Follow another machine:** CLOCK, **LISTEN**. The microphone hears clicks, for example from the sync output of a pocket synth played over a small speaker. Choose how many clicks there are per beat (pocket synths: 2). Wear headphones on the 3DS, or it hears itself. If it sounds early or late, `<` and `>` shift it by 5 ms per tap. It follows clicks, not full songs, and works only while no deck leads.

## Output modes
The console has one stereo socket. On its plug the tip is the left channel, the ring the right one.

| Mode | Left | Right | Cable |
|---|---|---|---|
| **Stereo** | mix | mix | any headphone or aux cable |
| **Split cue** | mix, mono | preview, mono | DJ split cable (one stereo plug to two mono channels): left to the speakers, right to the headphones. Press CUE under the fader on the MIXER page for the channel you want to hear in advance |
| **Sync pulse** | mix, mono | 2 pulses per beat | 3.5 mm stereo plug to two mono plugs: left to the speakers, right to SYNC IN of a Volca, a Pocket Operator (in a mode with sync input) or an EP-133 |
| **MIDI** | mix, mono | data | to the [ESP32-C3 dongle](../bridge/esp32c3/README.md) or the [Pico bridge](../bridge/README.md), stereo cable with 3 contacts |

- **Do not listen to the right channel in the modes Sync pulse and MIDI.** It is loud clicking or buzzing. Connect the cable first, then choose the mode. With nothing plugged in it comes out of the console's own speakers.
- An ordinary Y adapter with two stereo sockets does not separate left from right.
- Sync pulse and MIDI need volume: start at half or more, and turn it up if the other device misses beats.
- Pocket Operators and Volcas expect 2 pulses per beat. On the EP-133, set the sync rate to match.

## Play an M-VAVE FM-1
Needs the [dongle](../bridge/esp32c3/README.md) (or the [Pico bridge](../bridge/README.md)). Checked in a simulation, not on a real FM-1 yet.
1. Dongle on the headphone socket, volume at half or more, OUTPUT on **MIDI**.
2. **FM-1** page, **LINK**: set the same channels as on the synth (GLO page 1; factory: effects on 2), choose firmware 15 or 16, tap **FM PART PLAYS IT**. KEYS, the arpeggiator and the FM track of SEQ now play the synth.
3. To follow the tempo, switch SYNC on at the FM-1: ARP page 2, knob 4, and SEQ page 3, knob 2.

| On the page | Does |
|---|---|
| BANK, -, + | choose one of the 128 voices, A01 to D32 |
| PLAY | pitch bend (springs back), mod wheel, volume and expression (firmware 16), pedal |
| TONE | algorithm, feedback and LFO speed of the voice; RELOAD brings the stored one back |
| FILTER to PHASER | the six effects, on or off with three settings each; SEND sends all of them |
| SILENCE | ends notes that hang |

The synth cannot answer, so the page shows what was sent last. If the effects do not react, the firmware setting in LINK is the first thing to change.

## Prepare music
MP3 and WAV files work directly. You can play a track right after choosing it; the console converts the rest and finds tempo, beats and key meanwhile. The result is kept on the SD card, so the same track loads almost at once the next time. A track started right after its first load waits about a second to get ahead, and the visual moves less often until it is well ahead. If the music still stops, let the track load a little longer before PLAY, or use PREPARE.

**PREPARE** on the MUSIC page does this for a whole folder in advance: open the folder, tap PREPARE, then START. Folders inside it are not included.
- Expect one to two minutes for each song, so use the charger. You can close the lid: the work goes on, and the console sleeps when it is done. You can also play and load tracks meanwhile; a track you load goes first.
- The button shows how far it is. Tap it again to stop; songs that are done stay ready. Songs with a copy say "ready" in the list and show tempo and key.
- If you replace a track before it is fully converted, it is finished in the background, so going back to it is fast too.
- Do not rename or move the files afterwards, or they are converted again.

You can also convert the tracks on the PC, which is faster. Other formats (FLAC, M4A, OGG and more) work only this way:

`python tools/djprep.py "D:/my music" out/music`

This needs Python and ffmpeg. Copy the contents of `out/music` to `sdmc:/music`. Folders are kept, finished tracks are skipped next time.
- A deck holds about 8 minutes. The end of a longer track is cut off, and the player says so.
- Detected keys can be the relative key (D minor shown as F major). Those two mix well anyway.

| On the SD card | |
|---|---|
| `music` or `3ds/dj3/music` | tracks |
| `3ds/dj3/samples` | `01.wav` to `128.wav` for the sampler pads, 16 for each bank |
| `3ds/dj3/samples/rec` | what you recorded or grabbed to the pads, loaded again at the next start |
| `3ds/dj3/rec` | your recordings, WAV |
| `3ds/dj3/cache` | converted copies of up to 256 MP3 and WAV tracks, about 2 MB for each minute of music (a folder of 50 songs takes about 400 MB). 300 MB of the card always stay free. When there is no room for one more, a track you load replaces the oldest copy, and PREPARE stops. You can delete the folder at any time |
| `3ds/dj3/song1.seq` to `song8.seq` | saved patterns. Songs of the older version load; songs saved now do not load in the older version |

Hot cues and grid changes are saved next to the track in a small `.cue3` file. Stop a recording before switching off; after a power cut the last two seconds may be missing.

## First start on a console

- One deck is too quiet: look at the crossfader and the faders on the MIXER page. PLAY tells you when the deck is turned down. Tracks get an equal loudness by themselves; the knob GAIN corrects the rest.
- Hold SELECT while the program starts: a test page checks sound, touch, buttons, SD card and microphone. Let it run about ten seconds.
- The results are saved on the SD card: `3ds/dj3/log.txt` (app) or `3ds/dj3/bootlog.txt` (boot-from-SD version). The last line of `log.txt` after leaving should be `leaving`.
- The folder `3ds/dj3` must exist on the card, or nothing can be saved. The boot-from-SD version does not create it.
- On an Old 3DS some visuals run below 60 pictures a second. The next visual, the ones in sight in the list and the last ones you saw are prepared in advance and appear at once. One picked right after scrolling can need up to about two seconds: the top screen shows its name meanwhile, and the sound, touch and buttons go on. `log.txt` records the longest wait.
