#include "dj.h"
#include <stdio.h>
#include <stdlib.h>
#include <math.h>
#include <time.h>
static int bad; static f32 L[BLK], R[BLK]; static double beat; static u32 rs = 7;
#define CHECK(c, ...) do { bool ok_ = (c); printf(ok_ ? "ok   " : "FAIL "); printf(__VA_ARGS__); printf("\n"); if (!ok_) bad++; } while (0)
static u8 *mem; enum { MEM = 1 << 20 };
static u32 fresh(void) { arena_init(mem, MEM); u32 a = arena_left(); fx_init(); beat = 0; return a - arena_left(); }
static f32 rnd(void) { return mx_randf(&rs) * 0.5f + 0.5f; }
static void set(int u, int t, f32 w, f32 a, f32 b, f32 beats) { fx_type(u, t); fx_param(u, P_WET, w); fx_param(u, P_FXA, a); fx_param(u, P_FXB, b); fx_beats(u, beats); }
static void run(int u, f32 bpm) { fx_run(u, L, R, bpm, beat); beat += (double)bpm / 60 / SR * BLK; }
static void zero(void) { for (int i = 0; i < BLK; i++) L[i] = R[i] = 0; }
static double now(void) { return (double)clock() / CLOCKS_PER_SEC; }

static void t_echo(void) {
  static const f32 bp[] = { 128, 90, 174, 120 }, bt[] = { 0.5f, 1, 0.75f, 2 };
  for (int c = 0; c < 4; c++) {
    fresh(); set(0, FX_ECHO, 0.5f, 0.5f, 0.5f, bt[c]); fx_on(0, true); double T = bt[c] * 60.0 * SR / bp[c]; int n = (int)(T * 3.4 / BLK); double e[3] = {0}, m[3] = {0};
    for (int k = 0; k < 4; k++) { zero(); run(0, bp[c]); }
    for (int k = 0; k < n; k++) { zero(); if (!k) L[0] = R[0] = 0.9f; run(0, bp[c]); for (int i = 0; i < BLK; i++) { int f = k * BLK + i, j = (int)(f / T + 0.5) - 1; if (f > 9 && j >= 0 && j < 3 && fabsf(L[i]) > m[j]) m[j] = fabsf(L[i]), e[j] = f - T * (j + 1); } }
    CHECK(fabs(e[0]) < 1.1 && fabs(e[1]) < 2.1, "echo %.2f beats at %.0f bpm: repeats off by %+.2f %+.2f %+.2f frames, levels %.3f %.3f %.3f", bt[c], bp[c], e[0], e[1], e[2], m[0], m[1], m[2]);
  }
  fresh(); set(0, FX_ECHO, 1, 1, 0.5f, 0.25f); fx_on(0, true); f32 hold = 0, pk = 0; int k; // endless feedback, then off
  for (k = 0; k < 128 * 20; k++) { for (int i = 0; i < BLK; i++) L[i] = R[i] = k < 256 ? 0.9f * sinf((k * BLK + i) * 0.05f) : 0; run(0, 120); if (k > 128 * 18) for (int i = 0; i < BLK; i++) hold = fmaxf(hold, fabsf(L[i])); }
  fx_on(0, false); int end = 0;
  for (k = 0; k < 128 * 60; k++) { zero(); run(0, 120); f32 s = 0; for (int i = 0; i < BLK; i++) s = fmaxf(s, fabsf(L[i])); if (k == 40) pk = s; if (s > 0) end = k; }
  CHECK(hold > 0.05f && pk > 0.01f && end < 128 * 59, "echo A=1: level %.3f after 16 s without input; off: %.3f after 0.3 s, exact zero after %.1f s", hold, pk, end * BLK / (f32)SR);
}
static void t_reverb(void) {
  static const f32 as[] = { 0, 0.5f, 0.8f }; static f32 ir[SR * 8];
  for (int c = 0; c < 3; c++) {
    fresh(); set(1, FX_REVERB, 1, as[c], 0.5f, 1); fx_on(1, true); for (int k = 0; k < 4; k++) { zero(); run(1, 120); }
    double lr = 0, ll = 0, rr = 0; int n = 0;
    for (int k = 0; k < SR * 8 / BLK; k++) { zero(); if (!k) L[0] = R[0] = 1; run(1, 120); if (!k) L[0] = R[0] = 0; for (int i = 0; i < BLK; i++, n++) { ir[n] = L[i]; lr += L[i] * R[i]; ll += L[i] * L[i]; rr += R[i] * R[i]; } }
    double e = 0, tot = 0; int t5 = 0, t25 = 0; for (int i = 0; i < n; i++) tot += ir[i] * ir[i];
    for (int i = n - 1; i >= 0; i--) { e += ir[i] * ir[i]; if (!t25 && e > tot * 0.003162) t25 = i; if (!t5 && e > tot * 0.3162) { t5 = i; break; } }
    f32 want = 0.25f * powf(64, as[c]), got = 3.0f * (t25 - t5) / SR; f32 dn[3]; for (int z = 0; z < 3; z++) { int s0 = SR / 20 << z; double sd = 0; for (int i = 0; i < 1024; i++) sd += ir[s0 + i] * ir[s0 + i]; sd = sqrt(sd / 1024); dn[z] = 0; for (int i = 0; i < 1024; i++) dn[z] += (fabs(ir[s0 + i]) > sd) / 1024.0f; }
    for (int k = 0; k < 256; k++) { for (int i = 0; i < BLK; i++) { L[i] = mx_randf(&rs) * 0.5f; R[i] = mx_randf(&rs) * 0.5f; } run(1, 120); } double q = 0; for (int i = 0; i < BLK; i++) q += L[i] * L[i] + R[i] * R[i];
    CHECK(got > want * 0.45f && got < want * 1.2f && fabs(lr / sqrt(ll * rr)) < 0.4, "reverb A=%.1f: T60 %.2f s (knob says %.2f, the damping shortens), L/R correlation %+.2f, density at 50, 100, 200 ms %.2f %.2f %.2f (noise 0.32), gain for noise %.2f", as[c], got, want, lr / sqrt(ll * rr), dn[0], dn[1], dn[2], sqrt(q / (2 * BLK)) / 0.2887);
  }
}
static void t_gate(void) { // step edges against the beat while the tempo runs from 90 to 150
  fresh(); set(0, FX_GATE, 1, 0.01f, 0.5f, 1); fx_on(0, true); double lo = 1e9, hi = -1e9; int n = 0; f32 prev = 1;
  for (int k = 0; k < 128 * 20; k++) { f32 bpm = 90 + k * (60.0f / 2560); double b0 = beat; for (int i = 0; i < BLK; i++) L[i] = R[i] = 1; run(0, bpm); double fpb = 60.0 * SR / bpm;
    for (int i = 0; i < BLK; i++) { if (prev < 0.5f && L[i] >= 0.5f && k > 9) { double s = (b0 + i / fpb) * 4, e = (s - floor(s + 0.5)) / 4 * fpb; if (e < lo) lo = e; if (e > hi) hi = e; n++; } prev = L[i]; } }
  CHECK(n > 150 && hi - lo < 3, "gate: %d openings during a tempo ramp 90..150, half open %.1f .. %.1f frames after the step", n, lo, hi);
  bool diff = true; f32 sum[16]; for (int p = 0; p < 16; p++) { fresh(); set(0, FX_GATE, 1, (p + 0.5f) / 16, 0.4f, 1); f32 s = 0; for (int k = 0; k < 768; k++) { if (k == 512) fx_on(0, true); for (int i = 0; i < BLK; i++) L[i] = R[i] = sinf((float)fmod(beat, 4) * 0.3f) ; run(0, 120); if (k > 513) for (int i = 0; i < BLK; i++) s += L[i] * (1 + (k % 64) * 0.01f); } sum[p] = s; for (int q = 0; q < p; q++) if (sum[q] == s) diff = false; }
  CHECK(diff, "gate: 16 patterns, all different");
}
static f32 per(double b, f32 f) { double x = b * f; return sinf((f32)((x - floor(x)) * 6.283185307)); }
static void t_roll(void) {
  static const f32 sz[] = { 1 / 32.0f, 0.125f, 0.5f, 1, 2, 4 };
  for (int c = 0; c < 6; c++) { // a sound made of the beat itself: the loop must keep giving the sound of the present beat
    fresh(); set(0, FX_ROLL, 1, 0.5f, 0.5f, sz[c]); f32 f = 64, worst = 0, bpm = 124; double sum = 0, amp = 0;
    for (int k = 0; k < 128 * 8; k++) { if (k == 128 * 3 + 5) fx_on(0, true); if (k > 128 * 3 + 5) bpm = 124 + 20 * sinf((k - 389) * 0.01f); double b0 = beat, d = bpm / 60.0 / SR; for (int i = 0; i < BLK; i++) L[i] = R[i] = k < 389 ? 0.5f * per(b0 + i * d, f) : 0; run(0, bpm);
      if (k > 391) for (int i = 0; i < BLK; i++) { f32 w = 0.5f * per(b0 + i * d, f), e = fabsf(L[i] - w); worst = fmaxf(worst, e); sum += e * e; amp += w * w; } }
    double er = sqrt(sum / amp) / 6.2832 / f * 60 * SR / 124; // phase error in frames
    CHECK(er < 1.5, "roll %.3f beats: over 5 s of tempo swings 104..144 without input, RMS error equals %.2f frames, worst sample %.4f", sz[c], er, worst);
  }
  fresh(); set(0, FX_ROLL, 1, 0.5f, 0.5f, 1); static f32 x[SR * 4]; int n = 0; f32 bpm = 60.0f * SR / 16384; double e = 0, s = 0; // plain noise, exact period
  for (int i = 0; i < SR * 4; i++) x[i] = (i ? 0.7f * x[i - 1] : 0) + 0.2f * mx_randf(&rs);
  for (int k = 0; k < 400; k++) { if (k == 128) fx_on(0, true); for (int i = 0; i < BLK; i++) L[i] = R[i] = x[n + i]; run(0, bpm); if (k > 128) for (int i = 0; i < BLK; i++) { int o = n + i, y = o - 16384 * ((o - 128 * BLK + 3) / 16384 + 1); if (y < 128 * BLK - 3 - 200) { e += (L[i] - x[y]) * (L[i] - x[y]); s += x[y] * x[y]; } } n += BLK; }
  CHECK(e / s < 1e-3, "roll 1 beat of noise repeats the last beat, error %.1f dB", 10 * log10(e / s + 1e-20));
  fresh(); set(0, FX_ROLL, 1, 0.5f, 0.5f, 1); f32 d2 = 0, p1 = 0, p2 = 0; n = 0; // changing the size and jumping the beat inside a roll
  for (int k = 0; k < 128 * 20; k++) { if (k == 600) fx_on(0, true); if (k > 610 && k % 23 == 0) fx_beats(0, exp2f((int)(rnd() * 7) - 4)); if (k > 610 && k % 41 == 0) beat += rnd() * 3; for (int i = 0; i < BLK; i++, n++) L[i] = R[i] = 0.5f * sinf(n * 0.02f); run(0, 120); for (int i = 0; i < BLK; i++) { if (n > 600) d2 = fmaxf(d2, fabsf(L[i] - 2 * p1 + p2)); p2 = p1; p1 = L[i]; } }
  CHECK(d2 < 0.02f, "roll size changes and beat jumps: sharpest corner %.4f (a hard cut gives up to 1)", d2);
}
static void t_click(void) { // smooth bass in: no sharp corner may come out while everything is switched and turned at random
  for (int pass = 0; pass <= FX_COUNT; pass++) {
    if (pass == FX_NOISE) continue;
    fresh(); f32 d2 = 0, p1 = 0, p2 = 0, pk = 0; int n = 0, next = 0, at = 0; bool on = false; f32 bpm = 120;
    for (int k = 0; k < 128 * 40; k++) {
      if (k == next) { next += 2 + (int)(rnd() * 60); int t = pass < FX_COUNT ? pass : (int)(rnd() * 8.99f); if (t == FX_NOISE) t = FX_RINGMOD; bool c = t == FX_CRUSH, rm = t == FX_RINGMOD;
        set(0, t, rnd(), c ? 0 : rm ? rnd() * 0.2f : rnd(), c ? 0 : rm ? rnd() * 0.3f : rnd(), exp2f((int)(rnd() * 6) - 3)); on = pass < FX_COUNT ? !on : rnd() < 0.7f; fx_on(0, on); if (rnd() < 0.3f) bpm = 80 + rnd() * 90; }
      for (int i = 0; i < BLK; i++, n++) L[i] = R[i] = 0.4f * sinf(n * 0.02f);
      run(0, bpm); for (int i = 0; i < BLK; i++) { f32 d = fabsf(L[i] - 2 * p1 + p2); if (d > d2) d2 = d, at = k; p2 = p1; p1 = L[i]; pk = fmaxf(pk, fabsf(L[i])); }
    }
    CHECK(d2 < 0.025f, "no clicks, %-8s sharpest corner %.4f (block %d), peak %.2f", pass < FX_COUNT ? fx_name[pass] : "ALL", d2, at, pk);
  }
}
static void t_tails(void) {
  fresh(); set(0, FX_ECHO, 0.5f, 0.6f, 0.5f, 0.5f); fx_on(0, true); f32 lv[3] = {0}; // old echo under a new type, then after off
  for (int k = 0; k < 128 * 3; k++) { for (int i = 0; i < BLK; i++) L[i] = R[i] = k < 64 ? 0.5f * sinf((k * BLK + i) * 0.03f) : 0; if (k == 64) fx_type(0, FX_CRUSH); if (k == 200) fx_on(0, false); run(0, 120); int z = k < 64 ? -1 : k < 128 ? 0 : k < 200 ? 1 : 2; if (z >= 0) for (int i = 0; i < BLK; i++) lv[z] = fmaxf(lv[z], fabsf(L[i])); }
  CHECK(lv[0] > 0.1f && lv[1] > 0.05f && lv[2] > 0.01f, "echo rings on under another type and after off: %.3f %.3f %.3f", lv[0], lv[1], lv[2]);
  fresh(); f32 e0 = 0, e1 = 0; int n = 0; // both units: loud echo tails, then rolls that need tapes: four wanted, three there
  for (int u = 0; u < 2; u++) { set(u, FX_ECHO, 1, 1, 0.5f, 0.5f); fx_on(u, true); }
  for (int k = 0; k < 128 * 6; k++) { double b = beat; if (k == 128) for (int u = 0; u < 2; u++) { fx_on(u, false); set(u, FX_ROLL, 1, 0.5f, 0.5f, 0.5f); } if (k == 400) { fx_on(0, true); fx_on(1, true); }
    for (int u = 0; u < 2; u++) { for (int i = 0; i < BLK; i++) L[i] = R[i] = k < 128 || k >= 400 ? (k < 128 ? 0.5f * sinf((k * BLK + i) * 0.03f) : 0) : 0.4f; beat = b; run(u, 120); if (k > 700) for (int i = 0; i < BLK; i++) { if (u) e1 += L[i]; else e0 += L[i], n++; } } }
  CHECK(fabsf(e0 / n - 0.343f) < 0.02f && fabsf(e1 / n - 0.343f) < 0.02f, "both units change from echo to roll: both rolls play (%.3f %.3f, expected 0.343 = 0.4 after 2.4 s of the 0.01 Hz high pass)", e0 / n, e1 / n);
  fresh(); set(0, FX_NOISE, 1, 0.8f, 0.3f, 1); fx_on(0, true); int zc[4] = {0}; f32 rm[4] = {0}, pv = 0; // riser: one bar at 120
  for (int k = 0; k < 256; k++) { zero(); run(0, 120); for (int i = 0; i < BLK; i++) { zc[k / 64] += (L[i] > 0) != (pv > 0); rm[k / 64] += L[i] * L[i]; pv = L[i]; } }
  CHECK(zc[0] < zc[1] && zc[1] < zc[2] && zc[2] < zc[3] && rm[3] > rm[0], "noise riser, quarter bars: %d %d %d %d Hz, RMS %.3f %.3f %.3f %.3f", zc[0], zc[1], zc[2], zc[3], sqrtf(rm[0] / 16384), sqrtf(rm[1] / 16384), sqrtf(rm[2] / 16384), sqrtf(rm[3] / 16384));
  fresh(); set(0, FX_ROLL, 1, 0.5f, 0.5f, 1); f32 d = 0; for (int k = 0; k < 600; k++) { if (k == 300) fx_on(0, true); for (int i = 0; i < BLK; i++) L[i] = 0.3f, R[i] = -0.3f; run(0, 120); if (k > 305) d = fmaxf(d, fabsf(L[0] - R[0] - 0.6f)); }
  CHECK(d < 0.2f, "roll of 1 beat stays stereo");
}
static bool finite_block(f32 *pk) { bool ok = true; for (int i = 0; i < BLK; i++) { if (!isfinite(L[i]) || !isfinite(R[i])) ok = false; *pk = fmaxf(*pk, fmaxf(fabsf(L[i]), fabsf(R[i]))); } return ok; }
static void t_extreme(void) {
  for (int t = 0; t < FX_COUNT; t++) {
    f32 pk = 0; bool ok = true; int tail = 0; static const f32 bp[] = { 0, 20, 400, 120 }, bt[] = { 0, 1 / 32.0f, 1, 100 };
    for (int c = 0; c < 72; c++) {
      if (c % 9 == 0) fresh();
      set(0, t, (c % 3) * 0.5f, (c / 3 % 3) * 0.5f, (c / 9 % 3) * 0.5f, bt[c % 4]); if (c % 7 == 6) fx_param(0, P_FXA, NAN); fx_on(0, true); f32 bpm = bp[c / 4 % 4];
      for (int k = 0; k < 70; k++) { for (int i = 0; i < BLK; i++) L[i] = R[i] = c & 1 ? ((k * BLK + i) / 60 & 1 ? 1 : -1) : mx_randf(&rs); if (k == 30) L[5] = c % 2 ? NAN : INFINITY; if (c % 5 == 4) beat -= 0.05; if (c % 11 == 10) beat = -1e9; fx_run(0, L, R, bpm, beat); beat += bpm / 60 / SR * BLK; if (k != 30) ok &= finite_block(&pk); }
    }
    fx_on(0, false); for (int k = 0; k < 128 * 90; k++) { zero(); L[3] = 1e-30f; run(0, 120); ok &= finite_block(&pk); bool q = L[3] == 1e-30f; for (int i = 0; i < BLK; i++) if (R[i] != 0) q = false; if (!q) tail = k; }
    CHECK(ok && pk < 12 && tail < 128 * 89, "extremes %-8s finite, peak %.2f, then only the dry signal bit for bit after %.1f s", fx_name[t], pk, tail * BLK / (f32)SR);
  }
}
static void t_long(void) { // 5 minutes, both units in a row, everything random
  fresh(); f32 pk = 0; bool ok = true; f32 bpm = 120; double t0 = now(), slow = 0; int types = 0;
  for (int k = 0; k < 300 * SR / BLK; k++) {
    for (int u = 0; u < 2; u++) { if (rnd() < 0.02f) { int t = (int)(rnd() * 8.99f); fx_type(u, t); types |= 1 << t; } if (rnd() < 0.03f) fx_on(u, rnd() < 0.6f); if (rnd() < 0.1f) fx_param(u, P_WET + (int)(rnd() * 2.99f), rnd()); if (rnd() < 0.02f) fx_beats(u, exp2f((int)(rnd() * 9) - 5)); }
    if (rnd() < 0.05f) bpm = mx_clamp(bpm + mx_randf(&rs) * 5, 60, 190); if (rnd() < 0.002f) beat += rnd() * 8; bool quiet = k / 1000 % 4 == 3;
    for (int i = 0; i < BLK; i++) { L[i] = quiet ? 0 : 0.6f * mx_randf(&rs); R[i] = quiet ? 0 : 0.6f * mx_randf(&rs); }
    double a = now(); fx_run(0, L, R, bpm, beat); fx_run(1, L, R, bpm, beat); a = now() - a; if (a > slow) slow = a; beat += (double)bpm / 60 / SR * BLK; ok &= finite_block(&pk);
  }
  CHECK(ok && pk < 30 && types == 511, "5 minutes of random automation: finite, peak %.2f, %.2f s of PC time", pk, now() - t0);
}
static void t_speed(void) {
  for (int t = 0; t < FX_COUNT; t++) {
    fresh(); set(0, t, 0.5f, 0.7f, 0.6f, 1); double a = 0, z = 0;
    for (int k = 0; k < 256; k++) { for (int i = 0; i < BLK; i++) L[i] = R[i] = 0.3f * mx_randf(&rs); run(0, 128); } fx_on(0, true);
    for (int j = 0; j < 2; j++) { double s = now(); for (int k = 0; k < 4000; k++) { for (int i = 0; i < BLK; i++) L[i] = R[i] = j ? 0 : 0.1f; run(0, 128); } if (j) z = now() - s; else a = now() - s; }
    printf("     PC time per frame %-8s %.1f ns with sound, %.1f ns in the silence after it\n", fx_name[t], a * 1e9 / 1024000, z * 1e9 / 1024000);
    if (z > a * 3 + 0.02) CHECK(false, "slow in silence: denormal numbers?");
  }
}
// ------------------------------------------------------------------ second round: tests from the review
static f32 smooth(int n, int ch) { return 0.4f * sinf((f32)fmod(n * (ch ? 0.017 : 0.02), 6.283185307179586)); }
typedef struct { f32 p1, p2, d2; int at; } corner;
static void corner_run(corner *c, const f32 *x, int k) { for (int i = 0; i < BLK; i++) { f32 d = fabsf(x[i] - 2 * c->p1 + c->p2); if (k > 1 && d > c->d2) c->d2 = d, c->at = k; c->p2 = c->p1; c->p1 = x[i]; } }
static void t_clock(void) { // the clock stops, runs backwards, at half and at double speed, jumps, all while the effect is on
  static const int ty[] = { FX_ECHO, FX_REVERB, FX_FLANGER, FX_PHASER, FX_GATE, FX_ROLL, FX_RINGMOD };
  for (int j = 0; j < 7; j++) { int t = ty[j]; fresh(); corner c = {0}; int n = 0; f32 pk = 0; bool ok = true; double sp = 1; bool rm = t == FX_RINGMOD;
    set(0, t, 1, rm ? 0.1f : 0.7f, rm ? 0.2f : 0.7f, t == FX_ROLL ? 0.5f : 1);
    for (int k = 0; k < 128 * 40; k++) { if (k == 200) fx_on(0, true); if (k % 37 == 0) { static const f32 v[] = { 1, 0, -1, 0.5f, 2, 1, -0.3f, 1.3f }; sp = v[(int)(rnd() * 7.99f)]; if (rnd() < 0.3f) beat += rnd() * 9 - 4; }
      for (int i = 0; i < BLK; i++, n++) L[i] = R[i] = smooth(n, 0);
      fx_run(0, L, R, 125, beat); beat += sp * 125 / 60 / SR * BLK; ok &= finite_block(&pk); corner_run(&c, L, k); }
    CHECK(ok && c.d2 < 0.025f, "clock abuse %-8s sharpest corner %.4f (block %d), peak %.2f", fx_name[t], c.d2, c.at, pk); }
}
static void t_fastclock(void) { // a beat that rushes along steadily must not drive the loop out of its tape
  int all = 0, good = 0;
  for (int t = 0; t < FX_COUNT; t++) for (int z = 0; z < 4; z++) { static const double st[] = { 0.9, 20, 3000, -700 }; fresh(); set(0, t, 1, 0.5f, 0.5f, 1 / 32.0f); f32 pk = 0; all++; bool ok = true;
    for (int k = 0; k < 600; k++) { if (k == 300) fx_on(0, true); for (int i = 0; i < BLK; i++) L[i] = R[i] = 0.5f; fx_run(0, L, R, 120, beat); beat += k < 310 ? 120.0 / 60 / SR * BLK : st[z]; ok &= finite_block(&pk); }
    if (ok && pk < 3) good++; else printf("     rushing beat %s %.1f per block: peak %f\n", fx_name[t], st[z], pk); }
  CHECK(good == all, "a rushing beat (up to 3000 beats per block) stays in bounds: %d of %d", good, all);
}
static void t_neutral(void) { // WET 0 = input bit for bit; left input only = left output only
  for (int t = 0; t < FX_COUNT; t++) { fresh(); set(0, t, 0, 0.9f, 0.9f, 0.5f); fx_on(0, true); int diff = 0, leak = 0;
    for (int k = 0; k < 300; k++) { f32 a[BLK]; for (int i = 0; i < BLK; i++) a[i] = L[i] = R[i] = 0.5f * mx_randf(&rs); run(0, 120); for (int i = 0; i < BLK; i++) diff += L[i] != a[i] || R[i] != a[i]; }
    fresh(); set(0, t, 1, 0.6f, 0.6f, 0.5f); for (int k = 0; k < 500; k++) { if (k == 200) fx_on(0, true); for (int i = 0; i < BLK; i++) L[i] = 0.5f * mx_randf(&rs), R[i] = 0; run(0, 120); for (int i = 0; i < BLK; i++) leak += fabsf(R[i]) > 1e-6f; }
    CHECK(!diff && (!leak || t == FX_REVERB || t == FX_NOISE), "%-8s wet 0 changes %d samples, left leaks into right in %d", fx_name[t], diff, leak); }
}
static void t_slices(void) { // the input is the number of the 1/4 beat step: the output shows which step is played
  static const u8 want[6][16] = { { 0, 0, 2, 2, 4, 4, 6, 6, 8, 8, 10, 10, 12, 12, 14, 14 }, { 0, 1, 2, 3, 0, 1, 2, 3, 0, 1, 2, 3, 0, 1, 2, 3 }, { 0, 1, 0, 1, 4, 5, 4, 5, 8, 9, 8, 9, 12, 13, 12, 13 },
    { 0, 1, 2, 3, 4, 5, 6, 7, 0, 1, 2, 3, 4, 5, 6, 7 }, { 0, 1, 0, 3, 4, 1, 4, 0, 8, 9, 2, 3, 12, 8, 4, 0 }, { 0, 1, 2, 3, 0, 1, 2, 3, 0, 1, 0, 1, 0, 0, 0, 0 } };
  int wrong = 0, seen = 0; f32 bpm = 150;
  for (int p = 0; p < 6; p++) { fresh(); set(0, FX_GATE, 1, (p + 10.5f) / 16, 1, 1); fx_on(0, true); double d = bpm / 60.0 / SR; if (p & 1) beat = 8e6; // = a month of play
    for (int k = 0; k < 1000; k++) { double b0 = beat; for (int i = 0; i < BLK; i++) L[i] = R[i] = ((int)((b0 + i * d) * 4) & 15) * 0.05f; run(0, bpm);
      for (int i = 0; i < BLK; i++) { double s = (b0 + i * d) * 4; int n = (int)s; f32 f = (f32)(s - n); if (k < 220 || f < 0.2f || f > 0.8f) continue; seen++; if (fabsf(L[i] - want[p][n & 15] * 0.05f) > 0.001f) wrong++; } } }
  CHECK(seen > 100000 && !wrong, "slicer plays the right steps: %d of %d samples wrong", wrong, seen);
}
static void t_slice_jump(void) { // the beat jumps to a point just before a step: two changes of slice within one crossfade
  int wrong = 0; f32 bpm = 120; for (int c = 0; c < 40; c++) { fresh(); set(0, FX_GATE, 1, 11.5f / 16, 1, 1); fx_on(0, true); // steps 0 1 2 3 0 1 2 3 0 1 2 3
    for (int k = 0; k < 400; k++) { if (k == 300) beat = 34 - (c + 0.5) * 0.0004; f32 v = k * 0.002f; for (int i = 0; i < BLK; i++) L[i] = R[i] = v; run(0, bpm); if (k == 306 && fabsf(v - L[0] - 0.256f) > 0.004f) wrong++; } } // step 8 plays step 0: 2 beats = 128 blocks old
  CHECK(!wrong, "slicer after a jump to just before a step: %d of 40 play the wrong slice for the whole step", wrong);
}
static void t_dc(void) { // constant input: whatever moves at a switch is a click. Crush, gate and the rest of the types
  for (int t = 0; t < FX_COUNT; t++) { if (t == FX_NOISE || t == FX_RINGMOD) continue; fresh(); f32 st = 0, p = 0.4f; set(0, t, 1, t == FX_CRUSH ? 1 : 0.6f, 0.5f, 0.25f);
    for (int k = 0; k < 128 * 20; k++) { if (k > 300 && rnd() < 0.05f) fx_on(0, rnd() < 0.5f); if (k > 300 && rnd() < 0.05f) fx_param(0, P_WET, rnd()); for (int i = 0; i < BLK; i++) L[i] = R[i] = 0.4f; run(0, 120); for (int i = 0; i < BLK; i++) { st = fmaxf(st, fabsf(L[i] - p)); p = L[i]; } }
    CHECK(st < 0.03f, "constant input, %-8s largest step while switching %.4f", fx_name[t], st); }
}
static void t_pair(void) { // both units change types all the time and fight for the three tapes; also switching in every block
  for (int m = 0; m < 3; m++) { fresh(); corner c[2] = {{0}}; f32 pk = 0; bool ok = true; int n = 0; static const int ty[] = { FX_ECHO, FX_ROLL, FX_GATE, FX_REVERB, FX_PHASER, FX_FLANGER };
    for (int k = 0; k < 128 * 60; k++) { double b = beat;
      for (int u = 0; u < 2; u++) { if (rnd() < (m == 1 ? 0.5f : 0.02f)) set(u, ty[(int)(rnd() * (m == 2 ? 2.99f : 5.99f))], rnd(), rnd(), rnd(), exp2f((int)(rnd() * 5) - 4)); if (rnd() < (m == 1 ? 0.5f : 0.03f)) fx_on(u, rnd() < 0.6f);
        for (int i = 0; i < BLK; i++) L[i] = smooth(n + i, u), R[i] = smooth(n + i, !u); beat = b; run(u, 130); ok &= finite_block(&pk); corner_run(&c[u], L, k); }
      n += BLK; }
    CHECK(ok && c[0].d2 < 0.025f && c[1].d2 < 0.025f, "two units, %s: sharpest corners %.4f %.4f (blocks %d %d), peak %.2f", m == 0 ? "slow changes" : m == 1 ? "changes in every block" : "tape effects only", c[0].d2, c[1].d2, c[0].at, c[1].at, pk); }
}
static void t_indep(void) { // unit 0 must sound the same whatever unit 1 does
  static f32 ref[400 * BLK]; for (int t = 0; t < FX_COUNT; t++) { if (t == FX_NOISE) continue; int diff = 0; for (int pass = 0; pass < 2; pass++) { fresh(); u32 q = 99, h = 5; set(0, t, 0.7f, 0.6f, 0.6f, 0.5f);
      for (int k = 0; k < 400; k++) { double b = beat; if (k == 150) fx_on(0, true); for (int i = 0; i < BLK; i++) L[i] = R[i] = 0.3f * mx_randf(&q); run(0, 120); for (int i = 0; i < BLK; i++) if (!pass) ref[k * BLK + i] = L[i]; else diff += ref[k * BLK + i] != L[i];
        if (pass) { if (k % 20 == 0) { fx_type(1, mx_rand(&h) % FX_COUNT); fx_on(1, mx_rand(&h) & 1); } for (int i = 0; i < BLK; i++) L[i] = R[i] = 0.3f * mx_randf(&h); beat = b; run(1, 120); } } }
    CHECK(!diff, "%-8s in unit 0 is untouched by unit 1 (%d samples differ)", fx_name[t], diff); }
}
static void t_full(void) { // no memory: sound passes untouched, nothing crashes
  static const u32 sz[] = { 64, 100000, 500000, 640000, 690000 }; bool ok = true;
  for (int c = 0; c < 5; c++) { arena_init(mem, sz[c]); fx_init(); beat = 0; for (int t = 0; t < FX_COUNT; t++) for (int u = 0; u < 2; u++) { set(u, t, 1, 0.5f, 0.5f, 1); fx_on(u, true); for (int k = 0; k < 20; k++) { for (int i = 0; i < BLK; i++) L[i] = R[i] = 0.25f; run(u, 120); for (int i = 0; i < BLK; i++) ok &= L[i] == 0.25f && R[i] == 0.25f; } } }
  CHECK(ok, "arena too small: the effects pass the sound through");
}
static void t_again(void) { // 1 beat roll held for 3/4 beat, released, pressed again on the next beat; then a 1/4 beat roll held for long and made larger
  static f32 x[SR * 12]; f32 bpm = 60.0f * SR / 16384; for (int i = 0; i < SR * 12; i++) x[i] = (i ? 0.7f * x[i - 1] : 0) + 0.2f * mx_randf(&rs);
  fresh(); set(0, FX_ROLL, 1, 0.5f, 0.5f, 1); double e = 0, s = 0;
  for (int k = 0; k < 64 * 20; k++) { int q = k & 63, P = (k - q) * BLK; if (k >= 256) fx_on(0, q < 48); for (int i = 0; i < BLK; i++) L[i] = R[i] = x[k * BLK + i]; run(0, bpm);
    if (k >= 256 && q > 0 && q < 48) for (int i = 0; i < BLK; i++) { int y = k * BLK + i - 16384 * ((k * BLK + i - P + 3) / 16384 + 1); e += (L[i] - x[y]) * (L[i] - x[y]); s += x[y] * x[y]; } }
  CHECK(e / s < 1e-3, "roll pressed again a quarter beat after release repeats the last beat at once, error %.1f dB", 10 * log10(e / s + 1e-20));
  fresh(); set(0, FX_ROLL, 1, 0.5f, 0.5f, 0.25f); e = s = 0; int P = 256 * BLK;
  for (int k = 0; k < 1000; k++) { if (k == 256) fx_on(0, true); if (k == 800) fx_beats(0, 1); for (int i = 0; i < BLK; i++) L[i] = R[i] = x[k * BLK + i]; run(0, bpm); int len = k < 800 ? 4096 : 16384;
    if ((k > 256 && k < 800) || k > 801) for (int i = 0; i < BLK; i++) { int o = k * BLK + i, y = o - len * ((o - P + 3) / len + 1); if (y < P - 3 - 170) { e += (L[i] - x[y]) * (L[i] - x[y]); s += x[y] * x[y]; } } }
  CHECK(e / s < 1e-3, "roll of 1/4 beat made 1 beat long after 4 s: still the beat before the press, error %.1f dB", 10 * log10(e / s + 1e-20));
}
int main(void) {
  setvbuf(stdout, NULL, _IONBF, 0); mem = malloc(MEM); u32 m = fresh(); CHECK(m <= 700000, "arena %u bytes", m);
  t_echo(); t_reverb(); t_gate(); t_roll(); t_click(); t_tails(); t_extreme(); t_speed(); t_long();
  t_neutral(); t_slices(); t_slice_jump(); t_dc(); t_pair(); t_indep(); t_full(); t_again(); t_clock(); t_fastclock();
  printf("%.1f s\n", now()); printf(bad ? "%d FAILED\n" : "all passed\n", bad); return bad != 0;
}
