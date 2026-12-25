// Tempo from the microphone: clicks (metronome, sync output of a groovebox on its speaker) or drum hits. Audio thread, no allocation.
// Every onset gets a time on the engine's frame clock. A straight line through the last onsets gives period and phase; hits off that line are ignored.
#include "dj.h"
#define NON 16
static i32 on[NON], last_on; static int non, good, lost; static f32 env, slow, per, hp, px; static i32 anchor, shift; static bool have, locked, seen; static int ppb = 2; static u32 cnt;
void listen_reset(int p) { non = good = lost = 0; env = slow = per = hp = px = 0; have = locked = seen = false; anchor = shift = last_on = 0; cnt = 0; if (p == 1 || p == 2 || p == 4) ppb = p; }

static void fit(void) { // least squares over the onsets that lie on the grid through the newest one
  f32 lo = 60.0f * SR / (240.0f * (f32)ppb), hi = 60.0f * SR / (50.0f * (f32)ppb), best = 0, bs = 0;
  if (non < 4) return;
  for (int i = 1; i < non; i++) for (int j = 1; j <= 2; j++) { // candidates: the gaps between neighbours, whole or halved (a missed click)
    f32 p = (f32)(on[i - 1] - on[i]) / (f32)j; if (p < lo || p > hi) continue;
    f32 s = 0; for (int k = 1; k < non; k++) { f32 x = (f32)(on[k - 1] - on[k]) / p, r = x - mx_floor(x + 0.5f); if (x > 0.5f && x < 4.5f && r > -0.07f && r < 0.07f) s += x < 1.5f ? 1 : 0.6f; }
    if (s > bs + 0.01f) bs = s, best = p; }
  if (locked && per > 0) { f32 s = 0; for (int k = 1; k < non; k++) { f32 x = (f32)(on[k - 1] - on[k]) / per, r = x - mx_floor(x + 0.5f); if (x > 0.5f && x < 4.5f && r > -0.07f && r < 0.07f) s += x < 1.5f ? 1 : 0.6f; } if (s >= bs * 0.75f) best = per, bs = s; }
  if (bs < 2.5f || bs < 0.5f * (f32)(non - 1)) { if (++lost > 6) locked = false; return; }
  f32 sn = 0, sm = 0, st = 0, smm = 0, smt = 0, p = best, m = 0; int used = 0;
  for (int k = 0; k < non; k++) { // the grid is followed from hit to hit, so that a small error of p does not add up
    if (k) { f32 x = (f32)(on[k - 1] - on[k]) / p, q = mx_floor(x + 0.5f), r = x - q; m -= q; if (r < -0.12f || r > 0.12f) { m += q; on[k] = on[k - 1]; continue; } if (q < 1) continue; }
    f32 t = (f32)(on[k] - on[0]); sn += 1; sm += m; st += t; smm += m * m; smt += m * t; used++; }
  f32 d = sn * smm - sm * sm; if (used < 4 || d < 1) return;
  per = (sn * smt - sm * st) / d; f32 a = (st - per * sm) / sn; anchor = on[0] + (i32)(a < 0 ? a - 0.5f : a + 0.5f); have = locked = true; lost = 0;
}
void listen_put(const i16 *x, int n, i32 now) {
  i32 d = now - (i32)(cnt + (u32)n); if (!seen) { shift = d; seen = true; } // the microphone delivers in lumps: the smallest delay seen counts, and it may grow only slowly
  else if (d < shift) shift = d; else shift += (d - shift) >> 9; if (d - shift > SR / 4) shift = d;
  for (int i = 0; i < n; i++, cnt++) {
    f32 v = x[i] * (1 / 32768.0f), h = v - px + 0.93f * hp; px = v; hp = h; if (h < 0) h = -h;   // without rumble
    env += (h - env) * (h > env ? 0.25f : 0.004f); slow += (env - slow) * 0.00035f;
    i32 at = (i32)cnt; if (env > slow * 3 + 0.004f && at - last_on > SR / 14) { // an onset; the next one 70 ms later at the earliest
      last_on = at; i32 t = at + shift - 4; for (int k = NON - 1; k > 0; k--) on[k] = on[k - 1]; on[0] = t; if (non < NON) non++; if (non > 1 && on[0] - on[1] > SR * 3) non = 1; fit(); }
  }
}
bool listen_get(f32 *bpm, i32 *at, i32 now) { if (locked && now - on[0] > SR * 3) { locked = false; non = 0; } if (!have || !locked || per < 1) return false; *bpm = 60.0f * SR / (per * (f32)ppb); *at = anchor; return true; }
