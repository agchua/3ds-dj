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
  CHECK(fabsf(e0 / n - 0.38f) < 0.04f && fabsf(e1 / n - 0.38f) < 0.04f, "both units change from echo to roll: both rolls play (%.3f %.3f of 0.4)", e0 / n, e1 / n);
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
int main(void) {
  setvbuf(stdout, NULL, _IONBF, 0); mem = malloc(MEM); u32 m = fresh(); CHECK(m <= 700000, "arena %u bytes", m);
  t_echo(); t_reverb(); t_gate(); t_roll(); t_click(); t_tails(); t_extreme(); t_speed(); t_long();
  printf("%.1f s\n", now()); printf(bad ? "%d FAILED\n" : "all passed\n", bad); return bad != 0;
}
