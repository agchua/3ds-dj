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

## External synth (added later: engine, mixer, seq, ui and integration must include it)
- `OUT_MIDI`: the mixer treats it like OUT_SYNC without pulses (left = mono music, right = silent), then the engine calls `midi_render`, which writes the data signal to the right channel. The recording and the visuals still get the plain stereo master.
- The engine calls `midi_init`, `midi_route` for C_MIDI, `midi_run` once per block next to `seq_run`, `midi_panic` on C_PANIC. Every note that goes to `syn_note` also goes to `midi_note`; when `midi_local(part)` is false the internal voice stays silent.
- UI: output mode "MIDI cable" in Settings with a one-line explanation, and per synth part an "External" choice (off, channel 1-16, external only).

## Pocket sampler functions (punch.c, listen.c, seq.c, sampler.c)
- Step locks live in spare bytes of `seq_cell`; the encoding is described at the top of `seq.c`. `C_SEQ_LOCK` sets them, `smp_hit` and `syn_lock` receive them.
- The chain holds 128 entries of five pattern numbers and a bar count. Effects are stored per step with the PADS pattern. Song files are version 2; version 1 still loads.
- `punch.c` keeps the last 2 seconds of the synth and pad buses (1 MB) and plays them back with moving read positions and 128-frame crossfades. 6/8 and retrigger are done in the sequencer.
- `listen.c` finds onsets in the microphone signal and fits a line through them; the engine slews its own clock towards it and never jumps.

## Flash safety (all visuals)
At most 3 flashes a second, over the whole picture and in every eighth of it (4 x 2 tiles). A flash is a pair of opposite luminance changes of 10 % or more where the darker one is below 0.8. No full-screen beat strobes: move, grow or recolour instead. `tests/flash.c` measures it.
