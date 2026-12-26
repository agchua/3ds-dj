// Engine, auto DJ and app_init against simple stand-ins of all other modules (ideal decks, constant signals, a file system in memory).
// python tools/cc.py test_engine.exe tests/test_engine.c core/engine.c core/autodj.c core/app.c core/mathx.c -- 
#include "dj.h"
#include "sampler.h"
#include <stdio.h>
#include <math.h>
#include <stdlib.h>
void app_init(void);
static int fails;
#define CHECK(c, ...) do { if (!(c)) { fails++; printf("FAIL line %d: ", __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)
static double fab(double x) { return x < 0 ? -x : x; }
static i32 nearest(double x) { return (i32)(x < 0 ? x - .5 : x + .5); }

// ------------------------------------------------------------------ hal
typedef struct { char name[256]; u8 *d; u32 n, cap; } file_t;
static file_t fs[64]; static int nfs; static i32 disk_left = 1 << 30; static u64 now_us; 
void hal_dmb(void) { __sync_synchronize(); }
u64 hal_us(void) { return now_us; }
int hal_open(const char *p, int w) { int i = 0; while (i < nfs && sx_cmp_nocase(fs[i].name, p)) i++; if (i == nfs) { if (!w) return -1; sx_copy(fs[nfs++].name, p, 256); } if (w == 1) fs[i].n = 0; return i; }
i32 hal_read(int f, u32 o, void *b, u32 n) { if (o >= fs[f].n) return 0; if (n > fs[f].n - o) n = fs[f].n - o; memcpy(b, fs[f].d + o, n); return (i32)n; }
i32 hal_write(int f, u32 o, const void *b, u32 n) { file_t *x = &fs[f]; if (o + n > x->n && (disk_left -= (i32)(o + n - x->n)) < 0) return -1; if (o + n > x->cap) x->d = realloc(x->d, x->cap = (o + n) * 2); memcpy(x->d + o, b, n); if (o + n > x->n) x->n = o + n; return (i32)n; }
u32 hal_size(int f) { return fs[f].n; } void hal_close(int f) { (void)f; } int hal_mkdir(const char *p) { (void)p; return 0; }
static double click_bpm, click_ph; static i64 mic_rd, mic_fr; static bool mic_open; static i16 mic_v; int hal_mic_start(void) { mic_open = true; return 0; } void hal_mic_stop(void) { mic_open = false; }
int hal_mic_read(i16 *o, int m) { if (click_bpm > 0) { i64 can = mic_fr / 1024 * 1024 - mic_rd; if (can < m) m = can > 0 ? (int)can : 0; for (int i = 0; i < m; i++) { double per = 30.0 * SR / click_bpm, x = fmod((double)mic_rd++ - click_ph + per * 9, per); o[i] = (i16)(x < 200 ? 9000 * exp(-x / 40) * sin(x * 0.7) : 0); } return m; } if (m > 300) m = 300; // clicks arrive in lumps of 1024
  for (int i = 0; i < m; i++) o[i] = mic_v++; return m; }

// ------------------------------------------------------------------ decks: ideal players that follow the clock like a real one
typedef struct { double pos; f32 set, speed, level; bool play, sync; u32 gen; } sdeck; static sdeck D[2]; static track_t T[2]; static f32 cbpm; static double cbeat; static int cmaster;
static int log_op[2048], log_a[2048], nlog;
void deck_init(void) { memset(D, 0, sizeof D); for (int i = 0; i < 2; i++) D[i].set = 1, D[i].level = .5f; }
static void dsync(int d) { if (D[d].gen != T[d].generation) { D[d].gen = T[d].generation; D[d].play = false; D[d].pos = 0; } } // like the real deck: a new track is noticed by the next command or block
void deck_cmd(int d, int op, int b, f32 f) { dsync(d); if (nlog < 2048) log_op[nlog] = op, log_a[nlog++] = b; if (op == C_PLAY) D[d].play = b == 2 ? !D[d].play : b; if (op == C_SEEK) D[d].pos = (double)f; if (op == C_SYNC) D[d].sync = b; }
void deck_param_speed(int d, f32 s) { D[d].set = s; }
void deck_sync_clock(f32 b, double t, int m) { cbpm = b; cbeat = t; cmaster = m; }
static double dbeat(int d) { return (D[d].pos - T[d].beat0) * (double)T[d].bpm / (60.0 * SR); }
static f32 val[4] = { .25f, .125f, .0625f, .03125f };
static void fill(f32 *l, f32 *r, f32 v) { for (int i = 0; i < BLK; i++) l[i] = v, r[i] = -v; }
void deck_render(int d, f32 *l, f32 *r) {
  dsync(d); sdeck *x = &D[d]; x->speed = x->set; if (x->sync && cmaster != d && T[d].bpm > 0) { double e = cbeat - dbeat(d); e -= nearest(e); x->speed = cbpm / T[d].bpm * (1 + mx_clamp((f32)e, -.05f, .05f)); } else if (x->sync) x->speed = cbpm / T[d].bpm;
  bool on = x->play && T[d].state == TRK_READY; if (on) x->pos += (double)x->speed * BLK; if (x->pos >= T[d].frames) x->play = on = false; fill(l, r, on ? val[d] : 0);
}
void deck_get(int d, deck_view *v) { memset(v, 0, sizeof *v); v->pos = D[d].pos; v->playing = D[d].play; v->synced = D[d].sync; v->loaded = T[d].state == TRK_READY; v->speed = D[d].play ? D[d].speed : 0; v->bpm = T[d].bpm * (D[d].play && D[d].sync ? cbpm / T[d].bpm : D[d].set); v->beat = T[d].bpm > 0 ? (f32)dbeat(d) : 0; v->level = D[d].play ? D[d].level : 0; }
void deck_grab(int d, f32 b, i16 *m, int x, int *g) { (void)d; (void)b; (void)m; (void)x; *g = 0; }

// ------------------------------------------------------------------ mixer, effects, synth, sampler, sequencer, midi
static f32 mp[5][P_COUNT], fnow[5], ML[BLK], MR[BLK]; static bool count_mode; static u32 counter; static int pulses, pulse_was;
void mix_init(void) { memset(mp, 0, sizeof mp); } void mix_param(int c, int p, f32 v) { mp[c][p] = v; } void mix_strip(int c, f32 *l, f32 *r) { if (c == CH_MASTER) for (int i = 0; i < BLK; i++) l[i] *= .5f, r[i] *= .5f; }
f32 mix_fader(int c) { f32 x = mp[CH_MASTER][P_XFADE], v = mp[c][P_VOL]; return c == CH_A ? v * mx_cos(x * .25f) : c == CH_B ? v * mx_sin(x * .25f) : v; }
void mix_begin(void) { memset(ML, 0, sizeof ML); memset(MR, 0, sizeof MR); }
void mix_add(int c, const f32 *l, const f32 *r) { f32 g = fnow[c], to = mix_fader(c), k = (to - g) / 160; fnow[c] = to; for (int i = 0; i < BLK; i++) { f32 a = i < 160 ? g + k * i : to; ML[i] += l[i] * a; MR[i] += r[i] * a; } }
void mix_bus(f32 **l, f32 **r) { *l = ML; *r = MR; }
void mix_end(i16 *lr, int m, const u8 *p, i16 *ms) { for (int i = 0; i < BLK; i++) { if (p[i] && !pulse_was) pulses++; pulse_was = p[i]; lr[i * 2] = ms[i * 2] = count_mode ? (i16)counter : (i16)nearest((double)ML[i] * 32767); lr[i * 2 + 1] = ms[i * 2 + 1] = count_mode ? (i16)(counter >> 16) : (i16)nearest((double)MR[i] * 32767); counter++; } (void)m; }
f32 mix_level(int c) { return c; } void mix_peaks(f32 *l, f32 *r, f32 *g) { *l = *r = 0; *g = 1; }
static bool fon[2]; static int late_echo, echo_in[2]; void fx_init(void) { } void fx_type(int u, int t) { (void)u; (void)t; } void fx_on(int u, bool o) { fon[u] = o; } void fx_param(int u, int p, f32 v) { (void)u; (void)p; (void)v; } void fx_beats(int u, f32 b) { (void)u; (void)b; }
void fx_run(int u, f32 *l, f32 *r, f32 bpm, double beat) { (void)bpm; (void)beat; if (late_echo) { if (fon[u]) echo_in[u] = late_echo; else if (echo_in[u] && !--echo_in[u]) l[5] += .1f; return; } if (fon[u]) for (int i = 0; i < BLK; i++) l[i] *= .5f, r[i] *= .5f; }
static f32 synth_v = 0, pad_v = 0; static int notes, offs, midis, midi_runs, midi_starts; static f32 synp[4][P_COUNT];
void syn_init(void) { } void syn_note(int p, int n, f32 v, int o) { (void)p; (void)n; (void)v; (void)o; } void syn_alloff(int p) { (void)p; offs++; } void syn_patch(int p, int n) { (void)p; (void)n; } void syn_param(int p, int q, f32 v) { synp[p][q] = v; } static u32 burn; void syn_render(f32 *l, f32 *r) { fill(l, r, synth_v); now_us += burn; } int syn_voices(void) { return 3; } f32 syn_level(int p) { return p; }
static i16 mic_next; static int mic_got, mic_gaps; static u32 vtick;
void syn_lock(int p, f32 v) { (void)p; (void)v; } void smp_tempo(f32 b) { (void)b; } static u32 rc_back, rc_n; static f32 rc_b; void smp_recall(int p, u32 k, u32 n, f32 b) { (void)p; rc_back = k; rc_n = n; rc_b = b; } static int knobs_seen; void seq_knob(int c, int p, f32 v) { (void)c; (void)p; (void)v; knobs_seen++; } void smp_init(void) { } void smp_pad(int p, f32 v, int o) { (void)p; (void)v; (void)o; } void smp_cmd(int op, int a, int b, f32 f) { (void)op; (void)a; (void)b; (void)f; } void smp_mic(const i16 *m, int n) { for (int i = 0; i < n; i++) { if (mic_got && m[i] != mic_next) mic_gaps++; mic_next = m[i] + 1; mic_got++; } } void smp_master(const i16 *l, int n) { (void)l; (void)n; } void smp_render(f32 *l, f32 *r) { fill(l, r, pad_v); } bool smp_background(void) { return false; } int smp_load_dir(const char *d) { (void)d; return 0; }
void smp_view(eng_view *v) { v->voices = 0; v->pad_full = (u16)vtick; v->param[CH_PART3][P_PSEND] = (f32)(vtick & 0xFFFFF); }
static bool srun; static double send, sjump; static bool sseen;
void seq_init(void) { srun = false; } void seq_cmd(int op, int a, int b, f32 f) { (void)a; (void)f; if (op == C_SEQ_RUN) srun = b == 2 ? !srun : b; } void seq_live(int p, int n, f32 v) { (void)p; (void)n; (void)v; notes++; }
void seq_run(double b, double k, int n) { if (!srun) sseen = false; if (sseen && fab(b - send) > sjump) sjump = fab(b - send); send = b + k * n; sseen = srun; } void seq_view(eng_view *v) { v->seq_run = srun; vtick++; v->swing = (f32)(vtick & 0xFFFFF); }
void midi_init(void) { } void midi_ext(int c, int k, int a, int b) { (void)c; (void)k; (void)a; (void)b; } void midi_route(int p, int b) { (void)p; (void)b; midis++; } void midi_run(double b, double k, int n, bool r) { static bool was; (void)b; (void)k; (void)n; midi_runs++; if (r && !was) midi_starts++; was = r; } void midi_panic(void) { offs++; } void midi_render(i16 *l, int n) { for (int i = 0; i < n; i++) l[i * 2 + 1] = 777; }

// ------------------------------------------------------------------ loader: tracks from .djt headers in the memory file system, wave made up
static struct { char path[256]; int wait, open; } L[2]; static int load_ms = 1500, nloads; static char order[32][256]; static u32 init_bytes; static u32 seq_no, t_loader, t_viz, t_eng, t_ui;
static wave_pt wv[2][80000]; static u32 outro_at;
void loader_init(u32 b) { init_bytes = b; t_loader = ++seq_no; arena_alloc(b, 32); arena_alloc(b, 32); } track_t *loader_track(int d) { return &T[d]; } void loader_eject(int d) { T[d].state = TRK_EMPTY; }
void loader_request(int d, const char *p) { sx_copy(L[d].path, p, 256); L[d].wait = load_ms * SR / BLK / 1000 + 3; L[d].open = 2; if (nloads < 32) sx_copy(order[nloads++], p, 256); }
bool loader_poll(void) { return false; } void loader_save_cues(int d) { (void)d; }
static void loader_tick(void) {
  for (int d = 0; d < 2; d++) if (L[d].wait) {
    L[d].wait--; track_t *t = &T[d]; if (L[d].open && !--L[d].open) { t->generation++; t->state = TRK_LOADING; sx_copy(t->path, L[d].path, 256); if (!t->path[0]) { t->state = TRK_EMPTY; L[d].wait = 0; } }
    if (L[d].wait || !t->path[0]) continue;
    djt_header h; int f = hal_open(L[d].path, 0); if (f < 0 || hal_read(f, 0, &h, sizeof h) != sizeof h) { t->state = TRK_ERROR; continue; }
    t->frames = h.frames; t->bpm = h.bpm; t->beat0 = h.beat0; t->key = h.key; t->energy = h.energy; t->wave = wv[d]; t->wave_ready = h.blocks;
    double fpb = 60.0 * SR / (double)h.bpm; for (u32 i = 0; i < h.blocks; i++) { double b = ((double)i * BLK - h.beat0) / fpb; u8 q = b < 32 || b >= outro_at ? 60 : 200; if (b >= 128 && b < 160) q = 50; wv[d][i] = (wave_pt){ q, q, q, q }; }
    t->state = TRK_READY;
  }
}
int lib_scan(const char *dir, lib_entry *o, int max) { int n = 0; size_t k = strlen(dir); if (n < max) { memset(o, 0, sizeof *o); sx_copy(o->path, "..", 256); o[n++].is_dir = true; } for (int i = 0; i < nfs && n < max; i++) if (strlen(fs[i].name) > k && !memcmp(fs[i].name, dir, k) && sx_ends(fs[i].name, ".djt")) { memset(&o[n], 0, sizeof *o); sx_copy(o[n].path, fs[i].name, 256); n++; } return n; }
void ui_init(void) { t_ui = ++seq_no; } void viz_init(void) { t_viz = ++seq_no; arena_alloc(640 * 1024, 16); }

// ------------------------------------------------------------------ helpers
static i16 out[BLK * 2]; static eng_view v;
static void run(int blocks) { while (blocks--) { loader_tick(); eng_render(out, BLK); now_us += 1000; } eng_read(&v); }
static void set_track(int d, f32 bpm, i32 beat0, f32 sec) { T[d].bpm = bpm; T[d].beat0 = beat0; T[d].frames = (u32)(sec * SR); T[d].state = TRK_READY; D[d].gen = ++T[d].generation; D[d].pos = 0; }
static void reset(void) { static u8 *mem; if (!mem) mem = malloc(4 << 20); arena_init(mem, 4 << 20); eng_init(); sseen = false; sjump = 0; synth_v = pad_v = 0; nlog = 0; }
#define P(c, p, f) eng_cmd(C_PARAM, c, p, f)

static void t_ring(void) {
  reset(); for (int i = 0; i < 600; i++) eng_cmd(C_LOOP_IN, 0, i, 0);
  run(1); int bad = 0; for (int i = 0; i < nlog; i++) bad += log_op[i] != C_LOOP_IN || log_a[i] != i;
  CHECK(nlog == 512 && !bad, "ring: %d commands, %d wrong", nlog, bad); printf("ring: 600 sent at once, %d kept in order\n", nlog);
  for (int op = -1; op <= C_COUNT; op++) for (int a = -3; a < 12; a++) { if (op == C_REC || op == C_AUTODJ) continue; eng_cmd(op, a, a * 7, 1e9f); run(1); } // nonsense values must do no harm
}
static f32 level_of(int m0, int m1) { eng_cmd(C_FX_ASSIGN, 0, m0, 0); eng_cmd(C_FX_ASSIGN, 1, m1, 0); run(4); return out[0] / 32767.0f; }
static void t_fx(void) {
  reset(); set_track(0, 120, 0, 600); set_track(1, 120, 0, 600); for (int c = 0; c < 5; c++) P(c, P_VOL, 1); P(CH_MASTER, P_XFADE, .5f);
  eng_cmd(C_PLAY, 0, 1, 0); eng_cmd(C_PLAY, 1, 1, 0); synth_v = val[2]; pad_v = val[3]; run(4);
  f32 a = .25f * mx_cos(.125f), b = .125f * mx_cos(.125f), s = .0625f, p = .03125f, all = a + b + s + p, e = 0; eng_cmd(C_FX_ON, 0, 1, 0); eng_cmd(C_FX_ON, 1, 1, 0);
  struct { int m0, m1; f32 want; } c[] = { { 0, 0, all }, { 1, 0, all - a / 2 }, { 2, 0, all - b / 2 }, { 4, 8, all - s / 2 - p / 2 }, { 3, 0, all - (a + b) / 2 }, { 15, 0, all / 2 }, { 16, 0, all / 2 }, { 1, 1, all - a * .75f }, { 16, 1, (all - a / 2) / 2 }, { 1, 16, (all - a / 2) / 2 }, { 16, 16, all / 4 }, { 17, 0, all / 2 } };
  for (u32 i = 0; i < sizeof c / sizeof *c; i++) { f32 g = level_of(c[i].m0, c[i].m1), d = g - c[i].want; if (d < 0) d = -d; if (d > e) e = d; CHECK(d < 2e-4f, "fx masks %d/%d: %f instead of %f", c[i].m0, c[i].m1, (double)g, (double)c[i].want); }
  i16 last = out[(BLK - 1) * 2]; int step = 0; for (int k = 0; k < 40; k++) { eng_cmd(C_FX_ASSIGN, k & 1, (k * 7) & 31, 0); if (k % 5 == 0) P(CH_MASTER, P_FILTER, k % 10 ? .5f : .7f); run(1); for (int i = 0; i < BLK; i++) { int d = abs(out[i * 2] - last); if (d > step) step = d; last = out[i * 2]; } }
  CHECK(step < 500, "routing change jumps by %d", step); printf("fx routing: 12 mask pairs, largest error %.6f; largest step between samples while switching routes %d of 32767\n", (double)e, step);
}
static void t_clock(void) {
  reset(); run(1); double b0 = v.beat; run(60 * SR / BLK); double got = v.beat - b0, want = (double)(60 * SR / BLK) * BLK / SR * 2; CHECK(fab(got - want) < 1e-3, "internal clock %f beats, expected %f", got, want);
  set_track(0, 128, 12345, 900); set_track(1, 97, -4000, 900); P(CH_MASTER, P_XFADE, 0); eng_cmd(C_PLAY, 0, 1, 0);
  double worst = 0, prev = v.beat; int lock = -1, jumps = 0; // while nothing plays to the clock it may jump up to a bar forward
  #define STEP(n) for (int i = 0; i < (n); i++) { run(1); if (v.beat - prev > .04) { jumps++; CHECK(v.beat - prev < 4.02 && !v.seq_run, "jump of %f beats", v.beat - prev); prev = v.beat; continue; } double k = (v.beat - prev) / ((double)v.bpm * (double)BLK / (60.0 * SR)); if (fab(k - 1) > worst) worst = fab(k - 1); prev = v.beat; double e = v.beat - (double)v.d[v.master & 1].beat; e -= 4 * nearest(e / 4); if (v.master < 2 && fab(e) < .002) { if (lock < 0) lock = i; } else lock = -1; }
  STEP(3000) CHECK(v.master == 0 && lock >= 0 && v.d[0].is_master, "no lock to deck A"); printf("clock: internal error %.6f beats a minute; locked to the bar of deck A after %.2f s", got - want, lock * BLK / (double)SR);
  eng_cmd(C_PLAY, 1, 1, 0); STEP(500) CHECK(v.master == 0, "silent deck became master"); P(CH_MASTER, P_XFADE, 1); lock = -1; STEP(3000) CHECK(v.master == 1 && lock >= 0, "no hand-over to B: master %d", v.master); printf(", deck B %.2f s after the crossfader", lock * BLK / (double)SR);
  CHECK(worst < .51, "clock speed off by %f", worst); f32 bpmb = v.bpm; CHECK(bpmb == 97, "bpm %f", (double)bpmb);
  eng_cmd(C_SEEK, 1, 0, 9e6f); worst = 0; STEP(1500) CHECK(worst < .51 && lock >= 0, "seek: worst %f", worst);
  eng_cmd(C_SEQ_RUN, 0, 1, 0); run(2); prev = v.beat; worst = 0; eng_cmd(C_SEEK, 1, 0, 3e6f); STEP(2000) CHECK(worst < .045, "with the sequencer running the clock bends by %f", worst); printf("; %d jumps while nobody listened; tempo bend while the sequencer runs %.3f", jumps, worst); CHECK(jumps >= 2 && jumps <= 4, "%d jumps", jumps);
  eng_cmd(C_MASTER, 0, 0, 0); STEP(600) CHECK(v.master == 0, "fixed master"); eng_cmd(C_MASTER, -2, 0, 0); STEP(10) CHECK(v.master == 2, "internal"); eng_cmd(C_TEMPO, 0, 0, 140); run(200); CHECK(v.bpm == 140, "tempo %f", (double)v.bpm);
  CHECK(sjump < 1e-9, "beat jump %g seen by the sequencer", sjump); printf("; largest gap between blocks %.2g beats\n", sjump);
  eng_cmd(C_MASTER, 1, 0, 0); eng_cmd(C_SYNC, 0, 1, 0); run(300); eng_cmd(C_SEQ_RUN, 0, 0, 0); eng_cmd(C_PLAY, 0, 1, 0); run(2); eng_cmd(C_SEEK, 1, 0, (f32)(v.d[1].pos + 60.0 * SR / 97)); run(50); double off = (v.beat - (double)v.d[1].beat) / 4; CHECK(fab(off - nearest(off)) > .1, "test: bars should be apart here"); eng_cmd(C_SEQ_RUN, 0, 1, 0); run(200); double br = (v.beat - (double)v.d[1].beat) / 4; CHECK(fab(br - nearest(br)) < .01, "sequencer started off the deck's bar: %f", br);
  eng_cmd(C_SYNC, 0, 0, 0); eng_cmd(C_MASTER, -2, 0, 0); run(10); eng_cmd(C_TEMPO, 0, 0, 140); run(200);
  P(CH_MASTER, P_XFADE, .5f); eng_cmd(C_SEQ_RUN, 0, 0, 0); eng_cmd(C_MASTER, -1, 0, 0); eng_cmd(C_PLAY, 0, 0, 0); run(200); CHECK(v.master == 1, "B leads"); eng_cmd(C_SYNC, 0, 1, 0); eng_cmd(C_PLAY, 0, 1, 0); P(1, P_VOL, .4f); run(400); CHECK(v.master == 1, "a synced deck took the lead in a quiet passage"); P(1, P_VOL, 0); run(400); CHECK(v.master == 0, "faded out: the synced deck should lead");
  P(1, P_VOL, 1); eng_cmd(C_SYNC, 0, 0, 0); eng_cmd(C_SEQ_RUN, 0, 1, 0); eng_cmd(C_MASTER, -2, 0, 0); run(10); eng_cmd(C_TEMPO, 0, 0, 140); run(200);
  double x = v.beat; eng_cmd(C_NUDGE, 0, 0, .25f); run(100); x += 100 * 140.0 * BLK / (60.0 * SR) + .25; CHECK(fab(v.beat - x) < 1e-3, "nudge %f %f", v.beat, x);
  eng_cmd(C_PLAY, 0, 0, 0); eng_cmd(C_PLAY, 1, 0, 0); eng_cmd(C_SEQ_RUN, 0, 0, 0); run(33); eng_cmd(C_SEQ_RUN, 0, 1, 0); int ms = midi_starts; run(1); double bar = v.beat / 4 - (double)v.bar; CHECK(bar < .01, "start is not on a bar: %f", bar); CHECK(midi_starts == ms + 1, "midi start");
  eng_cmd(C_OUTMODE, 0, OUT_SYNC, 0); run(1); pulses = 0; double q = v.beat; run(3000); CHECK(abs(pulses - (int)((v.beat - q) * 2)) <= 1, "%d pulses in %f beats", pulses, v.beat - q); printf("sync output: %d pulses in %.2f beats\n", pulses, v.beat - q);
  eng_cmd(C_OUTMODE, 0, OUT_MIDI, 0); run(1); CHECK(out[1] == 777 && midi_runs > 0, "midi output"); i16 t[TAP_N * 2]; eng_tap(t); CHECK(t[TAP_N * 2 - 1] != 777, "tap must be the plain master");
}
// Two real threads: the reader must never see a half written view or tap.
__declspec(dllimport) void *__stdcall CreateThread(void *, size_t, unsigned long(__stdcall *)(void *), void *, unsigned long, unsigned long *); __declspec(dllimport) unsigned long __stdcall WaitForSingleObject(void *, unsigned long);
static volatile int stop_reader, reads, torn, tapbad;
static unsigned long __stdcall reader(void *x) { (void)x; static eng_view r; static i16 t[TAP_N * 2]; while (!stop_reader) { eng_read(&r); if (r.swing != r.param[CH_PART3][P_PSEND] || (u16)(u32)r.swing != r.pad_full) torn++; eng_tap(t); u32 a = (u16)t[0] | (u32)(u16)t[1] << 16; for (int i = 0; i < TAP_N; i++) if (((u16)t[i * 2] | (u32)(u16)t[i * 2 + 1] << 16) != a + (u32)i) { tapbad++; break; } reads++; } return 0; }
static void t_threads(void) {
  reset(); count_mode = true; counter = 0; run(16); stop_reader = 0; void *h = CreateThread(0, 0, reader, 0, 0, 0); for (int i = 0; i < 200000; i++) eng_render(out, BLK); stop_reader = 1; WaitForSingleObject(h, 5000); count_mode = false;
  CHECK(reads > 100 && !torn && !tapbad, "%d reads, %d torn views, %d bad taps", reads, torn, tapbad); printf("threads: 200000 blocks against %d reads: %d torn views, %d broken taps\n", reads, torn, tapbad);
}
static int find(const char *n) { for (int i = 0; i < nfs; i++) if (!sx_cmp_nocase(fs[i].name, n)) return i; return -1; }
static u32 g32(const u8 *p) { return p[0] | p[1] << 8 | p[2] << 16 | (u32)p[3] << 24; }
static void t_rec(void) {
  reset(); count_mode = true; counter = 5000; run(1); u32 first = counter; eng_cmd(C_REC, 0, 1, 0); u32 lost = 0;
  for (int i = 0; i < 1280; i++) { run(1); if (i % 13 == 0 && (i < 300 || i > 500)) while (eng_background()) { } if (i > 700 && i % 50 == 0) { file_t *f = &fs[find("sdmc:/3ds/dj3/rec/mix001.wav")]; u32 l = v.rec_frames - g32(f->d + 40) / 4; if (l > lost) lost = l; } }
  eng_cmd(C_REC, 0, 0, 0); run(1); u32 n = v.rec_frames; while (eng_background()) { } run(1); int k = find("sdmc:/3ds/dj3/rec/mix001.wav"); CHECK(k >= 0, "no file"); if (k < 0) return;
  file_t *f = &fs[k]; u32 bad = 0; for (u32 i = 0; i < n && 44 + i * 4 + 4 <= f->n; i++) bad += g32(f->d + 44 + i * 4) != first + i;
  CHECK(n == 1280 * BLK && f->n == 44 + n * 4 && g32(f->d + 40) == n * 4 && g32(f->d + 4) == n * 4 + 36 && g32(f->d + 24) == SR && !bad, "%u frames, file %u, header %u, %u wrong", n, f->n, g32(f->d + 40), bad);
  CHECK(!v.recording, "still recording"); printf("recording: %u frames, all equal to the master, with a card stall of %.2f s; a power cut would lose at most %.2f s\n", n, 200.0 * BLK / SR, lost / (double)SR);
  eng_cmd(C_REC, 0, 1, 0); run(300); eng_cmd(C_REC, 0, 0, 0); run(1); eng_cmd(C_REC, 0, 1, 0); run(1); while (eng_background()) { } run(300); while (eng_background()) { } CHECK(find("sdmc:/3ds/dj3/rec/mix002.wav") >= 0 && find("sdmc:/3ds/dj3/rec/mix003.wav") >= 0, "second and third file"); CHECK(v.recording, "restart");
  disk_left = 100000; u32 x = v.xruns; for (int i = 0; i < 600; i++) { run(1); if (i % 5 == 0) eng_background(); } CHECK(!v.recording, "card full: recording must stop"); CHECK(v.xruns == x, "xruns %u", v.xruns - x); disk_left = 1 << 30;
  eng_cmd(C_REC, 0, 1, 0); run(5); while (eng_background()) { } run(1); CHECK(v.recording, "no recording after an error"); count_mode = false;
}
static void hear(int blocks) { while (blocks--) { mic_fr += BLK; run(1); eng_background(); } }
static double late(double want) { double p = v.beat * 2 - ((double)mic_fr - click_ph - want) * click_bpm / (30.0 * SR); return (p - floor(p + 0.5)) * 30000 / click_bpm; } // ms between the engine's beat and the clicks
static void t_listen(void) { // tempo and beat from the microphone
  static const f32 B[3] = { 117.3f, 88, 152 }; for (int k = 0; k < 3; k++) { reset(); mic_rd = mic_fr = 0; click_bpm = (double)B[k]; click_ph = 700 + 2111 * k; eng_cmd(C_MASTER, -2, 0, 0); eng_cmd(C_SEQ_RUN, 0, 1, 0); eng_cmd(C_LISTEN, 2, 1, 0); hear(30); CHECK(v.listen == 1, "searching at first"); hear(2470); double e0 = late(0), w = 0; for (int i = 0; i < 1000; i++) { hear(1); double e = fab(late(0) - e0); if (e > w) w = e; }
    printf("listening: %.1f bpm heard as %.2f, clock %.2f, beat %.1f ms from the click and steady within %.1f ms\n", (double)B[k], (double)v.listen_bpm, (double)v.bpm, e0, w); CHECK(v.listen == 2 && fab((double)(v.listen_bpm - B[k])) < .2 && fab((double)(v.bpm - B[k])) < .2 && fab(e0) < 40 && w < 6, "listen");
    for (int i = 0; i < 4; i++) eng_cmd(C_NUDGE, 0, 0, .02f); hear(1000); CHECK(fab(late(0) - e0 - 20) < 6, "four taps on > move the beat 20 ms: %.1f", late(0) - e0); CHECK(sjump < .02, "the beat never jumps: %.3f", sjump);
    f32 b = v.bpm; eng_cmd(C_LISTEN, 2, 0, 0); hear(200); CHECK(!v.listen && !mic_open && fab((double)(v.bpm - b)) < .2, "off: tempo stays"); }
  click_bpm = 0;
}
static void t_misc(void) {
  reset(); eng_cmd(C_MIC_REC, 3, 1, 0); for (int i = 0; i < 400; i++) { run(1); eng_background(); } CHECK(mic_open && mic_got > 300 * BLK && !mic_gaps, "mic: %d samples, %d gaps", mic_got, mic_gaps); eng_cmd(C_MIC_REC, 3, 0, 0); run(1); eng_background(); CHECK(!mic_open, "mic stays on"); printf("microphone: %d samples passed on, %d gaps\n", mic_got, mic_gaps);
  eng_cmd(C_XY, 0, 300, .8f); run(1); CHECK(v.fx_on[0] && v.param[CH_FX0][P_FXA] == .8f && fab((double)v.param[CH_FX0][P_WET] - .3) < 1e-6, "xy deck fx"); run(60); CHECK(!v.fx_on[0], "xy release"); eng_cmd(C_FX_ON, 1, 1, 0); eng_cmd(C_XY, 0, 500, .3f); run(100); CHECK(v.fx_on[1] && !v.fx_on[0] && v.param[CH_FX1][P_FXA] == .3f, "xy on unit 1");
  eng_cmd(C_PARAM, CH_PART2, P_WAVE, .1f); eng_cmd(C_XY, 1, 900, .2f); run(1); CHECK(synp[2][P_CUTOFF] == .2f && fab((double)synp[2][P_RESO] - .9) < 1e-6, "xy synth");
  eng_cmd(C_SEQ_RUN, 0, 1, 0); eng_cmd(C_FX_ON, 1, 1, 0); P(CH_A, P_LOW, 0); run(1); offs = 0; eng_cmd(C_PANIC, 0, 0, 0); run(1); CHECK(offs == 5 && !v.seq_run && !v.fx_on[1] && v.param[CH_A][P_LOW] == .5f, "panic"); CHECK(v.voices == 3, "view"); u32 x = v.xruns; burn = 1956; run(100); CHECK(fab((double)v.cpu - .25) < .001 && v.xruns == x, "cpu meter %f for 25 %% load", (double)v.cpu); burn = 9000; run(3); CHECK(v.xruns >= x + 2, "an overload is not counted"); burn = 0;
}
static void add(const char *name, f32 bpm, int key, f32 beats) { djt_header h; memset(&h, 0, sizeof h); h.magic = DJT_MAGIC; h.header_bytes = 512; h.rate = SR; h.bpm = bpm; h.beat0 = 5000; h.key = (u8)key; h.energy = 128; h.frames = 5000 + (u32)(beats * 60 * SR / bpm); h.blocks = h.frames / BLK; char p[256]; int n = sx_copy(p, "sdmc:/m/", 256); sx_copy(p + n, name, 256 - n); hal_write(hal_open(p, 1), 0, &h, sizeof h); }
static void t_autodj(void) {
  nfs = 0; memset(L, 0, sizeof L); memset(T, 0, sizeof T); outro_at = 224;
  add("a.djt", 124, 9 + 12, 288); add("b.djt", 126, 0, 288); add("c.djt", 124.5f, 6, 288); add("d.djt", 128, 7, 288); add("e.djt", 170, 9 + 12, 288);   // Am, C, F#, G, Am but far too fast
  static const char *want[] = { "sdmc:/m/a.djt", "sdmc:/m/b.djt", "sdmc:/m/d.djt" };
  reset(); nloads = 0; loader_request(0, "sdmc:/m/a.djt"); P(CH_MASTER, P_XFADE, 0); run(400); eng_cmd(C_PLAY, 0, 1, 0); eng_cmd(C_AUTODJ, 0, 1, 0);
  int both = 0, starts = 0, silent = 0, blend = 0; f32 worst = 0; double startb[8] = { 0 }, swapb[8] = { 0 }, lens[8] = { 0 }, req_at = -1; bool was[2] = { true, false }; int live = 0, nl = nloads;
  for (int i = 0; i < 128 * 560; i++) {
    run(1); eng_background(); f32 la = v.param[0][P_LOW], lb = v.param[1][P_LOW]; bool p0 = v.d[0].playing, p1 = v.d[1].playing;
    if (nloads != nl) { nl = nloads; if (req_at < 0) req_at = (double)v.d[live].beat; }
    for (int d = 0; d < 2; d++) { bool p = d ? p1 : p0; if (p && !was[d]) { if (starts < 8) startb[starts] = (double)v.d[live].beat; starts++; blend = 0; } if (!p && was[d]) { if (starts && starts <= 8) lens[starts - 1] = blend * (double)v.bpm * BLK / (60.0 * SR); live = !d; } was[d] = p; }
    if (p0 && p1) { blend++; if (la > .05f && lb > .05f) both++; f32 e = v.d[0].beat - v.d[1].beat; e -= (f32)nearest((double)e); if (e < 0) e = -e; if (e > worst && starts <= 3) worst = e; if (starts && starts <= 8 && !swapb[starts - 1] && v.param[!live][P_LOW] > .25f) swapb[starts - 1] = (double)v.d[live].beat; }
    else if (!p0 && !p1) silent++;
  }
  printf("auto dj: first request at beat %.1f\n", req_at);
  for (int i = 0; i < starts && i < 8; i++) printf("  track %d %s: mix starts at beat %.3f of the old track, bass swap at %.2f, %.1f beats long\n", i + 2, order[i + 1], startb[i], swapb[i], lens[i]);
  for (int i = 0; i < 3; i++) CHECK(!sx_cmp_nocase(order[i], want[i]), "choice %d is %s, expected %s", i, order[i], want[i]);
  for (int i = 0; i < nloads && i < 5; i++) for (int j = 0; j < i; j++) CHECK(sx_cmp_nocase(order[i], order[j]), "%s played twice", order[i]);
  CHECK(req_at >= 191 && req_at < 194, "request at beat %f", req_at); CHECK(starts >= 4, "%d mixes", starts); CHECK(silent == 0, "%d silent blocks", silent);
  for (int i = 0; i < 3 && i < starts; i++) { CHECK(fab(startb[i] - 224) < .1, "start at %f", startb[i]); CHECK(fab(swapb[i] - 240.5) < .6, "swap at %f", swapb[i]); CHECK(fab(lens[i] - 32) < .5, "length %f", lens[i]); }
  CHECK(worst < .02f, "decks apart by %f beats", (double)worst); CHECK(both * BLK / (double)SR < 1.0 * starts, "both basses open %d blocks", both); printf("  largest beat error in the three synced mixes %.4f beats, both basses open %.2f s in %d mixes, silence %d blocks\n", (double)worst, both * BLK / (double)SR, starts, silent);
  // slow card, nothing playing, wrong files, switched off in the middle
  load_ms = 25000; memset(L, 0, sizeof L); reset(); memset(T, 0, sizeof T); nloads = 0; hal_open("sdmc:/3ds/dj3/music/broken.djt", 1); add("../x", 100, 0, 1); nfs--; int f = hal_open("sdmc:/3ds/dj3/music/ok.djt", 1); djt_header h; hal_read(0, 0, &h, sizeof h); hal_write(f, 0, &h, sizeof h);
  eng_cmd(C_AUTODJ, 0, 1, 0); run(1); int t = 0; while (t < 8000 && !v.d[0].playing && !v.d[1].playing) { run(1); eng_background(); t++; } CHECK(v.d[0].playing || v.d[1].playing, "does not start from silence"); CHECK(nloads && !sx_cmp_nocase(order[0], "sdmc:/3ds/dj3/music/ok.djt"), "first load %s", order[0]); run(300); int on = v.d[1].playing; CHECK(v.param[on][P_VOL] > .5f && v.param[on][P_LOW] == .5f, "first track is muted"); printf("  from silence: %s playing after %.1f s (load time 25 s)\n", order[0], t * BLK / (double)SR);
  load_ms = 1500; memset(L, 0, sizeof L); reset(); memset(T, 0, sizeof T); nloads = 0; loader_request(0, "sdmc:/m/a.djt"); P(CH_MASTER, P_XFADE, 0); run(400); eng_cmd(C_SEEK, 0, 0, 230 * 60.0f * SR / 124); eng_cmd(C_PLAY, 0, 1, 0); eng_cmd(C_AUTODJ, 0, 1, 0);
  for (t = 0; t < 4000 && !v.d[1].playing; t++) { run(1); eng_background(); } CHECK(v.d[1].playing, "late start"); double at = (double)v.d[0].beat; run(400); eng_cmd(C_AUTODJ, 0, 0, 0); run(2); CHECK(!v.autodj && v.param[1][P_LOW] == .5f && v.param[1][P_VOL] > .5f && v.param[0][P_FILTER] == .5f, "not back to normal after switching off"); printf("  switched on after the outro began: mix starts at beat %.2f\n", at);
}
// Found in review: each of these failed before the fix.
static void t_edges(void) {
  reset(); late_echo = 30; synth_v = 0; eng_cmd(C_FX_ON, 0, 1, 0); run(5); eng_cmd(C_FX_ON, 0, 0, 0); int pk = 0; for (int i = 0; i < 40; i++) { run(1); for (int k = 0; k < BLK; k++) if (out[k * 2] > pk) pk = out[k * 2]; } late_echo = 0;
  CHECK(pk > 3000, "an echo that returns after a silent gap is lost (peak %d)", pk);
  reset(); eng_render(out, 0); run(1); CHECK(v.cpu == v.cpu && v.cpu < 1e6f, "cpu meter %f after a call for 0 frames", (double)v.cpu);
  eng_cmd(C_NUDGE, 0, 0, 1e9f); run(4000); double b = v.beat; run(100); double k = (v.beat - b) / (100 * 120.0 * BLK / (60.0 * SR)); CHECK(fab(k - 1) < 1e-4, "clock runs at %f after a nonsense nudge", k);
  volatile f32 zero = 0; eng_cmd(C_NUDGE, 0, 0, zero / zero); eng_cmd(C_TEMPO, 0, 0, zero / zero); eng_cmd(C_FX_BEATS, 0, 0, zero / zero); run(10); CHECK(v.beat == v.beat && v.bpm == 120 && v.fx_beats[0] > 0, "NaN gets into the clock: beat %f bpm %f fx beats %f", v.beat, (double)v.bpm, (double)v.fx_beats[0]);
  reset(); eng_cmd(C_XY, 0, 500, .5f); run(2); CHECK(v.fx_on[0], "xy on"); eng_cmd(C_FX_TYPE, 1, FX_FLANGER, 0); run(100); CHECK(!v.fx_on[0] && !v.fx_on[1], "the unit that C_XY switched on stays on");
  for (int m = OUT_SYNC; m <= OUT_MIDI; m++) { // with a synth or drum machine on the cable the clock must not race to the deck's bar
    reset(); set_track(0, 128, 12345, 900); eng_cmd(C_OUTMODE, 0, m, 0); eng_cmd(C_TEMPO, 0, 0, 128); run(77); eng_cmd(C_PLAY, 0, 1, 0); run(60); f32 w = 0; double p = v.beat;
    for (int i = 0; i < 1500; i++) { run(1); f32 q = (f32)((v.beat - p) / ((double)v.bpm * BLK / (60.0 * SR))) - 1; if (q < 0) q = -q; if (q > w) w = q; p = v.beat; } CHECK(w < .045f, "output mode %d: clock bends by %f", m, (double)w); }
}
static void adj_go(f32 beat, int cached) { // a.djt playing on deck A from this beat, auto DJ on. cached: loader time in ms
  load_ms = 100; memset(L, 0, sizeof L); reset(); memset(T, 0, sizeof T); nloads = 0; loader_request(0, "sdmc:/m/a.djt"); P(CH_MASTER, P_XFADE, 0); run(100); load_ms = cached;
  while (eng_background()) { } eng_cmd(C_SEEK, 0, 0, 5000 + beat * 60 * SR / 124); eng_cmd(C_PLAY, 0, 1, 0); run(2); eng_cmd(C_AUTODJ, 0, 1, 0); run(1); eng_background(); run(2); // the outro is known, and if it is near, a search has been asked for
}
static int adj_wait(int max) { int t = 0; while (t < max && !v.d[1].playing) { run(1); eng_background(); t++; } return t; }
static f32 apart(int blocks) { f32 w = 0; for (int i = 0; i < blocks; i++) { run(1); eng_background(); f32 e = v.d[0].beat - v.d[1].beat; e -= (f32)nearest((double)e); if (e < 0) e = -e; if (v.d[0].playing && v.d[1].playing && i > 60 && e > w) w = e; } return w; }
static void t_autodj_user(void) { // the user does something at every stage
  nfs = 0; outro_at = 224; add("a.djt", 124, 21, 288); add("b.djt", 126, 0, 288); add("mine.djt", 125, 6, 288);
  for (int m = -2; m < 2; m++) { adj_go(180, 1500); eng_cmd(C_MASTER, m, 0, 0); eng_cmd(C_TEMPO, 0, 0, 100); P(CH_B, P_MID, 0); adj_wait(6000); CHECK(v.d[1].playing, "no mix with clock mode %d", m); f32 w = apart(800); CHECK(w < .02f, "clock mode %d: decks apart by %f beats", m, (double)w); CHECK(v.param[CH_B][P_MID] == .5f, "mid band of the new track stays closed"); }
  // searching, the audio thread has asked: switched off, then on again while the user plays deck B
  adj_go(200, 1500); run(3); eng_cmd(C_AUTODJ, 0, 0, 0); run(1); loader_request(1, "sdmc:/m/mine.djt"); run(300); eng_cmd(C_PLAY, 1, 1, 0); run(5); int n = nloads; eng_cmd(C_AUTODJ, 0, 1, 0); for (int i = 0; i < 300; i++) { run(1); eng_background(); } CHECK(nloads == n && v.d[1].playing, "an old search replaced the deck that the user plays (%s)", order[nloads - 1]);
  // searching: the user starts deck B
  adj_go(10, 1500); loader_request(1, "sdmc:/m/mine.djt"); run(300); eng_cmd(C_PLAY, 1, 1, 0); run(5); eng_cmd(C_PLAY, 1, 0, 0); run(5); eng_cmd(C_SEEK, 0, 0, 200 * 60.0f * SR / 124); run(3); n = nloads; eng_cmd(C_PLAY, 1, 1, 0); run(2); for (int i = 0; i < 300; i++) { run(1); eng_background(); } CHECK(nloads == n && v.d[1].playing, "search result replaced a playing deck (%s)", order[nloads - 1]);
  // searching: the user loads another track by hand
  adj_go(200, 1500); run(2); loader_request(1, "sdmc:/m/mine.djt"); run(6); adj_wait(8000); CHECK(v.d[1].playing && !sx_cmp_nocase(T[1].path, "sdmc:/m/mine.djt"), "the user's choice was replaced by %s", T[1].path);
  // loading: the user ejects the deck
  adj_go(196, 1500); for (int i = 0; i < 100; i++) { run(1); eng_background(); } loader_request(1, ""); int t = adj_wait(12000); CHECK(v.d[1].playing, "auto DJ hangs after an eject (%d blocks)", t);
  // waiting for the outro: the user starts the next deck himself
  adj_go(196, 1500); for (int i = 0; i < 400; i++) { run(1); eng_background(); } eng_cmd(C_PLAY, 1, 1, 0); run(20); CHECK(v.param[CH_B][P_VOL] > .5f && v.param[CH_B][P_LOW] == .5f, "deck B stays mute when the user starts it"); f32 q = v.d[1].beat; while (v.d[0].playing && v.d[0].beat < 230) { run(1); eng_background(); if (v.d[1].beat < q - .5f) break; q = v.d[1].beat; } CHECK(v.d[1].beat >= q - .5f, "the deck started by the user jumps back to its start");
  // the user loads onto the playing deck: that track comes next, not another one
  adj_go(50, 1500); loader_request(0, "sdmc:/m/mine.djt"); run(5); for (t = 0; t < 3000 && !v.d[0].playing && !v.d[1].playing; t++) { run(1); eng_background(); } CHECK(v.d[0].playing && !sx_cmp_nocase(T[0].path, "sdmc:/m/mine.djt"), "after loading over the playing track %s plays on deck %d", T[v.d[1].playing].path, v.d[1].playing);
  load_ms = 1500;
}
static void t_app(void) {
  u32 mb[] = { 64, 40, 30, 16 }; for (int i = 0; i < 4; i++) { u8 *m = malloc((size_t)mb[i] << 20); arena_init(m, mb[i] << 20); seq_no = 0; app_init(); t_eng = arena_left(); printf("app_init with %u MB: %.2f MB per deck, %.2f MB left for effects, synth, sampler, decoder\n", mb[i], init_bytes / 1048576.0, t_eng / 1048576.0); if (mb[i] >= 40) CHECK(init_bytes == 16 << 20, "deck size"); CHECK(t_eng > (u32)(mb[i] >> 3) << 20 && t_viz < t_loader && t_loader < t_ui, "order or memory"); free(m); }
}
int main(void) { setvbuf(stdout, 0, _IONBF, 0); static u8 m[1 << 16]; arena_init(m, sizeof m); t_ring(); t_fx(); t_clock(); t_threads(); t_rec(); t_listen(); t_misc(); t_autodj(); t_edges(); t_autodj_user(); t_app(); printf(fails ? "%d FAILED\n" : "all passed\n", fails); return fails != 0; }
