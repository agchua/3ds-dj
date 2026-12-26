# DJ, synth and visualizer for the Nintendo 3DS: design
Shared rules for every module. Interfaces: `core/dj.h` (frozen) and `core/viz.h`.
- Own code only, C11 with GNU extensions, freestanding: in `core/` include nothing but `dj.h`/`viz.h`; no libc, no libm, no malloc, no printf. Float, never double, in inner loops (the CPU has scalar VFPv2, no NEON). Division and square root are slow (19 cycles): keep them out of per-sample loops.
- Do not copy code from GPL or unlicensed projects. Read documentation (3dbrew, GBATEK) and learn facts from sources, then write your own.
- Memory: big buffers from `arena_alloc` in the module's init; small state static.
- Threads: loader thread (SD card, decoding, analysis), audio thread (`eng_render`), main thread (input, drawing). Only the ring in engine.c and the volatile fields in track_t cross threads.
- Target: Old 3DS, one ARM11 core at 268 MHz = 8190 cycles per audio frame at 32728 Hz. Audio may use half. Budget in cycles per frame: each deck 600 with keylock, each mixer strip 200, both effects 500, synth 1000, sampler 400, master 150. Visuals: about 4 million cycles per picture at 30 pictures a second, for 400x240 (twice that area in 3D).
- No clicks: every gain, filter and jump is smoothed or crossfaded (about 5 ms).
- Tests: `tests/test_<module>.c`, host program that exits non-zero on failure and prints the measured numbers. Build and run ONLY with `python tools/cc.py` (it holds a lock so that this PC runs one job at a time; the PC loses power under load). Keep every run under 60 s. Also compile-check with `python tools/cc.py --arm core/<file>.c`, no warnings.
- No personal music, names or paths of the owner in the repository. Test sounds are generated.
- Only edit the files you own. If an interface cannot work, say so in your result instead of changing dj.h.

## Loading a track (loader.c)
- Two halves with a ring of 64 blocks between them: `loader_poll` reads, decodes and resamples; waveform, analysis and ADPCM are done by whoever holds `job->busy`, the same thread or a second one that calls `loader_help`. On an Old 3DS the thread on the other core (30 % at most) helps this way. The result is the same bit for bit, with or without helper.
- 44.1 and 48 kHz use a table of 1280 filter phases and the nearest one (noise -66 dB); other rates interpolate between 128 phases.
- Converted tracks are stored as .djt in `3ds/dj3/cache` (256 files `00.djt` to `FF.djt`, least recently used is replaced, header written last; 64 files where the free space is unknown, and none that would leave less than 300 MB). The key is made of path, size and the first 512 bytes. Change `KEEP_TAG` when the analysis or the format changes. Off until `loader_keep(true)`; the self-start version does not store.
- A third job without a deck buffer (`BG`) works while no deck loads: it writes blocks to the copy as they are made, through a buffer of 256 blocks. It takes interrupted tracks first (`iq`, at most 4), then the folder of `loader_prepare`. The two analysis states are shared by the three jobs; two converting decks take it from `BG`, which starts its file again later. Costs 260 KB, taken from the sampler (about 4 s of 130 s).
- While PREPARE runs the console refuses to sleep when the lid is closed (`apt_busy`).
- While a track is being converted and a picture takes more than 8 ms, the Old 3DS shows every second blank.
- A deck starts a track that is still being converted with 1 s in hand; after every stall it waits for twice as much, up to 8 s (`deck_t.lead`). While less than 10 s are in hand the Old 3DS redraws the visual less often (`in_hand` in main_ctr.c). `first_play` runs this on a console slowed down three times: `python tests/sim_app/gaps.py <folder>/first_play/sound.wav` must list no breaks.
- Loudness: `gain` (RMS) times `even` (bass counts a quarter, made from the waveform, at most 3 dB). Before 10 s are analysed the gain leans on -5 dB, that of a usual record. A deck takes the gain at once when it starts and moves by 3 dB a second while it is heard.
- Load times on the simulated console: `python tests/sim_app/run.py loading` and `loading_heavy`; converting ahead: `prepare`, `prepare_mix`, `prepare_lid`, `one_two_one`.

## External synth (added later: engine, mixer, seq, ui and integration must include it)
- `OUT_MIDI`: the mixer treats it like OUT_SYNC without pulses (left = mono music, right = silent), then the engine calls `midi_render`, which writes the data signal to the right channel. The recording and the visuals still get the plain stereo master.
- The engine calls `midi_init`, `midi_route` for C_MIDI, `midi_run` once per block next to `seq_run`, `midi_panic` on C_PANIC. Every note that goes to `syn_note` also goes to `midi_note`; when `midi_local(part)` is false the internal voice stays silent.
- `C_EXT` (page FM-1) calls `midi_ext`: a table of waiting controller values, newest wins, sent in the gaps between notes. The bridge passes them on and adds the F7 of a voice parameter. New settings go to the end of `cfg_t`, so older files still load and older versions can read newer files.
- UI: output mode "MIDI cable" in Settings with a one-line explanation, and per synth part an "External" choice (off, channel 1-16, external only).

## Pocket sampler functions (punch.c, listen.c, seq.c, sampler.c)
- Step locks live in spare bytes of `seq_cell`; the encoding is described at the top of `seq.c`. `C_SEQ_LOCK` sets them, `smp_hit` and `syn_lock` receive them.
- The chain holds 128 entries of five pattern numbers and a bar count. Effects are stored per step with the PADS pattern. Song files are version 3; versions 1 and 2 still load.
- `punch.c` keeps the last 2 seconds of the synth and pad buses (1 MB) and plays them back with moving read positions and 128-frame crossfades. 6/8 and retrigger are done in the sequencer.
- `listen.c` finds onsets in the microphone signal and fits a line through them; the engine slews its own clock towards it and never jumps.

## Beat machine functions (sampler.c, kits.c, seq.c, fx.c, ui_play.c)
- Pads are numbered bank * 16 + 0..15. A pattern has 16 pad lanes; a map gives the pad of each lane, so 128 pads cost no more cells than 16.
- A cell has a small time offset (1/126 step x 2, bit 0 = exactly on the grid). `C_LOOSE` scales it when it plays, so timing can be changed afterwards.
- Knob recording: up to 48 lanes of one value per step, for parts, pads and effects; `seq_knob` in, `eng_auto` out.
- Recall: the engine writes the master into a ring all the time. `C_RECALL` copies from the last bar line back.
- Warp: overlapping pieces, placed so that hits are never cut or doubled. No Fourier transform, so sustained chords sound rougher than drums.
- Kits are calculated on the loader thread by `kit_render` from tables, one pad after the other.
- Memory: the sampler takes what is left, but leaves 11.5 MB for the visuals prepared in advance (`viz_threads`). About 60 MB on an Old 3DS: 132 s of mono samples, 20 s of recall.
- Load with two tracks, four warped loops, the pattern, two effects and note repeat on the simulated Old 3DS: `python tests/sim_app/run.py mpc`.

## Flash safety (all visuals)
At most 3 flashes a second, over the whole picture and in every eighth of it (4 x 2 tiles). A flash is a pair of opposite luminance changes of 10 % or more where the darker one is below 0.8. No full-screen beat strobes: move, grow or recolour instead. `tests/flash.c` measures it.
