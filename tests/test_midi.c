// core/midi.c -> simulated headphone output, cable and bridge input -> bridge/decode.c (the same file as in the bridge firmware).
// Build: python tools/cc.py test_midi.exe tests/test_midi.c bridge/decode.c core/mathx.c -- [quick | trouble]
#include "../core/midi.c"              // direct access to frame_of for the raw line test
#include "../bridge/decode.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

static int fails;
#define CHECK(c, ...) do { if (!(c)) { fails++; printf("FAIL %s:%d ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

// ------------------------------------------------------------------ channel
typedef struct {
  double peak;        // volts at the jack for a full-scale sample at this volume setting
  int invert; double lp /*Hz, console output filter*/, ppm, noise /*mV rms at the input*/, hum /*mV, 60 Hz*/;
  int iir;            // a second, analog low-pass (2 poles, phase shift) at the same frequency
  int gpio; double vhi, vlo;   // gpio: digital input with these thresholds instead of the ADC
} chan_t;
#define TAPS 32
#define PHASES 256
static float kern[PHASES + 1][TAPS]; static double kern_fc;
static void make_kern(double fc) {     // the console's DAC: band-limited, cut at fc
  if (fc == kern_fc) return; kern_fc = fc;
  for (int p = 0; p <= PHASES; p++) { double s = 0; for (int i = 0; i < TAPS; i++) {
      double x = i - TAPS / 2 + 1 - (double)p / PHASES, a = 2 * fc / SR, w = .5 + .5 * cos(M_PI * x / (TAPS / 2 + 1));
      double v = fabs(x) < 1e-9 ? a : sin(M_PI * a * x) / (M_PI * x); kern[p][i] = (float)(v * w); s += v * w; }
    for (int i = 0; i < TAPS; i++) kern[p][i] /= (float)s; }
}
typedef struct { chan_t c; float hist[TAPS * 2]; int hp; double in_t, out_t; double h1, h2, x1, x2, b[3], y1, y2; u32 rnd; int lvl; u64 nadc; } sim_t;
static float gauss(u32 *r) { float s = 0; for (int i = 0; i < 6; i++) s += mx_randf(r); return s * .7071f; } // variance 6/3 -> 1
static void sim_init(sim_t *s, chan_t c, u32 seed) { memset(s, 0, sizeof *s); s->c = c; s->rnd = seed * 2654435761u + 12345; make_kern(c.lp);
  double w = tan(M_PI * c.lp / BRX_RATE), n = 1 / (1 + sqrt(2) * w + w * w); s->b[0] = w * w * n; s->b[1] = 2 * (w * w - 1) * n; s->b[2] = (1 - sqrt(2) * w + w * w) * n; }

typedef void (*sink_fn)(void *ctx, int byte, double t); // t in seconds of console time
static void sim_push(sim_t *s, brx_t *d, i16 smp, sink_fn sink, void *ctx) { // one console sample in, about 7.6 ADC samples out
  s->hist[s->hp] = s->hist[s->hp + TAPS] = (float)smp / 32768.f; s->hp = (s->hp + 1) % TAPS;
  s->in_t += 1; double step = (double)SR / BRX_RATE * (1 + s->c.ppm * 1e-6);
  while (s->out_t < s->in_t) {
    double fr = s->out_t - (s->in_t - 1); const float *k = kern[(int)(fr * PHASES + .5)], *h = s->hist + s->hp; float v = 0;
    for (int i = 0; i < TAPS; i++) v += k[i] * h[i];
    double x = (double)v * s->c.peak * (s->c.invert ? -1 : 1);
    if (s->c.iir) { double w = x - s->b[1] * s->y1 - s->b[2] * s->y2; x = s->b[0] * (w + 2 * s->y1 + s->y2); s->y2 = s->y1; s->y1 = w; }
    double a1 = 1 - 2 * M_PI * 20 / BRX_RATE, a2 = 1 - 2 * M_PI * 265 / BRX_RATE; // 20 Hz output capacitor; 100 nF into 1k + 5k
    s->h1 = a1 * (s->h1 + x - s->x1); s->x1 = x; s->h2 = a2 * (s->h2 + s->h1 - s->x2); s->x2 = s->h1;
    double u = 1.65 + s->h2 * 5. / 6. + 1e-3 * (s->c.noise * (double)gauss(&s->rnd) + s->c.hum * sin(2 * M_PI * 60 * (double)s->nadc / BRX_RATE));
    if (s->c.gpio) { int l = s->lvl ? u > s->c.vlo : u > s->c.vhi; if (l != s->lvl) { s->lvl = l; brx_edge(d, (u32)(s->nadc * 16)); } else if (!(s->nadc & 255)) brx_time(d, (u32)(s->nadc * 16)); }
    else { double q = u / 3.3 * 4096; u16 w = (u16)(q < 0 ? 0 : q > 4095 ? 4095 : q); brx_adc(d, &w, 1); }
    s->nadc++; s->out_t += step;
    for (int b; (b = brx_get(d)) >= 0;) if (sink) sink(ctx, b, s->out_t / SR);
  }
}

// ------------------------------------------------------------------ 1. raw line: random bytes, random gaps, byte error rate
typedef struct { u32 sent, ok, wrong, lost; } ber_t;
static ber_t raw(chan_t c, double seconds, u32 seed) {
  static sim_t s; static brx_t d; sim_init(&s, c, seed); brx_init(&d);
  u32 r = seed + 99, bits = 0; int nb = 0, sub = 0, level = 1, gap = 600; ber_t e = {0};
  static struct { double t; u8 b; } sent[8]; u32 sw = 0, sr = 0, seen = 0; double lag = (FRAME_N + TAPS / 2 + 1);
  for (u32 i = 0; i < seconds * SR; i++) {
    if (!sub) {
      if (!nb) {
        if (gap > 0 || i > seconds * SR - 400) { gap--; bits = 1; nb = 1; }
        else { u8 b = (u8)(mx_rand(&r) >> 11); if (b >= 0xF8) b &= 0x7F; bits = frame_of(b); nb = FRAME_H; sent[sw % 8].t = i; sent[sw++ % 8].b = b; e.sent++; if (!(mx_rand(&r) >> 13 & 7)) gap = mx_rand(&r) >> 9 & 63; }
      }
      if (bits & 1) level = -level;
      bits >>= 1; nb--; sub = HALF;
    }
    sub--; sim_push(&s, &d, (i16)(level * AMP), NULL, NULL);
    while (sr != sw && sent[sr % 8].t + lag + 24 < i) { sr++; e.lost++; } // its time is over
    if (d.bytes != seen) {
      seen = d.bytes;
      if (sr != sw && fabs(i - (sent[sr % 8].t + lag)) < 20) { if (sent[sr % 8].b == d.last) e.ok++; else e.wrong++; sr++; } else e.wrong++;
    }
  }
  e.lost += sw - sr; return e;
}
static double min_peak(chan_t c, double secs) { // lowest volume without a single error
  double lo = 1e-4, hi = 2; c.peak = hi; ber_t b = raw(c, secs, 5); if (b.lost + b.wrong) return -1;
  for (int i = 0; i < 9; i++) { c.peak = sqrt(lo * hi); b = raw(c, secs, 5 + (u32)i); if (b.lost + b.wrong) lo = c.peak; else hi = c.peak; }
  return hi;
}

// ------------------------------------------------------------------ 2. messages through the public interface
typedef struct { u8 b[3]; double t; } rec_t;
static rec_t got[60000]; static int ngot; static double clk[60000]; static int nclk; static struct { u8 b; double t; } sys[512]; static int nsys;
static u8 ms[3]; static int mn; static u8 sx[8]; static int sxn, nvoice; static struct { u8 cc[16][128], prog[16], par[256]; int bend[16], n[16]; double t[4096]; int nt; } X;
static struct { bool run; i32 pos, from; u8 on[16][128]; int stuck; } Y; // the synth: sequencer position in clocks, sounding notes, note-ons for a note whose note off never came
static void synth(int b) {
  if (b == 0xF8) { if (Y.run) Y.pos++; } else if (b == 0xFA) { Y.run = true; Y.pos = -1; } else if (b == 0xFB) { Y.run = true; Y.pos = Y.from - 1; } else if (b == 0xFC) Y.run = false;
  CHECK(b == 0xF8 || (b >= 0xFA && b <= 0xFC), "byte %02X reached the synth", (unsigned)b);
}
static void synth_msg(const u8 *b) { if (b[0] == 0xF2) Y.from = (b[1] | b[2] << 7) * 6; else if ((b[0] & 0xF0) == 0x90) { u8 *o = &Y.on[b[0] & 15][b[1]]; if (b[2] && *o) Y.stuck++; *o = b[2] != 0; } }
static void sink(void *ctx, int b, double t) { (void)ctx;
  if (b >= 0xF8) synth(b);
  if (b == 0xF8) { if (nclk < 60000) clk[nclk++] = t; return; }
  if (b > 0xF8) { if (nsys < 512) { sys[nsys].b = (u8)b; sys[nsys++].t = t; } return; }
  if (b == 0xF7) { CHECK(sxn == 5 && sx[0] == 0x43 && sx[1] == 0x10, "voice parameter of %d bytes", sxn); X.par[sx[2] << 7 | sx[3]] = sx[4]; X.n[15]++; nvoice++; sxn = 0; return; }
  if (b == 0xF0) { CHECK(!mn && !sxn, "message cut in half"); sxn = 0; ms[0] = 0xF0; mn = -1; return; }
  if (mn == -1 && !(b & 128)) { if (sxn < 5) sx[sxn++] = (u8)b; if (sxn == 5) mn = 0; return; }
  if (b & 128) { CHECK(!mn, "message cut in half"); ms[0] = (u8)b; mn = 1; return; }
  CHECK(mn > 0, "data byte without status"); if (mn <= 0) return;
  ms[mn++] = (u8)b; int k = ms[0] >> 4, ch = ms[0] & 15; if (mn == 2 && k == 12) { mn = 0; X.prog[ch] = ms[1]; X.n[k]++; return; }
  if (mn == 3 && (k == 11 || k == 14)) { X.n[k]++; if (X.nt < 4096) X.t[X.nt++] = t; if (k == 11) X.cc[ch][ms[1]] = ms[2]; else X.bend[ch] = (ms[1] | ms[2] << 7) - 8192; if (k == 14) { mn = 0; return; } }
  if (mn == 3) { mn = 0; synth_msg(ms); if (ngot < 60000) { memcpy(got[ngot].b, ms, 3); got[ngot++].t = t; } }
}
static sim_t S; static brx_t D; static double beat, bpf; static u32 pos;
static void begin(chan_t c, u32 seed, double bpm) { midi_init(); sim_init(&S, c, seed); brx_init(&D); ngot = nclk = nsys = mn = 0; memset(&Y, 0, sizeof Y); beat = 0; bpf = bpm / 60 / SR; pos = 0; }
static void block(bool run, bool cable) {
  i16 lr[BLK * 2]; for (int i = 0; i < BLK * 2; i++) lr[i] = 1234;
  midi_run(beat, bpf, BLK, run); if (run) beat += bpf * BLK;
  if (cable) midi_render(lr, BLK); else for (int i = 0; i < BLK; i++) lr[2 * i + 1] = 0;
  for (int i = 0; i < BLK; i++) { if (lr[2 * i] != 1234) { CHECK(0, "left channel touched"); break; } sim_push(&S, &D, lr[2 * i + 1], sink, NULL); }
  pos += BLK;
}
static u8 on_state[16][128]; // sounding notes as the synth sees them
static int replay(void) { memset(on_state, 0, sizeof on_state); int n = 0;
  for (int i = 0; i < ngot; i++) { u8 *b = got[i].b; if ((b[0] & 0xF0) == 0x90) on_state[b[0] & 15][b[1]] = b[2] != 0; }
  for (int c = 0; c < 16; c++) for (int k = 0; k < 128; k++) n += on_state[c][k]; return n; }
static const chan_t GOOD = { .peak = .4, .lp = 14000, .ppm = 300, .noise = 2, .hum = 3 };

static void test_clock(void) {
  double worst = 0;
  for (int k = 0; k < 3; k++) {
    double bpm = k == 0 ? 120 : k == 1 ? 174.37 : 87.1; begin(GOOD, 7, bpm); midi_route(0, 1); midi_route(1, 2);
    for (int i = 0; i < 8; i++) block(false, true);
    double t0 = (double)pos / SR; u32 r = 3; int held[2] = { -1, -1 }, before_ = nclk; // clocks run before the start, too
    for (int i = 0; i < 128 * 8; i++) { // with heavy note traffic
      for (int p = 0; p < 2; p++) if (!(mx_rand(&r) >> 10 & 3)) { if (held[p] >= 0) midi_note(p, held[p], 0, 10); held[p] = 40 + (int)(mx_rand(&r) >> 12 & 31); midi_note(p, held[p], .8f, 10 + (int)(mx_rand(&r) >> 9 & 127)); }
      block(true, true);
    }
    double sum = 0, lo = 1e9, hi = -1e9; int n = 0, first = -1; double first_dev = 0;
    for (int i = 0; i < nclk; i++) if (nsys && clk[i] > sys[0].t) { double dev = clk[i] - (t0 + n / (24 * bpm / 60)); if (first < 0) { first = i; first_dev = dev; n = 1; continue; } if (dev < lo) lo = dev; if (dev > hi) hi = dev; sum += dev; n++; }
    double jit = (hi - lo) * 1e3; if (jit > worst) worst = jit;
    printf("clock %.2f bpm with %d notes: %d clocks, delay %.2f ms, jitter %.3f ms peak to peak; the first one after Start %.2f ms\n", bpm, ngot, n, sum / (n - 1) * 1e3, jit, first_dev * 1e3); CHECK(first_dev < .006, "first clock");
    CHECK(before_ >= 1, "no clock while stopped"); CHECK(abs(n - (int)(8 * 128 * (double)BLK / SR * bpm / 60 * 24)) <= 1, "clock count %d", n);
    CHECK(nsys == 1 && sys[0].b == 0xFA, "start missing (%d)", nsys); CHECK(sys[0].t < clk[first] && sys[0].t > t0, "start must come just before the first clock");
    block(false, true); block(false, true); CHECK(nsys == 2 && sys[1].b == 0xFC, "stop missing");
    CHECK(D.errors == 0, "line errors %u", D.errors);
  }
  CHECK(worst < .2, "clock jitter");
}
static void test_continue(void) {
  begin(GOOD, 8, 120); for (int i = 0; i < 8; i++) block(false, true);
  for (int i = 0; i < 100; i++) block(true, true); // 1.56 beats
  block(false, true); block(false, true); double t1 = (double)pos / SR, b1 = beat;
  for (int i = 0; i < 400; i++) block(true, true);
  CHECK(nsys == 3 && sys[0].b == 0xFA && sys[1].b == 0xFC && sys[2].b == 0xFB, "start, stop, continue: %d", nsys);
  CHECK(ngot == 1 && got[0].b[0] == 0xF2 && got[0].b[1] == 16 && got[0].b[2] == 0, "song position"); CHECK(got[0].t < sys[2].t, "position after continue");
  double bar = t1 + (4 - b1) * .5, next = 0; for (int i = 0; i < nclk; i++) if (clk[i] > sys[2].t) { next = clk[i]; break; }
  printf("continue: first clock %.2f ms after the bar line\n", (next - bar) * 1e3); CHECK(next > bar && next < bar + .004, "continue not on the bar");
  beat += 1.5; int s0 = nsys; for (int i = 0; i < 400; i++) block(true, true); // a jump
  CHECK(nsys == s0 + 2 && sys[s0].b == 0xFC && sys[s0 + 1].b == 0xFB, "after a jump: stop, continue at the bar (%d)", nsys - s0);
  beat += 8; s0 = nsys; for (int i = 0; i < 100; i++) block(true, true); CHECK(nsys == s0, "a jump by whole bars needs no restart");
}
static void test_notes(chan_t c, const char *name, int blocks) { // random playing, routing changes and panics; nothing may hang, nothing may get lost
  begin(c, 21, 126); static struct { u8 b[3]; double t; } want[60000]; int nw = 0; u32 r = 77; u8 down[NPART][128] = {{0}};
  for (int p = 0; p < 3; p++) midi_route(p, p + 1);
  for (int i = 0; i < 12; i++) block(false, true);
  for (int i = 0; i < blocks; i++) {
    int p = (int)(mx_rand(&r) >> 12) % 3;
    if (!(mx_rand(&r) >> 12 & 3)) { int n = 36 + (int)(mx_rand(&r) >> 12 & 31), o = (int)(mx_rand(&r) >> 12 & 255), v = down[p][n] ? 0 : 2 + (int)((mx_rand(&r) >> 12) % 126);
      down[p][n] = v > 0; midi_note(p, n, v ? (v - 1) / 126.f : 0, o);
      if (v && nw < 60000) { want[nw].b[0] = (u8)(0x90 | p); want[nw].b[1] = (u8)n; want[nw].b[2] = (u8)v; want[nw++].t = (double)(pos + (u32)o) / SR; } }
    block(true, true);
  }
  int j = 0, missing = 0, extra = 0; double lat = 0, worst = 0; // compare the note-ons in order, per channel
  for (int ch = 0; ch < 3; ch++) { j = 0; for (int i = 0; i < nw; i++) { if ((want[i].b[0] & 15) != ch) continue;
      while (j < ngot && !(got[j].b[0] == (0x90 | ch) && got[j].b[2])) j++;
      if (j < ngot && !memcmp(got[j].b, want[i].b, 3)) { double l = got[j].t - want[i].t; lat += l; if (l > worst) worst = l; j++; } else missing++; }
    for (; j < ngot; j++) if (got[j].b[0] == (0x90 | ch) && got[j].b[2]) extra++; }
  int down_n = 0; for (int p = 0; p < 3; p++) for (int n = 0; n < 128; n++) down_n += down[p][n];
  int sounding = replay();
  printf("%s: %d notes, %d missing, %d wrong, latency mean %.2f ms, worst %.2f ms, line errors %u, sounding %d of %d\n", name, nw, missing, extra, nw > missing ? lat / (nw - missing) * 1e3 : 0, worst * 1e3, D.errors, sounding, down_n);
  CHECK(!missing && !extra && !D.errors, "notes lost"); CHECK(sounding == down_n, "note state"); CHECK(worst < .02, "latency");
  midi_route(0, 5); midi_route(1, 0); for (int i = 0; i < 40; i++) block(true, true); sounding = replay();
  int left = 0; for (int n = 0; n < 128; n++) left += down[2][n]; CHECK(sounding == left, "routing change left %d notes, %d expected", sounding, left);
  midi_note(0, 60, 1, 200); midi_route(0, 6); midi_note(0, 61, 1, 0); midi_panic(); for (int i = 0; i < 40; i++) block(true, true);
  CHECK(replay() == 0, "panic left notes"); int cc = 0; for (int i = 0; i < ngot; i++) cc += (got[i].b[0] & 0xF0) == 0xB0 && got[i].b[1] == 123; CHECK(cc >= 3 + 2, "all notes off: %d", cc);
}
static void test_chord(void) {
  begin(GOOD, 31, 120); midi_route(0, 1); for (int i = 0; i < 12; i++) block(false, true);
  double t = (double)pos / SR; for (int i = 0; i < 4; i++) midi_note(0, 60 + 3 * i, .7f, 0);
  int g = ngot; block(false, true); block(false, true); block(false, true); block(false, true);
  printf("chord of 4: notes arrive after %.1f %.1f %.1f %.1f ms\n", (got[g].t - t) * 1e3, (got[g + 1].t - t) * 1e3, (got[g + 2].t - t) * 1e3, (got[g + 3].t - t) * 1e3);
  CHECK(ngot == g + 4, "chord");
  // cable pulled: the bridge itself releases the notes
  for (int i = 0; i < 12; i++) block(false, false);
  CHECK(replay() == 0, "cable out left notes"); CHECK(nsys && sys[nsys - 1].b == 0xFC, "no stop after cable out");
  // drums, shared channel, local switch
  midi_route(0, 0); midi_route(3, 10 + 32); midi_route(1, 3 + 32); midi_route(2, 3);
  CHECK(midi_local(1), "own voice must play while the mode is off"); for (int i = 0; i < 12; i++) block(false, true);
  CHECK(!midi_local(1) && midi_local(2) && midi_local(0), "midi_local"); ngot = 0;
  midi_note(3, 0, 1, 0); midi_note(1, 50, 1, 0); midi_note(2, 50, 1, 20); midi_note(1, 50, 0, 60); for (int i = 0; i < 8; i++) block(false, true);
  CHECK(got[0].b[0] == 0x99 && got[0].b[1] == 36, "drum map"); replay(); CHECK(on_state[2][50], "one part released a note that the other still holds");
  midi_note(2, -1, 0, 0); midi_note(3, 0, 0, 0); for (int i = 0; i < 8; i++) block(false, true); CHECK(replay() == 0, "part off");
}
static void test_dropouts(void) { // a bad plug: bursts of noise. Errors are allowed, wrong or stuck notes are not
  begin(GOOD, 41, 120); midi_route(0, 1); u32 r = 9; int bad_notes = 0; for (int i = 0; i < 12; i++) block(false, true);
  for (int i = 0; i < 3000; i++) { int n = 40 + (i / 4 % 12); if (i % 4 == 0) midi_note(0, n, .5f, 0); if (i % 4 == 2) midi_note(0, n, 0, 0);
    S.c.noise = mx_rand(&r) >> 12 & 15 ? 2 : 400; block(true, true); }
  S.c.noise = 2; for (int i = 0; i < 12; i++) block(true, true);
  for (int i = 0; i < ngot; i++) if (got[i].b[0] != 0x90 && got[i].b[0] != 0xB0) bad_notes++; else if (got[i].b[0] == 0x90 && (got[i].b[1] < 40 || got[i].b[1] > 51 || (got[i].b[2] && got[i].b[2] != 64))) bad_notes++;
  int hang = replay(); printf("noise bursts in 6 %% of the time: %u line errors, %d wrong messages of %d, %d hanging\n", D.errors, bad_notes, ngot, hang);
  CHECK(bad_notes <= 3, "wrong messages"); CHECK(hang <= 1, "hanging notes");
}
static void test_garbage(void) { // music or an open input on the data channel must not play the synth
  chan_t c = GOOD; int out = 0;
  for (int k = 0; k < 4; k++) { begin(c, 50 + (u32)k, 120); u32 r = 5; double ph = 0; float lp = 0; S.c.noise = k == 3 ? 30 : 2;
    for (int i = 0; i < 20 * SR; i++) { float v; ph += (k == 0 ? 8182 : 200 + 6000 * (.5 + .5 * sin(i * 1e-5))) / SR; float w = mx_randf(&r); lp += .3f * (w - lp);
      v = k == 0 ? (float)sin(2 * M_PI * ph) * .5f : k == 1 ? w * .5f : k == 2 ? (sin(2 * M_PI * ph) > 0 ? .4f : -.4f) + lp * .2f : 0; sim_push(&S, &D, (i16)(v * 32000), sink, NULL); }
    out += ngot + nclk; printf("garbage %d (%s): %d messages, %d clocks\n", k, k == 0 ? "tone" : k == 1 ? "white noise" : k == 2 ? "square sweep" : "open input", ngot, nclk); }
  CHECK(out == 0, "garbage was taken for MIDI");
}

// Is the synth's sequencer on the same 16th of the bar as ours?
static bool in_step(void) { if (!Y.run) return false; i32 d = bar_pos(m.tick - 1 - Y.pos); return d <= 1; } // 1: the last clock is still on its way
static void test_heal(int seeds) { // the synth's sequencer must find back after every kind of trouble, at the latest at the next bar line but one
  int out[6] = {0};
  for (int k = 0; k < seeds; k++) {
    begin(GOOD, 60 + (u32)k, 125); midi_route(0, 1); for (int i = 0; i < 12 + k; i++) block(false, true);
    for (int i = 0; i < 300; i++) block(true, true);
    CHECK(in_step(), "undisturbed: synth at %d", (int)Y.pos);
    // a crackle of 8 ms, five times
    for (int c = 0; c < 5; c++) { S.c.noise = 400; block(true, true); S.c.noise = 2; for (int i = 0; i < 17 + k; i++) block(true, true); }
    for (int i = 0; i < 520; i++) block(true, true);
    out[0] += !in_step();
    // plug out for 0.2 s
    for (int i = 0; i < 25; i++) { S.c.peak = 0; block(true, true); } S.c.peak = GOOD.peak; for (int i = 0; i < 520; i++) block(true, true);
    out[1] += !in_step();
    // the bridge gets its power back
    brx_init(&D); mn = 0; memset(&Y, 0, sizeof Y); for (int i = 0; i < 520; i++) block(true, true);
    out[2] += !in_step();
    // cable mode switched on while the sequencer runs, a little before a bar line
    begin(GOOD, 90 + (u32)k, 125); midi_route(0, 1); beat = 4 - .055 * (k + .5) / seeds; for (int i = 0; i < 400; i++) block(true, true);
    out[3] += !in_step();
    // the stop is hit by a crackle; the clock runs on, so the synth would play on
    S.c.noise = 400; block(false, true); block(false, true); S.c.noise = 2; for (int i = 0; i < 80; i++) block(false, true);
    out[4] += Y.run;
    // tempo 40 to 300 and back, fast, with chords
    begin(GOOD, 120 + (u32)k, 125); midi_route(0, 1); for (int i = 0; i < 12 + k; i++) block(false, true);
    for (int i = 0; i < 700; i++) { bpf = (170 + 130 * sin(i * .07 + k)) / 60 / SR; if (i % 16 == 0) for (int q = 0; q < 4; q++) midi_note(0, 50 + 4 * q, 1, 0); if (i % 16 == 9) midi_note(0, -1, 0, 0); block(true, true); }
    out[5] += !in_step(); CHECK(nsys == 1, "tempo change: %d start or stop messages", nsys);
  }
  printf("synth out of step two bars later, of %d tries: after crackles %d, plug out %d, bridge restarted %d, mode switched on while running %d, still running after a hit stop %d, tempo sweeps %d\n", seeds, out[0], out[1], out[2], out[3], out[4], out[5]);
  CHECK(!(out[0] + out[1] + out[2] + out[3] + out[4] + out[5]), "the synth's sequencer stays out of step");
}
static void test_stuck(int seeds) { // note offs under fire, dense playing
  int stuck = 0, hang = 0, n = 0;
  for (int k = 0; k < seeds; k++) {
    begin(GOOD, 200 + (u32)k, 120); midi_route(0, 1); midi_route(1, 2); u32 r = 5 + (u32)k; for (int i = 0; i < 12; i++) block(false, true);
    for (int i = 0; i < 1500; i++) { for (int p = 0; p < 2; p++) { int v = 40 + ((i + 3 * p) / 6 % 12); if ((i + 3 * p) % 6 == 0) midi_note(p, v, .5f, 100); if ((i + 3 * p) % 6 == 3) midi_note(p, v, 0, 30); }
      S.c.noise = i % 13 == 0 && (mx_rand(&r) >> 12 & 1) ? 400 : 2; block(true, true); } // never two bursts within 100 ms
    S.c.noise = 2; for (int p = 0; p < 2; p++) midi_note(p, -1, 0, 0);
    for (int i = 0; i < 30; i++) block(true, true);
    for (int c = 0; c < 16; c++) for (int q = 0; q < 128; q++) hang += Y.on[c][q]; stuck += Y.stuck; n += ngot;
  }
  printf("single crackles in dense playing: %d messages, %d note offs lost for good, %d notes hanging at the end\n", n, stuck, hang); CHECK(stuck + hang == 0, "lost note offs");
}
static void test_route_crackle(void) { // the note offs of a routing change are hit by a crackle
  int hang = 0; for (int k = 0; k < 8; k++) { begin(GOOD, 300 + (u32)k, 120); midi_route(0, 1); for (int i = 0; i < 12; i++) block(false, true);
    for (int i = 0; i < 3; i++) midi_note(0, 60 + i, 1, 0); for (int i = 0; i < 6; i++) block(false, true);
    midi_route(0, 2); S.c.noise = 400; block(false, true); block(false, true); S.c.noise = 2; for (int i = 0; i < 40; i++) block(false, true); hang += replay(); }
  printf("routing change under a crackle: %d of 24 notes hanging\n", hang); CHECK(!hang, "routing change left notes");
}
static void test_analog(void) { // moving the volume slider, music leaking into the data channel, sample counter wrap (every 17.9 minutes)
  begin(GOOD, 400, 120); midi_route(0, 1); for (int i = 0; i < 12; i++) block(false, true); int want = 0;
  for (int i = 0; i < 2000; i++) { S.c.peak = .5 * pow(10, -.5 + .5 * sin(i * .05)); if (i % 4 == 0) midi_note(0, 40 + i / 4 % 40, .5f, 0), want++; if (i % 4 == 2) midi_note(0, 40 + i / 4 % 40, 0, 0); block(true, true); }
  int on = 0; for (int i = 0; i < ngot; i++) on += got[i].b[0] == 0x90 && got[i].b[2]; printf("volume slider moving 20 dB up and down 2.5 times a second... %d of %d notes, %u line errors\n", on, want, D.errors); CHECK(on >= want - 1 && !D.errors, "volume change");
  begin(GOOD, 401, 120); midi_route(0, 1); D.n = 0u - 3 * BRX_RATE; D.t_edge = D.t_valid = D.n * 16; for (int i = 0; i < 1200; i++) { if (i % 4 == 0) midi_note(0, 60, .5f, 0); if (i % 4 == 2) midi_note(0, 60, 0, 0); block(true, true); }
  printf("counter wrap: %u errors, %d messages\n", D.errors, ngot); CHECK(!D.errors, "wrap");
}

static void test_ext(void) { // controllers of the outside synth: newest value, sent twice, never in the way of notes, back at rest at the end
  begin(GOOD, 500, 120); memset(&X, 0, sizeof X); nvoice = 0; midi_route(0, 1); midi_ext(1, 0xB0, 72, 5); for (int i = 0; i < 12; i++) block(false, true); CHECK(!X.cc[0][72], "sent although the mode was off");
  for (int i = 0; i < 24; i++) midi_ext(2, 0xB0, 70 + i, i + 1); midi_ext(1, 0xC0, 100, 0); midi_ext(1, 0xC0, 127, 0); midi_ext(1, 0xF0, 134, 31); midi_ext(1, 0xF0, 0, 99); midi_ext(1, 0xE0, 16383, 0); midi_ext(1, 0xB0, 64, 127); midi_ext(1, 0xB0, 1, 9); midi_ext(1, 0xF0, 156, 1); midi_ext(0, 0xB0, 1, 1); midi_ext(17, 0xB0, 1, 1);
  int i0 = 0; bool all = false; for (; i0 < 200 && !all; i0++) { block(true, true); all = X.prog[0] == 127 && X.par[134] == 31 && X.par[0] == 99 && X.bend[0] == 8191 && X.cc[0][64] == 127 && X.cc[0][1] == 9; for (int i = 0; i < 24; i++) all &= X.cc[1][70 + i] == i + 1; }
  printf("30 settings at once: all there after %.0f ms\n", i0 * BLK * 1e3 / SR); CHECK(all, "settings missing"); for (int i = 0; i < 100; i++) block(true, true); CHECK(X.n[12] == 1, "voice number sent %d times", X.n[12]); CHECK(X.n[11] == 53 /* 26 twice, and all notes off at the start */ && X.n[14] == 2 && nvoice == 4, "each twice: %d %d %d", X.n[11], X.n[14], nvoice);
  // a fader that never stops, with notes
  double lat = 0, worst = 0; int nn = 0; X.nt = 0; ngot = 0; for (int i = 0; i < 2000; i++) { midi_ext(2, 0xB0, 72, i & 127); midi_ext(1, 0xE0, i * 8 & 16383, 0); double t = (double)pos / SR; int g = ngot; if (i % 8 == 0) midi_note(0, 40 + i / 8 % 40, .5f, 0); block(true, true); if (i % 8 == 0) { for (int k = 0; k < 3; k++) { i++; block(true, true); } for (; g < ngot; g++) if (got[g].b[0] == 0x90 && got[g].b[2]) { double l = got[g].t - t; lat += l; nn++; if (l > worst) worst = l; break; } } if (i % 8 == 4) midi_note(0, -1, 0, 0); }
  printf("two faders in motion: %d values in %.1f s; notes: %d, delay mean %.1f ms, worst %.1f ms\n", X.nt, 2000. * BLK / SR, nn, lat / nn * 1e3, worst * 1e3); CHECK(nn == 250 && worst < .02 && X.nt > 500, "notes under fader motion"); CHECK(!D.errors, "line errors");
  midi_note(0, 60, 1, 0); midi_ext(1, 0xB0, 64, 127); for (int i = 0; i < 40; i++) block(true, true); CHECK(X.cc[0][64] == 127 && X.bend[0], "test itself"); midi_panic(); for (int i = 0; i < 40; i++) block(true, true); CHECK(!X.cc[0][64] && !X.bend[0] && !X.cc[0][1] && !replay(), "panic: pedal %d, bend %d, wheel %d", X.cc[0][64], X.bend[0], X.cc[0][1]);
  midi_ext(1, 0xB0, 64, 127); midi_ext(1, 0xE0, 3, 0); for (int i = 0; i < 40; i++) block(true, true); for (int i = 0; i < 12; i++) block(true, false); CHECK(!X.cc[0][64] && !X.bend[0], "cable out: pedal %d, bend %d", X.cc[0][64], X.bend[0]);
  int lost = 0; for (int k = 0; k < 40; k++) { begin(GOOD, 520 + (u32)k, 120); memset(&X, 0, sizeof X); for (int i = 0; i < 12; i++) block(true, true); midi_ext(1, 0xB0, 70, 127); S.c.noise = 400; block(true, true); S.c.noise = 2; for (int i = 0; i < 30; i++) block(true, true); lost += X.cc[0][70] != 127; } // a crackle right on it
  printf("a switch under a crackle: %d of 40 lost\n", lost); CHECK(!lost, "switch lost"); mn = sxn = 0;
}

int main(int argc, char **argv) {
  bool quick = argc > 1 && !strcmp(argv[1], "quick"); double T = quick ? 4 : 20;
  if (argc > 1 && !strcmp(argv[1], "trouble")) { test_heal(8); test_stuck(6); test_route_crackle(); test_analog(); return fails != 0; }
  // 1. matrix: volume, polarity, low-pass, clock error
  static const double gain[] = { .05, .1, .25, .5, 1 }, lp[] = { 12000, 14000, 16000 }, ppm[] = { -10000, -200, 200, 10000 };
  ber_t all = {0}; int k = 0;
  for (int g = 0; g < 5; g++) for (int l = 0; l < 3; l++) for (int p = 0; p < 4; p++) {
    chan_t c = { .peak = gain[g], .invert = k & 1, .iir = k >> 1 & 1, .lp = lp[l], .ppm = ppm[p], .noise = 2, .hum = 3 }; ber_t e = raw(c, T / 10, 100 + (u32)k++);
    if (e.lost + e.wrong) printf("  gain %.2f lp %.0f ppm %.0f: %u of %u lost, %u wrong\n", gain[g], lp[l], ppm[p], e.lost, e.sent, e.wrong);
    all.sent += e.sent; all.lost += e.lost; all.wrong += e.wrong; }
  printf("matrix of %d channels (full scale at the jack 0.05..1 V peak, 12-16 kHz, half of them with 2 more poles, +-200 ppm..1 %%, both polarities): %u bytes, %u lost, %u wrong\n", k, all.sent, all.lost, all.wrong);
  CHECK(all.lost + all.wrong == 0, "byte errors");
  // 2. long run in the hardest corner
  chan_t h = { .peak = .05, .invert = 1, .lp = 12000, .ppm = 10000, .noise = 2, .hum = 5 }; ber_t e = raw(h, quick ? 20 : 240, 1);
  printf("long run, 0.05 V, 12 kHz, 1 %%: %u bytes, %u lost, %u wrong\n", e.sent, e.lost, e.wrong); CHECK(e.lost + e.wrong == 0, "long run");
  // 3. lowest volume, ADC against a digital input
  for (int l = 0; l < 3; l += 1) { chan_t c = { .lp = lp[l], .ppm = 300, .noise = 2, .hum = 3 }; double a = min_peak(c, T / 5); c.gpio = 1; c.vhi = 1.75; c.vlo = 1.55; double b = min_peak(c, T / 5);
    c.vhi = 1.9; c.vlo = 1.6; double w = min_peak(c, T / 5); c.gpio = 0; c.noise = 8; c.hum = 20; double z = min_peak(c, T / 5);
    printf("lowest full-scale level, low-pass %.0f Hz: ADC %.0f mV peak, with 8 mV noise and 20 mV hum %.0f mV; digital input 1.55/1.75 V: %.0f mV; 1.6/1.9 V: %.0f mV (-1 = never)\n", lp[l], a * 1e3, z * 1e3, b * 1e3, w * 1e3); if (a > .05 || a < 0) CHECK(0, "sensitivity"); }
  // 4. everything else
  test_clock(); test_continue(); test_notes(GOOD, "notes", quick ? 1000 : 8000);
  chan_t c = { .peak = .05, .invert = 1, .lp = 12000, .ppm = -10000, .noise = 2, .hum = 5 }; test_notes(c, "notes, worst channel", quick ? 500 : 3000);
  test_chord(); test_ext(); test_dropouts(); test_garbage(); test_heal(quick ? 3 : 8); test_stuck(quick ? 2 : 6); test_route_crackle(); test_analog();
  printf(fails ? "%d FAILED\n" : "all passed\n", fails); return fails != 0;
}
