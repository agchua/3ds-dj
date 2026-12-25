// Test music as a pure function of time, so that every beat and every sample is known exactly at any rate and speed. Smooth on purpose: no part has a jump, so a click in the output is a fault.
#pragma once
#include <math.h>
typedef struct { const char *file, *title; double bpm, b0 /*seconds of the first beat*/; int root /*0..11*/, minor, rate, key /*as in track_t*/; } song_t;
#define NSONG 4
#define SONG_BEATS 160            // 0-31 drums, 32-95 all, 96-111 no drums, 112-127 all, 128-159 drums
static const song_t SONG[NSONG] = {
  { "a_harbour.djt", "Slow Harbour", 122, .250, 9, 1, SR, 21 }, { "b_lantern.wav", "Paper Lantern", 125, .400, 4, 1, 44100, 16 },
  { "c_monsoon.mp3", "Monsoon Line", 128, .150, 2, 1, 44100, 14 }, { "d_terrace.wav", "Terrace", 119, .310, 7, 0, 48000, 7 } };
static double song_len(const song_t *s) { return s->b0 + SONG_BEATS * 60 / s->bpm + .5; }
static double s_kick(double t) { // t = seconds since the hit
  if (t < 0 || t > .45) return 0;
  double e = t < .0015 ? .5 - .5 * cos(M_PI * t / .0015) : 1; if (t > .35) e *= .5 + .5 * cos(M_PI * (t - .35) / .1);
  return .5 * e * exp(-t / .13) * sin(2 * M_PI * (48 * t + 150 * .022 * (1 - exp(-t / .022))));
}
static double s_env(double t, double a, double len) { return t <= 0 || t >= len ? 0 : t < a ? .5 - .5 * cos(M_PI * t / a) : t > len - a ? .5 - .5 * cos(M_PI * (len - t) / a) : 1; }
static void song_at(const song_t *s, double t, double *l, double *r) {
  double B = 60 / s->bpm, b = (t - s->b0) / B, x = 0, y = 0, amp = t < .05 ? t / .05 : 1; *l = *r = 0;
  int n = (int)floor(b), bar = (int)floor(b / 4); double in = (b - n) * B, inbar = (b - bar * 4.0) * B; bool drums = n >= 0 && (n < 96 || (n >= 112 && n < SONG_BEATS)), full = n >= 32 && n < 128;
  if (t < 0 || b >= SONG_BEATS + .4) return;
  if (drums) { x += s_kick(in); double h = in - B / 2; if (h > 0) { double e = s_env(h, .003, .08) * exp(-h / .02) * .016; x += e * (sin(2 * M_PI * 2500 * h) + sin(2 * M_PI * 3370 * h)); } }
  static const int PM[4] = { 0, 8, 3, 10 }, PJ[4] = { 0, 7, 9, 5 }; const int *P = s->minor ? PM : PJ; double qn = full ? 1 : .22, sum[2] = { 0 };
  int c = ((bar % 4) + 4) % 4, rt = P[c]; bool mj = s->minor ? c != 0 : c != 2; double g = bar < 0 ? 1 : s_env(inbar, .02, 4 * B); // this bar's chord, faded at both ends
  for (int i = 0; i < 3; i++) { double hz = 440 * exp2((s->root + rt + (i == 0 ? 0 : i == 1 ? mj ? 4 : 3 : 7) - 9) / 12.), v = sin(2 * M_PI * hz * t) + .3 * sin(4 * M_PI * hz * t); sum[0] += v * g * (1.1 - .3 * i); sum[1] += v * g * (.5 + .3 * i); }
  if (full) { double hz = 440 * exp2((s->root + rt - 45 + (rt + s->root > 12 ? -12 : 0)) / 12.), h = fmod(in, B / 2), e = s_env(h, .006, B / 2 * .9); x += .13 * e * (sin(2 * M_PI * hz * t) + .35 * sin(4 * M_PI * hz * t)) * (in < B / 2 ? .5 : 1); }
  y = x; x += sum[0] * .035 * qn; y += sum[1] * .035 * qn; *l = x * amp; *r = y * amp;
}
