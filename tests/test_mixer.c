// python tools/cc.py test_mixer.exe tests/test_mixer.c core/mixer.c core/mathx.c --
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include "dj.h"
static int bad; static double PI2 = 2 * M_PI;
static void check(const char *what, double v, double lo, double hi) { bool ok = v >= lo && v <= hi; if (!ok) bad++; printf("%s %-58s %11.4f   [%g .. %g]\n", ok ? "ok  " : "FAIL", what, v, lo, hi); }
static double db(double x) { return 20 * log10(x > 1e-12 ? x : 1e-12); }
static f32 L[BLK], Rr[BLK]; static i16 O[BLK * 2], Ms[BLK * 2];
static u32 seed = 1; static double rnd(void) { seed = seed * 1664525 + 1013904223; return (double)(i32)seed / 2147483648.0; }
static void sine(double hz, double amp, long t) { for (int i = 0; i < BLK; i++) L[i] = Rr[i] = (f32)(amp * sin(PI2 * hz * (double)(t + i) / SR)); }
static double strip_gain(double hz) { // steady state gain of strip A at the current settings
  double re = 0, im = 0, w = 0, amp = 0.25; int N = 96;
  for (int b = 0; b < N + 30; b++) {
    sine(hz, amp, (long)b * BLK); mix_strip(CH_A, L, Rr); if (b < 30) continue;
    for (int i = 0; i < BLK; i++) { long t = (long)b * BLK + i; double h = .5 - .5 * cos(PI2 * ((b - 30) * BLK + i) / (N * BLK)), a = PI2 * hz * (double)t / SR; re += h * (double)L[i] * cos(a); im += h * (double)L[i] * sin(a); w += h; }
  }
  return 2 * sqrt(re * re + im * im) / w / amp;
}
static void set(int p, double v) { mix_param(CH_A, p, (f32)v); }
static void eq(double a, double b, double c) { set(P_LOW, a); set(P_MID, b); set(P_HIGH, c); }

typedef struct { double z[6]; } hp6; // 3 one-pole-pair high passes at 5 kHz, to hear clicks over a 200 Hz tone
static double hpf(hp6 *s, double x) {
  double g = tan(M_PI * 5000 / SR), k = 1.4142, a = 1 / (1 + g * (g + k));
  for (int j = 0; j < 6; j += 2) { double v3 = x - s->z[j + 1], v1 = a * s->z[j] + g * a * v3, v2 = s->z[j + 1] + g * v1; s->z[j] = 2 * v1 - s->z[j]; s->z[j + 1] = 2 * v2 - s->z[j + 1]; x = x - k * v1 - v2; }
  return x;
}
static double click(int ch, int p, int kind) { // kind 0: knob jumps 0<->1 every 20 blocks, 1: turns up and down once a second with 60 steps/s
  mix_init(); if (p == P_RESO) set(P_FILTER, .1); hp6 h = { 0 }; double pk = 0; f32 *ml, *mr;
  for (int b = 0; b < 400; b++) {
    double t = b * (double)BLK / SR, v = kind ? floor(60 * fabs(2 * (t - floor(t)) - 1)) / 60 : (b / 20) & 1;
    mix_param(ch, p, (f32)v); sine(200, .5, (long)b * BLK); mix_strip(CH_A, L, Rr); mix_begin(); mix_add(CH_A, L, Rr); mix_bus(&ml, &mr);
    for (int i = 0; i < BLK; i++) { double y = fabs(hpf(&h, (double)ml[i])); if (b > 30 && y > pk) pk = y; }
  }
  return db(pk / .5);
}
#define LA_ 64 // delay of mix_end
static void send(int ch) { mix_begin(); mix_add(ch, L, Rr); }

// one block of the whole chain for a 200 Hz tone on deck A; returns the loudest click (above 5 kHz) on output side c, relative to the tone
static double chain_click(int ch, int p, int out, int c) { // a parameter jumps end to end every 20 blocks, seen at the final 16 bit output
  mix_init(); mix_param(CH_MASTER, P_XCURVE, 1); mix_param(CH_A, P_CUE, 1); mix_param(CH_MASTER, P_CUEVOL, 1); if (p == P_CUEVOL || p == P_CUE) mix_param(CH_MASTER, P_CUEMIX, 0); if (p == P_XCURVE) mix_param(CH_MASTER, P_XFADE, .9f);
  hp6 h = { 0 }; double pk = 0;
  for (int b = 0; b < 400; b++) {
    mix_param(ch, p, (f32)((b / 20) & 1)); sine(200, .5, (long)b * BLK); mix_strip(CH_A, L, Rr); send(CH_A); mix_end(O, out, NULL, NULL);
    for (int i = 0; i < BLK; i++) { double y = fabs(hpf(&h, O[2 * i + c] / 32768.)); if (b > 30 && y > pk) pk = y; }
  }
  return db(pk / .5);
}
static void noise(f32 *d, double amp) { for (int i = 0; i < BLK; i++) d[i] = (f32)(amp * rnd()); }
static void wire_tests(void) { // things that only show when left, right and the strips carry different signals
  static f32 a[2][BLK], b[2][BLK], c[2][BLK]; static const f32 knob[2][5] = { { .7f, .2f, .9f, .3f, .6f }, { .4f, .8f, .1f, .8f, .5f } }; // trim low mid high filter
  static const int P[5] = { P_GAIN, P_LOW, P_MID, P_HIGH, P_FILTER };
  mix_init(); for (int j = 0; j < 5; j++) mix_param(CH_A, P[j], knob[0][j]);
  double cross = 0, swap = 0; u32 s0 = seed; // the same noise once on the left, once on the right: mirrored result, other side silent
  static f32 keep[40][BLK];
  for (int n = 0; n < 40; n++) { noise(a[0], .5); memset(a[1], 0, sizeof a[1]); mix_strip(CH_A, a[0], a[1]); memcpy(keep[n], a[0], sizeof a[0]); for (int i = 0; i < BLK; i++) cross = fmax(cross, fabs((double)a[1][i])); }
  mix_init(); for (int j = 0; j < 5; j++) mix_param(CH_A, P[j], knob[0][j]);
  seed = s0; for (int n = 0; n < 40; n++) { noise(a[1], .5); memset(a[0], 0, sizeof a[0]); mix_strip(CH_A, a[0], a[1]); for (int i = 0; i < BLK; i++) { cross = fmax(cross, fabs((double)a[0][i])); swap = fmax(swap, fabs((double)(a[1][i] - keep[n][i]))); } }
  check("strip: crosstalk between left and right", cross, 0, 0); check("strip: right differs from left by", swap, 0, 0);
  for (int run = 0; run < 2; run++) { // strip A alone, then with B and SYNTH working in between: must not notice
    mix_init(); seed = 77; for (int k = 0; k < 2; k++) for (int j = 0; j < 5; j++) mix_param(CH_A + k, P[j], knob[k][j]);
    swap = 0; for (int n = 0; n < 40; n++) { noise(a[0], .5); noise(a[1], .5); mix_strip(CH_A, a[0], a[1]); if (run) { memcpy(b, a, sizeof b); memcpy(c, a, sizeof c); mix_strip(CH_B, b[0], b[1]); mix_strip(CH_SYNTH, c[0], c[1]); for (int i = 0; i < BLK; i++) swap = fmax(swap, fabs((double)(a[0][i] - keep[n][i]))); } else memcpy(keep[n], a[0], sizeof a[0]); }
  }
  check("strip A with others running in between, difference", swap, 0, 0);
  // a mono-sided signal for 4 s: the silent side must reach true zero, never creep through subnormal numbers (trapped = very slow on the ARM11 without flush to zero)
  int sub = 0; mix_init(); mix_param(CH_A, P_FILTER, .3f);
  for (int n = 0; n < 500; n++) { noise(a[0], .5); if (n < 20) noise(a[1], .5); else memset(a[1], 0, sizeof a[1]); mix_strip(CH_A, a[0], a[1]); if (n >= 24) for (int i = 0; i < BLK; i++) sub += a[1][i] != 0 && fabs((double)a[1][i]) < 1.2e-38; }
  check("one side silent: subnormal samples after 30 ms", sub, 0, 0);
  // stereo image of the master, and every output mode with different sides
  int wrong = 0; for (int m = 0; m < OUT_COUNT; m++) { mix_init(); for (int n = 0; n < 8; n++) { for (int i = 0; i < BLK; i++) { a[0][i] = .5f; a[1][i] = -.25f; } mix_begin(); mix_add(CH_FX0, a[0], a[1]); mix_end(O, m, NULL, Ms); }
    int wl = m == OUT_STEREO ? 16384 : 4096, wr = m == OUT_STEREO ? -8192 : 0; char t[60]; wrong = 0; for (int i = 0; i < BLK; i++) wrong += O[2 * i] != wl || O[2 * i + 1] != wr || Ms[2 * i] != 16384 || Ms[2 * i + 1] != -8192;
    static const char *mn[] = { "stereo", "split cue", "sync", "MIDI" }; snprintf(t, 60, "output mode %s: wrong frames", mn[m]); check(t, wrong, 0, 0); }
  // only the right side carries a signal: cue bus, meters and peaks must see it
  mix_init(); mix_param(CH_SYNTH, P_CUE, 1); mix_param(CH_MASTER, P_CUEVOL, 1); f32 x, y, z;
  for (int n = 0; n < 8; n++) { for (int i = 0; i < BLK; i++) { a[0][i] = 0; a[1][i] = .5f; } mix_begin(); mix_add(CH_SYNTH, a[0], a[1]); mix_end(O, OUT_SPLIT_CUE, NULL, NULL); }
  mix_peaks(&x, &y, &z); check("right side only: headphones", O[101], 8192, 8192); check("  channel meter", (double)mix_level(CH_SYNTH), .5, .5); check("  peak left", (double)x, 0, 0); check("  peak right", (double)y, .5, .5);
  double q[2]; for (int j = 0; j < 2; j++) { mix_init(); set(P_FILTER, .25); set(P_RESO, j); q[j] = 0; for (int i = 0; i < 40; i++) q[j] = fmax(q[j], strip_gain(500 * pow(4, i / 39.))); }
  check("filter resonance 0: peak, dB", db(q[0]), -1, 1); check("filter resonance 1: peak, dB", db(q[1]), 12, 15);
  // a knob moved while the strip is silent is already in place when the sound starts
  mix_init(); memset(a, 0, sizeof a); mix_strip(CH_A, a[0], a[1]); set(P_GAIN, 0); mix_strip(CH_A, a[0], a[1]); noise(a[0], 1); mix_strip(CH_A, a[0], a[1]); x = 0; for (int i = 0; i < BLK; i++) x = fmaxf(x, fabsf(a[0][i])); check("trim closed during silence: what leaks at the start", (double)x, 0, 0);
}

int main(void) {
  wire_tests();
  // ---- EQ
  mix_init(); double worst = 0;
  for (int i = 0; i <= 40; i++) { double e = db(strip_gain(20 * pow(750, i / 40.))); if (fabs(e) > fabs(worst)) worst = e; }
  check("neutral strip, worst deviation 20 Hz..15 kHz, dB", worst, -.1, .1);
  mix_init(); eq(0, .5, .5); check("low killed, 50 Hz, dB", db(strip_gain(50)), -200, -40); check("  what stays at 1 kHz", db(strip_gain(1000)), -.5, .5);
  check("  (information) low killed, 100 Hz", db(strip_gain(100)), -200, -20);
  mix_init(); eq(.5, 0, .5); check("mid killed, 914 Hz, dB", db(strip_gain(914)), -200, -40);
  mix_init(); eq(.5, .5, 0); check("high killed, 13 kHz, dB", db(strip_gain(13000)), -200, -40);
  mix_init(); eq(0, 0, 0); check("all killed, 1 kHz, dB", db(strip_gain(1000)), -300, -200);
  mix_init(); eq(1, .5, .5); check("low full up, 40 Hz, dB", db(strip_gain(40)), 5.7, 6.2);
  mix_init(); set(P_GAIN, 1); check("trim full up, dB", db(strip_gain(1000)), 11.9, 12.1); set(P_GAIN, 0); check("trim off, dB", db(strip_gain(1000)), -300, -200);
  // ---- filter
  mix_init(); set(P_FILTER, .25); check("filter 0.25: 8 kHz, dB", db(strip_gain(8000)), -200, -30); check("filter 0.25: 100 Hz, dB", db(strip_gain(100)), -.5, 1);
  mix_init(); set(P_FILTER, 0); check("filter 0: 1 kHz, dB", db(strip_gain(1000)), -200, -40);
  mix_init(); set(P_FILTER, .75); check("filter 0.75: 50 Hz, dB", db(strip_gain(50)), -200, -20); check("filter 0.75: 6 kHz, dB", db(strip_gain(6000)), -.5, 1);
  mix_init(); double pk = 0; for (int i = 0; i < 60; i++) pk = fmax(pk, strip_gain(250 * pow(8, i / 59.)) * (set(P_FILTER, .25), 1)); check("filter 0.25: resonance peak, dB", db(pk), 1, 8);
  for (int kind = 0; kind < 3; kind++) { // knob: random every block, square every block, square every 5 blocks; highest resonance, noise at full scale
    mix_init(); set(P_RESO, 1); pk = 0; bool fin = true;
    for (int b = 0; b < 4000; b++) {
      set(P_FILTER, kind == 0 ? fabs(rnd()) : kind == 1 ? b & 1 : (b / 5) & 1); for (int i = 0; i < BLK; i++) { L[i] = (f32)rnd(); Rr[i] = (f32)rnd(); }
      mix_strip(CH_A, L, Rr); for (int i = 0; i < BLK; i++) { fin &= isfinite(L[i]) && isfinite(Rr[i]); pk = fmax(pk, fabs((double)L[i])); }
    }
    check("filter hammered with full noise, 31 s: peak (1 = input)", fin ? pk : 1e9, 0, 6);
  }
  // ---- zipper noise: everything above 5 kHz while a 200 Hz tone plays, relative to the tone. A bare 0/1 step would be about -5 dB
  static const struct { const char *n; int ch, p; } K[] = { { "trim", CH_A, P_GAIN }, { "low", CH_A, P_LOW }, { "mid", CH_A, P_MID }, { "filter", CH_A, P_FILTER }, { "resonance", CH_A, P_RESO }, { "fader", CH_A, P_VOL }, { "crossfader", CH_MASTER, P_XFADE } };
  for (int i = 0; i < 7; i++) { char s[80]; snprintf(s, 80, "zipper %s: knob jumps end to end, dB", K[i].n); check(s, click(K[i].ch, K[i].p, 0), -300, -43); snprintf(s, 80, "zipper %s: turning, 60 steps/s, dB", K[i].n); check(s, click(K[i].ch, K[i].p, 1), -300, -60); }
  check("zipper high: knob jumps end to end, dB", click(CH_A, P_HIGH, 0), -300, -40);
  check("zipper master volume, at the output, dB", chain_click(CH_MASTER, P_VOL, OUT_STEREO, 0), -300, -40); check("zipper crossfader with the cut curve, dB", chain_click(CH_MASTER, P_XFADE, OUT_STEREO, 1), -300, -40); check("zipper crossfader curve, dB", chain_click(CH_MASTER, P_XCURVE, OUT_STEREO, 0), -300, -40);
  check("zipper cue button, headphones, dB", chain_click(CH_A, P_CUE, OUT_SPLIT_CUE, 1), -300, -40); check("zipper cue volume, dB", chain_click(CH_MASTER, P_CUEVOL, OUT_SPLIT_CUE, 1), -300, -40); check("zipper cue mix, dB", chain_click(CH_MASTER, P_CUEMIX, OUT_SPLIT_CUE, 1), -300, -40);
  mix_init(); set(P_FILTER, .1); int quiet = -1; // silence: the tail ends in exact zeros and a returning tone starts without a click
  for (int b = 0; b < 200; b++) { if (b < 20) sine(200, .5, b * BLK); else { memset(L, 0, sizeof L); memset(Rr, 0, sizeof Rr); } mix_strip(CH_A, L, Rr); int z = 1; for (int i = 0; i < BLK; i++) z &= L[i] == 0 && Rr[i] == 0; if (z && quiet < 0) quiet = b; if (!z) quiet = -1; }
  check("silence: blocks until output is exactly 0", quiet - 20, 1, 100);
  // ---- crossfader
  mix_init(); worst = 0;
  for (int i = 0; i <= 100; i++) { mix_param(CH_MASTER, P_XFADE, (f32)i / 100); double a = (double)mix_fader(CH_A), b = (double)mix_fader(CH_B); worst = fmax(worst, fabs(a * a + b * b - 1)); }
  check("smooth curve: power error (0.001 = 0.004 dB)", worst, 0, 1e-3);
  mix_param(CH_MASTER, P_XFADE, 1); check("fully B: gain of A", (double)mix_fader(CH_A), 0, 0); check("fully B: synth is not crossfaded", (double)mix_fader(CH_SYNTH), 1, 1);
  mix_param(CH_MASTER, P_XCURVE, 1); mix_param(CH_MASTER, P_XFADE, .95f); check("cut curve at 0.95: A", (double)mix_fader(CH_A), 1, 1); check("cut curve at 0.95: B", (double)mix_fader(CH_B), 1, 1);
  mix_param(CH_MASTER, P_XFADE, .995f); check("cut curve at 0.995: A", (double)mix_fader(CH_A), 0, 0);
  mix_param(CH_MASTER, P_XCURVE, .5f); mix_param(CH_MASTER, P_XFADE, .5f); check("half curve, middle: A", (double)mix_fader(CH_A), .95, 1);
  // ---- limiter
  mix_init(); static i16 ref[BLK * 101 * 2]; int diff = 0; f32 pl, pr, lg;
  for (int b = 0; b < 100; b++) {
    for (int i = 0; i < BLK; i++) { i16 a = (i16)(rnd() * 32600), c = (i16)(rnd() * 32600); ref[(b * BLK + i) * 2] = a; ref[(b * BLK + i) * 2 + 1] = c; L[i] = (f32)a / 32768; Rr[i] = (f32)c / 32768; }
    send(CH_FX0); mix_end(O, OUT_STEREO, NULL, Ms);
    for (int i = 0; i < BLK * 2; i++) { int k = b * BLK * 2 + i - 128; if (k >= 0 && O[i] != ref[k]) diff++; if (O[i] != Ms[i]) diff++; }
  }
  check("limiter below threshold: samples changed (noise -0.04 dBFS)", diff, 0, 0);
  static const char *sig[] = { "sine 1 kHz", "sine 50 Hz", "white noise", "square 80 Hz", "single impulses", "tone bursts" };
  for (int k = 0; k < 6; k++) {
    mix_init(); int top = 0; double c = 0, s = 0, e = 0, n = 0, hz = k == 1 ? 50 * 32728 / 32768. : 1000 * 32728 / 32768.; char t[80]; static double y[BLK * 128];
    for (int b = 0; b < 256; b++) {
      for (int i = 0; i < BLK; i++) {
        double x = b * BLK + i, v = k < 2 ? sin(PI2 * hz * x / SR) : k == 2 ? rnd() : k == 3 ? (fmod(x * 80 / SR, 1) < .5 ? 1 : -1) : k == 4 ? ((b * BLK + i) % 1777 == 0) : fmod(x, 5000) < 700 ? sin(PI2 * 3000 * x / SR) : 0;
        L[i] = (f32)(4 * v); Rr[i] = (f32)(-4 * v);
      }
      send(CH_FX0); mix_end(O, OUT_STEREO, NULL, NULL);
      for (int i = 0; i < BLK * 2; i++) if (abs(O[i]) > top) top = abs(O[i]);
      if (b >= 128) for (int i = 0; i < BLK; i++) y[(b - 128) * BLK + i] = O[2 * i];
    }
    snprintf(t, 80, "limiter +12 dB, %s: highest sample", sig[k]); check(t, top, 30000, 32701);
    if (k > 1) continue;
    for (int i = 0; i < BLK * 128; i++) { c += y[i] * cos(PI2 * hz * i / SR); s += y[i] * sin(PI2 * hz * i / SR); n++; }
    c *= 2 / n; s *= 2 / n; for (int i = 0; i < BLK * 128; i++) { double d = y[i] - c * cos(PI2 * hz * i / SR) - s * sin(PI2 * hz * i / SR); e += d * d; }
    snprintf(t, 80, "limiter +12 dB, %s: distortion, percent", sig[k]); check(t, 100 * sqrt(e / n / ((c * c + s * s) / 2)), 0, 1);
    mix_peaks(&pl, &pr, &lg); check("  peak meter (before the limiter)", (double)pl, 3.9, 4.1); check("  limiter gain, dB", db((double)lg), -12.2, -11.9);
  }
  int rec = 0; for (; rec < 1000; rec++) { memset(L, 0, sizeof L); memset(Rr, 0, sizeof Rr); send(CH_FX0); mix_end(O, OUT_STEREO, NULL, NULL); mix_peaks(&pl, &pr, &lg); if (lg == 1) break; }
  check("limiter back to exactly 1 after, seconds", rec * (double)BLK / SR, .1, 2);
  int over = 0, quietdiff = 0, rests = 0; mix_init(); // random bursts from -40 to +120 dB with random lengths and lone samples: never above the ceiling
  for (int b = 0, left = 0; b < 6000; b++) {
    static double amp; for (int i = 0; i < BLK; i++) { if (left-- <= 0) { left = (int)(fabs(rnd()) * fabs(rnd()) * 3000); amp = pow(10, rnd() * 4 + 2); if (rnd() < 0 || b % 400 > 200) amp = .01; } L[i] = (f32)(amp * rnd()); Rr[i] = (f32)(amp * .7 * rnd()); }
    send(CH_FX0); mix_end(O, OUT_STEREO, NULL, NULL); for (int i = 0; i < BLK * 2; i++) over += abs(O[i]) > 32701;
    mix_peaks(&pl, &pr, &lg); rests += lg == 1; if (lg == 1) for (int i = LA_; i < BLK; i++) quietdiff += abs(O[2 * i] - (int)lrint((double)L[i - LA_] * 32768)) > 1;
  }
  check("limiter, random bursts up to +120 dB: samples over the ceiling", over, 0, 0); check("  blocks at rest in between", rests, 500, 5500); check("  samples changed while it rests", quietdiff, 0, 0);
  mix_init(); for (int b = 0; b < 20; b++) { sine(500, .5, b * BLK); if (b == 5) L[7] = NAN; if (b == 7) Rr[9] = INFINITY; mix_strip(CH_A, L, Rr); f32 *a, *c; mix_begin(); mix_add(CH_A, L, Rr); mix_bus(&a, &c); if (b == 9) a[3] = NAN; mix_end(O, OUT_STEREO, NULL, NULL); }
  pk = 0; for (int i = 0; i < BLK; i++) pk = fmax(pk, abs(O[i * 2])); check("works again after NaN and infinity, peak", pk, 11000, 12200); // .5 * -3 dB crossfader = 11585
  // ---- output modes. A = 500 Hz (cued, fader down), B = 0.3 constant
  mix_init(); mix_param(CH_A, P_VOL, 0); mix_param(CH_A, P_CUE, 1); mix_param(CH_MASTER, P_XFADE, 1); mix_param(CH_MASTER, P_CUEVOL, 1); double lmax = 0, lmin = 9e9, rmax = 0;
#define FEED(b) do { mix_begin(); sine(500, .5, (long)(b) * BLK); mix_add(CH_A, L, Rr); for (int i_ = 0; i_ < BLK; i_++) { L[i_] = .4f; Rr[i_] = .2f; } mix_add(CH_B, L, Rr); } while (0)
  for (int b = 0; b < 40; b++) { FEED(b); mix_end(O, OUT_SPLIT_CUE, NULL, Ms); if (b > 10) for (int i = 0; i < BLK; i++) { lmax = fmax(lmax, O[2 * i]); lmin = fmin(lmin, O[2 * i]); rmax = fmax(rmax, abs(O[2 * i + 1])); } }
  check("split cue: left = master mono, max", lmax, 9829, 9831); check("split cue: left, min", lmin, 9829, 9831); check("split cue: right = cued deck although its fader is down", rmax, 16300, 16400);
  check("  recording output stays stereo: left", Ms[100], 13106, 13108); check("  right", Ms[101], 6553, 6554);
  mix_param(CH_MASTER, P_CUEMIX, 1); for (int b = 0; b < 10; b++) { FEED(b); mix_end(O, OUT_SPLIT_CUE, NULL, NULL); } check("split cue, mix = master: right", O[201], 9829, 9831);
  mix_param(CH_MASTER, P_VOL, 0); for (int b = 0; b < 10; b++) { FEED(b); mix_end(O, OUT_SPLIT_CUE, NULL, NULL); } check("master volume 0: left", O[200], 0, 0); check("  headphones still hear the master", O[201], 9829, 9831);
  mix_param(CH_MASTER, P_CUEMIX, 0); int top = 0; for (int b = 0; b < 60; b++) { sine(300, 4, b * BLK); mix_begin(); mix_add(CH_A, L, Rr); mix_end(O, OUT_SPLIT_CUE, NULL, NULL); for (int i = 0; i < BLK; i++) if (abs(O[2 * i + 1]) > top) top = abs(O[2 * i + 1]); }
  check("headphone limiter, +12 dB: highest sample", top, 30000, 32701);
  for (int held = 0; held < 2; held++) { // sync: 120.5 bpm, two pulses per beat; flags as single frames, then held for 5 ms
    mix_init(); mix_param(CH_MASTER, P_XFADE, 1); double per = SR * 60 / 120.5 / 2, next = 300; int n = 0, wrong = 0, start = -1, was = 0, want[64], nw = 0, lenerr = 0, poserr = 0; u8 fl[BLK]; int on = -1000;
    for (int b = 0; b < 300; b++) {
      for (int i = 0; i < BLK; i++) { int t = b * BLK + i; fl[i] = 0; if (t == (int)next) { on = t; next += per; if (nw < 64) want[nw++] = t; } if (t - on < (held ? 164 : 1)) fl[i] = 1; }
      FEED(b); mix_end(O, OUT_SYNC, fl, NULL);
      for (int i = 0; i < BLK; i++) { int v = O[2 * i + 1], t = b * BLK + i; if (v && !was) { start = t; if (n < nw && t != want[n] + 64) poserr++; n++; } if (!v && was && t - start != 164) lenerr++; if (v && v != 32767) wrong++; if (b > 4 && abs(O[2 * i] - 9830) > 1) wrong++; was = v; }
    }
    check(held ? "sync, held flags: pulses in 2.35 s" : "sync, single flags: pulses in 2.35 s", n, 10, 10); check("  wrong starts (same 64 frame delay as the music)", poserr, 0, 0); check("  wrong lengths (164 frames = 5.01 ms)", lenerr, 0, 0); check("  wrong levels, pulse 32767 or left not mono music", wrong, 0, 0);
  }
  mix_init(); mix_param(CH_MASTER, P_XFADE, 1); int prev[2] = { 0 }, jump = 0; // constant signals: any step is caused by the change of mode
  for (int b = 0; b < 100; b++) { FEED(b); mix_end(O, b < 10 ? OUT_STEREO : (b / 6) % OUT_COUNT, NULL, NULL); for (int i = 0; i < BLK * 2; i++) { if (b > 4 && abs(O[i] - prev[i & 1]) > jump) jump = abs(O[i] - prev[i & 1]); prev[i & 1] = O[i]; } }
  check("largest step while changing the output mode, of 13107", jump, 0, 200);
  // ---- meters
  mix_init(); for (int b = 0; b < 8; b++) { sine(700, .5, b * BLK); send(CH_SYNTH); mix_end(O, OUT_STEREO, NULL, NULL); } check("meter synth", (double)mix_level(CH_SYNTH), .49, .505); check("meter master", (double)mix_level(CH_MASTER), .49, .505);
  memset(L, 0, sizeof L); memset(Rr, 0, sizeof Rr); for (int b = 0; b < 128; b++) { send(CH_SYNTH); mix_end(O, OUT_STEREO, NULL, NULL); } check("meter synth 1 s after the end, dB", db((double)mix_level(CH_SYNTH)), -45, -35);
  printf(bad ? "%d FAILED\n" : "mixer: all passed\n", bad); return bad != 0;
}
