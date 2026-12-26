// The engine: command ring, master clock, block render order, effect routing, view, tap, recording, microphone.
#include "eng_int.h"
#include "sampler.h"
#include "seq.h"
#define RING 512
#define TAPN 4096                                            // power of two, > TAP_N + BLK
#define MICN 8192
#define FADE 160                                             // the mixer's own fader ramp, so that dry parts cancel exactly
#define REC_CHUNK 4096                                       // frames per SD write (16 KB)
#define BEATS_BLK (BLK / (60.0f * SR))                       // beats per block at 1 bpm
typedef struct { i32 op, a, b; f32 f; } cmd_t;
static cmd_t ring[RING]; static volatile u32 ring_w, ring_r;
static eng_view V, P; static volatile u32 pseq;              // V: working copy of the audio thread. P: published under pseq
static f32 cl[4][BLK], cr[4][BLK], sl[BLK], sr[BLK], wl[BLK], wr[BLK], dl0[BLK], dr0[BLK] /* what unit 0 added */;
static f32 fxg[2][5], chain, fxlev[2]; static bool fxquiet[2]; static i16 mlr[BLK * 2]; static u8 pulse[BLK];
static i16 tapbuf[TAPN * 2]; static volatile u32 tap_w;
static int part_last, fx_last, xy_idle, xy_unit; static bool xy_auto; // the XY pads act on the part and the effect unit used last

void eng_cmd(int op, int a, int b, f32 f) {
  u32 w = ring_w; if (w - ring_r >= RING) return;
  ring[w % RING] = (cmd_t){ op, a, b, f }; hal_dmb(); ring_w = w + 1;
}

// ------------------------------------------------------------------ master clock
// When a deck leads, beat = deck beat + off (a whole number); what is left of the difference is slewed away. `beat` never runs backwards, and it jumps
// (forward) only while nothing plays to it: no sequencer, no synced second deck, no sync or MIDI output.
static struct { double beat, off, prev[NDECK]; f32 bpm, lvl[NDECK], nudge, adv; int mode, cur, cand; bool aligned, set /* the user chose the tempo */; } ck;
static double rnd(double x) { return (double)(i32)(x < 0 ? x - 0.5 : x + 0.5); }
static void clock_step(void) {
  const deck_view *d = V.d; bool ok[NDECK]; f32 w[NDECK]; int want;
  for (int i = 0; i < NDECK; i++) { ok[i] = d[i].loaded && d[i].playing && d[i].bpm > 20; ck.lvl[i] += (d[i].level - ck.lvl[i]) * 0.02f; w[i] = ck.lvl[i] * mix_fader(i); }
  int mode = V.autodj ? -1 : ck.mode;                        // Auto DJ mixes on the beat of the playing deck, so the clock has to follow it
  if (mode >= 0) want = ok[mode] ? mode : -1;
  else if (mode == -2) want = -1;
  else if (ck.cur < 0 || !ok[ck.cur]) want = ok[0] && ok[1] ? w[1] > w[0] : ok[0] ? 0 : ok[1] ? 1 : -1;
  else { int o = !ck.cur; want = ck.cur; f32 k = d[o].synced && !d[want].synced ? 30 : 1.5f; if (ok[o] && w[o] > w[want] * k + 0.001f) { if (++ck.cand > 64) want = o; } else ck.cand = 0; } // clearly louder for half a second. A deck that follows the other one takes over only when that one is faded out, not in a quiet passage: it would lose what it is synced to
  if (want != ck.cur) { ck.cur = want; ck.cand = 0; ck.aligned = false; }
  int m = ck.cur; f32 corr = 0; if (m >= 0) ck.set = false;
  if (m >= 0) { f32 e = d[m].bpm - ck.bpm; ck.bpm = e < 0.01f && e > -0.01f ? d[m].bpm : ck.bpm + e * 0.25f; }
  f32 step = ck.bpm * BEATS_BLK;
  if (m >= 0) {
    double b = (double)d[m].beat, moved = b - ck.prev[m]; f32 lb = d[m].loop_beats;
    bool steady = !d[m].touched && !d[m].reverse && moved > (double)(step * 0.7f) && moved < (double)(step * 1.3f) && (!d[m].looping || (lb >= 1 && lb == mx_floor(lb)));
    if (steady) {                                            // else run free: scratch, brake, seek, short loop
      bool heard = V.seq_run || V.outmode == OUT_SYNC || V.outmode == OUT_MIDI || (d[!m].playing && d[!m].synced); double e = b + ck.off - ck.beat;
      if (!heard && ck.off * 0.25 != rnd(ck.off * 0.25)) ck.aligned = false;   // only whole beats were kept while somebody listened: now back to the deck's bars
      if (!ck.aligned || e > 0.5 || e < -0.5) {
        double q = heard ? 1 : 4; ck.off = q * rnd((ck.beat - b) / q); e = b + ck.off - ck.beat; ck.aligned = true;
        if (!heard && (e > 0.02 || e < -0.02)) { if (e < 0) { e += 4; ck.off += 4; } ck.beat += e; e = 0; } // forward at once. Slewing would take beats, and a deck started meanwhile would lock to a wrong clock
      }
      f32 lim = step * (heard ? 0.04f : 0.5f); corr = mx_clamp((f32)e * 0.1f, -lim, lim);
    }
    ck.nudge = 0;
  } else if (ck.nudge != 0) { corr = mx_clamp(ck.nudge, -0.25f * step, 0.25f * step); ck.nudge -= corr; }
  for (int i = 0; i < NDECK; i++) ck.prev[i] = (double)d[i].beat;
  ck.adv = step + corr;
}

// ------------------------------------------------------------------ parameters and commands
static void set_param(int ch, int p, f32 v) {
  if (ch < 0 || ch >= NCH || p < 0 || p >= P_COUNT || v != v) return;
  v = p == P_SPEED ? mx_clamp(v, 0.25f, 4) : mx_clamp(v, 0, 1); V.param[ch][p] = v;
  if (p == P_SPEED) { if (ch <= CH_B) deck_param_speed(ch, v); }
  else if (ch <= CH_MASTER) mix_param(ch, p, v);
  else if (ch <= CH_FX1) { fx_last = ch - CH_FX0; fx_param(fx_last, p, v); }
  else { syn_param(ch - CH_PART0, p, v); part_last = ch - CH_PART0; }
}
void eng_auto(int ch, int p, f32 v) { int a = part_last, b = fx_last; set_param(ch, p, v); part_last = a; fx_last = b; } // a recorded knob is not what the user touched last
f32 eng_param(int ch, int p) { return V.param[ch][p]; }
static void set_fx(int u, bool on) { fx_last = u; V.fx_on[u] = on; fx_on(u, on); }
static void xy(int pad, f32 x, f32 y) {
  if (pad == 0) {                                            // deck effects: x = character, y = amount, sounds while touched
    int u = fx_last; if (!V.fx_assign[u]) V.fx_assign[u] = 1 << (ck.cur > 0);
    seq_knob(CH_FX0 + u, P_FXA, x); seq_knob(CH_FX0 + u, P_WET, y); set_param(CH_FX0 + u, P_FXA, x); set_param(CH_FX0 + u, P_WET, y); xy_idle = 0;
    if (!V.fx_on[u]) { set_fx(u, true); xy_auto = true; xy_unit = u; }    // the UI switches the unit itself; this is for callers that only send C_XY
  } else { int p = part_last > 2 ? 0 : part_last; int q = p == 1 ? P_MOD : P_RESO; seq_knob(CH_PART0 + p, P_CUTOFF, x); seq_knob(CH_PART0 + p, q, y); set_param(CH_PART0 + p, P_CUTOFF, x); set_param(CH_PART0 + p, q, y); }
}
static struct { i16 *buf; u32 cap; volatile u32 w, r; volatile u8 run, busy, err; bool want; int fd; u32 total, headed; int num; } R; // recorder
static struct { i16 buf[MICN]; volatile u32 w, r; volatile u8 want; u8 on; u32 age; } M;
static bool ears, micrec; static int ear_ppb = 2; static i32 frames; static bool ear_ok; static f32 ear_bpm, ear_off /*frames, set with the nudge buttons: delay of loudspeaker, air and microphone*/; // tempo from the microphone; frames: clock of the engine
static void mic_want(bool on) { micrec = on; M.age = 0; on |= ears; if (on && !M.want) M.r = M.w; hal_dmb(); M.want = on; }
static void ear_step(void) { // the internal clock follows the clicks. A leading deck keeps the tempo
  f32 bpm; i32 at; ear_ok = listen_get(&bpm, &at, frames); if (!ear_ok) return; ear_bpm = bpm; if (ck.cur >= 0) return;
  ck.set = true; ck.bpm += (mx_clamp(bpm, 30, 300) - ck.bpm) * 0.05f; f32 pul = ((f32)(frames - at) + ear_off) * ck.bpm / (60.0f * SR) * (f32)ear_ppb; double c = ck.beat * ear_ppb; f32 mine = (f32)(c - (double)(i32)c), e = pul - mx_floor(pul) - mine; e -= mx_floor(e + 0.5f);
  ck.nudge = mx_clamp(e / (f32)ear_ppb * 0.03f, -0.02f, 0.02f);
}
static void panic(void) {
  adj_enable(false); V.autodj = 0; seq_cmd(C_SEQ_RUN, 0, 0, 0); seq_cmd(C_PANIC, 0, 0, 0);
  for (int i = 0; i < NPART; i++) syn_alloff(i);
  midi_panic(); for (int i = 0; i < NPADS; i++) smp_pad(i, 0, 0);
  smp_cmd(C_PANIC, 0, 0, 0); mic_want(false);
  for (int d = 0; d < NDECK; d++) { deck_cmd(d, C_TOUCH, 0, 0); deck_cmd(d, C_BEND, 0, 0); deck_cmd(d, C_ROLL, 0, 0); deck_cmd(d, C_CENSOR, 0, 0); set_param(d, P_LOW, 0.5f); set_param(d, P_MID, 0.5f); set_param(d, P_HIGH, 0.5f); set_param(d, P_FILTER, 0.5f); set_fx(d, false); }
  xy_auto = false;
}
void eng_do(int op, int a, int b, f32 f) {
  if (op >= C_PLAY && op <= C_TAP) { if (a >= 0 && a < NDECK) deck_cmd(a, op, b, f); return; }
  switch (op) {
  case C_PARAM: if (a >= 0 && a < NCH && b >= 0 && b < P_COUNT) seq_knob(a, b, f); set_param(a, b, f); break;
  case C_FX_TYPE: a &= 1; if (b >= 0 && b < FX_COUNT) { fx_last = a; V.fx_type[a] = (u8)b; fx_type(a, b); } break;
  case C_FX_ON: a &= 1; set_fx(a, b == 2 ? !V.fx_on[a] : b != 0); xy_auto = false; break;
  case C_FX_ASSIGN: V.fx_assign[a & 1] = b & 31; break;
  case C_FX_BEATS: if (f != f) break; a &= 1; V.fx_beats[a] = mx_clamp(f, 1 / 32.0f, 32); fx_beats(a, V.fx_beats[a]); break;
  case C_NOTE: if (a >= 0 && a <= NPART) { seq_live(a, b, f); if (a < 3) part_last = a; } break;
  case C_ALLOFF: for (int i = 0; i <= NPART; i++) if (a < 0 || a == i) { seq_cmd(op, i, b, f); if (i < NPART) syn_alloff(i); } break;
  case C_PATCH: if (a >= 0 && a < NPART) { b = mx_iclamp(b, 0, 15); V.patch[a] = (u8)b; syn_patch(a, b); part_last = a; } break;
  case C_SEQ_RUN: // from standstill the pattern starts at once: nothing is running that could hear the clock move to the next bar
    if (b && !V.seq_run && ck.cur < 0 && !V.d[0].playing && !V.d[1].playing) { double q = ck.beat / 4; i32 k = (i32)q; ck.beat = 4.0 * (k + ((double)k < q)); }
    else if (b && !V.seq_run && ck.cur >= 0 && ck.aligned) { double x = ck.off - 4 * rnd(ck.off * 0.25); x = x > 0 ? 4 - x : -x; ck.beat += x; ck.off += x; } // whole beats on, so that its bars are the leading deck's bars
    // fall through
  case C_SEQ_LOCK: case C_CHAIN: case C_PUNCH: case C_ARP: case C_SCALE: case C_SEQ_REC: case C_SEQ_PAT: case C_SEQ_STEP: case C_SEQ_CLEAR: case C_SEQ_LEN: case C_SEQ_CELL: case C_SWING: case C_REPEAT: case C_LOOSE: case C_SEQ_UNDO: case C_SEQ_RECALL: seq_cmd(op, a, b, f); break;
  case C_PAD: seq_cmd(op, a, b, f); break;
  case C_BANK: seq_cmd(op, a, b, f); smp_cmd(op, a, b, f); break;
  case C_CLICK: V.click = b == 2 ? !V.click : b != 0; break;
  case C_RECALL: { // up to the last bar line, so that it can go round at once; or simply the last f seconds
    if (b <= 0) { if (f > 0) smp_recall(a, 0, (u32)(mx_clamp(f, 0.1f, 60) * SR), 0); break; }
    f32 per = 60.0f * SR / ck.bpm, over = (f32)(ck.beat - 4.0 * (double)mx_floor((f32)(ck.beat * 0.25))); if (over < 0 || over > 4) over = 0;
    smp_recall(a, (u32)(over * per), (u32)((f32)b * per + 0.5f), (f32)b); } break;
  case C_LISTEN: { bool e = b == 2 ? !ears : b != 0; if (a == 1 || a == 2 || a == 4) ear_ppb = a; ears = e; ear_ok = false; listen_reset(ear_ppb); mic_want(micrec); } break;
  case C_MIC_REC: mic_want(b != 0); // fall through
  case C_PAD_MODE: case C_PAD_SLICE: case C_PAD_GRAB: case C_PAD_CLEAR: case C_RESAMPLE: case C_KIT: case C_CHOP: case C_CHOP_GO: case C_AUDITION: case C_PAD_UNDO: smp_cmd(op, a, b, f); break;
  case C_TEMPO: if (ck.cur < 0 && f == f) { ck.bpm = mx_clamp(f, 30, 300); ck.set = true; } break;
  case C_MASTER: ck.mode = mx_iclamp(a, -2, NDECK - 1); break;
  case C_NUDGE: if (ears && f == f) ear_off = mx_clamp(ear_off + f * 0.25f * SR, -SR / 4, SR / 4); /* 5 ms a tap */ else if (ck.cur < 0 && f == f) ck.nudge = mx_clamp(ck.nudge + f, -4, 4); break;
  case C_AUTODJ: V.autodj = b == 2 ? !V.autodj : b != 0; adj_enable(V.autodj); break;
  case C_OUTMODE: if (b >= 0 && b < OUT_COUNT) V.outmode = (u8)b; break;
  case C_PANIC: panic(); break;
  case C_REC: R.want = b == 2 ? !R.want : b != 0; break;
  case C_XY: xy(a, f, b * 0.001f); break;
  case C_EXT: midi_ext(a, b & 0xF0, b >> 8 & 0x3FFF, b >> 22 & 127); break;
  case C_MIDI: if (a >= 0 && a < NPART) midi_route(a, b); break;
  }
}

// ------------------------------------------------------------------ effects. A unit hears the sum of its sources after their faders; only the
// difference it makes is added to the master bus, so the dry path stays with the mixer and echo tails survive a closed fader.
static void mac(f32 *restrict o, const f32 *restrict x, f32 g, int i) { // four at a time: hides the 8 cycle latency of the VFP
  for (; i < BLK; i += 4) { f32 a = o[i], b = o[i + 1], c = o[i + 2], d = o[i + 3]; a += x[i] * g; b += x[i + 1] * g; c += x[i + 2] * g; d += x[i + 3] * g; o[i] = a; o[i + 1] = b; o[i + 2] = c; o[i + 3] = d; }
}
static void ramp_add(f32 *restrict ol, f32 *restrict or, const f32 *restrict l, const f32 *restrict r, f32 *g, f32 to) {
  f32 a = *g, k = (to - a) * (1.0f / FADE); int i = 0; *g = to; if (a == 0 && to == 0) return;
  if (a != to) for (; i < FADE; i++) { ol[i] += l[i] * a; or[i] += r[i] * a; a += k; }
  if (to != 0) { mac(ol, l, to, i); mac(or, r, to, i); }
}
typedef u32 __attribute__((may_alias)) bits_t;
static void add_diff(f32 *restrict b, const f32 *restrict w, const f32 *restrict s, f32 *restrict d) {
  for (int i = 0; i < BLK; i += 4) { f32 x = w[i] - s[i], y = w[i + 1] - s[i + 1], z = w[i + 2] - s[i + 2], q = w[i + 3] - s[i + 3]; d[i] = x; d[i + 1] = y; d[i + 2] = z; d[i + 3] = q; b[i] += x; b[i + 1] += y; b[i + 2] += z; b[i + 3] += q; }
}
static f32 peak4(const f32 *p) { const bits_t *q = (const bits_t *)p; union { u32 i; f32 f; } m = { 0 }; for (int i = 0; i < BLK; i += 4) { u32 a = q[i] << 1 >> 1; if (a > m.i) m.i = a; } return m.f; } // as integers: a compare on the VFP costs far more
static bool silent(const f32 *l, const f32 *r) { const bits_t *a = (const bits_t *)l, *b = (const bits_t *)r; u32 m = 0; for (int i = 0; i < BLK; i++) m |= a[i] | b[i]; return !(m << 1); }
static u8 fxuse[2];                                           // masks in use
static void fx_unit(int u, const u8 mask[2], f32 *bl, f32 *br) {
  u8 m = mask[u], o = mask[!u]; bool all = m & 16;
  memset(sl, 0, sizeof sl); memset(sr, 0, sizeof sr);
  if (!V.fx_on[u] && fxquiet[u] && V.fx_type[u] != FX_ROLL && V.fx_type[u] != FX_GATE) { // off and rung out: no sums (roll and gate always listen)
    memset(fxg[u], 0, sizeof fxg[u]); if (u) chain = 0; memset(wl, 0, sizeof wl); memset(wr, 0, sizeof wr); fx_run(u, wl, wr, ck.bpm, ck.beat);
    if (silent(wl, wr)) { fxlev[u] *= 0.95f; return; }        // else an echo came back after a gap between two hits: heard below
  } else {
    for (int c = 0; c < 4; c++) ramp_add(sl, sr, cl[c], cr[c], &fxg[u][c], !all && m >> c & 1 ? mix_fader(c) : 0);
    ramp_add(sl, sr, bl, br, &fxg[u][4], all);
    if (u) ramp_add(sl, sr, dl0, dr0, &chain, !((m | o) & 16) && (m & o));     // same source on both units: in series
    memcpy(wl, sl, sizeof wl); memcpy(wr, sr, sizeof wr); fx_run(u, wl, wr, ck.bpm, ck.beat);
  }
  static f32 xl[BLK], xr[BLK]; f32 *dl = u ? xl : dl0, *dr = u ? xr : dr0; add_diff(bl, wl, sl, dl); add_diff(br, wr, sr, dr);
  f32 pk = peak4(dl), q = peak4(dr); if (q > pk) pk = q;     // every fourth frame will do: a unit taken for quiet by mistake is found out by silent()
  fxquiet[u] = pk == 0;
  fxlev[u] = pk > fxlev[u] ? pk : fxlev[u] * 0.95f;
}

static void master_strip(f32 *l, f32 *r) {                   // EQ and filter of the master cost a full strip: only while they are used
  static bool was; bool on = false; for (int p = P_GAIN; p <= P_FILTER; p++) on |= V.param[CH_MASTER][p] != 0.5f;
  if (!on && !was) return;
  memcpy(wl, l, sizeof wl); memcpy(wr, r, sizeof wr); mix_strip(CH_MASTER, l, r);
  if (on != was) for (int i = 0; i < BLK; i++) { f32 t = (f32)i * (1.0f / BLK); if (!on) t = 1 - t; l[i] = wl[i] + (l[i] - wl[i]) * t; r[i] = wr[i] + (r[i] - wr[i]) * t; }
  was = on;
}

static void fx_all(f32 *bl, f32 *br) {
  u8 mask[2]; int first = (fxuse[0] & 16) && !(fxuse[1] & 16);  // a unit on the master comes last
  for (int u = 0; u < 2; u++) mask[u] = (fxuse[u] ^ V.fx_assign[u]) & 16 ? 0 : V.fx_assign[u]; // to or from the master: one block without input, because the order changes
  fx_unit(first, mask, bl, br); fx_unit(!first, mask, bl, br); fxuse[0] = V.fx_assign[0]; fxuse[1] = V.fx_assign[1];
}

// ------------------------------------------------------------------ recorder (audio side) and view
static void rec_push(void) {
  if (R.err) { R.run = 0; R.want = false; }
  if (!R.run && R.want && !R.busy) { if (!R.buf) { R.want = false; return; } V.rec_frames = 0; R.w = R.r; R.busy = 1; hal_dmb(); R.run = 1; }
  if (R.run && !R.want) { hal_dmb(); R.run = 0; }
  if (!R.run) return;
  if (R.w - R.r > R.cap - BLK) { V.xruns++; return; }        // SD card too slow: one block lost
  memcpy(R.buf + (R.w & (R.cap - 1)) * 2, mlr, sizeof mlr); hal_dmb(); R.w += BLK;
  if ((V.rec_frames += BLK) > 0x3F000000u) R.want = false;   // WAV size limit
}
static void publish(void) {
  for (int d = 0; d < NDECK; d++) { deck_get(d, &V.d[d]); V.d[d].is_master = ck.cur == d; f32 b = loader_track(d)->bpm; if (V.d[d].synced && V.d[d].loaded && b > 20 && V.d[d].bpm > 0) V.param[d][P_SPEED] = V.d[d].bpm / b; } // sync moves the pitch fader too: without this the tempo would jump when somebody touches it afterwards
  V.bpm = ck.bpm; V.beat = ck.beat; V.bar = (u32)(i32)(ck.beat * 0.25); V.master = ck.cur < 0 ? 2 : (u8)ck.cur; V.recording = R.want || R.run;
  for (int c = 0; c <= CH_MASTER; c++) V.level[c] = mix_level(c);
  for (int u = 0; u < 2; u++) V.level[CH_FX0 + u] = fxlev[u];
  for (int p = 0; p < NPART; p++) V.level[CH_PART0 + p] = syn_level(p);
  mix_peaks(&V.peak_l, &V.peak_r, &V.limiter_gain); V.mic_rec = micrec; V.listen = ears ? 1 + ear_ok : 0; V.listen_bpm = ear_bpm; seq_view(&V); smp_view(&V); V.voices += (u8)syn_voices();
  if (micrec && ++M.age > 64 && !V.mic_rec) mic_want(false);      // the pad is full
  pseq++; hal_dmb(); memcpy(&P, &V, sizeof P); hal_dmb(); pseq++;
}
void eng_read(eng_view *o) { for (;;) { u32 s = pseq; hal_dmb(); if (s & 1) continue; memcpy(o, &P, sizeof *o); hal_dmb(); if (pseq == s) return; } }
void eng_tap(i16 *lr) {
  for (;;) {
    u32 w = tap_w, a = (w - TAP_N) & (TAPN - 1), n = TAPN - a; if (n > TAP_N) n = TAP_N; hal_dmb();
    memcpy(lr, tapbuf + a * 2, n * 4); memcpy(lr + n * 2, tapbuf, (TAP_N - n) * 4); hal_dmb();
    if (tap_w - w <= TAPN - TAP_N - BLK) return;
  }
}

// ------------------------------------------------------------------ metronome: only in the output, never in a recording. In the split and data modes only where the ear is
static void click(i16 *lr, double beat, double inc) {
  static f32 env, s, c, w; i32 b = (i32)beat; double next = (double)b >= beat ? beat : b + 1.0; int at = inc > 1e-7 && next < beat + inc * BLK ? (int)((next - beat) / inc) : BLK;
  for (int i = 0; i < BLK; i++) {
    if (i == at) { bool bar = !((i32)(next + 0.5) & 3); env = 0.35f; s = 0; c = 1; w = bar ? 0.36f : 0.24f; }
    if (env < 0.0005f) { if (at <= i || at == BLK) return; i = at - 1; continue; }
    c -= s * w; s += c * w; env *= 0.993f; int x = (int)(s * env * 32000);
    for (int k = V.outmode == OUT_SPLIT_CUE; k < (V.outmode == OUT_STEREO || V.outmode == OUT_SPLIT_CUE ? 2 : 1); k++) lr[i * 2 + k] = (i16)mx_iclamp(lr[i * 2 + k] + x, -32768, 32767);
  }
}

// ------------------------------------------------------------------ one block
static void block(i16 *lr) {
  hal_dmb();
  for (u32 w = ring_w; ring_r != w;) { hal_dmb(); cmd_t c = ring[ring_r % RING]; hal_dmb(); ring_r++; eng_do(c.op, c.a, c.b, c.f); }
  if (xy_auto && ++xy_idle > SR / BLK / 3) { xy_auto = false; set_fx(xy_unit, false); } // finger lifted: no C_XY for a third of a second
  for (int d = 0; d < NDECK; d++) deck_get(d, &V.d[d]);
  adj_block(&V); seq_view(&V); if (ears) ear_step(); clock_step();
  double beat = ck.beat, inc = (double)(ck.adv * (1.0f / BLK));
  bool idle = ck.cur < 0 && ck.mode == -1 && !ck.set && !V.seq_run; // nothing plays and nobody chose a tempo: a deck with SYNC lit keeps its own instead of taking the 120 bpm of the resting clock
  deck_sync_clock(idle ? 0 : ck.bpm, beat, ck.cur);
  deck_render(0, cl[CH_A], cr[CH_A]); deck_render(1, cl[CH_B], cr[CH_B]);
  seq_run(beat, inc, BLK); midi_run(beat, inc, BLK, V.seq_run);
  syn_render(cl[CH_SYNTH], cr[CH_SYNTH]);
  if (M.want) for (int k = 0; k < 4 && M.w != M.r; k++) { u32 n = M.w - M.r, a = M.r & (MICN - 1); if (n > BLK) n = BLK; if (n > MICN - a) n = MICN - a; hal_dmb(); if (micrec) smp_mic(M.buf + a, (int)n); if (ears) listen_put(M.buf + a, (int)n, frames); hal_dmb(); M.r += n; }
  smp_tempo(ck.bpm); smp_render(cl[CH_PADS], cr[CH_PADS]); punch_run(cl[CH_SYNTH], cr[CH_SYNTH], cl[CH_PADS], cr[CH_PADS], beat, inc);
  mix_begin(); for (int c = 0; c < 4; c++) { mix_strip(c, cl[c], cr[c]); mix_add(c, cl[c], cr[c]); }
  f32 *bl, *br; mix_bus(&bl, &br); fx_all(bl, br); master_strip(bl, br);
  if (V.outmode == OUT_SYNC && (V.seq_run || V.d[0].playing || V.d[1].playing)) { // 2 pulses per beat, 5 ms
    double h = beat * 2; f32 p = (f32)(h - (double)(i32)h), k = (f32)inc * 2, w = k * (SR * 0.005f);
    for (int i = 0; i < BLK; i++) { pulse[i] = p < w; p += k; if (p >= 1) p -= 1; }
  } else memset(pulse, 0, sizeof pulse);
  mix_end(lr, V.outmode, pulse, mlr); if (V.outmode == OUT_MIDI) midi_render(lr, BLK);
  if (V.click && V.seq_run) click(lr, beat, inc);
  smp_master(mlr, BLK); memcpy(tapbuf + (tap_w & (TAPN - 1)) * 2, mlr, sizeof mlr); hal_dmb(); tap_w += BLK;
  rec_push(); ck.beat = beat + (double)ck.adv; frames += BLK; publish();
}
void eng_render(i16 *lr, int frames) {
  if (frames < BLK) return;
  u64 t = hal_us(); for (int i = 0; i + BLK <= frames; i += BLK) block(lr + i * 2);
  f32 u = (f32)(u32)(hal_us() - t) * (SR * 1e-6f) / frames; V.cpu += (u - V.cpu) * 0.1f; if (u > 1) V.xruns++;
}

// ------------------------------------------------------------------ loader thread
static void put32(u8 *p, u32 v) { p[0] = (u8)v; p[1] = (u8)(v >> 8); p[2] = (u8)(v >> 16); p[3] = (u8)(v >> 24); }
static bool rec_header(void) { // rewritten every two seconds, so the file is valid up to there after a power cut
  u8 h[44]; memcpy(h, "RIFF....WAVEfmt ", 16); u32 n = R.total * 4; put32(h + 4, n + 36); put32(h + 16, 16); put32(h + 20, 1 | 2 << 16); put32(h + 24, SR); put32(h + 28, SR * 4); put32(h + 32, 4 | 16 << 16); memcpy(h + 36, "data", 4); put32(h + 40, n);
  R.headed = R.total; return hal_write(R.fd, 0, h, 44) == 44;
}
static bool rec_open(void) {
  char p[64]; int fd; hal_mkdir("sdmc:/3ds"); hal_mkdir("sdmc:/3ds/dj3"); hal_mkdir("sdmc:/3ds/dj3/rec");
  for (;; R.num++) { if (R.num > 999) return false; int n = sx_copy(p, "sdmc:/3ds/dj3/rec/mix000.wav", sizeof p); p[n - 7] += (char)(R.num / 100); p[n - 6] += (char)(R.num / 10 % 10); p[n - 5] += (char)(R.num % 10); if ((fd = hal_open(p, 0)) < 0) break; hal_close(fd); }
  R.fd = hal_open(p, 1); R.total = 0; return R.fd >= 0 && rec_header();
}
static void rec_fail(void) { if (R.fd >= 0) { rec_header(); hal_close(R.fd); R.fd = -1; } R.err = 1; }
static bool rec_bg(void) {
  if (!R.busy) return false;
  if (R.err) { if (R.run) return false; R.r = R.w; R.err = 0; hal_dmb(); R.busy = 0; return true; }
  if (R.fd < 0) { if (!rec_open()) rec_fail(); return true; }
  hal_dmb(); bool run = R.run; hal_dmb(); u32 r = R.r, n = R.w - r, a = r & (R.cap - 1); hal_dmb();
  if (n >= REC_CHUNK || (!run && n)) {
    if (n > REC_CHUNK) n = REC_CHUNK;
    if (n > R.cap - a) n = R.cap - a;
    if (hal_write(R.fd, 44 + R.total * 4, R.buf + a * 2, n * 4) != (i32)(n * 4)) { rec_fail(); return true; }
    hal_dmb(); R.r = r + n; R.total += n; if (R.total - R.headed >= SR * 2 && !rec_header()) rec_fail();
    return true;
  }
  if (run) return false;
  rec_header(); hal_close(R.fd); R.fd = -1; R.num++; hal_dmb(); R.busy = 0; return true;
}
static bool mic_bg(void) {
  if (M.want && !M.on) M.on = hal_mic_start() < 0 ? 2 : 1;   // 2: no microphone, do not try again until released
  if (!M.want && M.on) { if (M.on == 1) hal_mic_stop(); M.on = 0; }
  if (M.on != 1) return false;
  u32 a = M.w & (MICN - 1), n = MICN - (M.w - M.r); if (n > MICN - a) n = MICN - a;
  if (n > 1024) n = 1024;
  int got = n ? hal_mic_read(M.buf + a, (int)n) : 0; if (got <= 0) return false;
  hal_dmb(); M.w += (u32)got; return true;
}
bool eng_background(void) { bool a = rec_bg(), b = mic_bg(), c = adj_background(), d = smp_background(); return a || b || c || d; }

void eng_init(void) {
  memset(&V, 0, sizeof V); memset(&ck, 0, sizeof ck); memset(&R, 0, sizeof R); memset(&M, 0, sizeof M); memset(fxg, 0, sizeof fxg);
  memset(fxquiet, 0, sizeof fxquiet); memset(fxlev, 0, sizeof fxlev); ring_w = ring_r = 0; tap_w = 0; chain = 0; xy_auto = false;
  ck.bpm = 120; ck.mode = ck.cur = -1; R.fd = -1; R.num = 1; V.armed_pad = -1;
  for (R.cap = 65536; R.cap >= 16384 && !(R.buf = arena_alloc(R.cap * 4, 32)); R.cap /= 2) { } // 2 seconds
  deck_init(); mix_init(); fx_init(); syn_init(); seq_init(); midi_init(); adj_init(); punch_init(); listen_reset(2); ears = micrec = ear_ok = false; ear_off = 0; frames = 0; smp_init();  // sampler last: it takes what is left
  for (int c = 0; c < NCH; c++) for (int p = 0; p < P_COUNT; p++) V.param[c][p] = 0.5f;
  for (int c = 0; c <= CH_MASTER; c++) {
    for (int p = P_GAIN; p <= P_FILTER; p++) set_param(c, p, 0.5f);
    V.param[c][P_RESO] = 0.6f; set_param(c, P_VOL, c == CH_SYNTH || c == CH_PADS ? 0.8f : 1); set_param(c, P_CUE, 0); if (c <= CH_B) set_param(c, P_SPEED, 1);
  }
  set_param(CH_MASTER, P_XFADE, 0.5f); set_param(CH_MASTER, P_XCURVE, 0); set_param(CH_MASTER, P_CUEMIX, 0); set_param(CH_MASTER, P_CUEVOL, 0.7f);
  for (int u = 0; u < 2; u++) { V.fx_type[u] = u ? FX_REVERB : FX_ECHO; fx_type(u, V.fx_type[u]); V.fx_assign[u] = 3; V.fx_beats[u] = u ? 1 : 0.5f; fx_beats(u, V.fx_beats[u]); set_fx(u, false); for (int p = P_WET; p <= P_FXB; p++) set_param(CH_FX0 + u, p, 0.5f); }
  for (int p = 0; p < NPART; p++) set_param(CH_PART0 + p, P_VOL, 1);
  fxuse[0] = fxuse[1] = 3; part_last = fx_last = 0; publish();
}
