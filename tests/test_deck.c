// python tools/cc.py test_deck.exe tests/test_deck.c core/deck.c -- [part 1..14]     with the real maths: add core/mathx.c -DREAL_MATH
#include "dj.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
// ---- other modules, small versions
#ifndef REAL_MATH
f32 mx_sin(f32 t) { return (f32)sin((double)t * 2 * M_PI); }
f32 mx_exp2(f32 x) { return (f32)exp2((double)x); }
void *arena_alloc(u32 n, u32 a) { (void)a; return calloc(1, n); }
#endif
#define N (SR * 150)
static i16 *pcm[2]; static track_t T[2]; static int frames_bad; static u32 slot[2][64]; static int misses; // the real cache holds 64 blocks, direct mapped
track_t *loader_track(int d) { return &T[d]; }
void trk_fetch(const track_t *t, trk_cache *c, i32 f, int n, i16 *o) {
  (void)c; i64 end = (i64)t->blocks_ready * BLK; const i16 *p = pcm[t == &T[1]]; if (t->frames < end) end = t->frames;
  if (n < 0 || n > 1600) frames_bad++;
  for (i64 b = f < 0 ? 0 : f / BLK; n > 0 && b <= ((i64)f + n - 1) / BLK && b * BLK < end; b++) { u32 *z = &slot[t == &T[1]][b & 63]; if (*z != (u32)b + 1) { *z = (u32)b + 1; misses++; } }
  for (int i = 0; i < n; i++) { i64 k = (i64)f + i; bool ok = k >= 0 && k < end; o[2 * i] = ok ? p[2 * k] : 0; o[2 * i + 1] = ok ? p[2 * k + 1] : 0; }
}
// ---- helpers
static int fails; static f32 L[2][BLK], R[2][BLK]; static f32 *rec; static int rn;
#define CHECK(c, ...) do { bool ok_ = (c); printf("%s ", ok_ ? "  ok " : " FAIL"); printf(__VA_ARGS__); puts(""); if (!ok_) fails++; } while (0)
static double mb, mbpm; static int mdeck = -1;
static void ready(int d, f32 bpm, i32 beat0) { track_t *t = &T[d]; t->frames = N; t->blocks_ready = N / BLK; t->bpm = bpm; t->beat0 = beat0; t->gain = 1; t->state = TRK_READY; t->generation++; for (int i = 0; i < 8; i++) t->cue[i] = NO_CUE; }
static void fresh(f32 bpm, i32 beat0) {
#ifdef REAL_MATH
  static u64 heap[40000]; arena_init(heap, sizeof heap);
#endif
  deck_init(); mb = mbpm = 0; mdeck = -1; ready(0, bpm, beat0); ready(1, bpm, beat0); rn = 0; }
static void run(int blocks) { // records deck 0 left
  while (blocks--) {
    deck_sync_clock((f32)mbpm, mb, mdeck); deck_render(0, L[0], R[0]); deck_render(1, L[1], R[1]); mb += mbpm / 60 * BLK / SR;
    if (rn + BLK <= N) { memcpy(rec + rn, L[0], sizeof L[0]); rn += BLK; }
  }
}
static deck_view V(int d) { deck_view v; deck_get(d, &v); return v; }
static void c0(int op, int b, double f) { deck_cmd(0, op, b, (f32)f); }
static void tone(int d, double hz, double amp) { for (int i = 0; i < N; i++) pcm[d][2 * i] = pcm[d][2 * i + 1] = (i16)lrint(amp * 32767 * sin(2 * M_PI * hz * i / SR)); }
static void noise(int d) { u32 s = 1; for (int i = 0; i < 2 * N; i++) { s = s * 1664525 + 1013904223; pcm[d][i] = (i16)((i32)s >> 18); } }
static void kicks(int d, double fpb, i32 b0) { // decaying 60 Hz kicks with a click, over a soft pad
  for (int i = 0; i < N; i++) { double p = fmod(i - b0 + fpb * 8, fpb), t = p / SR, x = .55 * exp(-t * 14) * sin(2 * M_PI * (55 * t + 3 * (1 - exp(-t * 40)))) + .3 * exp(-t * 400) * sin(2 * M_PI * 3000 * t) + .04 * sin(2 * M_PI * 220. * i / SR); pcm[d][2 * i] = pcm[d][2 * i + 1] = (i16)(x * 32767); }
}
#pragma clang diagnostic ignored "-Wdouble-promotion"
#pragma clang diagnostic ignored "-Wunsequenced"
static double freq(const f32 *x, int n, double guess) { // demodulate, phase of the first and last third
  double a[2] = {0, 0}; int m = n / 3;
  for (int k = 0; k < 2; k++) { double c = 0, s = 0; int o = k * (n - m); for (int i = 0; i < m; i++) { double w = .5 - .5 * cos(2 * M_PI * i / m), p = 2 * M_PI * guess * (o + i) / SR; c += w * x[o + i] * cos(p); s += w * x[o + i] * sin(p); } a[k] = atan2(-s, c); }
  double d = a[1] - a[0]; d -= 2 * M_PI * rint(d / (2 * M_PI)); return guess - (-d) * SR / (2 * M_PI * (n - m)) * 1.0;
}
static double rms(const f32 *x, int n) { double s = 0; for (int i = 0; i < n; i++) s += (double)x[i] * x[i]; return sqrt(s / n); }
static double kink(int from) { double m = 0; for (int i = from + 2; i < rn; i++) { double k = fabs((double)rec[i] - 2 * (double)rec[i - 1] + (double)rec[i - 2]); if (k > m) m = k; } return m; }
static double resid(const f32 *x, int n, double hz) { // everything that is not the tone, relative to it, dB
  double c = 0, s = 0, q = 0, cc = 0, cs = 0, ss = 0; for (int i = 0; i < n; i++) { double p = 2 * M_PI * hz * i / SR, a = cos(p), b = sin(p); c += x[i] * a; s += x[i] * b; cc += a * a; cs += a * b; ss += b * b; }
  double z = cc * ss - cs * cs, c1 = (c * ss - s * cs) / z; s = (s * cc - c * cs) / z; c = c1;
  for (int i = 0; i < n; i++) { double p = 2 * M_PI * hz * i / SR, e = x[i] - c * cos(p) - s * sin(p); q += e * e; } return 10 * log10(q / n / ((c * c + s * s) / 2) + 1e-20);
}

static void t_speed(void) {
  puts("speed and interpolation"); noise(0); fresh(120, 0); c0(C_PLAY, 1, 0); run(40); int bad = 0; for (int i = 64; i < rn; i++) if (rec[i] != pcm[0][2 * i] / 32768.f) bad++;
  CHECK(bad == 0, "speed 1 returns the track bit for bit, %d samples differ", bad);
  double worst = 0; f32 sp[] = {.5f, .92f, 1.06f, 1.337f, 2};
  for (int k = 0; k < 5; k++) { fresh(120, 0); deck_param_speed(0, sp[k]); run(40); c0(C_PLAY, 1, 0); run(20); double a = V(0).pos; run(4000); double e = (V(0).pos - a) / (4000. * BLK * (double)sp[k]) - 1; if (fabs(e) > worst) worst = fabs(e); }
  CHECK(worst < 1e-6, "speed error over 31 s: %.4f ppm", worst * 1e6);
  struct { double hz; f32 s; double lim; } q[] = {{1000, 1.03f, -60}, {5000, 1.03f, -50}, {1000, .5f, -56}, {1000, 1.5f, -65}, {1000, 2, -65}, {4000, 1.9f, -50}, {1000, 3, -60}};
  for (int k = 0; k < 7; k++) { tone(0, q[k].hz, .5); fresh(120, 0); deck_param_speed(0, q[k].s); run(40); c0(C_PLAY, 1, 0); run(60); double hz = q[k].hz * (double)q[k].s, d = resid(rec + rn - 5120, 5120, hz); CHECK(d < q[k].lim, "varispeed %.2f, %.0f Hz tone: noise and images %.1f dB", (double)q[k].s, q[k].hz, d); }
  for (int k = 0; k < 2; k++) { double hz = k ? 14000 : 12000; f32 s = k ? 3 : 2; tone(0, hz, .5); fresh(120, 0); deck_param_speed(0, s); run(40); c0(C_PLAY, 1, 0); run(60); double d = 20 * log10(rms(rec + rn - 5120, 5120) / .3535); CHECK(d < -20, "band limit: %.0f Hz at speed %.0f, alias level %.1f dB", hz, (double)s, d); }
}
static void t_keylock(void) {
  puts("keylock"); double worst = 0, wa = 0, wk = 0; f32 sp[] = {.5f, .75f, .94f, 1.06f, 1.25f, 1.6f, 2}; double hz[] = {55, 220, 1000, 3000};
  for (int h = 0; h < 4; h++) { tone(0, hz[h], .5); for (int k = 0; k < 7; k++) {
    fresh(120, 0); deck_param_speed(0, sp[k]); c0(C_KEYLOCK, 1, 0); run(40); c0(C_PLAY, 1, 0); run(20); rn = 0; run(1200); double f = freq(rec, rn, hz[h]), c = 1200 * log2(f / hz[h]), lo = 9, hi = 0;
    for (int i = 0; i + 1024 <= rn; i += 1024) { double a = rms(rec + i, 1024); if (a < lo) lo = a; if (a > hi) hi = a; }
    if (fabs(c) > fabs(worst)) worst = c;
    if (hi - lo > wa) wa = hi - lo;
    double kk = kink(0) / (.5 * pow(2 * M_PI * hz[h] / SR, 2) + 1e-3); if (kk > wk) wk = kk;
    if (hz[h] == 1000 || fabs(c) > 2) printf("       %4.0f Hz speed %.2f: %+.3f cents, level %.3f..%.3f\n", hz[h], (double)sp[k], c, lo, hi); } }
  CHECK(fabs(worst) < 3, "worst pitch error %.3f cents", worst); CHECK(wa < .12, "worst level ripple %.3f of 0.354 rms", wa); CHECK(wk < 6, "worst kink %.2f times the tone's own curvature", wk);
  worst = 0; tone(0, 440, .5);
  for (int k = -12; k <= 12; k += 3) for (int j = 0; j < 2; j++) { fresh(120, 0); deck_param_speed(0, j ? 1.08f : 1); c0(C_KEYLOCK, 1, 0); c0(C_KEYSHIFT, 0, k); run(40); c0(C_PLAY, 1, 0); run(20); rn = 0; run(1200); double w = 440 * pow(2, k / 12.), c = 1200 * log2(freq(rec, rn, w) / w); if (fabs(c) > fabs(worst)) worst = c; }
  CHECK(fabs(worst) < 3, "key shift -12..12: worst %.3f cents", worst);
  fresh(120, 0); deck_param_speed(0, 1.3f); c0(C_KEYLOCK, 1, 0); run(40); c0(C_PLAY, 1, 0); run(20); double a = V(0).pos; run(3000); double e = (V(0).pos - a) / (3000. * BLK * (double)1.3f) - 1; CHECK(fabs(e) < 1e-6, "tempo with keylock: %.4f ppm", e * 1e6);
  // attacks: time of each kick in the output against where the playhead says it is
  double fpb = SR * 60. / 124; kicks(0, fpb, 5000);
  for (int k = 0; k < 7; k++) {
    fresh(124, 5000); deck_param_speed(0, sp[k]); c0(C_KEYLOCK, 1, 0); run(40); rn = 0; c0(C_PLAY, 1, 0); run(1500); double we = 0; int cnt = 0, dbl = 0;
    double s = (double)sp[k];
    for (int b = 1; ; b++) { double at = (5000 + b * fpb) / s, best = 0; int bi = 0, src = (int)(5000 + b * fpb) - 4; if (at + 3000 > rn) break; // match the second difference of the attack: only its click counts
#define HP(x, st) ((double)(x)[0] - 2 * (double)(x)[st] + (double)(x)[2 * (st)])
      static double x[3001]; for (int i = 0; i <= 3000; i++) { double z = 0; for (int j = 0; j < 100; j++) z += HP(rec + (int)at - 1504 + i + j, 1) * HP(pcm[0] + 2 * (src + j), 2); x[i] = z; if (z > best) { best = z; bi = i; } }
      double er = (bi - 1500) * 1000. / SR; if (fabs(er) > fabs(we)) we = er; cnt++;
      for (int i = 0; i <= 3000; i++) if (abs(i - bi) > 250 && x[i] > .3 * best) { dbl++; break; } }
    CHECK(fabs(we) < 2 && dbl == 0, "speed %.2f: %d kicks, worst attack timing %+.2f ms, doubled or torn attacks %d", s, cnt, we, dbl);
  }
}
static void t_loop(void) {
  puts("loops"); noise(0); // at 120 bpm a beat is 16364 frames
  for (int k = 0; k < 5; k++) { double b[] = {.25, .5, 1, 4, 16}; int len = (int)(b[k] * 16364); fresh(120, 0); c0(C_PLAY, 1, 0); run(10); c0(C_LOOP_BEATS, 0, b[k]); run(len / BLK * 3 + 12); int bad = 0, seen = 0;
    for (int i = rn - len; i < rn; i++) { int p = i % len; if (p > len - 200 || p < 8) continue; seen++; if (rec[i] != rec[i - len] || rec[i] != pcm[0][2 * p] / 32768.f) bad++; } CHECK(!bad && seen, "loop of %g beats repeats every %d frames exactly (%d of %d samples differ)", b[k], len, bad, seen); }
  // fractional lengths and other speeds: one impulse per loop, mean period
  for (int k = 0; k < 6; k++) { double b[] = {1 / 32., 1 / 16., 1 / 8., 1 / 32., .25, 1 / 8.}; f32 s[] = {1, 1, 1.06f, 2, .7f, 1.3f}; bool kl = k == 5; double fpb = SR * 60. / 127.3, len = b[k] * fpb;
    memset(pcm[0], 0, N * 4); for (int i = 0; i < 40; i++) pcm[0][2 * ((int)(len * .4) + i)] = (i16)(20000 * sin(M_PI * i / 40)); // half sine bump, near the start of the loop
    fresh(127.3f, 0); c0(C_KEYLOCK, kl, 0); deck_param_speed(0, s[k]); run(40); rn = 0; c0(C_PLAY, 1, 0); c0(C_LOOP_BEATS, 0, b[k]); run(2500);
    double first = -1, last = 0, per = len / (double)s[k]; int n = 0; for (int i = 1; i < rn - 1; i++) if (rec[i] > .3f && rec[i] >= rec[i - 1] && rec[i] > rec[i + 1]) { double y0 = rec[i - 1], y1 = rec[i], y2 = rec[i + 1], t = i + .5 * (y0 - y2) / (y0 - 2 * y1 + y2); if (first >= 0 && t - last < per * .5) continue; if (first < 0) first = t; else n++; last = t; }
    double m = (last - first) / (n ? n : 1); CHECK(n > 50 && fabs(m - per) < .02, "loop 1/%g beat at speed %.2f%s: mean of %d periods %.4f frames, ideal %.4f", 1 / b[k], (double)s[k], kl ? " keylock" : "", n, m, per); }
  noise(0); fresh(120, 0); c0(C_PLAY, 1, 0); run(100); c0(C_LOOP_IN, 0, 0); run(125); c0(C_LOOP_OUT, 0, 0); deck_view v = V(0); CHECK(v.looping && fabs(v.loop_b - v.loop_a - 32728) < 1e-3 && fabs(remainder(v.loop_a, 16364)) < 1e-3, "in/out with quantise: %.3f to %.3f", v.loop_a, v.loop_b);
  c0(C_LOOP_SCALE, 0, .5); c0(C_LOOP_SCALE, 0, .5); v = V(0); CHECK(fabs(v.loop_b - v.loop_a - 8182) < 1e-3, "halved twice: %.3f", v.loop_b - v.loop_a); run(50); v = V(0); CHECK(v.pos >= v.loop_a && v.pos < v.loop_b, "stays inside");
  double p0 = v.pos; c0(C_LOOP_MOVE, 0, 4); v = V(0); CHECK(fabs(v.pos - p0 - 4 * 16364) < 1e-3, "loop move carries the playhead: %.3f", v.pos - p0); c0(C_LOOP_BEATS, 0, 0); run(100); v = V(0); CHECK(!v.looping && v.pos > v.loop_b, "exit");
  c0(C_LOOP_OUT, 0, 0); run(1); v = V(0); CHECK(v.looping && v.pos >= v.loop_a - 200 && v.pos < v.loop_b, "reloop");
}
static void t_jumps(void) {
  puts("cue, slip, roll, jumps"); noise(0); fresh(120, 100); deck_view v;
  c0(C_PLAY, 1, 0); run(200); c0(C_HOTCUE, 2, 0); v = V(0); CHECK(fabs(remainder(v.hot[2] - 100., 16364)) < 1, "hot cue snaps to the beat: %u", v.hot[2]);
  run(333); double ph = (double)V(0).beat; c0(C_HOTCUE, 2, 0); double ph2 = (double)V(0).beat; CHECK(fabs(remainder(ph - ph2, 1)) < 1e-4 && fabs(V(0).pos - v.hot[2]) <= 8183, "quantised jump keeps the beat: phase change %.6f beats", remainder(ph - ph2, 1));
  double p = V(0).pos; c0(C_SEEK_REL, 0, 4); CHECK(fabs(V(0).pos - p - 4 * 16364) < 1e-6, "beat jump 4: %.6f frames", V(0).pos - p);
  c0(C_CUE, 1, 0); run(3); v = V(0); CHECK(!v.playing && v.at_cue && v.pos == 0, "cue while playing: back at the cue point, stopped"); c0(C_CUE, 0, 0);
  c0(C_CUE, 1, 0); run(10); v = V(0); CHECK(v.playing && v.pos == 2560, "cue held: plays (%.1f)", v.pos); c0(C_CUE, 0, 0); run(2); CHECK(!V(0).playing && V(0).at_cue, "cue released: back");
  c0(C_CUE, 1, 0); run(10); c0(C_PLAY, 1, 0); c0(C_CUE, 0, 0); run(10); CHECK(V(0).playing && V(0).pos > 5000, "play while cue is held: goes on");
  c0(C_PLAY, 0, 0); c0(C_QUANT, 0, 0); c0(C_SEEK, 0, 50000); run(1); c0(C_CUE, 1, 0); c0(C_CUE, 0, 0); CHECK(V(0).cue_main == 50000 && V(0).at_cue, "cue while paused elsewhere sets it: %u", V(0).cue_main);
  int slip_ops[][2] = {{C_ROLL, 0}, {C_CENSOR, 1}, {C_REVERSE, 1}, {C_TOUCH, 1}, {C_LOOP_BEATS, 0}}; const char *nm[] = {"roll", "censor", "reverse", "scratch", "loop"};
  for (int k = 0; k < 5; k++) { fresh(120, 0); deck_param_speed(0, 1.05f); run(40); c0(C_PLAY, 1, 0); c0(C_SEEK, 0, 200000); c0(C_SLIP, k > 1, 0); run(50); double a = V(0).pos; int op = slip_ops[k][0]; c0(op, slip_ops[k][1], .25); if (op == C_TOUCH) c0(C_SCRATCH, 0, -1.5);
    run(200); double mid = V(0).pos; c0(op, 0, 0); run(100); double e = V(0).pos - a - 300. * BLK * (double)1.05f; CHECK(fabs(e) < .5 && fabs(mid - a) > 100, "slip %s: returns %.4f frames off", nm[k], e); }
  fresh(120, 0); c0(C_BRAKE, 0, 1); c0(C_SPINUP, 0, .5); c0(C_PLAY, 1, 0); run(64); double q = V(0).pos; CHECK(fabs(q - (64 * BLK - SR * .25)) < 40, "spin-up 0.5 s: %.0f frames played", q); c0(C_PLAY, 0, 0); run(150); CHECK(fabs(V(0).pos - q - SR * .5) < 40 && V(0).speed == 0, "brake 1 s: %.0f frames to standstill", V(0).pos - q);
  fresh(120, 0); c0(C_PLAY, 1, 0); c0(C_SEEK, 0, N - 20000); run(100); v = V(0); CHECK(!v.playing && v.pos == N, "end of track: stops at %.0f", v.pos);
  fresh(0, 0); T[0].bpm = 0; c0(C_PLAY, 1, 0); double w = 0; for (int i = 0; i < 9; i++) { while (V(0).pos < w) run(1); c0(C_TAP, 0, 0); w += SR * 60 / 125.; } double bt = (double)V(0).beat; CHECK(fabsf(T[0].bpm - 125) < .01f && fabs(remainder(bt, 1)) < .02, "tap tempo: %.2f bpm, last tap at phase %.3f", (double)T[0].bpm, remainder(bt, 1));
  bt = (double)V(0).beat; c0(C_GRID_BPM, 0, 126); CHECK(fabs(remainder((double)V(0).beat, 1) - remainder(bt, 1)) < .001, "new bpm keeps the grid under the playhead");
  static i16 g[SR]; int got; noise(0); fresh(120, 0); c0(C_PLAY, 1, 0); run(300); int e0 = (int)V(0).pos, bad = 0, nb = 0; deck_grab(0, 1, g, SR, &got); while (got < 0 && nb < 99) { run(1); nb++; } CHECK(nb == 8, "grab one beat: ready after %d blocks", nb); for (int i = 0; i < got; i++) if (g[i] != (pcm[0][2 * (e0 - got + i)] + pcm[0][2 * (e0 - got + i) + 1]) >> 1) bad++; CHECK(got == 16364 && !bad, "grab one beat: %d frames, %d wrong", got, bad);
}
static void t_sync(void) {
  puts("sync"); tone(0, 220, .5); double wst = 0, wsp = 0; struct { f32 bpm; double m; int quant; } q[] = {{120, 128, 1}, {120, 128, 0}, {70, 141, 1}, {174, 87, 1}, {174, 88.5, 0}, {128, 126.37, 1}, {100, 135, 0}};
  for (int k = 0; k < 7; k++) {
    fresh(q[k].bpm, 777); mbpm = q[k].m; mb = 3.37; c0(C_QUANT, 0, 0); c0(C_PLAY, 1, 0); run(30); c0(C_QUANT, q[k].quant, 0); c0(C_SYNC, 1, 0); run(1);
    double mul = q[k].m / (double)q[k].bpm; mul = mul > 1.42 ? 2 : mul < .71 ? .5 : 1; double lock = -1, st = 0, smin = 9, smax = 0;
    for (int i = 0; i < 2000; i++) { run(1); deck_view v = V(0); double b = (v.pos - 777) / (SR * 60. / (double)q[k].bpm), e = mul == .5 ? remainder(b - mb * 2, 1) / 2 : remainder(b * mul - mb, 1); e *= 60000 / q[k].m; if (fabs(e) > 2) lock = i; if (i > 1500) { if (fabs(e) > st) st = fabs(e); if ((double)v.speed < smin) smin = v.speed; if ((double)v.speed > smax) smax = v.speed; } }
    if (st > wst) wst = st;
    if (smax - smin > wsp) wsp = smax - smin;
    printf("       %.1f bpm to %.2f, quantise %d: speed %.5f, under 2 ms after %.2f s, then at most %.4f ms\n", (double)q[k].bpm, q[k].m, q[k].quant, (double)V(0).speed, (lock + 1) * BLK / SR, st);
  }
  CHECK(wst < 2, "steady phase error at most %.4f ms", wst); CHECK(wsp < 1e-4, "steady speed varies by %.2g", wsp);
  fresh(124, 0); mbpm = 124; c0(C_SYNC, 1, 0); c0(C_PLAY, 1, 0); run(200); double st = 0; for (int i = 0; i < 3000; i++) { mbpm = 124 + 6 * sin(i * .002); run(1); double e = remainder(V(0).pos / (SR * 60. / 124) - mb, 1) * 60000 / 124; if (i > 200 && fabs(e) > st) st = fabs(e); } CHECK(st < 2, "master tempo gliding 118..130: at most %.3f ms", st);
  // quantised start against the other deck: every press time
  double we = 0; for (int k = 0; k < 24; k++) { fresh(120, 0); deck_cmd(1, C_PLAY, 1, 0); mbpm = 120; mdeck = 1; run(100 + k * 3); T[0].beat0 = 5000; c0(C_SEEK, 0, 5000 + 16364 * 4); c0(C_PLAY, 1, 0); run(150); double e = remainder((V(0).pos - 5000) / 16364 - mb, 1) * 500; if (fabs(e) > fabs(we)) we = e; }
  CHECK(fabs(we) < .1, "quantised start against deck B, 24 press times: worst %.4f ms", we);
  fresh(120, 0); mbpm = 122; c0(C_SYNC, 1, 0); c0(C_PLAY, 1, 0); run(300); c0(C_ROLL, 0, .125); run(130); c0(C_ROLL, 0, 0); run(20); double e = remainder(V(0).pos / 16364 - mb, 1) * 60000 / 122; CHECK(fabs(e) < 2, "synced after a roll: %.3f ms", e);
}
static void t_clicks(void) {
  puts("clicks (220 Hz tone at 0.5; second difference, a step shows with its full height; the tone's own slope is 0.021)"); tone(0, 220, .5); double wst = 0;
  struct { const char *n; int op, b; double f; int op2, b2; double f2; int kl; } q[] = {
    {"play/stop", C_PLAY, 0, 0, C_PLAY, 1, 0, 0}, {"cue", C_CUE, 1, 0, C_PLAY, 1, 0, 0}, {"hot cue", C_HOTCUE, 1, 0, C_HOTCUE, 1, 0, 0}, {"beat jump", C_SEEK_REL, 0, 1.3, C_SEEK_REL, 0, -.7, 0}, {"seek", C_SEEK, 0, 90011, C_SEEK, 0, 123457, 0},
    {"loop 1/32", C_LOOP_BEATS, 0, 1 / 32., C_LOOP_BEATS, 0, 0, 0}, {"loop 1/3", C_LOOP_BEATS, 0, .333, C_LOOP_BEATS, 0, 0, 0}, {"loop scale", C_LOOP_BEATS, 0, .7, C_LOOP_SCALE, 0, .5, 0}, {"loop move", C_LOOP_BEATS, 0, .7, C_LOOP_MOVE, 0, .37, 0}, {"roll", C_ROLL, 0, .11, C_ROLL, 0, 0, 0}, {"reverse", C_REVERSE, 1, 0, C_REVERSE, 0, 0, 0}, {"censor", C_CENSOR, 1, 0, C_CENSOR, 0, 0, 0},
    {"keylock", C_KEYLOCK, 1, 0, C_KEYLOCK, 0, 0, 0}, {"key shift", C_KEYSHIFT, 0, 5, C_KEYSHIFT, 0, -5, 1}, {"keylock loop", C_LOOP_BEATS, 0, .23, C_LOOP_BEATS, 0, 0, 1}, {"keylock reverse", C_REVERSE, 1, 0, C_REVERSE, 0, 0, 1}, {"bend", C_BEND, 0, .3, C_BEND, 0, -.3, 0}, {"touch", C_TOUCH, 1, 0, C_TOUCH, 0, 0, 0}, {"brake", C_PLAY, 0, 0, C_PLAY, 1, 0, 2}, {"load", -1, 0, 0, C_PLAY, 1, 0, 0}};
  for (int k = 0; k < (int)(sizeof q / sizeof *q); k++) {
    fresh(123, 0); deck_param_speed(0, 1.1f); c0(C_QUANT, 0, 0); c0(C_KEYLOCK, q[k].kl == 1, 0); if (q[k].kl == 2) { c0(C_BRAKE, 0, .3); c0(C_SPINUP, 0, .2); } run(40); c0(C_PLAY, 1, 0); run(300); c0(C_HOTCUE, 1, 0); run(3);
    for (int i = 0; i < 40; i++) { if (q[k].op == -1) ready(0, 123, 0); else c0(q[k].op, q[k].b, q[k].f); run(7 + i % 31); c0(q[k].op2, q[k].b2, q[k].f2); run(5 + i % 17); }
    double x = kink(0); if (x > wst) wst = x;
    if (x > .024) for (int i = 2, n = 0; i < rn && n < 6; i++) if (fabs(HP(rec + i - 2, 1)) > .024) printf("         at %d %.4f %.4f %.4f\n", i, (double)rec[i - 1], (double)rec[i], (double)rec[i + 1]), n++;
    printf("       %-16s %.4f\n", q[k].n, x);
  }
  CHECK(wst < .024, "largest %.4f", wst);
}
static void t_scratch(void) {
  puts("scratch"); tone(0, 220, .5); fresh(120, 0); c0(C_PLAY, 1, 0); c0(C_SEEK, 0, 1000000); run(50); c0(C_TOUCH, 1, 0); run(30); double p0 = V(0).pos, fing = 0, lag = 0, target = 0; rn = 0; // a finger moves the platter back and forth, seen 60 times a second
  for (int i = 0; i < 1500; i++) { if (i % 2 == 0) { target = 2 * sin(i * BLK / (double)SR * 2 * M_PI * 1.5); c0(C_SCRATCH, 0, target); } run(1); fing += target * BLK; double e = fabs(V(0).pos - p0 - fing); if (e > lag) lag = e; }
  c0(C_SCRATCH, 0, 0); run(30); double end = V(0).pos - p0 - fing; CHECK(fabs(end) < 20, "after 12 s of scratching the platter is %.2f frames from the finger", end); CHECK(lag * 1000 / SR < 60, "largest distance while moving %.1f ms of sound", lag * 1000 / SR);
  CHECK(kink(0) < .02, "largest second difference %.4f", kink(0)); // zipper: energy around the 64 Hz steps would show as sidebands at constant speed changes
  c0(C_TOUCH, 0, 0); run(60); CHECK(V(0).speed == 1, "released: back at speed %.3f", (double)V(0).speed);
  fresh(120, 0); c0(C_SEEK, 0, 100000); c0(C_TOUCH, 1, 0); c0(C_SCRATCH, 0, -1); run(40); CHECK(V(0).pos < 95000, "scratches a stopped deck: %.0f", V(0).pos); c0(C_SCRATCH, 0, 0); run(20); rn = 0; run(20); CHECK(rms(rec, rn) < 1e-3, "a held record is silent: %.6f", rms(rec, rn));
}
static void t_loading(void) {
  puts("loading"); tone(0, 220, .5); for (int kl = 0; kl < 2; kl++) { fresh(120, 0); deck_param_speed(0, 1.5f); c0(C_KEYLOCK, kl, 0); T[0].state = TRK_LOADING; T[0].blocks_ready = 0; run(3); c0(C_PLAY, 1, 0); int over = 0, waits = 0, was = 0;
    for (int i = 0; i < 3000; i++) { if (i > 20 && T[0].blocks_ready < N / BLK) T[0].blocks_ready += i % 5 != 0; if (i == 500) c0(C_SEEK, 0, 2000000); if (i == 700) c0(C_SEEK, 0, 1000); run(1); deck_view v = V(0); if (v.speed != 0 && v.pos > T[0].blocks_ready * (double)BLK) over++; int w = v.speed == 0; waits += w && !was; was = w; }
    CHECK(!over && waits > 1 && V(0).playing, "played while loading%s: never past the loaded edge (%d), %d waits, largest second difference %.4f", kl ? " with keylock" : "", over, waits, kink(0)); CHECK(kink(0) < .02, "no click"); T[0].state = TRK_READY; T[0].blocks_ready = N / BLK; run(3); CHECK(V(0).speed == 1.5f, "goes on when ready"); }
  T[0].state = TRK_EMPTY; run(2); CHECK(!V(0).loaded, "ejected");
}
static void t_fuzz(int count) {
  puts("random commands"); noise(0); kicks(1, 15000, 300); fresh(120, 0); u32 s = 12345; int bad = 0, blocks = 0; double pk = 0;
#define RND (s = s * 1664525 + 1013904223, s >> 8)
  for (int i = 0; i < count; i++) {
    int d = RND & 1, op = C_PLAY + (int)(RND % (C_TAP - C_PLAY + 1)), b = (int)(RND % 11) - 1; f32 f; u32 k = RND % 12;
    if (op == C_BRAKE || op == C_SPINUP) f = (f32)(RND % 100) / 50; else if (op == C_SEEK) f = (f32)(RND % N); else f = k < 5 ? (f32)(1 << RND % 7) / 32 : k < 9 ? (f32)((i32)(RND % 2001) - 1000) * .01f : k == 9 ? 0 : k == 10 ? (f32)((i32)RND - (1 << 23)) * 1e3f : (RND & 63) ? 1 : NAN;
    if (op == C_GRID_SHIFT && k == 10) f = 5; // far grids are legal but make every later test beat the same
    deck_cmd(d, op, b, f);
    if (RND % 50 == 0) deck_param_speed(d, (f32)(RND % 300) * .01f);
    if (RND % 400 == 0) { mbpm = RND % 5 ? 60 + RND % 120 : 0; mdeck = (int)(RND % 3) - 1; }
    if (RND % 3000 == 0) { ready(d, RND % 6 ? (f32)(60 + RND % 140) : 0, (i32)(RND % 40000) - 5000); if (RND % 2) { T[d].state = TRK_LOADING; T[d].blocks_ready = RND % 3000; T[d].frames = RND % 3 ? N : 0; } else if (RND % 8 == 0) T[d].frames = RND % 3000; else if (RND % 9 == 0) T[d].state = (u8)(RND % 4); }
    if (T[d].state == TRK_LOADING && T[d].blocks_ready < N / BLK && RND % 4 == 0) T[d].blocks_ready++;
    if (RND % 8 == 0) { rn = 0; run(1); blocks++; for (int q = 0; q < 2; q++) { for (int j = 0; j < BLK; j++) { double x = fabs((double)L[q][j]) + fabs((double)R[q][j]); if (!(x < 20)) bad++; if (x > pk) pk = x; } deck_view v = V(q); if (!(fabs(v.pos) < 3e9) || !(v.level >= 0) || !(fabsf(v.speed) < 7)) bad++; } }
  }
  CHECK(!bad && !frames_bad, "%d commands, %d blocks: %d bad values, %d bad fetches, peak %.2f", count, blocks, bad, frames_bad, pk / 2);
}
// ---- defects found by the review, each with the situation that showed it
static double kick_err(double at, int src) { // where the attack of the kick at track frame src is in the record, frames away from `at`
  double best = 0; int bi = 0; for (int i = 0; i <= 2400; i++) { double z = 0; for (int j = 0; j < 100; j++) z += HP(rec + (int)at - 1204 + i + j, 1) * HP(pcm[0] + 2 * (src - 4 + j), 2); if (z > best) { best = z; bi = i; } } return bi - 1200 - (at - floor(at));
}
static void t_review(void) {
  puts("review"); deck_view v; double a, e, w = 0;
  // the expected length of an MP3 can be too short: the loader then raises frames together with blocks_ready
  tone(0, 220, .5); fresh(120, 0); T[0].state = TRK_LOADING; T[0].blocks_ready = 60; T[0].frames = 60 * BLK; c0(C_PLAY, 1, 0); int stops = 0;
  for (int i = 0; i < 2000; i++) { if (i % 3) { T[0].blocks_ready++; T[0].frames = T[0].blocks_ready * BLK; } run(1); stops += !V(0).playing; } CHECK(!stops && V(0).pos > 200000, "length underestimated while loading: waits, stopped in %d blocks, at %.0f", stops, V(0).pos); CHECK(kink(0) < .02, "no click there: %.4f", kink(0));
  // the loader empties the track before it raises the generation
  fresh(120, 0); c0(C_PLAY, 1, 0); for (int i = 0; i < 20; i++) { run(9 + i % 7); T[0].blocks_ready = 0; T[0].state = TRK_LOADING; run(1 + i % 3); ready(0, 120, 0); run(3); c0(C_PLAY, 1, 0); } CHECK(kink(0) < .024, "audio thread runs in the middle of a track change: largest second difference %.4f", kink(0));
  // backspin over the start of the record
  fresh(120, 0); c0(C_PLAY, 1, 0); run(20); c0(C_TOUCH, 1, 0); c0(C_SCRATCH, 0, -2); run(30); a = V(0).pos; c0(C_TOUCH, 0, 0); run(100); v = V(0); CHECK(a < 0 && v.playing && v.speed == 1, "backspin past the start (%.0f) goes on playing: speed %.2f at %.0f", a, (double)v.speed, v.pos);
  // quantised starts
  for (int k = 0; k < 8; k++) for (int sl = 0; sl < 2; sl++) {
    fresh(120, 0); deck_cmd(1, C_PLAY, 1, 0); mbpm = 120; mdeck = 1; c0(C_SLIP, sl, 0); c0(C_SEEK, 0, 16364 * 8); c0(C_LOOP_BEATS, 0, k & 1 ? 1 : 4); run(100 + 8 * k); c0(C_PLAY, 1, 0); run(200); if (!V(0).looping) w++;
    if (sl) { c0(C_LOOP_BEATS, 0, 0); run(2); e = remainder(V(0).pos / 16364 - mb, 1); if (fabs(e) > .001) w++; } }
  CHECK(w == 0, "a loop set on a stopped deck survives a quantised start, with slip in phase: %.0f of 16 wrong", w);
  w = 0; for (int k = 0; k < 8; k++) { fresh(120, 0); deck_cmd(1, C_PLAY, 1, 0); mbpm = 120; mdeck = 1; run(100 + 8 * k); c0(C_SEEK, 0, 16364 * 8); run(1); c0(C_PLAY, 1, 0); run(2); double m = V(0).pos; c0(C_PLAY, 0, 0); run(2); if (m < 16364 * 8 && V(0).pos != 16364 * 8) w++; } CHECK(w == 0, "play and stop again before the beat comes: playhead back where it was, %.0f of 8 wrong", w);
  // half and double tempo starts
  w = 0; for (int k = 0; k < 12; k++) { f32 tb = k % 3 == 0 ? 70 : k % 3 == 1 ? 170 : 125; double m = k % 3 == 0 ? 138 : k % 3 == 1 ? 87 : 130; fresh(tb, 777); mbpm = m; run(50 + 7 * k); c0(C_SYNC, 1, 0); run(20); c0(C_PLAY, 1, 0); for (int i = 0; i < 300; i++) { run(1); double b = (V(0).pos - 777) / (SR * 60. / (double)tb); e = k % 3 == 1 ? remainder(b - mb * 2, 1) / 2 : remainder(k % 3 ? b - mb : b * 2 - mb, 1); if (fabs(e * 60000 / m) > w) w = fabs(e * 60000 / m); } } CHECK(w < 2, "synced starts at 70/138, 170/87, 125/130 bpm: at most %.4f ms from the first block on", w);
  // a nudge by hand
  for (int k = 0; k < 3; k++) { fresh(120, 0); mbpm = 121; c0(C_SYNC, 1, 0); c0(C_PLAY, 1, 0); run(200); c0(C_BEND, 0, .03); run(40); c0(C_BEND, 0, 0); run(100); double x = remainder(V(0).pos / 16364 - mb, 1); if (k == 0) c0(C_SEEK_REL, 0, 4); else if (k == 1) { c0(C_ROLL, 0, .25); run(70); c0(C_ROLL, 0, 0); } else { c0(C_LOOP_BEATS, 0, 2); c0(C_LOOP_MOVE, 0, 2); } run(1200); e = remainder(V(0).pos / 16364 - mb, 1); CHECK(fabs(x) > .01 && fabs(e - x) < .002, "nudge kept after a %s: %.4f beats before, %.4f after", k == 0 ? "beat jump" : k == 1 ? "roll" : "loop move", x, e); }
  // roll between other loop commands
  fresh(120, 0); c0(C_PLAY, 1, 0); run(100); c0(C_LOOP_IN, 0, 0); run(20); c0(C_ROLL, 0, .25); run(20); c0(C_ROLL, 0, 0); run(80); c0(C_LOOP_OUT, 0, 0); v = V(0); CHECK(v.looping && v.loop_b - v.loop_a >= 16363, "roll between loop in and loop out: loop %d, %.0f frames", v.looping, v.loop_b - v.loop_a);
  c0(C_LOOP_OUT, 0, 0); run(100); c0(C_ROLL, 0, .25); run(20); c0(C_ROLL, 0, 0); run(20); c0(C_LOOP_OUT, 0, 0); CHECK(V(0).looping && V(0).loop_a == v.loop_a && V(0).loop_b == v.loop_b, "reloop still works after a roll");
  w = 0; for (int k = 0; k < 9; k++) { fresh(120, 0); c0(C_PLAY, 1, 0); run(100); c0(C_LOOP_BEATS, 0, k % 3 ? k % 3 : .5); run(90); c0(C_LOOP_OUT, 0, 0); run(131 + 9 * k); a = V(0).beat; c0(C_LOOP_OUT, 0, 0); v = V(0); e = fabs(remainder((double)v.beat - a, k % 3 ? 1 : .5)); if (!v.looping || v.pos >= v.loop_b) e = 9; if (e > w) w = e; } CHECK(w < 1e-3, "quantised reloop keeps the beat: phase change %.5f", w);
  fresh(120, 0); c0(C_SEEK, 0, N); run(1); c0(C_REVERSE, 1, 0); c0(C_PLAY, 1, 0); run(20); v = V(0); CHECK(v.playing && v.pos < N - 4000 && v.pos > N - 9000, "reverse play from the end: at %.0f of %d", v.pos, N);
  w = 0; for (int k = 0; k < 8; k++) { fresh(120, 0); deck_cmd(1, C_PLAY, 1, 0); mbpm = 120; mdeck = 1; run(100 + 8 * k); c0(C_SEEK, 0, 16364 * 8); c0(C_REVERSE, 1, 0); run(1); c0(C_PLAY, 1, 0); run(40); rn = 0; run(20); if (rms(rec, rn) < .1) w++; } CHECK(w == 0, "quantised start in reverse is heard: %.0f of 8 silent", w);
  // long loops: length
  for (int n = 32; n <= 64; n *= 2) { fresh(174, 0); double F = SR * 60. / 174; c0(C_PLAY, 1, 0); deck_param_speed(0, 4); run(20); c0(C_LOOP_BEATS, 0, n); v = V(0); a = v.pos; int wraps = 0; double p = a, sum = 0; for (int i = 0; i < 4000; i++) { run(1); double q = V(0).pos; if (q < p) { wraps++; sum += q + n * F - p; } else sum += q - p; p = q; } CHECK(wraps >= 3 && fabs(v.loop_b - v.loop_a - n * F) < 1e-3 && fabs(sum - 4000. * BLK * 4) < 1, "%d beat loop: %.3f frames, %d rounds, %.4f frames lost", n, v.loop_b - v.loop_a, wraps, sum - 4000. * BLK * 4); }
  // attacks in a loop with keylock
  double F = SR * 60. / 124; kicks(0, F, 5000); f32 sp[] = {.8f, 1.06f, 1.25f, 1}; for (int k = 0; k < 4; k++) for (int n = 1; n <= 2; n++) { fresh(124, 5000); deck_param_speed(0, sp[k]); c0(C_KEYLOCK, 1, 0); if (k == 3) c0(C_KEYSHIFT, 0, 4); run(40); c0(C_SEEK, 0, 5000 + 8 * F); c0(C_LOOP_BEATS, 0, n); rn = 0; c0(C_PLAY, 1, 0); run(700); double we = 0; int c = 0;
    for (int b = 2; ; b++) { double at = b * F / (double)sp[k]; if (at + 3000 > rn) break; double x = kick_err(at, (int)(5000 + (8 + b % n) * F)) * 1000 / SR; c++; if (fabs(x) > fabs(we)) we = x; } CHECK(fabs(we) < 2, "keylock loop of %d at speed %.2f: %d kicks, worst timing %+.2f ms", n, (double)sp[k], c, we); }
  // nothing to play
  fresh(120, 0); T[0].frames = 0; T[0].blocks_ready = 0; c0(C_PLAY, 1, 0); c0(C_LOOP_BEATS, 0, 1); c0(C_HOTCUE, 0, 0); c0(C_ROLL, 0, .25); run(20); static i16 g[64]; int got; deck_grab(0, 1, g, 64, &got); run(1); CHECK(got >= 0 && rms(rec, rn) == 0, "empty track: silence");
}
static void t_clickfuzz(int count) { // random commands on a 100 Hz tone: nothing but jumps can make a kink. At 6 times the speed the tone itself has 0.007, and the shortest crossfade (32 frames, tiny loops only) at most 1/32
  puts("random commands, clicks"); tone(0, 100, .5); for (int i = 0; i < 1000; i++) for (int c = 0; c < 2; c++) { pcm[0][2 * i + c] = (i16)(pcm[0][2 * i + c] * i / 1000); i16 *z = &pcm[0][2 * (N - 1 - i) + c]; *z = (i16)(*z * i / 1000); }
  for (int kind = 0; kind < 3; kind++) { fresh(123, 200); u32 s = 77 + (u32)kind; double w = 0, y1 = 0, y2 = 0; int over = 0; char log[8][40] = {{0}}; int ln = 0; if (kind == 2) { T[0].state = TRK_LOADING; T[0].blocks_ready = 3000; }
    for (int i = 0; i < count; i++) {
      int op = C_PLAY + (int)(RND % (C_TAP - C_PLAY)), b = (int)(RND % 11) - 1; u32 k = RND % 4; f32 f = op == C_BRAKE || op == C_SPINUP ? (f32)(RND % 100) / 80 : op == C_SEEK ? (f32)(RND % (N - 100000)) : op == C_KEYSHIFT ? (f32)(RND % 25) - 12 : op == C_GRID_BPM ? 60 + (f32)(RND % 140) : k < 2 ? (f32)(1 << RND % 7) / 16 : (f32)((i32)(RND % 2001) - 1000) * .002f;
      if (op == C_GRID_BPM && RND % 20) op = C_PLAY, b = 1;
      if (kind == 1 && op == C_KEYLOCK) b = 1;
      c0(op, b, (double)f); snprintf(log[ln++ & 7], 40, "op %d b %d f %g", op, b, (double)f);
      if (RND % 20 == 0) deck_param_speed(0, .5f + (f32)(RND % 200) * .01f);
      if (RND % 100 == 0) mbpm = RND % 4 ? 60 + RND % 120 : 0;
      if (kind == 2) { if (T[0].blocks_ready < N / BLK && RND % 8 == 0) T[0].blocks_ready++; }
      if (RND % 3 == 0) { rn = 0; run(1 + (int)(RND % 4)); for (int j = 0; j < rn; j++) { double x = rec[j], q = fabs(x - 2 * y1 + y2); y2 = y1; y1 = x; if (q > w) w = q; if (q > .035 && over++ < 2) { printf("         %.3f at command %d, pos %.0f speed %.2f:", q, i, V(0).pos, (double)V(0).speed); for (int g = 0; g < 8; g++) printf(" [%s]", log[(ln + g) & 7]); puts(""); } } }
    }
    CHECK(w < .035, "%d commands%s: largest second difference %.4f, %d above 0.035", count, kind == 1 ? ", keylock" : kind == 2 ? ", loading" : "", w, over); }
}
static void t_cache(void) { // ADPCM blocks decoded per block of sound: each costs about 512 samples of decoding
  puts("decoding"); kicks(0, 16364, 0); struct { const char *n; f32 s; int kl; double loop; int rev; } q[] = {{"speed 1", 1, 0, 0, 0}, {"keylock 1.06", 1.06f, 1, 0, 0}, {"keylock 2", 2, 1, 0, 0}, {"keylock 1.2, loop 1", 1.2f, 1, 1, 0}, {"loop 4", 1, 0, 4, 0}, {"loop 1/4", 1, 0, .25, 0}, {"keylock 1.2 reverse", 1.2f, 1, 0, 1}, {"keylock 1.2, loop 1/2, reverse", 1.2f, 1, .5, 1}};
  for (int k = 0; k < 8; k++) { fresh(120, 0); deck_param_speed(0, q[k].s); c0(C_KEYLOCK, q[k].kl, 0); run(40); c0(C_SEEK, 0, 2000000); c0(C_REVERSE, q[k].rev, 0); c0(C_PLAY, 1, 0); if (q[k].loop > 0) c0(C_LOOP_BEATS, 0, q[k].loop); run(20); int m0 = misses, mx = 0; for (int i = 0; i < 2000; i++) { int m = misses; run(1); m = misses - m; if (m > mx) mx = m; }
    double av = (misses - m0) / 2000.; CHECK(av < 1.6 * (double)q[k].s + .1 && mx <= 14, "%s: %.2f on average, at most %d", q[k].n, av, mx); }
}
static double cpu(int blocks) { clock_t t = clock(); for (int i = 0; i < blocks; i++) deck_render(0, L[0], R[0]); return (double)(clock() - t) / CLOCKS_PER_SEC * 1e9 / (blocks * (double)BLK); }
static void t_cost(void) {
  puts("cost on this PC, with checks compiled in, ns per frame"); kicks(0, 15000, 0); f32 sp[] = {1, 1.06f, 1.5f, 2}; for (int k = 0; k < 2; k++) for (int j = 0; j < 4; j++) { fresh(SR * 60 / 15000.f, 0); c0(C_KEYLOCK, k, 0); deck_param_speed(0, sp[j]); c0(C_PLAY, 1, 0); run(5); printf("       speed %.2f keylock %d: %.1f\n", (double)sp[j], k, cpu(4000)); }
}
static double wrapd(double x) { return x - rint(x); }
// First load: the track is converted while it plays. A loader that delivers `rate` times the playing speed in lumps, and does nothing for 0.4 s every 3 s
static void slow_loader(double rate, int len, int *stops, double *wait, double *silent) {
  tone(0, 220, .5); fresh(120, 0); track_t *t = &T[0]; t->state = TRK_LOADING; t->blocks_ready = 0; t->bpm = 0; run(2); c0(C_PLAY, 1, 0); double done = 0; bool was = false, begun = false; *stops = 0; *wait = *silent = 0;
  for (int i = 0; i < len * SR / BLK; i++) { double s = i * (double)BLK / SR; if (fmod(s, 3) > .4) done += rate; if (i % 8 == 0 && t->state == TRK_LOADING) { if (done >= len * SR / BLK) { t->blocks_ready = N / BLK; t->state = TRK_READY; } else t->blocks_ready = (u32)done; }
    run(1); bool go = V(0).speed != 0; if (go) begun = true; if (was && !go) ++*stops; if (!go) { if (begun) *silent += BLK / (double)SR; else *wait += BLK / (double)SR; } was = go; } }
static void t_first_load(void) { puts("first load, converted while it plays"); static const double RATE[6] = { 5, 2, 1.3, 1, .85, .7 }; static const int MAX[6] = { 0, 0, 0, 3, 4, 5 }; static const double WAIT[6] = { .8, 1.2, 1.6, 2, 2.2, 2.6 };
  for (int k = 0; k < 6; k++) { int n; double w, q; slow_loader(RATE[k], 100, &n, &w, &q); CHECK(n <= MAX[k] && w < WAIT[k], "converted at %.2f x playing speed: starts after %.2f s, then %d stops in 100 s, %.1f s of silence", RATE[k], w, n, q); }
  // the beat is found and refined while the deck plays in SYNC with the other one
  kicks(0, SR * .5, 1000); fresh(120, 0); track_t *t = &T[0]; t->state = TRK_LOADING; t->bpm = 0; mbpm = 122; mdeck = 1; T[1].bpm = 122; run(2); c0(C_SYNC, 1, 0); c0(C_PLAY, 1, 0); int jumps = 0; double far = 0, last = 0; deck_view a = V(0);
  for (int i = 0; i < 40 * SR / BLK; i++) { if (i == 250) { t->beat0 = 1300; t->bpm = 120.4f; } if (i == 700) { t->beat0 = 17900; t->bpm = 120.05f; } if (i == 1500) { t->beat0 = 1000; t->bpm = 120; } if (i == 3000) { t->state = TRK_READY; }
    run(1); deck_view v = V(0); double d = v.pos - a.pos - v.speed * BLK; if (fabs(d) > 60) { jumps++; if (fabs(d) > far) far = fabs(d); last = i * (double)BLK / SR; } a = v; }
  double e = wrapd((a.pos - 1000) / (SR * .5) - mb); CHECK(jumps <= 1 && last < 3 && fabs(e) < .01, "SYNC while the beat is refined: %d jumps (largest %.0f ms, last at %.1f s), at the end %.1f ms from the beat", jumps, far * 1000 / SR, last, e * 500); }
int main(int c, char **v) {
  int only = c > 1 ? atoi(v[1]) : 0; setvbuf(stdout, NULL, _IONBF, 0); rec = malloc(N * sizeof *rec); pcm[0] = calloc(N, 4); pcm[1] = calloc(N, 4);
  void (*t[])(void) = {t_speed, t_keylock, t_loop, t_jumps, t_sync, t_clicks, t_scratch, t_loading, t_cost};
  for (int i = 0; i < 9; i++) if (!only || only == i + 1) t[i]();
  if (!only || only == 11) t_review();
  if (!only || only == 12) t_clickfuzz(60000);
  if (!only || only == 13) t_cache();
  if (!only || only == 14) t_first_load();
  if (!only || only == 10) t_fuzz(1000000);
  printf(fails ? "%d FAILED" : "all passed", fails); printf(", %.1f s\n", (double)clock() / CLOCKS_PER_SEC); return fails != 0;
}
