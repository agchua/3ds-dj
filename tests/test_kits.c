// Test of the built-in pad kits: python tools/cc.py test_kits.exe tests/test_kits.c core/kits.c core/mathx.c --
// Measures every sound; prints one table per kit. Lines that fail start with FAIL.
#pragma clang diagnostic ignored "-Wdouble-promotion"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <time.h>
#include "kits.h"
static int bad;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL "); printf(__VA_ARGS__); printf("\n"); bad++; } } while (0)
// frames and FNV-1a checksum of every pad, taken from the kit that was in core/sampler.c before kits.c existed
static const struct { u32 n, sum; } first[NPAD] = {
  { 39272, 0x82D3ADCAu }, { 78546, 0x8B2FBD33u }, { 85092, 0x166F1FEAu }, { 122730, 0xF020335Cu }, { 78546, 0xE5B69794u }, { 58910, 0x3C3B42FDu }, { 26182, 0xD77A0DECu }, { 36000, 0x4A6A2B98u },
  { 26182, 0xEDF12330u }, { 39272, 0x80C75148u }, { 16364, 0x52B843CFu }, { 61364, 0x56128653u }, { 19636, 0xC4C691A6u }, { 19636, 0x995057D7u }, { 18000, 0x46438643u }, { 61364, 0x1BC33988u } };
#define DRUMS(k) ((k) >= 1 && (k) <= 6)                                            // kick 1, snare 2, hats 3 and 4
enum { KULIN = 7, STABS, BASSES, BELLS_, RISE, TAPE };
static const int bass[16] = { 33, 36, 38, 40, 43, 45, 48, 50, 52, 55, 57, 60, 62, 64, 67, 69 }, bells[16] = { 57, 60, 62, 64, 67, 69, 72, 74, 69, 72, 76, 79, 81, 84, 86, 88 };
static const int gongs[16] = { 45, 0, 0, 0, 57, 60, 62, 64, 67, 69, 72, 74 };
static const struct { const char *name; int root; const char *tones; } chord[16] = {  // root as MIDI note, all pitch classes that must sound
  { "Am7", 57, "ACEG" }, { "Dm7", 50, "DFAC" }, { "Em7", 52, "EGBD" }, { "Fmaj7", 53, "FACE" }, { "G7", 55, "GBDF" }, { "Cmaj7", 48, "CEGB" }, { "Am9", 45, "AGBC" }, { "Dm9", 50, "DCEF" },
  { "Am", 57, "ACE" }, { "F", 53, "FAC" }, { "G", 55, "GBD" }, { "Em", 52, "EGB" }, { "Am11", 45, "AEGD" }, { "Fmaj7", 53, "FCEA" }, { "Dm11", 50, "DFCG" }, { "E7sus4", 52, "EABD" } };

#define N 2048
static double cs[N], sn[N];
static void fft(double *re, double *im) {
  for (int i = 1, j = 0; i < N; i++) { int b = N >> 1; for (; j & b; b >>= 1) j ^= b; j ^= b; if (i < j) { double t = re[i]; re[i] = re[j]; re[j] = t; t = im[i]; im[i] = im[j]; im[j] = t; } }
  for (int s = 2; s <= N; s *= 2) for (int i = 0; i < N; i += s) for (int k = 0; k < s / 2; k++) {
    int a = i + k, b = a + s / 2, w = k * (N / s); double x = re[b] * cs[w] + im[b] * sn[w], y = im[b] * cs[w] - re[b] * sn[w];
    re[b] = re[a] - x; im[b] = im[a] - y; re[a] += x; im[a] += y; }
}
#define NB 48
#define NE 24
typedef struct { double band[NB], envl[NE], cen, low2k; } feat;                     // sixth-octave spectrum, envelope over 2 s, both of length 1
static feat F[NKIT][NPAD];
static void features(const i16 *x, u32 n, feat *f) {
  static double re[N], im[N]; double p[N / 2] = {0}, s = 0, m = 0, lo = 0;
  for (u32 at = 0; at < n; at += N / 2) {
    for (u32 i = 0; i < N; i++) re[i] = at + i < n ? x[at + i] * (0.5 - 0.5 * cos(2 * M_PI * (i + .5) / N)) : 0, im[i] = 0;
    if (!at) for (u32 i = 0; i < N / 2 && i < n; i++) re[i] = x[i];                // the attack counts fully
    fft(re, im); for (int i = 1; i < N / 2; i++) p[i] += re[i] * re[i] + im[i] * im[i];
  }
  memset(f, 0, sizeof *f);
  for (int i = 1; i < N / 2; i++) { double hz = i * (double)SR / N; s += p[i]; m += p[i] * hz; if (hz < 2000) lo += p[i]; int b = (int)(6 * log2(hz / 60)); f->band[b < 0 ? 0 : b >= NB ? NB - 1 : b] += p[i]; }
  f->cen = m / s; f->low2k = lo / s;
  double e = 0; for (int i = 0; i < NB; i++) f->band[i] = sqrt(f->band[i] / s);
  for (u32 i = 0; i < n; i++) { int b = (int)(NE * sqrt(i / (2.0 * SR))); f->envl[b < NE ? b : NE - 1] += (double)x[i] * x[i]; }
  for (int i = 0; i < NE; i++) e += f->envl[i];
  for (int i = 0; i < NE; i++) f->envl[i] = sqrt(f->envl[i] / e);
}
static double dist(const feat *a, const feat *b) { double d = 0; for (int i = 0; i < NB; i++) d += pow(a->band[i] - b->band[i], 2); for (int i = 0; i < NE; i++) d += pow(a->envl[i] - b->envl[i], 2); return sqrt(d); }
static double power_at(const i16 *x, int n, double hz) {                           // Hann window, one frequency
  double w = 2 * M_PI * hz / SR, c = 2 * cos(w), a = 0, b = 0, h1 = cos(2 * M_PI * .5 / n), h0 = cos(2 * M_PI * -.5 / n), hc = 2 * cos(2 * M_PI / n);
  for (int i = 0; i < n; i++) { double y = x[i] * (1 - h1) + c * a - b; b = a; a = y; double h = hc * h1 - h0; h0 = h1; h1 = h; }
  return (a * a + b * b - c * a * b) / ((double)n * n);
}
static double cents(const i16 *x, int n, double hz, double *pw) {                  // centre of the spectral line near hz, in cents from hz. Two detuned voices give their middle
  double wd = 2.0 * SR / n / hz * 1731, s = 0, m = 0, at = 0; if (wd < 12) wd = 12; if (wd > 48) wd = 48;
  for (int pass = 0; pass < 4; pass++) { s = m = 0; for (int i = -12; i <= 12; i++) { double c = at + i * wd / 12, p = power_at(x, n, hz * pow(2, c / 1200)); s += p; m += p * c; } at = m / s; }
  if (pw) *pw = power_at(x, n, hz * pow(2, at / 1200));
  return at;
}
static double lowest_peak(const i16 *x, int n) { double best = 0, hz = 0; for (double f = 20; f < 300; f += 1) { double p = power_at(x, n, f); if (p > best) best = p, hz = f; } return hz; }
static u32 fnv(const i16 *x, u32 n) { u32 h = 2166136261u; for (u32 i = 0; i < n; i++) h = (h ^ (u16)x[i]) * 16777619u; return h; }

#define GUARD 64
static i16 b1[4 * SR + 2 * GUARD], b2[4 * SR + 2 * GUARD];
static double slowest;
static void one(int k, int p, double *total) {
  const char *nm = kit_name[k]; const u32 n = kit_frames(k, p); i16 *x = b1 + GUARD; int guard = 0, peak = 0, flat = 0, run = 0; double sum = 0; char note[96] = "";
  CHECK(n > 800 && !(n & 1) && n <= 4 * SR, "%s pad %d: %u frames", nm, p + 1, n); if (n > 4 * SR || !n) return;
  memset(b1, 0x55, sizeof b1); memset(b2, 0xAA, sizeof b2);
  clock_t t = clock(); kit_render(k, p, x, n); double us = 1e6 * (clock() - t) / CLOCKS_PER_SEC / n; if (us > slowest && n > SR / 2) slowest = us;
  if (p) { static i16 other[4 * SR]; kit_render(k, p - 1, other, kit_frames(k, p - 1)); } // another sound in between must change nothing
  kit_render(k, p, b2 + GUARD, n);
  for (int i = 0; i < GUARD; i++) guard += b1[i] != 0x5555 || b2[i] != (i16)0xAAAA || x[n + i] != 0x5555 || b2[GUARD + n + i] != (i16)0xAAAA;
  CHECK(!guard, "%s pad %d writes outside its buffer", nm, p + 1); CHECK(!memcmp(x, b2 + GUARD, n * 2), "%s pad %d is not deterministic", nm, p + 1);
  for (u32 i = 0; i < n; i++) { int v = abs(x[i]); if (v > peak) peak = v; sum += x[i]; run = v >= 26990 ? run + 1 : 0; if (run > flat) flat = run; }
  int tail = 0; for (u32 i = n - 20; i < n; i++) if (abs(x[i]) > tail) tail = abs(x[i]);
  double dc = sum / n, sec = (double)n / SR; feat *f = &F[k][p]; features(x, n, f); *total += sec;
  CHECK(peak >= 26000 && peak <= 28000, "%s pad %d: peak %d", nm, p + 1, peak);
  CHECK(fabs(dc) <= (k ? 60 : 400), "%s pad %d: DC %.0f", nm, p + 1, dc);
  CHECK(abs(x[0]) <= 1600 && abs(x[n - 1]) <= 100 && tail <= 1400, "%s pad %d: starts with %d, ends with %d, last 20 up to %d", nm, p + 1, x[0], x[n - 1], tail);
  if (k) CHECK(sec <= (k == TAPE ? 3.001 : 2.001), "%s pad %d: %.2f s", nm, p + 1, sec);
  if (k) CHECK(flat < 12, "%s pad %d: %d samples in a row at full level, clipped", nm, p + 1, flat);
  if (!k) CHECK(n == first[p].n && fnv(x, n) == first[p].sum, "%s pad %d differs from the first kit: %u frames, 0x%08X", nm, p + 1, n, fnv(x, n));
  if (DRUMS(k) && !p) { int a = SR / 12, m = (int)n - a < SR / 3 ? (int)n - a : SR / 3; double hz = lowest_peak(x + a, m); sprintf(note, "fundamental %.0f Hz", hz); CHECK(hz >= 35 && hz <= 58, "%s kick at %.0f Hz", nm, hz); }
  if (DRUMS(k) && (p == 2 || p == 3)) { sprintf(note, "below 2 kHz %.2f %%", 100 * f->low2k); CHECK(f->low2k < 0.03, "%s pad %d: %.1f %% of the energy below 2 kHz", nm, p + 1, 100 * f->low2k); }
  int want = k == BASSES ? bass[p] : k == BELLS_ ? bells[p] : k == KULIN ? gongs[p] : k == STABS ? chord[p].root : 0;
  if (want) {
    int a = k == BASSES ? 1600 : 330, m = (int)n - a; if (k == BASSES && m > SR / 2) m = SR / 2;
    static i16 dry[4 * SR]; const i16 *was = x;
    if (k == STABS && p >= 12) { const u32 E = (u32)(0.18f * SR); for (u32 i = 0; i < n; i++) dry[i] = (i16)(x[i] - (i < E ? 0 : 0.55 * x[i - E])); x = dry; m = SR * 2 / 5; } // the dub chords without their echo, which would cut a spectral line into several
    double pw, hz = 440 * pow(2, (want - 69) / 12.0), c = cents(x + a, m, hz, &pw); int at = sprintf(note, "%s %.1f Hz %+.1f cents", k == STABS ? chord[p].name : "", hz, c);
    CHECK(fabs(c) <= 5, "%s pad %d: %+.1f cents from %.2f Hz", nm, p + 1, c, hz);
    double under = 10 * log10(power_at(x + a, m, hz) / (power_at(x + a, m, hz / 2) + 1e-9)); // a fifth in a driven chord makes a weak difference tone there
    CHECK(under > 20, "%s pad %d: something sounds an octave below its note, only %.1f dB weaker", nm, p + 1, under);
    if (k == STABS) { // level of every pitch class between the root and two octaves above; those of the chord must be the loudest
      static const char *const cls = "C D EF G A B"; double lv[12] = {0}, least = 1e99, most = 0;
      for (int i = 0; i < 20; i++) { double e = power_at(x + a, m, 440 * pow(2, (want + i - 69) / 12.0)); if (e > lv[(want + i) % 12]) lv[(want + i) % 12] = e; }
      for (int i = 0; i < 12; i++) { if (cls[i] != ' ' && strchr(chord[p].tones, cls[i])) { if (lv[i] < least) least = lv[i]; } else if (i != (want + 7) % 12 && lv[i] > most) most = lv[i]; } // the fifth is in every root as its third harmonic
      sprintf(note + at, ", tones %+.0f dB", 10 * log10(least / most)); CHECK(least > 4 * most, "%s pad %d: %s has a wrong or missing tone", nm, p + 1, chord[p].name);
    }
    x = (i16 *)was;
  }
  printf("  %2d  %5.2f s  peak %5d  dc %4.0f  first %5d last %4d  centre %5.0f Hz%s  %s\n", p + 1, sec, peak, dc, x[0], x[n - 1], f->cen, kit_choke(k, p) ? "  choke" : "", note);
}
int main(void) {
  for (int i = 0; i < N; i++) cs[i] = cos(2 * M_PI * i / N), sn[i] = sin(2 * M_PI * i / N);
  static u64 mem[1024]; arena_init(mem, sizeof mem); double secs[NKIT] = {0}, near_[NKIT]; clock_t t = clock();
  CHECK(kit_name[NKIT] == NULL, "the list of names has no end"); CHECK(!kit_frames(-1, 0) && !kit_frames(NKIT, 0) && !kit_frames(0, -1) && !kit_frames(0, NPAD) && !kit_choke(-1, 0) && !kit_choke(0, NPAD), "numbers out of range");
  for (int k = 0; k < NKIT; k++) {
    const char *s = kit_name[k]; int up = 1; for (int i = 0; s[i]; i++) if (s[i] >= 'a' && s[i] <= 'z') up = 0;
    printf("%d %s\n", k, s); CHECK(strlen(s) >= 1 && strlen(s) <= 10 && up, "name %s", s);
    for (int i = 0; i < k; i++) CHECK(strcmp(s, kit_name[i]), "name %s twice", s);
    for (int p = 0; p < NPAD; p++) { one(k, p, &secs[k]); int hat = (DRUMS(k) || k == KULIN) && (p == 2 || p == 3); CHECK(kit_choke(k, p) == (hat ? 3 : 0), "%s pad %d: choke group %d", s, p + 1, kit_choke(k, p)); }
    if (DRUMS(k)) for (int p = 0; p < NPAD; p++) {
      if (p) CHECK(F[k][p].cen > F[k][0].cen, "%s pad %d is lower than the kick: %.0f, %.0f Hz", s, p + 1, F[k][p].cen, F[k][0].cen);
      if (p != 2 && p != 3) CHECK(F[k][p].cen < F[k][2].cen && F[k][p].cen < F[k][3].cen, "%s pad %d is brighter than a hat: %.0f, %.0f, %.0f Hz", s, p + 1, F[k][p].cen, F[k][2].cen, F[k][3].cen);
    }
    near_[k] = 9; int a = 0, b = 0;
    for (int p = 0; p < NPAD; p++) for (int r = 0; r < p; r++) { double d = dist(&F[k][p], &F[k][r]); if (d < near_[k]) near_[k] = d, a = r, b = p; if (k) CHECK(d > 0.2, "%s pads %d and %d are nearly the same: %.2f", s, r + 1, p + 1, d); }
    printf("  total %.2f s, most similar pads %d and %d: distance %.2f\n", secs[k], a + 1, b + 1, near_[k]);
    if (k) CHECK(secs[k] <= 14, "%s: %.2f s", s, secs[k]);
  }
  printf("\nkit         seconds  closest pads\n"); for (int k = 0; k < NKIT; k++) printf("%-10s  %7.2f  %.2f\n", kit_name[k], secs[k], near_[k]);
  printf("slowest sound %.3f us per sample on this PC; test took %.1f s\n%s\n", slowest, (double)(clock() - t) / CLOCKS_PER_SEC, bad ? "FAIL some checks failed" : "all ok");
  return bad != 0;
}
