// Host test of core/synth.c: renders out/synth_<part>.wav and checks level, tuning, aliasing, DC, clicks, sample accuracy, silence. 
// python tools/cc.py test_synth.exe core/synth.c core/mathx.c tests/test_synth.c -DSYN_TEST --
#include "dj.h"
#include <stdio.h>
#include <stdlib.h>
#include <math.h>
#include <time.h>
int syn_cost(void), syn_wraps(int *line), syn_true(void);
#define PI 3.14159265358979
#define N 16384
static u8 mem[1 << 20]; static int bad; static f32 *wl, *wr; static int wn; static const char *PN[4] = { "poly", "fm", "acid", "drums" };
#define CHECK(c, ...) do { if (!(c)) { bad++; printf("FAIL: "); printf(__VA_ARGS__); printf("\n"); } } while (0)
static void run(int blocks) { while (blocks--) { syn_render(wl + wn, wr + wn); wn += BLK; } }
static void fresh(int part, int patch) { syn_init(); syn_patch(part, patch); wn = 0; }
static void wav(const char *name) {
  FILE *f = fopen(name, "wb"); if (!f) { CHECK(0, "cannot write %s", name); return; } u32 b = wn * 4, h[11] = { 0x46464952, 36 + b, 0x45564157, 0x20746D66, 16, 2 << 16 | 1, SR, SR * 4, 16 << 16 | 4, 0x61746164, b }; fwrite(h, 4, 11, f);
  for (int i = 0; i < wn; i++) { i16 s[2] = { (i16)(mx_clamp(wl[i], -1, 1) * 32767), (i16)(mx_clamp(wr[i], -1, 1) * 32767) }; fwrite(s, 2, 2, f); } fclose(f);
}
typedef struct { double re, im; } cx; static cx F[N];
static void fft(const f32 *x) { // Blackman-Harris window, radix 2
  for (int i = 0, j = 0; i < N; i++) { double t = 2 * PI * i / N, w = 0.35875 - 0.48829 * cos(t) + 0.14128 * cos(2 * t) - 0.01168 * cos(3 * t); F[j] = (cx){ (double)x[i] * w, 0 }; int m = N >> 1; while (m >= 1 && j & m) j ^= m, m >>= 1; j |= m; }
  for (int s = 2; s <= N; s *= 2) for (int k = 0; k < s / 2; k++) { double c = cos(2 * PI * k / s), d = -sin(2 * PI * k / s); for (int i = k; i < N; i += s) { cx *a = F + i, *b = a + s / 2; double r = b->re * c - b->im * d, q = b->re * d + b->im * c; b->re = a->re - r; b->im = a->im - q; a->re += r; a->im += q; } }
}
static double pw(int i) { return F[i].re * F[i].re + F[i].im * F[i].im; }
static double alias_db(double f0) { double in = 0, out = 0, bin = f0 * N / SR; for (int i = 8; i < N / 2 - 1; i++) { double h = i / bin; if (fabs(h - floor(h + 0.5)) * bin <= 5 && h > 0.4) in += pw(i); else out += pw(i); } return 10 * log10(out / in + 1e-20); }
static double pitch_at(const f32 *x, double f) { // phase advance between two windows of the same partial
  double a[2]; int len = 8192, hop = 64; for (int k = 0; k < 2; k++) { double c = 0, s = 0; for (int i = 0; i < len; i++) { double w = 0.5 - 0.5 * cos(2 * PI * i / len), t = 2 * PI * f * (i + k * hop) / SR; c += (double)x[i + k * hop] * w * cos(t); s -= (double)x[i + k * hop] * w * sin(t); } a[k] = atan2(s, c); }
  double d = a[1] - a[0]; while (d > PI) d -= 2 * PI; while (d < -PI) d += 2 * PI; return f + d * SR / (2 * PI * hop);
}
static f32 peak(int a, int b) { f32 p = 0; for (int i = a; i < b; i++) p = fmaxf(p, fmaxf(fabsf(wl[i]), fabsf(wr[i]))); return p; }
static double rms(int a, int b) { double s = 0; for (int i = a; i < b; i++) s += (double)wl[i] * (double)wl[i] + (double)wr[i] * (double)wr[i]; return sqrt(s / (2 * (b - a) + 1e-9)); }
static double dc(int a, int b) { double s = 0; for (int i = a; i < b; i++) s += (double)wl[i] + (double)wr[i]; return s / (2.0 * (b - a)); }
static double jump(int a, int b) { double m = 0; for (int i = a + 1; i < b; i++) m = fmax(m, fabs((double)wl[i] - (double)wl[i - 1])); return m; } // largest step between neighbours
#define DB(x) (20 * log10((double)(x) + 1e-12))
static void plain(int part) { syn_param(part, P_DETUNE, part == 1 ? 0.5f : 0); syn_param(part, P_LFO, 0); syn_param(part, P_RESO, 0); syn_param(part, P_DRIVE, 0); if (part != 1) syn_param(part, P_CUTOFF, 1); if (part == 0) syn_param(0, P_MOD, 0); syn_param(part, P_SUSTAIN, 1); }

// ------------------------------------------------------------------ regressions found in review
static double kink(int a, int b) { double m = 0; for (int i = a + 2; i < b; i++) { double d = fabs((double)wl[i] - 2 * (double)wl[i - 1] + (double)wl[i - 2]); m = fmax(m, d); } return m; } // corner or step: second difference
static double tone(const f32 *x, int len, double f) { double c = 0, s = 0; for (int i = 0; i < len; i++) { double w = 1 - cos(2 * PI * i / len), t = 2 * PI * f * i / SR; c += (double)x[i] * w * cos(t); s += (double)x[i] * w * sin(t); } return 2 * sqrt(c * c + s * s) / len; }
static void review(void) {
  int ln; (void)syn_wraps(&ln); srand(11); // fixed point overflow anywhere, every preset, knobs at the ends
  for (int part = 0; part < 4; part++) for (int q = 0; synth_patch_name[part][q]; q++) { int tot = 0, bad_t = -1; for (int t = 0; t < 12; t++) {
    fresh(part, q); for (int i = P_CUTOFF; i <= P_DRIVE; i++) syn_param(part, i, t == 0 ? 0.5f : t == 1 ? 1 : t == 2 && i != P_CUTOFF ? 1 : rand() % 3 * 0.5f); if (t < 3) syn_param(part, P_ATTACK, 0), syn_param(part, P_GAIN, 1); if (t == 2) syn_param(part, P_CUTOFF, 0.4f), syn_param(part, P_WAVE, 0.55f);
    for (int b = 0; b < 48; b++) { if (b % 12 == 0) for (int i = 0; i < 6; i++) syn_note(part, part == 3 ? rand() % 16 : (b % 24 ? 24 : 48) + i * (t & 1 ? 0 : 7) + (part == 2 ? rand() % 24 : 0), 1, i); wn = 0; run(1); }
    int w = syn_wraps(&ln); if (w && bad_t < 0) bad_t = t; tot += w; }
    if (tot) printf("  %s %s: %d overflows (try %d, line %d)\n", PN[part], synth_patch_name[part][q], tot, bad_t, ln); CHECK(!tot, "fixed point overflow"); }
  // a full event list must not lose a note off
  fresh(0, 8); syn_note(0, 60, 0.9f, 0); run(4); syn_note(0, 60, 0, 250); for (int i = 0; i < 30; i++) syn_note(0, 64 + i % 6, 0.8f, i), syn_note(0, 64 + i % 6, 0, i); run(200); printf("voices after an event flood: %d\n", syn_voices()); CHECK(syn_voices() == 0, "stuck note");
  // a note out of range must not act as "all notes off"
  fresh(0, 8); syn_note(0, 60, 0.9f, 0); run(20); syn_note(0, -3, 0, 0); run(60); printf("held note after a negative note number: %d voice\n", syn_voices()); CHECK(syn_voices() == 1, "negative note silences the part");
  // a held chord survives a long solo
  fresh(0, 8); plain(0); syn_param(0, P_RELEASE, 1); run(8); syn_note(0, 48, 0.9f, 0); run(20); double h0 = 0, h1 = 0; h0 = tone(wl + 12 * BLK, 8 * BLK, 130.8128); for (int i = 0; i < 1600; i++) { wn = 0; syn_note(0, 70 + i % 12, 0.3f, 0); run(1); syn_note(0, 70 + i % 12, 0, 0); } run(1); syn_param(0, P_RELEASE, 0.5f); run(120); wn = 0; run(8); h1 = tone(wl, 8 * BLK, 130.8128); printf("held note %.1f dB, after 1600 other notes %.1f dB\n", DB(h0), DB(h1)); CHECK(h1 > h0 * 0.5, "old held note stolen before released ones");
  // the filter of the FM part switches in and out without a click
  fresh(1, 7); syn_note(1, 40, 0.9f, 0); syn_note(1, 47, 0.9f, 0); run(40); double k0 = kink(20 * BLK, wn); int a = wn; for (int i = 0; i < 24; i++) { syn_param(1, P_CUTOFF, i & 1 ? 0.5f : 0.46f); run(7); } double k1 = kink(a, wn); printf("fm cutoff across the bypass: kink %.5f, calm %.5f\n", k1, k0); CHECK(k1 < k0 * 2 + 0.002, "stale filter click");
  // drive turned in steps, like a finger does
  a = wn; for (int i = 0; i < 40; i++) { syn_param(1, P_DRIVE, 0.5f + i / 80.0f); run(2); } k1 = kink(a, wn); int e = wn; run(40); k0 = kink(e + 8 * BLK, wn); printf("fm drive turned: kink %.5f, calm at the top %.5f\n", k1, k0); CHECK(k1 < k0 * 1.5 + 0.002, "drive zipper");
  for (int t = 0; t < 2; t++) { fresh(3, 0); syn_note(3, 0, 1, 0); run(20); k0 = kink(8 * BLK, wn); a = wn; if (t) syn_patch(3, 9); else syn_alloff(3); run(12); k1 = kink(a, wn); printf("%s on a ringing kick: kink %.5f, calm %.5f\n", t ? "kit change" : "all off", k1, k0); CHECK(k1 < k0 * 4 + 0.0015, "kick cut with a click"); }
  // acid: slide from a soft to an accented note
  fresh(2, 7); syn_param(2, P_RATIO, 1); syn_param(2, P_CUTOFF, 0); syn_note(2, 33, 0.2f, 0); run(30); k0 = kink(10 * BLK, wn); a = wn; syn_note(2, 33, 0, 100); syn_note(2, 33, 1, 100); run(8); k1 = kink(a, wn); printf("acid soft to accent: kink %.5f, calm %.5f\n", k1, k0); CHECK(k1 < k0 * 4 + 0.004, "accent click");
  // governor
  fresh(0, 8); syn_patch(1, 7); int over = 0, worst_c = 0; for (int b = 0; b < 200; b++) { for (int i = 0; i < 4; i++) syn_note(b & 1, 48 + b % 40 + i * 5, 0.7f, 0); if (b % 8 == 0) for (int i = 0; i < 6; i++) syn_note(0, 40 + i * 5, 0.7f, 0), syn_note(1, 40 + i * 5, 0.7f, 0), syn_note(3, i, 1, 0); if (b == 100) syn_note(2, 33, 1, 0); wn = 0; run(1); int c = syn_true(); if (c > worst_c) worst_c = c; over += c > 1000; } printf("notes in every block: true cost up to %d, over budget in %d of 200 blocks\n", worst_c, over); CHECK(!over, "governor miscounts");
  fresh(0, 8); for (int i = 0; i < 6; i++) syn_note(0, 48 + i * 4, 0.7f, 0); run(20); int least = 9; for (int b = 0; b < 64; b++) { if (b % 4 == 0) syn_note(3, 4, 0.8f, 0); run(1); if (syn_voices() < least) least = syn_voices(); } printf("six note chord with a hat roll: never fewer than %d voices\n", least); CHECK(least >= 6, "hat restrikes eat the chord");
  // every preset plays the note it was given (detune, vibrato and drive off)
  for (int part = 0; part < 3; part++) for (int q = 0; synth_patch_name[part][q]; q++) { if (part == 0 && q == 13) continue; // the riser moves on purpose; chorus and noise presets show other partials of -17 dB and below, that is meant
    fresh(part, q); plain(part); if (part == 1) syn_param(1, P_MOD, 0.2f); run(4); wn = 0; syn_note(part, 57, 0.6f, 0); run(160); double c = 1200 * log2(pitch_at(wl + 40 * BLK, 220) / 220); fft(wl + 40 * BLK); double al = alias_db(110); printf("  %s %s: %.2f cents, other partials %.1f dB\n", PN[part], synth_patch_name[part][q], c, al); CHECK(fabs(c) < 6, "%s out of tune", synth_patch_name[part][q]); }
  // aliasing with the drive up
  for (int part = 0; part < 3; part += 2) for (int n = 60; n <= 84; n += 12) { fresh(part, part ? 0 : 4); plain(part); syn_param(part, P_DRIVE, 1); syn_param(part, P_RESO, 0.5f); run(4); wn = 0; syn_note(part, n, 0.6f, 0); run(200); fft(wl + 100 * BLK); double al = alias_db(440 * pow(2, (n - 69) / 12.0) * (part ? 1 : 0.5)); printf("alias, drive 1, %s note %d: %.1f dB\n", PN[part], n, al); CHECK(al < -35, "aliasing with drive"); }
  // the chord of a full step from silence: some notes are refused at once, none is cut a moment later
  fresh(0, 0); syn_patch(1, 4); for (int i = 0; i < 6; i++) syn_note(0, 48 + i * 4, 0.8f, 0), syn_note(1, 50 + i * 4, 0.8f, 0), syn_note(3, i, 1, 0); syn_note(2, 33, 1, 0); run(1); int v0 = syn_voices(), c0 = syn_true(); run(3); printf("19 notes at once from silence: %d voices, %d cycles; three blocks later %d voices\n", v0, c0, syn_voices()); CHECK(c0 <= 1000 && syn_voices() == v0, "voices cut right after their start");
  // meters come to rest at zero, and a NaN is refused
  fresh(0, 8); syn_note(0, 60, 0.9f, 0); run(10); syn_alloff(0); for (int i = 0; i < 400; i++) { wn = 0; run(1); } printf("meter at rest: %g\n", (double)syn_level(0)); CHECK(syn_level(0) == 0, "meter decays into denormal numbers");
  fresh(0, 2); syn_param(0, P_LFORATE, __builtin_nanf("")); syn_note(0, 60, 0.9f, 0); run(8); syn_param(0, P_LFORATE, 0.5f); run(40); CHECK(isfinite(wl[wn - 1]) && peak(20 * BLK, wn) > 0.001f, "NaN stays");
}

int main(int argc, char **argv) {
  int cap = SR * 80; wl = malloc(cap * 4); wr = malloc(cap * 4); arena_init(mem, sizeof mem); syn_init(); printf("arena used %u bytes\n", (u32)sizeof mem - arena_left());
  review(); if (argc > 1 && argv[1][0] == 'r') { printf(bad ? "%d FAILED\n" : "all passed\n", bad); return bad != 0; }
  // every preset: phrase, level, DC, silence
  for (int part = 0; part < 4; part++) {
    int cnt = 0; while (cnt < 16 && synth_patch_name[part][cnt]) cnt++; CHECK(cnt >= 12 && cnt <= 15, "%s has %d presets", PN[part], cnt); syn_init(); wn = 0;
    for (int q = 0; q < cnt; q++) {
      syn_patch(part, q); int a = wn; bool rise = strlen(synth_patch_name[part][q]) >= 5 && !memcmp(synth_patch_name[part][q], "Riser", 5), low = part == 0 && (q == 4 || q == 5);
      if (part < 2 && !low) { static const int ch[4] = { 57, 60, 64, 67 }; for (int i = 0; i < 4; i++) syn_note(part, ch[i], 0.8f, 0); run(rise ? 700 : 110); for (int i = 0; i < 4; i++) syn_note(part, ch[i], 0, 0); run(70); }
      else if (part == 2 || low) { static const int nt[16] = { 33, 33, 45, 33, 36, 33, 48, 45, 33, 40, 33, 45, 31, 43, 33, 57 }; for (int i = 0; i < 16; i++) { bool tie = i % 4 == 2; syn_note(part, nt[i], i % 3 ? 0.6f : 1.0f, 0); if (i && (i - 1) % 4 == 2) syn_note(part, nt[i - 1], 0, 1); run(9); if (!tie) syn_note(part, nt[i], 0, 0); run(6); } syn_alloff(part); run(40); }
      else { for (int s = 0; s < 32; s++) { if (s % 8 == 0 || s == 22) syn_note(3, 0, 1, 0); if (s % 8 == 4) syn_note(3, s < 16 ? 1 : 3, 0.9f, 0); syn_note(3, s % 4 == 2 ? 5 : 4, s & 1 ? 0.5f : 0.8f, 40); if (s >= 16) syn_note(3, 6 + (s - 16) % 10, 0.8f, 100); run(15); } run(120); }
      f32 pk = peak(a, wn); double r = rms(a, a + (wn - a) / 2), d = dc(a, wn); printf("%-6s %-17s peak %6.1f dB  rms %6.1f dB  dc %7.1f dB\n", PN[part], synth_patch_name[part][q], DB(pk), DB(r), DB(fabs(d)));
      CHECK(pk > 0.08f && pk < 1.0f, "%s level %.3f", synth_patch_name[part][q], (double)pk); CHECK(fabs(d) < 0.004, "%s dc %.5f", synth_patch_name[part][q], d);
    }
    char nm[64]; snprintf(nm, sizeof nm, "out/synth_%s.wav", PN[part]); wav(nm); syn_alloff(part); int a = wn; run(SR * 14 / BLK); (void)a; printf("%s after 14 s: peak %g, voices %d\n", PN[part], (double)peak(wn - SR, wn), syn_voices()); CHECK(peak(wn - SR, wn) == 0 && syn_voices() == 0, "%s not silent", PN[part]);
  }
  // tuning
  double worst = 0; for (int part = 0; part < 3; part++) for (int note = 28; note <= 100; note += 12) {
    fresh(part, part == 0 ? 4 : part == 1 ? 2 : 0); plain(part); if (part == 1) syn_param(1, P_MOD, 0); syn_note(part, note, 0.6f, 0); run(120); double f = 440 * pow(2, (note - 69) / 12.0), g = pitch_at(wl + 40 * BLK, f), c = 1200 * log2(g / f); if (fabs(c) > fabs(worst)) worst = c; if (fabs(c) > 1) printf("%s note %d: %.3f cents\n", PN[part], note, c);
  }
  printf("worst tuning error %.3f cents (parts 0-2, notes 28..100)\n", worst); CHECK(fabs(worst) < 2, "tuning");
  // aliasing: everything that is not a harmonic, against everything that is
  static const int an[] = { 48, 60, 72, 84, 96, 103 }; for (int part = 0; part < 3; part++) for (int i = 0; i < 6; i++) {
    fresh(part, part == 0 ? 4 : part == 1 ? 2 : 0); plain(part); if (part == 1) syn_param(1, P_MOD, 0.8f); syn_note(part, an[i], 0.6f, 0); run(200); double f = 440 * pow(2, (an[i] - 69) / 12.0); fft(wl + 100 * BLK); double a = alias_db(part == 2 ? f : f * 0.5); printf("alias %-5s note %3d (%6.0f Hz): %6.1f dB\n", PN[part], an[i], f, a); CHECK(a < (an[i] < 90 ? -50 : -40), "aliasing %s %d: %.1f", PN[part], an[i], a);
  }
  // resonance: the acid filter peak against the passband, and it must not blow up at any setting
  for (int q = 0; q < 2; q++) { fresh(2, 0); plain(2); syn_param(2, P_CUTOFF, 0.55f); syn_param(2, P_ENV, 0); syn_param(2, P_RESO, q ? 1 : 0.02f); syn_note(2, 33, 0.6f, 0); run(200); fft(wl + 100 * BLK); double m = 0, lo = 0; int mi = 0; for (int i = 10; i < N / 2; i++) { if (i > 200 * N / SR && pw(i) > m) m = pw(i), mi = i; if (i < 150 * N / SR && pw(i) > lo) lo = pw(i); } printf("acid reso %d: strongest above 200 Hz at %.0f Hz, %.1f dB against the bass\n", q, mi * (double)SR / N, 10 * log10(m / lo)); if (q) CHECK(m > lo * 1.5, "no squelch"); }
  srand(3); f32 wp = 0; for (int part = 0; part < 4; part++) for (int t = 0; t < 40; t++) { fresh(part, rand() % 14); for (int i = 0; i < P_COUNT; i++) if (i != P_VOL && i != P_GAIN) syn_param(part, i, rand() % 3 * 0.5f); for (int b = 0; b < 40; b++) { if (b % 5 == 0) syn_note(part, 24 + rand() % 90, rand() % 4 * 0.33f, rand() % BLK); run(1); } wp = fmaxf(wp, peak(0, wn)); for (int i = 0; i < wn; i++) if (!isfinite(wl[i])) { CHECK(0, "not finite"); break; } }
  printf("160 random extreme settings: highest peak %.2f\n", (double)wp); CHECK(wp < 4, "blow-up");
  // clicks: stealing, patch change, against the steepest step of undisturbed notes
  for (int part = 0; part < 2; part++) {
    int pt = part ? 7 : 8; fresh(part, pt); plain(part); if (!part) syn_param(0, P_WAVE, 0); for (int i = 0; i < 6; i++) syn_note(part, 45 + i * 2, 0.9f, 0); run(60); double calm = jump(20 * BLK, wn); int a = wn; for (int i = 0; i < 20; i++) { syn_note(part, 40 + i, 0.9f, 77); run(3); } double st = jump(a, wn); a = wn; syn_patch(part, 1); run(4); double pc = jump(a, wn); printf("%s largest step: held %.4f, while stealing %.4f, at a patch change %.4f\n", PN[part], calm, st, pc); CHECK(st < calm * 2.5 + 0.01 && pc < calm * 2.5 + 0.01, "click");
  }
  // sample accuracy
  for (int o = 0; o < 256; o += 85) { fresh(3, 1); syn_note(3, 12, 1, o); run(2); int i = 0; while (i < wn && wl[i] == 0) i++; printf("offset %d: first sound at %d\n", o, i); CHECK(i >= o && i <= o + 2, "offset"); }
  for (int v = 0; v < 16; v++) { static const char *const nm[16] = { "kick", "snare", "rim", "clap", "chat", "ohat", "ltom", "mtom", "htom", "crash", "ride", "bell", "clave", "shaker", "conga", "zap" }; printf("%-7s", nm[v]); for (int kt = 0; kt < 6; kt += kt == 1 ? 4 : 1) { fresh(3, kt); syn_note(3, v, 1, 0); run(250); int e = wn; f32 pk = peak(0, wn); while (e > 0 && fabsf(wl[e - 1]) < pk * 0.01f) e--; printf(" %6.1f dB %5.0f ms", DB(pk), e * 1000.0 / SR); CHECK(pk > 0.02f && pk < 1, "drum level"); } printf("\n"); }
  // choke: closed hat cuts the open hat
  { fresh(3, 1); syn_note(3, 5, 1, 0); run(10); double o = rms(8 * BLK, 10 * BLK); syn_note(3, 4, 0.05f, 0); run(6); double c = rms(14 * BLK, 16 * BLK); printf("open hat %.1f dB, after the choke %.1f dB\n", DB(o), DB(c)); CHECK(c < o * 0.2, "choke"); }
  // every knob must do something in every part, and 0.5 must be the preset itself
  { static const char *const kn[] = { "cutoff", "reso", "env", "attack", "decay", "sustain", "release", "wave", "detune", "mod", "ratio", "lfo", "lforate", "glide", "drive" }; static f32 ref[SR * 2];
    for (int part = 0; part < 4; part++) { printf("knobs without effect, %s:", PN[part]); int none = 0; for (int k = P_CUTOFF - 1; k <= P_DRIVE; k++) { double df = 0; for (int e = 0; e < 2; e++) { fresh(part, part == 0 ? 0 : part == 1 ? 0 : part == 2 ? 12 : 4); if (k >= P_CUTOFF) syn_param(part, k, (f32)e); else if (e) syn_param(part, P_CUTOFF, 0.5f); if (part == 3 && k == P_LFORATE) syn_param(3, P_LFO, 1); run(4); wn = 0; syn_note(part, part == 3 ? 1 : 50, 1, 0); if (part == 3) syn_note(3, 5, 1, 0), syn_note(3, 9, 1, 9); run(40); if (part < 3) syn_note(part, 57, 0.6f, 0), syn_note(part, 50, 0, 1); run(30); syn_alloff(part); run(30); if (!e) memcpy(ref, wl, (size_t)wn * 4); else for (int i = 0; i < wn; i++) df += fabs((double)wl[i] - (double)ref[i]); }
      if (k < P_CUTOFF) CHECK(df == 0, "%s: repeat differs by %g", PN[part], df); else if (df / wn < 1e-5) { printf(" %s", kn[k - P_CUTOFF]); none++; } } printf(none ? "\n" : " none\n"); CHECK(!none, "%s dead knob", PN[part]); } }
  // full polyphony
  fresh(0, 1); syn_patch(1, 11); syn_patch(2, 2); syn_patch(3, 1); for (int i = 0; i < 6; i++) syn_note(0, 48 + i * 4, 0.8f, 0), syn_note(1, 50 + i * 4, 0.8f, 0); syn_note(2, 33, 1, 0); for (int i = 0; i < 16; i++) syn_note(3, i, 0.8f, 0); run(4); printf("asked for 29 voices, the governor kept %d, estimated %d cycles per frame\n", syn_voices(), syn_cost()); run(20); printf("later: %d voices, %d cycles\n", syn_voices(), syn_cost()); CHECK(syn_cost() <= 1000, "over budget"); clock_t t = clock(); for (int i = 0; i < 3000; i++) { if (i % 16 == 0) for (int v = 0; v < 16; v++) syn_note(3, v, 0.8f, 0); wn = 0; run(1); } printf("this PC, full load (with sanitizer): %.0f ns per frame, peak %.2f\n", (double)(clock() - t) / CLOCKS_PER_SEC * 1e9 / (3000.0 * BLK), (double)peak(0, BLK));
  printf(bad ? "%d FAILED\n" : "all passed\n", bad); return bad != 0;
}
