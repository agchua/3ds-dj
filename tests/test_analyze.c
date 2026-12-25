// Tests analyze.c on generated tracks. Build with core/analyze.c core/mathx.c. Usage: test_analyze [all|edge|tempo|key|misc|rhythm [seed [rounds]]]
// The rules were tuned on rhythm seed 1; other seeds are unseen tracks. ALL=1 in the environment lists every rhythm track.
#include "dj.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <time.h>
enum { HOUSE, BREAK, DNB, HIPHOP, TRANCE, ROCK, TWOSTEP, DEMBOW, HALFTIME, NSTYLE };
static const char *const sname[NSTYLE] = { "house", "breakbeat", "dnb", "hiphop", "trance", "rock 8ths", "2-step", "dembow", "half-time" };
typedef struct { int style; double bpm, start; f32 swing; int intro /*beats with hats only*/, brk /*beats of break in the middle, 0 none*/, key /*0..23, -1 = none*/, prog, rot /*start inside the progression*/; f32 drums, detune, chords; double secs, human /*seconds of random timing, also uneven velocity*/; } spec;
#define MAXF (SR * 400)
static f32 *mixb; static i16 *pcm; static void *st; static u32 rng = 1;
static f32 smp[6][SR]; // kick snare hat clap ghost ride
static f32 nz(void) { return mx_randf(&rng); }
static void drums(void) {
  double ph = 0; f32 a = 0, b = 0;
  for (int i = 0; i < SR; i++) {
    double t = (double)i / SR; ph += (48 + 170 * exp(-t * 38)) / SR; f32 n = nz(); a += 0.45f * (n - a); b += 0.12f * (n - b);
    smp[0][i] = (f32)(0.9 * sin(6.28318530718 * ph) * exp(-t * 9) + 0.25 * (double)n * exp(-t * 700));
    smp[1][i] = (f32)((0.55 * (double)(n - b) + 0.4 * sin(6.28318530718 * 190 * t)) * exp(-t * 17));
    smp[2][i] = (f32)(0.35 * (double)(n - a) * exp(-t * 55)); smp[3][i] = (f32)(0.6 * (double)(a - b) * exp(-t * 20)); smp[4][i] = smp[1][i] * 0.3f; smp[5][i] = (f32)(0.2 * (double)(n - a) * exp(-t * 9));
  }
}
static double human;
static void hit(int s, double t, f32 g, int n) { if (human > 0) t += human * (double)nz(), g *= 0.8f + 0.2f * nz();
  int p = (int)(t * SR + 0.5); for (int i = 0; i < SR / 2 && p + i < n; i++) if (p + i >= 0) mixb[p + i] += smp[s][i] * g; }
static void tone(double t0, double len, double midi, f32 g, int harm, int n) { // additive saw like tone; sine recursion keeps the generator quick
  double f = 440 * exp2((midi - 69) / 12); int p = (int)(t0 * SR), m = (int)(len * SR);
  for (int h = 1; h <= harm && f * h < 6000; h++) {
    double w = 6.28318530718 * f * h / SR, c = 2 * cos(w), y1 = 0, y0 = sin(w);
    for (int i = 0; i < m && p + i < n; i++) { double y = c * y0 - y1; y1 = y0; y0 = y; f32 e = i < 200 ? i / 200.0f : i > m - 600 ? (m - i) / 600.0f : 1; if (p + i >= 0) mixb[p + i] += (f32)y1 * g * e / h; }
  }
}
// chord progressions as (semitones above the tonic, 0 major 1 minor), one chord per bar
static const i8 progs[2][3][4][2] = { { { {0,0},{7,0},{9,1},{5,0} }, { {0,0},{5,0},{7,0},{0,0} }, { {0,0},{9,1},{2,1},{7,0} } },
                                      { { {0,1},{8,0},{3,0},{10,0} }, { {0,1},{5,1},{7,0},{0,1} }, { {0,1},{10,0},{8,0},{10,0} } } };
static int make(const spec *s) {
  int n = (int)(s->secs * SR); if (n > MAXF) n = MAXF;
  human = s->human; u32 keep = rng; rng = 77; // the same spec always gives the same samples
  memset(mixb, 0, (size_t)n * sizeof *mixb); double B = 60 / s->bpm; int beats = (int)((s->secs - s->start) / B); f32 d = s->drums;
  for (int k = 0; k < beats; k++) {
    double t = s->start + k * B, sw = (double)s->swing * B / 4; int q = k & 3; bool on = k >= s->intro && !(s->brk && k >= beats / 2 / 4 * 4 && k < beats / 2 / 4 * 4 + s->brk);
    #define AT(x) (t + (x) * B / 4 + (((x) & 1) ? sw : 0)) /* 16th x of this beat, swing delays the odd ones */
    if (d > 0) switch (s->style) {
      case HOUSE: if (on) { hit(0, t, d, n); if (q & 1) hit(3, t, d * 0.8f, n); } hit(2, AT(2), d, n); hit(2, AT(1), d * 0.3f, n); hit(2, AT(3), d * 0.4f, n); break;
      case TRANCE: if (on) { hit(0, t, d, n); if (q & 1) hit(3, t, d * 0.5f, n); } hit(5, AT(2), d * 1.4f, n); break;
      case BREAK: case DNB: hit(2, t, d * 0.8f, n); hit(2, AT(2), d * 0.8f, n); if (!on) break;
        if (q == 0) hit(0, t, d, n);
        if (q == 1 || q == 3) hit(1, t, d, n);
        if (q == 2) hit(0, AT(2), d, n);
        if (s->style == BREAK) { if (q == 0) hit(0, AT(2), d * 0.8f, n); if (q == 1) hit(4, AT(3), d, n); if (q == 2) hit(4, AT(1), d, n), hit(0, AT(3), d * 0.7f, n); }
        break;
      case HIPHOP: hit(2, t, d * 0.8f, n); hit(2, AT(2), d * 0.7f, n); if (!on) break;
        if (q == 0) hit(0, t, d, n);
        if (q == 1 || q == 3) hit(1, t, d, n);
        if (q == 1) hit(0, AT(3), d * 0.7f, n);
        if (q == 2) hit(0, AT(2), d, n);
        break;
      case TWOSTEP: hit(2, AT(2), d, n); hit(2, AT(3), d * 0.6f, n); if (q & 1) hit(2, t, d * 0.5f, n);
        if (!on) break;
        if (q == 0) hit(0, t, d, n);
        if (q == 1 || q == 3) hit(1, t, d, n);
        if (q == 2) hit(0, AT(2), d, n);
        break;
      case DEMBOW: hit(2, t, d * 0.5f, n); hit(2, AT(2), d * 0.5f, n); if (!on) break;
        hit(0, t, d, n); if (q & 1) hit(1, AT(2), d * 0.8f, n); else hit(1, AT(3), d * 0.8f, n);
        break;
      case HALFTIME: hit(2, t, d * 0.7f, n); hit(2, AT(2), d * 0.7f, n); if (q == 3) hit(2, AT(1), d * 0.5f, n), hit(2, AT(3), d * 0.5f, n);
        if (!on) break;
        if (q == 0) hit(0, t, d, n);
        if (q == 1) hit(0, AT(2), d * 0.8f, n);
        if (q == 2) hit(1, t, d, n);
        break;
      default: hit(2, t, d * 0.8f, n); hit(2, AT(2), d * 0.8f, n); if (!on) break;
        if (q == 0 || q == 2) hit(0, t, d, n); else hit(1, t, d, n);
        if (q == 2) hit(0, AT(2), d * 0.8f, n);
    }
    if (s->key >= 0) {
      const i8 *c = progs[s->key >= 12][s->prog][(k / 4 + s->rot) & 3]; double root = 48 + s->key % 12 + c[0] + (double)s->detune;
      if (q == 0) { tone(t, 4 * B * 0.97, root + 12, 0.07f * s->chords, 6, n); tone(t, 4 * B * 0.97, root + 12 + (c[1] ? 3 : 4), 0.06f * s->chords, 6, n); tone(t, 4 * B * 0.97, root + 19, 0.06f * s->chords, 6, n); }
      if (on) { if (s->style == HOUSE || s->style == TRANCE) tone(AT(2), B * 0.4, root - 12, 0.25f, 8, n); else tone(t, B * 0.9, root - 12, 0.25f, 8, n); }
    }
  }
  for (int i = 0; i < n; i++) { f32 v = mx_tanh(mixb[i] * 0.8f + nz() * 0.0008f) * 32000; pcm[2 * i] = (i16)v; pcm[2 * i + 1] = (i16)(v * 0.9f); }
  rng = keep; return n;
}
typedef struct { f32 bpm, gain; i32 beat0; u8 key, energy; } res;
static double t_block, t_fin; static u64 n_block;
static res run(int n) {
  res r; wave_pt w; ana_init(st); clock_t c = clock();
  for (int i = 0; i + BLK <= n; i += BLK) ana_block(st, pcm + 2 * i, &w);
  clock_t d = clock(); ana_finish(st, (u32)n, &r.bpm, &r.beat0, &r.key, &r.energy, &r.gain); clock_t e = clock();
  t_block += (double)(d - c) / CLOCKS_PER_SEC; double f = (double)(e - d) / CLOCKS_PER_SEC; if (f > t_fin) t_fin = f; n_block += (u64)(n / BLK); return r;
}
typedef struct { bool tempo, octave, phase, bar; double drift, err; } verdict;
static verdict judge(const spec *s, const res *r, bool print, const char *label) {
  verdict v = {0}; double ratio = r->bpm > 0 ? (double)r->bpm / s->bpm : 0, B = 60 / s->bpm;
  v.tempo = fabs(ratio - 1) < 1e-3; v.octave = fabs(ratio - 2) < 2e-3 || fabs(ratio - 0.5) < 5e-4;
  v.drift = v.tempo ? fabs(360 * (1 / ratio - 1)) * 1000 : 999; // error of the grid after 6 minutes when it is right at the start
  double x = ((double)r->beat0 / SR - s->start) / B, off = x - floor(x + 0.5); v.err = off * B * 1000; v.phase = v.tempo && fabs(v.err) < 25;
  double bar = (x - off) / 4; v.bar = v.phase && fabs(bar - floor(bar + 0.5)) < 0.01;
  if (print) printf("%-22s %8.3f -> %8.3f %s drift/6min %6.2f ms, beat %+6.1f ms %s, bar %s, energy %2d\n", label, s->bpm, (double)r->bpm, v.tempo ? "ok    " : v.octave ? "OCTAVE" : "WRONG ", v.drift, v.err, v.phase ? "ok" : "WRONG", v.bar ? "ok" : "WRONG", r->energy);
  return v;
}
static int fails;
static void need(bool ok, const char *what) { if (!ok) { fails++; printf("FAIL: %s\n", what); } }

static void tempo(void) { // 20 tempos, 6 minutes each
  static const double T[20] = { 70, 76.5, 82.37, 87.5, 90, 95.21, 100, 104.8, 110, 115.55, 120, 123.456, 126, 128, 129.99, 133.7, 140, 150.3, 160, 174 };
  int ok = 0, oct = 0, ph = 0, bar = 0; double worst = 0;
  for (int i = 0; i < 20; i++) {
    spec s = { .style = T[i] < 98 ? HIPHOP : T[i] > 155 ? DNB : i % 3 == 0 ? BREAK : i % 3 == 1 ? HOUSE : TRANCE, .bpm = T[i], .start = 0.05 + 0.137 * i, .key = (i * 7) % 24, .drums = 0.8f, .chords = 1, .secs = 360 };
    res r = run(make(&s)); verdict v = judge(&s, &r, true, sname[s.style]); ok += v.tempo; oct += v.octave; ph += v.phase; bar += v.bar; if (v.tempo && v.drift > worst) worst = v.drift;
  }
  printf("TEMPO: right %d/20, octave errors %d, beat phase %d/20, bar start %d/20, worst drift %.2f ms in 6 min\n", ok, oct, ph, bar, worst);
  need(ok == 20, "tempo hit rate"); need(worst < 3, "drift"); need(ph == 20, "beat phase"); need(bar == 20, "bar start");
}
static void rhythm(int rounds, u32 seed) { rng = seed; // every style at its usual tempos, with swing, sparse intro, break; 100 s each
  static const struct { int style; double lo, hi; } R[NSTYLE] = { { HOUSE, 118, 130 }, { BREAK, 100, 140 }, { DNB, 165, 178 }, { HIPHOP, 78, 100 }, { TRANCE, 128, 145 }, { ROCK, 90, 150 }, { TWOSTEP, 128, 136 }, { DEMBOW, 88, 102 }, { HALFTIME, 136, 150 } };
  int all[5] = {0}, n = 0; double worst = 0, wh = 0;
  int tally[5][2] = {{0}}, sty[NSTYLE] = {0};
  for (int round = 0; round < rounds; round++) for (int c = 0; c < 5; c++) for (int y = 0; y < NSTYLE; y++) {
    double b = R[y].lo + (R[y].hi - R[y].lo) * (0.5 + 0.5 * (double)nz());
    spec s = { .style = y, .bpm = floor(b * 100) / 100, .start = 0.7 + 0.6 * (double)nz(), .key = c == 3 ? -1 : (int)(mx_rand(&rng) % 24), .prog = y % 3, .drums = 0.8f, .chords = 1, .secs = 100, .swing = c == 1 ? 0.6f : 0, .intro = c == 2 ? 48 : 0, .brk = c == 2 ? 32 : 0, .human = c == 4 ? 0.01 : 0 };
    static const char *const cn[5] = { "straight", "swing", "sparse+break", "drums only", "human" }; char l[64]; snprintf(l, sizeof l, "%.9s %.12s", sname[y], cn[c]);
    res r = run(make(&s)); verdict v = judge(&s, &r, false, l); if (!v.bar || getenv("ALL")) judge(&s, &r, true, l); n++; tally[c][0]++; tally[c][1] += v.tempo; sty[y] += v.tempo; all[0] += v.tempo; all[1] += v.octave; all[2] += v.phase; all[3] += v.bar; if (v.tempo) { double e = v.drift * s.secs / 360, *w = c == 4 ? &wh : &worst; if (e > *w) *w = e; }
  }
  for (int c = 0; c < 5; c++) printf("%s %d/%d  ", ((const char *[]){ "straight", "swing", "sparse+break", "drums only", "human" })[c], tally[c][1], tally[c][0]);
  for (int y = 0; y < NSTYLE; y++) printf("%s%s %d/%d", y ? ", " : "\n", sname[y], sty[y], rounds * 5);
  printf("\nRHYTHM, only tracks with an error are listed: right %d/%d, octave errors %d, beat phase %d, bar start %d, worst drift inside the 100 s track %.2f ms, with +-10 ms human timing %.2f ms\n", all[0], n, all[1], all[2], all[3], worst, wh);
  need(all[0] >= n * 95 / 100, "rhythm tempo"); need(all[2] >= n * 95 / 100, "rhythm phase"); need(all[3] >= n * 94 / 100, "rhythm bar start"); need(worst < 10 && wh < 10, "grid inside the track");
}
static const char *kname(int k) { static char b[2][8]; static int i; static const char *const N[12] = { "C","Db","D","Eb","E","F","F#","G","Ab","A","Bb","B" }; if (k > 23) return "?"; i ^= 1; snprintf(b[i], 8, "%s%s", N[k % 12], k > 11 ? "m" : ""); return b[i]; }
static void key(void) { // 24 keys x (chords alone, with drums and bass) x progressions; 30 s each
  static const char *const pn[2][3] = { { "I V vi IV", "I IV V I", "I vi ii V" }, { "i VI III VII", "i iv V i", "i VII VI VII" } }; int hits = 0, rels = 0, fifth = 0, tot = 0, cold = 0, cn = 0, crel = 0;
  for (int m = 0; m < 2; m++) for (int p = 0; p < 3; p++) for (int d = 0; d < 3; d++) {
    int h = 0, rel = 0, f = 0, o = 0; char bad[160] = "";
    for (int k = 0; k < 12; k++) {
      spec s = { .style = k % 2 ? HOUSE : BREAK, .bpm = 120 + k, .start = 0.1, .key = m * 12 + k, .prog = p, .rot = d == 2, .drums = d ? 0.8f : 0, .chords = 1, .detune = k % 4 == 3 ? 0.3f : 0, .secs = 30 };
      res r = run(make(&s)); int g = r.key, w = s.key; int rl = w < 12 ? (w + 9) % 12 + 12 : (w - 12 + 3) % 12;
      if (g == w) h++; else if (g == rl) rel++; else if (g < 24 && g / 12 == w / 12 && ((g - w + 24) % 12 == 7 || (g - w + 24) % 12 == 5)) f++; else o++;
      if (g != w && strlen(bad) < 140) { strcat(bad, " "); strcat(bad, kname(w)); strcat(bad, ">"); strcat(bad, kname(g)); }
    }
    printf("%s %-13s %s: right %2d/12, relative key %d, a fifth away %d, other %d%s\n", m ? "minor" : "major", pn[m][p], d == 2 ? "starts on 2nd chord" : d ? "+drums+bass" : "chords+bass", h, rel, f, o, bad); if (d == 2) { cold += h; crel += rel; cn += 12; continue; }
    hits += h; rels += rel; fifth += f; tot += 12;
  }
  printf("KEY, music starting inside the progression (not a pass condition): right %d/%d, relative %d\n", cold, cn, crel);
  printf("KEY: right %d/%d, relative %d, fifth %d, other %d\n", hits, tot, rels, fifth, tot - hits - rels - fifth); need(hits >= tot * 9 / 10, "key hit rate"); need(hits + rels + fifth >= tot * 95 / 100, "key compatible rate");
}
static void misc(void) {
  // silence, noise, pad only, short, early call, gain, energy order, waveform
  memset(pcm, 0, (size_t)SR * 60 * 4); res r = run(SR * 60); printf("silence: bpm %.2f key %d energy %d gain %.2f\n", (double)r.bpm, r.key, r.energy, (double)r.gain); need(r.bpm == 0 && r.key == 255 && r.gain == 1 && r.energy == 1, "silence");
  for (int i = 0; i < SR * 60 * 2; i++) pcm[i] = (i16)(nz() * 8000);
  r = run(SR * 60); double want = 0.19953 / (8000 / 32768.0 / sqrt(3)); printf("white noise: bpm %.2f key %d energy %d gain %.3f (wanted %.3f)\n", (double)r.bpm, r.key, r.energy, (double)r.gain, want); need(fabs((double)r.gain / want - 1) < 0.03, "gain of noise"); need(r.bpm == 0, "noise has no tempo");
  spec p = { .style = HOUSE, .bpm = 60, .start = 0, .key = 9 + 12, .prog = 1, .drums = 0, .chords = 2, .intro = 9999, .secs = 60 }; r = run(make(&p)); printf("pad only: bpm %.2f key %s energy %d\n", (double)r.bpm, kname(r.key), r.energy); int e_pad = r.energy;
  spec h = { .style = HOUSE, .bpm = 126, .start = 0.3, .key = 5, .drums = 0.8f, .chords = 1, .secs = 90 }; int n = make(&h); r = run(n); int e_house = r.energy;
  spec q = h; q.style = HIPHOP; q.bpm = 84; res r2 = run(make(&q)); spec z = h; z.style = DNB; z.bpm = 174; res r3 = run(make(&z)); printf("energy: pad %d, hiphop %d, house %d, dnb %d\n", e_pad, r2.energy, e_house, r3.energy); need(e_pad < r2.energy && r2.energy <= e_house && e_house <= r3.energy + 1, "energy order");
  n = make(&h); wave_pt w, top = {0}; res e = {0}; ana_init(st); // early calls must not disturb the final answer
  for (int i = 0; i + BLK <= n; i += BLK) { ana_block(st, pcm + 2 * i, &w); if (w.low > top.low) top.low = w.low; if (w.mid > top.mid) top.mid = w.mid; if (w.high > top.high) top.high = w.high; if (w.peak > top.peak) top.peak = w.peak; if (i == BLK * 1280 || i == BLK * 5000) { ana_finish(st, (u32)i, &e.bpm, &e.beat0, &e.key, &e.energy, &e.gain); printf("early guess after %d s: %.3f bpm, beat0 %d\n", i / SR, (double)e.bpm, e.beat0); need(fabs((double)e.bpm - 126) < 0.2, "early guess"); } }
  ana_finish(st, (u32)n, &e.bpm, &e.beat0, &e.key, &e.energy, &e.gain); printf("with early calls %.4f %d, without %.4f %d; waveform maxima peak %d low %d mid %d high %d\n", (double)e.bpm, e.beat0, (double)r.bpm, r.beat0, top.peak, top.low, top.mid, top.high);
  need(e.bpm == r.bpm && e.beat0 == r.beat0 && e.key == r.key && e.gain == r.gain, "early call changes result");
  r = run(BLK * 3); need(r.bpm == 0, "very short"); r = run(0); need(r.bpm == 0 && r.key == 255 && r.energy == 1 && r.gain == 1 && r.beat0 == 0, "empty");
  memset(pcm, 0, (size_t)MAXF * 4); ana_init(st); for (int k = 0; k < 160000; k++) ana_block(st, pcm + 2 * (k % 1000) * BLK, NULL); // 20 minutes: longer than the envelope memory
  ana_finish(st, 160000u * BLK, &r.bpm, &r.beat0, &r.key, &r.energy, &r.gain); printf("20 minutes of silence: no overrun\n");
}
static int tone_band(f32 hz, wave_pt *w) { // the strongest band of a steady sine, without the display scale of ana_block
  wave_pt p = {0}; ana_init(st); for (int b = 0; b < 40; b++) { i16 lr[BLK * 2]; for (int i = 0; i < BLK; i++) lr[2 * i] = lr[2 * i + 1] = (i16)(12000 * mx_sin((f32)((b * BLK + i) % SR) * (hz / SR))); ana_block(st, lr, &p); }
  *w = p; f32 l = p.low, m = p.mid / 1.4f, h = p.high / 2.0f; return l > m && l > h ? 0 : m > h ? 1 : 2;
}
static void edge(void) { // regressions found in review
  static const struct { int style; double bpm, want; } L[] = { { HOUSE, 183, 91.5 }, { DNB, 182.4, 91.2 }, { HIPHOP, 69, 138 }, { HIPHOP, 70, 70 }, { DNB, 180, 180 }, { HOUSE, 60, 120 }, { HOUSE, 200, 100 } }; // always 70..180
  for (int i = 0; i < 7; i++) { spec s = { .style = L[i].style, .bpm = L[i].bpm, .start = 0.3, .key = 5, .drums = 0.8f, .chords = 1, .secs = 60 }; res r = run(make(&s)); char w[80]; snprintf(w, sizeof w, "limit: %s %.1f gave %.3f, wanted %.1f", sname[s.style], s.bpm, (double)r.bpm, L[i].want); need(fabs((double)r.bpm - L[i].want) < 0.05, w); }
  spec h = { .style = HOUSE, .bpm = 126, .start = 0, .key = 17, .prog = 1, .drums = 0.8f, .chords = 1, .secs = 60 }; int n = make(&h); res r = run(n); verdict v = judge(&h, &r, true, "kick on frame 0"); need(v.bar && r.key == 17, "kick on frame 0");
  for (int i = 0; i < n; i++) pcm[2 * i + 1] = (i16)-pcm[2 * i];
  r = run(n); v = judge(&h, &r, true, "right side inverted"); need(v.bar && r.key == 17, "right side inverted: the mono sum is silent");
  n = make(&h); for (int i = 0; i < 2 * n; i++) pcm[i] = (i16)(pcm[i] / 100);
  r = run(n); v = judge(&h, &r, true, "40 dB quieter"); need(v.bar && r.key == 17 && r.gain == 4, "quiet track");
  for (int y = 0; y < NSTYLE; y++) { spec d = { .style = y, .bpm = y == DNB ? 174 : y == HIPHOP ? 90 : 128, .start = 0.3, .key = -1, .drums = 0.8f, .secs = 40 }; r = run(make(&d)); if (r.key != 255) printf("drums only, %s: key %s\n", sname[y], kname(r.key)); need(r.key == 255, "drums alone have no key"); }
  for (u32 k = 1; k < 6; k++) { rng = k * 991; for (int i = 0; i < SR * 30 * 2; i++) pcm[i] = (i16)(nz() * 8000); r = run(SR * 30); need(r.key == 255 && r.bpm == 0, "noise has no key and no tempo"); }
  for (int p = 0; p < 12; p += 5) { spec b = { .style = ROCK, .bpm = 120, .start = 0.1, .key = 12 + p, .prog = 1, .drums = 0.8f, .chords = 0, .secs = 30 }; r = run(make(&b)); need(r.key != 255, "bass line and drums have a key"); }
  wave_pt a, b, c; need(tone_band(50, &a) == 0 && tone_band(700, &b) == 1 && tone_band(9000, &c) == 2, "waveform bands"); need(a.peak > 88 && a.peak < 98 && c.peak > 88 && c.peak < 98, "waveform peak"); need(a.high < 8 && c.low < 8, "waveform bands leak");
  ana_init(st); ana_block(st, pcm, NULL); ana_finish(st, 0, &r.bpm, &r.beat0, &r.key, &r.energy, &r.gain); need(r.bpm == 0 && r.beat0 == 0, "0 frames"); ana_finish(st, 0xFFFFFFFFu, &r.bpm, &r.beat0, &r.key, &r.energy, &r.gain); need(r.bpm == 0, "wrong frame count");
}
int main(int c, char **v) {
  setvbuf(stdout, NULL, _IONBF, 0); const char *w = c > 1 ? v[1] : "all"; bool all = !strcmp(w, "all"); static u8 m[4096]; arena_init(m, sizeof m); // also fills the sine table
  mixb = malloc(MAXF * sizeof *mixb); pcm = malloc((size_t)MAXF * 4); st = malloc(ana_state_size()); if (!mixb || !pcm || !st) return 2;
  printf("state %u bytes\n", ana_state_size()); drums(); clock_t t = clock();
  if (all || !strcmp(w, "edge")) edge();
  if (all || !strcmp(w, "misc")) misc();
  if (all || !strcmp(w, "rhythm")) rhythm(c > 3 ? atoi(v[3]) : 2, c > 2 ? (u32)atoi(v[2]) : 1);
  if (all || !strcmp(w, "tempo")) tempo();
  if (all || !strcmp(w, "key")) key();
  printf("time %.1f s; ana_block %.2f us per block (%.0f x real time on this PC), slowest ana_finish %.1f ms; %d failure(s)\n", (double)(clock() - t) / CLOCKS_PER_SEC, n_block ? t_block / (double)n_block * 1e6 : 0, t_block > 0 ? (double)n_block * BLK / SR / t_block : 0, t_fin * 1e3, fails); return fails != 0;
}
