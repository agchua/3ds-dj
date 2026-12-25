// Punch-in effects and the tempo follower of the microphone.
// python tools/cc.py test_punch.exe tests/test_punch.c core/punch.c core/listen.c core/mathx.c --
#pragma GCC diagnostic ignored "-Wdouble-promotion"
#include "dj.h"
#include <stdio.h>
#include <stdlib.h>
#include <math.h>
static int bad; static void ok(bool c, const char *t, double a, double b) { printf("%s ", c ? "ok  " : "FAIL"); printf(t, a, b); printf("\n"); bad += !c; }
void hal_dmb(void) {}
#define N (400 * BLK)
static f32 in[N], o[N], l[BLK], r[BLK], p[BLK], q[BLK]; static int pos; static double beat;
static void src(int kind) { for (int i = 0; i < N; i++) in[i] = kind == 0 ? 0.5f * (f32)sin(2 * M_PI * 220 * i / SR) : kind == 1 ? (f32)i / N : 0.5f * (f32)sin(2 * M_PI * 110 * i / SR); pos = 0; beat = 0; punch_init(); }
static void go(int blocks, double bpm) { double bpf = bpm / 60 / SR; while (blocks--) { memcpy(l, in + pos, sizeof l); memcpy(r, l, sizeof l); memcpy(p, l, sizeof l); memcpy(q, l, sizeof l); punch_run(l, r, p, q, beat, bpf); memcpy(o + pos, l, sizeof l); if (memcmp(l, q, sizeof l)) bad++, printf("FAIL channels differ\n"); pos += BLK; beat += bpf * BLK; } }
static double tone(const f32 *x, int n, double f) { double a = 0, b = 0; for (int i = 0; i < n; i++) { a += x[i] * cos(2 * M_PI * f * i / SR); b += x[i] * sin(2 * M_PI * f * i / SR); } return 2 * sqrt(a * a + b * b) / n; }
static double near(double f) { double m = 0; for (double g = f * 0.93; g < f * 1.07; g += 0.5) m = fmax(m, tone(o + 60 * BLK, 16384, g)); return m; } // grains move the pitch a little
static f32 step(int from, int to) { f32 m = 0; for (int i = from + 1; i < to; i++) m = fmaxf(m, fabsf(o[i] - o[i - 1])); return m; }
static u32 seed = 5; static int R(int n) { seed = seed * 1103515245u + 12345u; return (int)(seed >> 16) % n; }
static void hear(double bpm, int ppb, double jitter, double miss, double noise, double extra, const char *name) { // clicks in noise, delivered in lumps like the real microphone
  listen_reset(ppb); static i16 m[SR * 24]; int n = SR * 24; for (int i = 0; i < n; i++) m[i] = (i16)((R(2001) - 1000) * noise); double per = 60.0 * SR / (bpm * ppb), first = 5000; static double at[400]; int na = 0;
  for (double t = first; t < n - 400; t += per) { at[na++] = t; if (R(1000) < miss * 1000) continue; int s = (int)(t + (R(2001) - 1000) * 0.001 * jitter * SR); for (int i = 0; i < 160 && s + i < n; i++) m[s + i] = (i16)mx_iclamp(m[s + i] + (int)(14000 * exp(-i / 40.0) * sin(i * 0.6)), -32768, 32767); }
  for (int k = 0; k < extra * 24; k++) { int s = R(n - 400); for (int i = 0; i < 100; i++) m[s + i] = (i16)mx_iclamp(m[s + i] + R(9000) - 4500, -32768, 32767); }
  int got = 0, lag = 0; double worst = 0, wph = 0; int locked = 0, asked = 0; for (int f = 0; f + 2048 < n; f += BLK) { if (R(3) == 0 || f - got > 1500) { int k = f - got; if (k > 0) { listen_put(m + got, k, f); got += k; } } f32 b; i32 a; asked += f > 6 * SR; if (listen_get(&b, &a, f) && f > 6 * SR) { locked++; double e = fabs(b - bpm); if (e > worst) worst = e; double x = (a - first) / per; x = fabs(x - floor(x + 0.5)) * per / SR * 1000; if (x > wph) wph = x; } } (void)lag;
  printf("%s: locked %.0f %% of the time, tempo off by %.2f at most, pulse by %.1f ms\n", name, 100.0 * locked / asked, worst, wph); if (locked < asked * 0.9 || worst > 1 || wph > 15) { bad++; printf("FAIL %s\n", name); }
}
int main(void) {
  static u8 mem[2 * 1024 * 1024]; arena_init(mem, sizeof mem); double bpm = 120, st = 60.0 * SR / bpm / 4;
  src(0); go(40, bpm); ok(!memcmp(in, o, 40 * BLK * 4), "off: untouched", 0, 0);
  for (int fx = 1; fx <= PU_REVERSE; fx++) { if (fx == PU_SIX || fx == PU_RETRIG) continue; src(0); go(30, bpm); punch_set(fx, 100); int a = pos + 100; go(120, bpm); int b = pos; punch_set(0, 37); go(20, bpm); int e = pos; f32 pk = 0; for (int i = 0; i < e; i++) pk = fmaxf(pk, fabsf(o[i]));
    bool back = !memcmp(in + b + 2 * BLK, o + b + 2 * BLK, 15 * BLK * 4), same = !memcmp(in, o, (size_t)a * 4); char t[80]; snprintf(t, sizeof t, "effect %d: largest step %%.3f, peak %%.2f%s%s", fx, back ? "" : " NOT BACK", same ? "" : " CHANGED BEFORE"); ok(back && same && step(0, e) < (fx == PU_SCRATCH || fx == PU_SCRFAST || fx == PU_OCTUP ? 0.1f : 0.06f) && pk < 1.0f, t, step(0, e), pk); }
  src(1); go(40, bpm); punch_set(PU_LOOP16, 0); go(80, bpm); { int L = (int)st, a = 60 * BLK; double w = 0; for (int i = a; i < a + 8000; i++) w = fmax(w, fabs(o[i] - o[i + L])); int s = (int)(floor(40 * BLK / st) * st); double lo = 9, hi = 0; for (int i = a; i < a + 8000; i++) lo = fmin(lo, o[i]), hi = fmax(hi, o[i]); ok(w < 1e-3 && fabs(lo * N - s) < 200 && fabs(hi * N - s - L) < 200, "loop 1/16: repeats exactly (%.5f), starts %.0f frames from the step line", w, lo * N - s); }
  src(1); go(60, bpm); punch_set(PU_REVERSE, 0); go(20, bpm); { int a = 70 * BLK; ok(o[a] > o[a + 1000] && fabs((o[a] - o[a + 1000]) * N - 1000) < 30, "reverse: %.0f frames back per 1000", (o[a] - o[a + 1000]) * N, 0); }
  src(1); go(40, bpm); punch_set(PU_STUT4, 0); go(80, bpm); { int s = (int)(ceil(70 * BLK / st) * st), q4 = (int)(st / 4); double w = 0; for (int i = 200; i < q4 - 200; i++) w = fmax(w, fabs(o[s + i] - o[s + i + q4 * 2])); ok(w < 1e-3 && fabs(o[s + 300] * N - s - 300) < 40, "stutter 4: the step starts with itself (%.0f) and repeats (%.5f)", o[s + 300] * N - s - 300, w); }
  src(0); go(30, bpm); punch_set(PU_OCTUP, 0); go(150, bpm); double up = near(440), dry = tone(o + 60 * BLK, 16384, 220); src(0); go(30, bpm); punch_set(PU_OCTDOWN, 0); go(150, bpm); double dn = near(110); ok(up > 5 * dry && up > 0.2 && dn > 0.2, "octave up %.2f, down %.2f of 0.5", up, dn);
  src(2); for (int i = 0; i < 390; i++) { if (R(4) == 0) punch_set(R(16), R(BLK)); go(1, 60 + R(200)); } { f32 pk = 0; for (int i = 0; i < pos; i++) pk = fmaxf(pk, isfinite(o[i]) ? fabsf(o[i]) : 99); ok(pk < 1.0f && step(0, pos) < 0.1f, "random switching: peak %.2f, largest step %.3f", pk, step(0, pos)); }
  hear(120, 2, 0, 0, 0.05, 0, "clean clicks 120"); hear(93.7, 2, 0.002, 0, 0.3, 0, "93.7, 2 ms jitter, noise"); hear(140, 1, 0.003, 0.1, 0.3, 0, "140 beats only, every tenth missing"); hear(174, 2, 0.002, 0.05, 0.2, 0.5, "174 with claps in between"); hear(80, 4, 0.001, 0, 0.1, 0, "80, 4 pulses per beat");
  { listen_reset(2); static i16 z[BLK]; int lk = 0; for (int f = 0; f < SR * 20; f += BLK) { for (int i = 0; i < BLK; i++) z[i] = (i16)(R(601) - 300); listen_put(z, BLK, f); f32 b; i32 a; lk += listen_get(&b, &a, f); } ok(!lk, "noise alone: no tempo (%.0f)", lk, 0); }
  printf(bad ? "%d FAILED\n" : "all passed\n", bad); return bad != 0;
}
