// Frozen interfaces. Every module includes only this file (plus its own private headers). Change nothing here without the integrator.
#pragma once
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
typedef uint8_t u8; typedef uint16_t u16; typedef uint32_t u32; typedef uint64_t u64;
typedef int8_t i8; typedef int16_t i16; typedef int32_t i32; typedef int64_t i64; typedef float f32;

#define SR 32728              // the 3DS sound hardware's own rate; the whole engine runs at it
#define BLK 256               // frames per engine block (7.8 ms); also frames per ADPCM block and per waveform point
#define NDECK 2
#define NPAD 16                     // pads on the screen = one bank
#define NBANK 8
#define NPADS (NPAD * NBANK)        // pad numbers in commands: bank * 16 + 0..15
#define NPART 4               // synth parts: 0 poly, 1 FM, 2 acid bass, 3 drums
#define NSTEP 128                   // steps of a pattern: up to 8 bars
#define NPAT 16               // patterns per part and for the sampler
#define NO_CUE 0xFFFFFFFFu

// ------------------------------------------------------------------ mathx.c : no libm, no libc
f32 mx_sin(f32 turns);        // argument in TURNS (1.0 = full circle), any size below 1e5
f32 mx_cos(f32 turns);
f32 mx_exp2(f32 x); f32 mx_log2(f32 x); f32 mx_pow(f32 a, f32 b); f32 mx_sqrt(f32 x); f32 mx_atan2(f32 y, f32 x); // atan2 returns TURNS, -0.5..0.5
f32 mx_tanh(f32 x);           // smooth soft clip, exact enough for audio
static inline f32 mx_floor(f32 x) { i32 i = (i32)x; f32 r = (f32)i; return r > x ? r - 1 : r; }
f32 mx_db(f32 db);            // decibels to gain
f32 mx_note_hz(f32 midi);     // 69 -> 440
u32 mx_rand(u32 *state); f32 mx_randf(u32 *state); // -1..1
static inline f32 mx_clamp(f32 x, f32 a, f32 b) { return x < a ? a : x > b ? b : x; }
static inline i32 mx_iclamp(i32 x, i32 a, i32 b) { return x < a ? a : x > b ? b : x; }
void *memcpy(void *, const void *, size_t); void *memset(void *, int, size_t); void *memmove(void *, const void *, size_t); int memcmp(const void *, const void *, size_t); size_t strlen(const char *);
int  sx_copy(char *dst, const char *src, int cap);           // always terminates, returns length
int  sx_cmp_nocase(const char *a, const char *b); bool sx_ends(const char *s, const char *suffix_lower);
char *sx_int(char *dst, i32 v); char *sx_fix(char *dst, f32 v, int decimals); // return pointer to the terminator
void *arena_alloc(u32 bytes, u32 align);                     // start-up only, never freed; returns NULL when full; zeroed
void arena_init(void *mem, u32 bytes); u32 arena_left(void);

// ------------------------------------------------------------------ hal: the only door to the machine (platform/ctr, platform/host)
int  hal_open(const char *path, int write);                  // write: 0 read, 1 create/truncate, 2 read+write existing or create. <0 = error
i32  hal_read(int fd, u32 off, void *buf, u32 n);            // bytes read, <0 = error
i32  hal_write(int fd, u32 off, const void *buf, u32 n);
u32  hal_size(int fd); void hal_close(int fd); int hal_mkdir(const char *path); u32 hal_free_mb(void) /*room on the card, 0xFFFFFFFF = unknown*/;
int  hal_list(const char *dir, void (*cb)(void *ctx, const char *name, bool is_dir, u32 size), void *ctx); // UTF-8 names
u64  hal_us(void);
void hal_dmb(void);                                          // memory barrier for data shared between threads
int  hal_mic_start(void); void hal_mic_stop(void); int hal_mic_read(i16 *out, int max); // mono at SR (backend resamples); frames got
typedef struct { u64 id; char name[48]; } hal_app;
int  hal_apps(hal_app *out, int max);                        // installed games/apps for the built-in menu; 0 when the platform cannot
bool hal_app_launch(u64 id); void hal_power(int what /*0 exit/back to system, 1 reboot, 2 power off*/); int hal_battery(void /*0..100, -1 unknown; +1000 when charging*/); bool hal_is_n3ds(void);
// Paths use '/', root "sdmc:/" on the console. Music in sdmc:/music and sdmc:/3ds/dj3/music; app data in sdmc:/3ds/dj3/

// ------------------------------------------------------------------ track in memory. Always IMA ADPCM at SR, stereo, whole track in RAM.
#define ADPCM_BLOCK 264       // per 256 frames: L {i16 predictor, u8 index, u8 0, 128 bytes nibbles low first}, then R the same.
                              // predictor/index = decoder state BEFORE the first nibble; all 256 samples come from nibbles.
typedef struct { u8 peak, low, mid, high; } wave_pt;         // 0..255, one per BLK frames
enum { TRK_EMPTY, TRK_LOADING, TRK_READY, TRK_ERROR };       // LOADING may already be played up to blocks_ready
typedef struct {
  u8 *audio; u32 cap_blocks; volatile u32 blocks_ready;      // written by the loader thread; hal_dmb() before raising blocks_ready
  u32 frames;                                                // expected length; exact once READY
  wave_pt *wave; volatile u32 wave_ready;                    // capacity = cap_blocks
  volatile f32 bpm; volatile i32 beat0;                      // bpm 0 = unknown; beat0 = frame of a downbeat (may be negative)
  volatile u8 key, energy, state;                            // key 0..11 = C..B major, 12..23 = C..B minor, 255 unknown
  f32 gain;                                                  // auto gain to about -14 dBFS RMS, 1 = unity
  f32 even;                                                  // small correction of it for what the ear hears: bass counts less. 0 = not known, as 1
  char title[64], artist[64], path[256], error[48];
  u32 cue[8]; volatile u32 generation;                       // generation changes with every load
} track_t;
// .djt file, little endian, made by tools/djprep on the PC: header (512 bytes), wave_pt[blocks], ADPCM blocks[blocks]
#define DJT_MAGIC 0x31544A44u /* "DJT1" */
typedef struct { u32 magic, version, header_bytes, rate, frames, blocks, wave_off, audio_off; f32 bpm; i32 beat0; u8 key, energy, pad[2]; f32 gain; u32 cue[8]; char title[64], artist[64]; u8 reserved[304]; } djt_header; // 512 bytes
_Static_assert(sizeof(djt_header) == 512, "djt header");

// adpcm.c
typedef struct { i32 pred, index; } adpcm_state;
void adpcm_encode(adpcm_state st[2], const i16 *lr, u8 *block);     // 256 interleaved stereo frames -> 264 bytes
void adpcm_decode(const u8 *block, i16 *lr);                        // the reverse
typedef struct { u32 gen, tag[64]; i16 pcm[64][BLK * 2]; } trk_cache;  // direct mapped, one per deck, audio thread only
void trk_fetch(const track_t *t, trk_cache *c, i32 frame, int n, i16 *lr); // any frame, also <0 or past the end or not loaded yet: silence there
// loader.c (loader thread only, except the *_request functions)
void loader_init(u32 bytes_per_deck);
track_t *loader_track(int deck);
void loader_request(int deck, const char *path);                    // main thread; a newer request cancels an older one
void loader_eject(int deck);
bool loader_poll(void);                                             // do up to about 20 ms of work; false = idle. Loads .djt .wav .mp3, resamples to SR, analyses when not .djt
bool loader_help(void);                                             // optional second thread: takes over a part of loader_poll's work; false = nothing to do
void loader_keep(bool on);                                          // store converted MP3 and WAV files in sdmc:/3ds/dj3/cache (off at the start); stored ones are used in any case
bool loader_converting(void);                                       // an MP3 or WAV is being decoded: the loader could use more computing time
enum { PREP_OFF, PREP_RUN, PREP_DONE, PREP_MANY /*stopped after 250 files*/, PREP_FULL /*card full*/ };
typedef struct { volatile u16 done /*looked at, with the one in work*/, total, made, failed; volatile u8 state; u8 percent; } prep_t;
bool loader_prepare(const char *dir);                               // main thread: convert all MP3 and WAV files of this folder to the card while no deck loads, NULL = stop; false = not possible here
const prep_t *loader_prep(void);
const char *loader_stored(u32 *seq);                                // the file whose copy was finished last; seq counts them
bool loader_copy(const char *path, djt_header *h);                  // head of the converted copy of a file, false = there is none
void loader_save_cues(int deck);                                    // sidecar file "<path>.cue3"; loaded automatically
typedef struct { char name[96]; char path[256]; bool is_dir; } lib_entry;
int  lib_scan(const char *dir, lib_entry *out, int max);            // sorted, folders first, only playable files; ".." first unless root
// mp3.c : own Layer III decoder (MPEG-1/2/2.5, mono/stereo/joint, CBR/VBR, Huffman, bit reservoir, IMDCT, polyphase)
typedef struct { int rate, channels, frame_bytes, samples; } mp3_info;   // samples per channel in this frame
u32  mp3_state_size(void); void mp3_init(void *st);
int  mp3_sync(const u8 *p, int len);                                // offset of the next believable frame header (checks the following one), -1 none
int  mp3_decode(void *st, const u8 *p, int len, i16 *pcm, mp3_info *info); // bytes used (>0), 0 needs more data, <0 bad: skip 1 byte. pcm interleaved, room for 1152*2
// analyze.c : streaming analysis, same code on the console and in djprep
u32  ana_state_size(void); void ana_init(void *st);
void ana_block(void *st, const i16 *lr, wave_pt *out);              // exactly BLK frames; fills one waveform point
void ana_finish(void *st, u32 frames, f32 *bpm, i32 *beat0, u8 *key, u8 *energy, f32 *gain); // may also be called early for a first guess
f32  ana_level(const void *st);                                     // loudness so far, dBFS RMS; -70 = nothing heard yet

// ------------------------------------------------------------------ engine: audio thread. UI talks to it only through eng_cmd().
enum { // op: a, b, f meanings
  C_NONE,
  // deck a
  C_PLAY /*b 0 stop 1 play 2 toggle*/, C_CUE /*b 1 press 0 release: classic cue button*/, C_SEEK /*f frame*/, C_SEEK_REL /*f beats, keeps phase*/,
  C_HOTCUE /*b slot; sets when empty, else jumps*/, C_HOTCUE_CLEAR /*b slot*/, C_LOOP_IN, C_LOOP_OUT, C_LOOP_BEATS /*f beats, 0 = exit*/, C_LOOP_SCALE /*f 0.5 or 2*/, C_LOOP_MOVE /*f beats*/,
  C_ROLL /*f beats, 0 = release: loop roll with slip*/, C_SLIP /*b*/, C_REVERSE /*b*/, C_CENSOR /*b hold: reverse with slip*/, C_SYNC /*b 0 off 1 on 2 toggle*/, C_KEYLOCK /*b*/, C_QUANT /*b*/, C_BRAKE /*f seconds*/, C_SPINUP /*f seconds*/,
  C_TOUCH /*b 1 finger on platter 0 off*/, C_SCRATCH /*f platter speed while touched, 1 = normal*/, C_BEND /*f temporary speed offset, e.g. 0.02*/, C_KEYSHIFT /*f semitones, needs keylock*/, C_GRID_SHIFT /*f frames*/, C_GRID_BPM /*f new bpm*/, C_TAP /*tap tempo sets the track grid*/,
  // parameter: a = channel, b = P_*, f = value
  C_PARAM,
  // fx: a = unit 0 or 1
  C_FX_TYPE /*b FX_*/, C_FX_ON /*b*/, C_FX_ASSIGN /*b bit mask: 1 deck A, 2 deck B, 4 synth, 8 sampler, 16 master*/, C_FX_BEATS /*f*/,
  // synth and sequencer, a = part 0..3, SEQ_PADS = 4 is the sampler
  C_NOTE /*b midi note, f velocity 0..1, 0 = off. drums: b = voice 0..15*/, C_ALLOFF, C_PATCH /*b preset*/, C_ARP /*b mode 0 off,1 up,2 down,3 updown,4 random,5 chord*/, C_SCALE /*a root 0..11, b scale 0..7*/,
  C_SEQ_RUN /*b 0 1 2 toggle*/, C_SEQ_REC /*b*/, C_SEQ_PAT /*a part, b pattern, takes effect at the bar*/, C_SEQ_STEP /*a part, b = step | note<<8 | on<<16, f velocity*/, C_SEQ_CLEAR /*a part*/, C_SEQ_LEN /*a part, b steps*/, C_SEQ_CELL /*a part, b = step | voice<<8 | hits 1..4<<16 | chance 0..7<<20 (7 = always) | accent<<24*/, C_SWING /*f 0..0.6*/,
  // sampler
  C_PAD /*a pad, f velocity, 0 = release; b = semitones + 64: played as a scale, 0 = plain*/, C_PAD_MODE /*a, b 0 one shot 1 gate 2 loop 3 reverse*/, C_PAD_SLICE /*a source pad, b slices: spread over all pads*/, C_PAD_GRAB /*a pad, b deck, f beats: sample from the deck*/, C_PAD_CLEAR,
  C_MIC_REC /*a pad, b 1 start 0 stop*/, C_RESAMPLE /*a pad, b 1 start 0 stop: record the master*/,
  // global
  C_TEMPO /*f bpm, when no deck is master*/, C_MASTER /*a 0,1 deck, -1 auto, -2 internal clock*/, C_NUDGE /*f beats, internal clock*/, C_AUTODJ /*b*/, C_OUTMODE /*b OUT_* */, C_PANIC, C_REC /*b master recording 0 1*/, C_XY /*a 0 deck fx 1 synth, f = x (0..1) ; b = y * 1000*/, C_MIDI /*a part 0..3, b = MIDI channel 1..16, 0 = off, +32 = external only (own voice silent)*/,
  C_SEQ_LOCK /*a part, b = step | voice<<8 | what<<16 (0 pitch, 1 start, 2 filter; +8 = back to its own), f semitones or 0..1*/, C_CHAIN /*a CHAIN_*, b*/, C_PUNCH /*b 1..15 effect while held, 16 erases recorded ones, 0 release*/, C_LISTEN /*b 0 1 2 toggle: tempo from a click heard by the microphone, a pulses per beat 1 2 4, 0 as before*/,
  // sampler, second part
  C_BANK /*a 0..7: the bank that eng_view shows*/, C_KIT /*a bank, b kit of kits.h: made in the background; f 1 = only pads without an own sound*/, C_RECALL /*a pad, b beats up to the last bar line, 0 = the last f seconds: what the master has just played*/,
  C_CHOP /*a index 0..63, b frame from the start of the pad: a cut, sent before C_CHOP_GO*/, C_CHOP_GO /*a source pad, b = number of cuts | first pad<<8*/, C_AUDITION /*a pad, b first frame, f frames, 0 = stop*/, C_PAD_UNDO /*swaps with the pads before the last change*/,
  // sequencer, second part
  C_REPEAT /*b 0 off, 1..8 = 1/4 1/8 1/8T 1/16 1/16T 1/32 1/32T 1/64: held drums and pads*/, C_LOOSE /*f 0 = exactly on the grid .. 1 = as it was played*/, C_SEQ_UNDO /*b 0 swap with the state before the last change, 1 remember the state now*/, C_SEQ_RECALL /*writes the notes just played into the patterns*/, C_CLICK /*b 0 1 2 toggle: metronome, not recorded*/,
  C_EXT /*outside synth in mode OUT_MIDI: a MIDI channel 1..16, b = kind | d1<<8 | d2<<22, see midi_ext*/, C_COUNT
};
enum { CHAIN_ON /*b 0 1 2 toggle*/, CHAIN_ADD /*the patterns of all parts as they are now; b bars, 0 = as long as they are*/, CHAIN_DEL /*b entry*/, CHAIN_CLEAR, CHAIN_BARS /*b entry | bars<<8*/, CHAIN_JUMP /*b entry, at the next bar*/ };
enum { PU_LOOP16 = 1, PU_LOOP12, PU_LOOP32, PU_LOOP64, PU_UNISON, PU_UNILOW, PU_OCTUP, PU_OCTDOWN, PU_STUT4, PU_STUT3, PU_SCRATCH, PU_SCRFAST, PU_SIX /*6/8, in seq.c*/, PU_RETRIG /*in seq.c*/, PU_REVERSE, PU_CLEAR };
enum { OUT_STEREO, OUT_SPLIT_CUE /*L master mono, R headphones mono*/, OUT_SYNC /*L music mono, R 2 pulses per beat for Pocket Operator, Volca, EP-133*/, OUT_MIDI /*L music mono, R MIDI as an audio data signal for the bridge in bridge/, see midi.c*/, OUT_COUNT };
enum { CH_A, CH_B, CH_SYNTH, CH_PADS, CH_MASTER, CH_FX0, CH_FX1, CH_PART0, CH_PART1, CH_PART2, CH_PART3, NCH };
enum { // all 0..1 with 0.5 = neutral where it has a middle, unless noted
  P_GAIN /*trim, 0.5 = 0 dB, 0 = off, 1 = +12 dB*/, P_LOW, P_MID, P_HIGH /*EQ: 0 = kill, 0.5 flat, 1 = +6 dB*/, P_FILTER /*below 0.5 low pass, above high pass*/, P_VOL, P_CUE /*headphone listen 0/1*/,
  P_SPEED /*CH_A/B: natural value, 1 = original speed*/, P_XFADE /*CH_MASTER 0 = A, 1 = B*/, P_XCURVE /*0 smooth .. 1 cut*/, P_CUEMIX, P_CUEVOL,
  P_WET, P_FXA, P_FXB /*fx units*/, P_CUTOFF, P_RESO, P_ENV, P_ATTACK, P_DECAY, P_SUSTAIN, P_RELEASE, P_WAVE, P_DETUNE, P_MOD /*FM depth*/, P_RATIO, P_LFO, P_LFORATE, P_GLIDE, P_DRIVE, P_PSEND /*reserved, no effect: the effects are routed by channel, C_FX_ASSIGN*/, P_COUNT
};
enum { FX_ECHO, FX_REVERB, FX_FLANGER, FX_PHASER, FX_CRUSH, FX_GATE /*beat slicer*/, FX_ROLL /*beat repeat*/, FX_NOISE /*riser*/, FX_RINGMOD, FX_COMP, FX_DRIVE, FX_CHORUS, FX_TREM, FX_WAH, FX_PING, FX_TAPE, FX_COUNT };

typedef struct { // one deck as seen by UI and visuals
  double pos; f32 speed;                 // frame in the track now; real speed now (0 = still, negative = backwards)
  f32 bpm;                               // effective tempo (track bpm * speed setting)
  f32 beat;                              // beats since beat0, fraction = phase
  u8 playing, synced, keylock, slip, looping, reverse, touched, at_cue, quant, is_master, loaded;
  double loop_a, loop_b; u32 cue_main, hot[8]; f32 loop_beats, level, peak;
} deck_view;
typedef struct { // copied under a sequence counter once per block
  deck_view d[NDECK];
  f32 bpm; double beat; u32 bar;         // master clock; beat counts up while running
  u8 seq_run, seq_rec, autodj, recording, mic_rec, outmode, master; i8 armed_pad; u8 step[5], pattern[5], pat_len[5], arp[NPART], patch[NPART], fx_type[2], fx_on[2], fx_assign[2], scale, root;
  f32 fx_beats[2], swing, level[NCH], peak_l, peak_r, limiter_gain, cpu; // cpu: share of real time used by audio, 0..1
  f32 param[NCH][P_COUNT];
  u16 pad_on /*any bank*/, pad_lit, pad_full; u8 bank, bank_full /*bit = bank has sounds*/, bank_kit[NBANK] /*kit + 1*/, kit_busy, pad_undo, pad_mode[NPAD], pad_set[NPAD][12] /*smp_get_set; these four: the chosen bank*/, recall_s /*seconds that C_RECALL can fetch*/, last_pad; i32 last_pos /*frame that this pad plays now, -1 = silent*/; u8 repeat, click, seq_undo, seq_lost /*counts notes that found no room*/, knobs /*recorded knobs in the current patterns*/; f32 loose; u8 punch, chain_on, chain_n, chain_pos, listen /*0 off, 1 searching, 2 locked*/, voices; f32 listen_bpm; u32 rec_frames, xruns;
} eng_view;
void eng_init(void);                                         // after arena_init and loader_init
void eng_cmd(int op, int a, int b, f32 f);                   // UI thread: single producer ring, never blocks
void eng_render(i16 *lr, int frames);                        // audio thread: any multiple of BLK, interleaved stereo
void eng_read(eng_view *out);                                // UI thread: consistent copy
#define TAP_N 2048
void eng_tap(i16 *lr);                                       // UI thread: last TAP_N stereo frames of the master, for visuals
bool eng_background(void);                                   // loader thread: writes the master recording to sdmc:/3ds/dj3/rec, feeds the mic, auto DJ track choice; false = idle
bool seq_used(int part, int pat);                           // UI: is there a note in this pattern?
u32  seq_pattern(int part, int step);                        // UI: note | on<<8 | velocity(0..127)<<16 of the current pattern (drums: bit mask of voices in 0..15; pads: the same for the chosen bank, on = mask != 0)
extern const char *const synth_patch_name[NPART][16];        // NULL ends the list
extern const char *const fx_name[FX_COUNT];

// ------------------------------------------------------------------ engine parts, all audio thread, planar float +-1, n is always BLK
// deck.c
void deck_init(void); void deck_cmd(int d, int op, int b, f32 f); void deck_param_speed(int d, f32 speed);
void deck_sync_clock(f32 master_bpm, double master_beat, int master_deck); // called before deck_render each block; master_deck -1 = internal
void deck_render(int d, f32 *l, f32 *r); void deck_get(int d, deck_view *v);
void deck_grab(int d, f32 beats, i16 *mono, int max, int *got);      // last beats before the playhead (sampler). Copied in pieces by the next deck_render(0) calls: *got = -1 until then, 0 = nothing to grab
// mixer.c : strip = trim, 3 band isolator EQ, sweep filter, volume with smoothing; master = crossfade, limiter, cue bus, output modes
void mix_init(void); void mix_param(int ch, int p, f32 v);
void mix_strip(int ch, f32 *l, f32 *r);                              // in place, after trim/EQ/filter, BEFORE the fader (cue listens here)
f32  mix_fader(int ch);                                              // target fader gain incl. crossfader for CH_A, CH_B, CH_SYNTH, CH_PADS
void mix_begin(void); void mix_add(int ch, const f32 *l, const f32 *r);  // adds to master (faded, smoothed) and cue bus
void mix_bus(f32 **l, f32 **r);                                      // the master bus before limiting, for master fx
void mix_end(i16 *lr, int outmode, const u8 *sync_pulse /*BLK flags*/, i16 *master_lr /*always the plain stereo master, for recording and tap*/);
f32  mix_level(int ch); void mix_peaks(f32 *l, f32 *r, f32 *limiter_gain);
// fx.c
void fx_init(void); void fx_type(int u, int type); void fx_on(int u, bool on); void fx_param(int u, int p, f32 v); void fx_beats(int u, f32 beats);
void fx_run(int u, f32 *l, f32 *r, f32 bpm, double beat);            // in place, wet/dry inside, click free, tails ring out after off
// synth.c
void syn_init(void); void syn_note(int part, int note, f32 vel, int offset /*frame in this block*/); void syn_alloff(int part); void syn_patch(int part, int preset); void syn_param(int part, int p, f32 v);
void syn_render(f32 *l, f32 *r); int syn_voices(void); f32 syn_level(int part);
// sampler.c
void smp_init(void); void smp_pad(int pad, f32 vel, int offset); void smp_cmd(int op, int a, int b, f32 f);
void smp_mic(const i16 *mono, int n); void smp_master(const i16 *lr, int n); // recording inputs, audio thread
void smp_render(f32 *l, f32 *r); void smp_view(eng_view *v);
int  smp_load_dir(const char *dir);                                   // start-up: 01.wav .. 128.wav, the others in alphabetical order in the gaps
// seq.c : 5 tracks (4 parts + pads), clocked by the master beat; calls syn_note / smp_pad with sample accurate offsets
void seq_init(void); void seq_cmd(int op, int a, int b, f32 f); void seq_live(int part, int note, f32 vel); // live notes go through here: arp, scale, record
void seq_run(double beat0, double beats_per_frame, int n); void seq_view(eng_view *v);
int  seq_save(const char *path); int seq_load(const char *path);

// punch.c : effects held with a finger on the instruments (synths, drums, pads), not on the decks
void punch_init(void); void punch_set(int fx /*PU_*, 0 off*/, int offset); void punch_run(f32 *sl, f32 *sr, f32 *pl, f32 *pr, double beat, double beats_per_frame);
// listen.c : tempo and phase from clicks or drum hits heard by the microphone
void listen_reset(int pulses_per_beat); void listen_put(const i16 *mono, int n, i32 now /*engine frames at the end of these samples*/); bool listen_get(f32 *bpm, i32 *pulse_at /*engine frames of the last pulse*/, i32 now);
void syn_lock(int part, f32 cutoff /*0..1 instead of the knob, below 0 = the knob again*/);
// midi.c : notes and clock for an external synth (M-VAVE FM-1 and others) as a data signal on the right output channel
void midi_init(void); void midi_route(int part, int b /*as C_MIDI*/); bool midi_local(int part);   // false = do not play the internal voice
void midi_note(int part, int note, f32 vel, int offset);              // called wherever syn_note is called (vel 0 = off)
void midi_run(double beat0, double beats_per_frame, int n, bool running); // clock 24 per beat, start, stop, continue
void midi_ext(int ch, int kind, int d1, int d2);                      // 0xB0 controller d1 = d2, 0xC0 voice d1, 0xE0 bend d1 = 0..16383, 0xF0 DX7 voice parameter d1 = d2
void midi_panic(void); void midi_render(i16 *lr, int n);              // mode OUT_MIDI only: overwrites the right channel

// ------------------------------------------------------------------ drawing. The surface IS the 3DS frame buffer: RGB565, column major, bottom up.
typedef struct { u16 *px; int w, h; } surf_t;                        // pixel (x,y), y down = px[x*h + (h-1-y)]. top 400x240, bottom 320x240
#define RGB(r,g,b) ((u16)((((r)&0xF8)<<8)|(((g)&0xFC)<<3)|((b)>>3)))
void g_clear(surf_t *s, u16 c); void g_rect(surf_t *s, int x, int y, int w, int h, u16 c); void g_frame(surf_t *s, int x, int y, int w, int h, u16 c);
void g_vline(surf_t *s, int x, int y0, int y1, u16 c);               // the fast direction
void g_line(surf_t *s, int x0, int y0, int x1, int y1, u16 c); void g_disc(surf_t *s, int x, int y, int r, u16 c); void g_ring(surf_t *s, int x, int y, int r, u16 c);
void g_round(surf_t *s, int x, int y, int w, int h, int r, u16 c); u16 g_mix(u16 a, u16 b, int t /*0..32*/);
int  g_text(surf_t *s, int x, int y, const char *str, u16 c, int size /*1 = 6x8, 2 = 12x16, 3 = 18x24*/); int g_textw(const char *str, int size); void g_textc(surf_t *s, int cx, int y, const char *str, u16 c, int size); // everything clips
// ui.c : bottom screen and all input
enum { K_A=1, K_B=2, K_SELECT=4, K_START=8, K_RIGHT=16, K_LEFT=32, K_UP=64, K_DOWN=128, K_R=256, K_L=512, K_X=1024, K_Y=2048, K_ZL=1<<14, K_ZR=1<<15 }; // the console's own bits
typedef struct { u32 held; i16 cx, cy; bool touch; i16 tx, ty; i16 ax, ay, az; f32 slider3d; u64 us; } input_t; // circle pad about +-155; accelerometer raw, 0 when absent
void ui_init(void); void ui_input(const input_t *in);                // every video frame, turns input into eng_cmd
void ui_draw(surf_t *bottom); bool ui_wants_exit(void); int ui_viz_mode(void); int ui_viz_next(int i); // draws only what changed when it can
// viz.c : top screen
void viz_init(void); void viz_threads(void (*boost)(bool)); bool viz_work(bool ahead); void viz_hints(const int *modes, int n); u32 viz_longest(void); int viz_slots(void); bool viz_waiting(void); int viz_total(void);                            // the visuals themselves: viz.h
const char *viz_title(int mode, const char **set, const char **credit);
void viz_draw(surf_t *left, surf_t *right /*NULL when 3D is off*/, const eng_view *v, int mode, f32 depth, u32 frame, u64 us);
