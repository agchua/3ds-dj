// Loader and ADPCM test. Files live in memory, the clock is virtual, the engine's audio thread is imitated inside hal_us/hal_read.
#include "dj.h"
#ifdef REAL
#pragma GCC diagnostic ignored "-Wunused"
#endif
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <stddef.h>
#include <time.h>
static int bad; 
#define CHECK(c, ...) do { if (!(c)) { bad++; printf("FAIL line %d: ", __LINE__); printf(__VA_ARGS__); puts(""); } } while (0)

// ---- stubs: mathx. With -DREAL the real mathx.c, analyze.c and mp3.c are linked and only load, cancel and a smaller fuzz are run
// -DREALMATH: only mathx.c is the real one, so the filter table is made with the console's own sine and square root
u32 mx_rand(u32 *s);
#if !defined REAL && !defined REALMATH
f32 mx_sin(f32 t) { return (f32)sin(6.283185307179586 * (double)t); }
f32 mx_sqrt(f32 x) { return sqrtf(x); }
f32 mx_db(f32 x) { return powf(10, x / 20); }
f32 mx_log2(f32 x) { return log2f(x); }
int sx_copy(char *d, const char *s, int cap) { int i = 0; for (; i < cap - 1 && s[i]; i++) d[i] = s[i]; d[i] = 0; return i; }
static int low(int c) { return c >= 'A' && c <= 'Z' ? c + 32 : c; }
int sx_cmp_nocase(const char *a, const char *b) { while (*a && low((u8)*a) == low((u8)*b)) a++, b++; return low((u8)*a) - low((u8)*b); }
bool sx_ends(const char *s, const char *e) { int n = (int)strlen(s), k = (int)strlen(e); return n >= k && !sx_cmp_nocase(s + n - k, e); }
#endif
// arena with guard zones
static struct { u8 *p; u32 n; } al[900]; static int nal;
#if !defined REAL && !defined REALMATH
void *arena_alloc(u32 n, u32 a) { u8 *p = calloc(1, n + 256 + a); p += 128; p += (a - (uintptr_t)p % a) % a; memset(p - 64, 0xA5, 64); memset(p + n, 0xA5, 64); al[nal].p = p; al[nal++].n = n; return p; }
#endif
static bool guards(void) { for (int i = 0; i < nal; i++) for (int k = 0; k < 64; k++) if (al[i].p[k - 64] != 0xA5 || al[i].p[al[i].n + (u32)k] != 0xA5) return false; return true; }
static i16 *cap; static u32 capn, capmax, fin_calls;
#define FB 417
#define ENC 576
#ifdef REAL
#define FUZZ 300 // the real analysis takes its time
#else
#define FUZZ 1500
#endif
static double src(double n) { return 10000 * sin(n * 2 * M_PI * 1000 / 44100); }
#ifndef REAL
// ---- stubs: analysis (records what the resampler made, before ADPCM)
u32 ana_state_size(void) { return 64; }
void ana_init(void *st) { memset(st, 1, 64); capn = 0; fin_calls = 0; }
void ana_block(void *st, const i16 *lr, wave_pt *o) { (void)st; if (cap && capn + BLK <= capmax) { memcpy(cap + capn * 2, lr, BLK * 4); capn += BLK; } o->peak = 7; o->low = o->mid = o->high = 1; }
f32 ana_level(const void *st) { (void)st; return -14; }
void ana_finish(void *st, u32 fr, f32 *bpm, i32 *b0, u8 *key, u8 *en, f32 *g) { (void)st; (void)fr; fin_calls++; *bpm = 128; *b0 = 77; *key = 5; *en = 9; *g = 1.5f; }
// ---- stubs: mp3. A frame is a real MPEG-1 Layer III 128 kbit/s 44.1 kHz header, 0xDA, then its number; the "decoder" plays a sine whose time 0 is after the encoder and decoder delay
static bool isf(const u8 *p) { return p[0] == 0xFF && p[1] == 0xFB && p[2] == 0x90 && p[3] == 0x00; }
u32 mp3_state_size(void) { return 32; } void mp3_init(void *st) { memset(st, 0, 32); }
int mp3_sync(const u8 *p, int n) { for (int i = 0; i + FB + 4 <= n; i++) if (isf(p + i) && isf(p + i + FB)) return i; return -1; }
int mp3_decode(void *st, const u8 *p, int n, i16 *pcm, mp3_info *f) {
  (void)st; if (n < 4) return 0; if (!isf(p)) return -1; if (n < FB) return 0;
  if (p[4] != 0xDA) return -1;
  int k = p[5] | p[6] << 8; *f = (mp3_info){ 44100, 2, FB, 1152 };
  for (int i = 0; i < 1152; i++) pcm[i * 2] = pcm[i * 2 + 1] = (i16)lrint(src(k * 1152.0 + i - ENC - 529));
  return FB;
}
#endif
// ---- stubs: hal
static u32 short_read, fail_at; // hal_read: at most so many bytes per call; error from this offset on
static struct { char name[300]; u8 *d; u32 n; } fs[300]; static int nfs, opened, disk_full; static u64 now_us; static int open_fds;
static int look(const char *p) { for (int i = 0; i < nfs; i++) if (!strcmp(fs[i].name, p)) return i; return -1; }
static void put(const char *name, const u8 *d, u32 n) { int i = look(name); if (i < 0) { i = nfs++; sx_copy(fs[i].name, name, 300); } fs[i].d = realloc(fs[i].d, n + 1); memcpy(fs[i].d, d, n); fs[i].n = n; }
int hal_open(const char *p, int w) { int i = look(p); if (w == 1) { put(p, (const u8 *)"", 0); i = look(p); } if (i >= 0) open_fds++, opened++; return i; }
int hal_mkdir(const char *p) { (void)p; return 0; } static u32 free_mb = 5000; u32 hal_free_mb(void) { return free_mb; }
static void audio_thread(void);
i32 hal_read(int f, u32 o, void *b, u32 n) { audio_thread(); now_us += n / 4; if (fail_at && o + n > fail_at) return -1; if (short_read && n > short_read) n = short_read; if (o >= fs[f].n) return 0; if (n > fs[f].n - o) n = fs[f].n - o; memcpy(b, fs[f].d + o, n); return (i32)n; }
i32 hal_write(int f, u32 o, const void *b, u32 n) { now_us += n / 4; if (disk_full && o + n > (u32)disk_full) return -5; CHECK(o <= fs[f].n, "write behind the end of %s", fs[f].name); if (o + n > fs[f].n) { fs[f].d = realloc(fs[f].d, o + n); fs[f].n = o + n; } memcpy(fs[f].d + o, b, n); return (i32)n; }
u32 hal_size(int f) { return fs[f].n; } void hal_close(int f) { (void)f; open_fds--; }
void hal_dmb(void) {}
u64 hal_us(void) { now_us += 200; audio_thread(); return now_us; }
static const char *const names[] = { "b.MP3", "Zed", "a.wav", "c.txt", ".hid.mp3", "alpha", "C.djt", "._x.mp3", "caf\xC3\xA9.mp3" };
int hal_list(const char *dir, void (*cb)(void *, const char *, bool, u32), void *ctx) {
  int l = (int)strlen(dir); if (strstr(dir, "/batch")) { for (int i = 0; i < nfs; i++) if (!strncmp(fs[i].name, dir, (size_t)l) && fs[i].name[l] == '/') cb(ctx, fs[i].name + l + 1, false, fs[i].n); return 0; }
  for (int i = 0; i < 9; i++) cb(ctx, names[i], i == 1 || i == 5, 1); return 9; }

// The imitated audio thread: one engine block every 7.8 ms. It takes generation and blocks_ready at the start of a block and copies from the
// buffer only at the end of it: the slowest reader the design allows. Every test track for it has all bytes of a block equal to its own mark.
static bool watch; static u64 tick; static u32 w_ready; static u8 w_mark; static int w_reads, w_torn; static u32 rng = 1;
static u8 mark_of(const char *path) { return (u8)path[0]; }
static void audio_thread(void) {
  if (!watch || now_us < tick) return;
  track_t *t = loader_track(0);
  if (w_ready) for (int i = 0; i < 20; i++) { u32 b = mx_rand(&rng) % w_ready, o = 4 + mx_rand(&rng) % 100; w_reads++; if (t->audio[b * ADPCM_BLOCK + o] != w_mark) w_torn++; }
  w_ready = t->blocks_ready; w_mark = mark_of(t->path); tick = now_us + 7800;
}
#if !defined REAL && !defined REALMATH
u32 mx_rand(u32 *s) { *s ^= *s << 13; *s ^= *s >> 17; *s ^= *s << 5; return *s; }
#endif

// ---- file builders
static u8 F[40 << 20]; static u32 Fn;
static void b1(u32 v) { F[Fn++] = (u8)v; } static void b2(u32 v) { b1(v); b1(v >> 8); } static void b4(u32 v) { b2(v); b2(v >> 16); }
static void bs(const char *s) { while (*s) b1((u8)*s++); } static void bn(const void *p, u32 n) { memcpy(F + Fn, p, n); Fn += n; }
typedef double (*sig)(double sec, int ch);
static double fA = 1000, amp = .5;
static double tone(double t, int c) { return amp * sin(2 * M_PI * fA * t + (c ? .5 : 0)); }
static void wav(u32 rate, int ch, int bits, bool flt, bool ext, bool odd, u32 frames, sig g) {
  Fn = 0; bs("RIFF"); b4(0); bs("WAVE"); if (odd) { bs("junk"); b4(3); b1(1); b1(2); b1(3); b1(0); bs("nopd"); b4(5); bs("ab"); b1(1); b1(2); b1(3); } // the second has no pad byte
  bs("fmt "); b4(ext ? 40 : 16); b2(ext ? 0xFFFE : flt ? 3 : 1); b2((u32)ch); b4(rate); b4(rate * (u32)(ch * bits / 8)); b2((u32)(ch * bits / 8)); b2((u32)bits);
  if (ext) { b2(22); b2((u32)bits); b4(3); b2(flt ? 3 : 1); for (int i = 0; i < 14; i++) b1(9); }
  if (odd) { bs("LIST"); b4(4 + 8 + 6 + 8 + 4); bs("INFO"); bs("INAM"); b4(5); bs("Tune"); b1(0); b1(0); bs("IART"); b4(4); bs("Band"); }
  bs("data"); b4(frames * (u32)(ch * bits / 8));
  for (u32 i = 0; i < frames; i++) for (int c = 0; c < ch; c++) {
    double v = g((double)i / rate, c); f32 f = (f32)v;
    if (flt) bn(&f, 4); else if (bits == 8) b1((u32)lrint(v * 127) + 128); else if (bits == 16) b2((u32)lrint(v * 32767)); else if (bits == 24) { i32 x = (i32)lrint(v * 8388607); b1((u32)x); b1((u32)x >> 8); b1((u32)x >> 16); } else b4((u32)llrint(v * 2147483647));
  }
}
static void djt(u32 blocks, u8 mark) {
  djt_header h; memset(&h, 0, sizeof h); h.magic = DJT_MAGIC; h.version = 1; h.header_bytes = 512; h.rate = SR; h.blocks = blocks; h.frames = blocks * BLK - 100; h.wave_off = 512; h.audio_off = 512 + blocks * 4;
  h.bpm = 124; h.beat0 = -50; h.key = 14; h.energy = 200; h.gain = .8f; for (int i = 0; i < 8; i++) h.cue[i] = NO_CUE; h.cue[2] = 5000; sx_copy(h.title, "T", 64); sx_copy(h.artist, "A", 64);
  Fn = 0; bn(&h, 512); memset(F + Fn, mark, blocks * (4 + ADPCM_BLOCK)); Fn += blocks * (4 + ADPCM_BLOCK);
}
static void frame_id(const char *id, const char *txt, u32 n) { bs(id); b1(0); b1(0); b1(0); b1(n + 1); b2(0); (void)txt; }
static void mp3(int frames, int tag /*0 none, 1 v2.3 UTF-16, 2 v2.4 UTF-8, 3 v1*/, bool lame, bool junk) {
  Fn = 0;
  if (tag == 1) { static const u8 u[] = { 0xFF, 0xFE, 'c', 0, 0xE9, 0, 0x3D, 0xD8, 0x00, 0xDE }; bs("ID3"); b1(3); b2(0); b1(0); b1(0); b1(1); b1(0x20); u32 s = Fn; frame_id("APIC", 0, 40); for (int i = 0; i < 41; i++) b1(0xFF); frame_id("TIT2", 0, sizeof u); b1(1); bn(u, sizeof u); frame_id("TPE1", 0, 3); b1(0); b1(0xD6); b1('l'); b1('f'); while (Fn < s + 160) b1(0); }
  if (tag == 2) { bs("ID3"); b1(4); b2(0); b1(0); b1(0); b1(0); b1(64); u32 s = Fn; frame_id("TIT2", 0, 5); b1(3); bs("caf\xC3\xA9"); frame_id("TPE1", 0, 2); b1(3); bs("X"); b1(0); while (Fn < s + 64) b1(0); }
  if (lame) { u32 s = Fn; b1(0xFF); b1(0xFB); b1(0x90); b1(0); for (int i = 0; i < 32; i++) b1(0); bs("Info"); b1(0); b1(0); b1(0); b1(1); b1(0); b1(0); b1((u32)frames >> 8); b1((u32)frames); bs("LAME3.100"); for (int i = 0; i < 12; i++) b1(0); b1(ENC >> 4); b1((ENC & 15) << 4 | 1200 >> 8); b1(1200 & 255); while (Fn < s + FB) b1(0); }
  for (int k = 0; k < frames; k++) { if (junk && k == 10) for (int i = 0; i < 1000; i++) b1((u32)i * 7); b1(0xFF); b1(0xFB); b1(0x90); b1(0); 
#ifdef REAL
    b1(0); b1(0); b1(0); for (int i = 7; i < FB; i++) b1(i < 36 && k % 3 ? 0 : (u32)(i * k * 37)); // every third has random side information
#else
    b1(0xDA); b2((u32)k); for (int i = 7; i < FB; i++) b1(0x55);
#endif
  }
  if (tag == 3) { u32 s = Fn; bs("TAG"); bs("Old title"); while (Fn < s + 33) b1(0); bs("Old artist"); while (Fn < s + 128) b1(' '); }
}
static track_t *load(int d, const char *path) {
  put(path, F, Fn); loader_request(d, path); u32 g = loader_track(d)->generation; int n = 0;
  while (loader_poll() && n < 2000000) n++;
  CHECK(n < 2000000, "loader hangs on %s", path); CHECK(loader_track(d)->generation != g, "generation did not change"); CHECK(open_fds == 0, "%d files left open", open_fds); return loader_track(d);
}
// least squares fit of a sine on one channel: amplitude, and noise relative to it
static void fit(const i16 *x, u32 from, u32 n, double f, double *a, double *noise) {
  double w = 2 * M_PI * f / SR, ss = 0, cc = 0, sc = 0, xs = 0, xc = 0, e = 0;
  for (u32 i = 0; i < n; i++) { double s = sin(w * i), c = cos(w * i), v = x[(from + i) * 2]; ss += s * s; cc += c * c; sc += s * c; xs += v * s; xc += v * c; }
  double D = ss * cc - sc * sc, p = (xs * cc - xc * sc) / D, q = (xc * ss - xs * sc) / D;
  for (u32 i = 0; i < n; i++) { double r = x[(from + i) * 2] - p * sin(w * i) - q * cos(w * i); e += r * r; }
  *a = sqrt(p * p + q * q); *noise = sqrt(e / n);
}
static double db(double x) { return 20 * log10(x + 1e-12); }
static double secs(void) { return (double)clock() / CLOCKS_PER_SEC; }

#ifndef REAL
static void t_adpcm(void) {
  enum { N = 400 }; static i16 a[N * BLK * 2], b[N * BLK * 2]; static u8 z[N * ADPCM_BLOCK]; u32 r = 5; double lp = 0, lp2 = 0;
  for (int mode = 0; mode < 4; mode++) {
    static const char *nm[4] = { "sine 1 kHz -6 dB", "sine 8 kHz -6 dB", "music-like mix", "white noise -12 dB" };
    for (int i = 0; i < N * BLK; i++) for (int c = 0; c < 2; c++) {
      double t = (double)i / SR, w = (double)(i32)mx_rand(&r) / 2147483648.0, beat = fmod(t, .5), v;
      if (c == 0) { lp += (w - lp) * .15; lp2 += (lp - lp2) * .15; }
      v = mode == 0 ? .5 * sin(2 * M_PI * 1000 * t + c) : mode == 1 ? .5 * sin(2 * M_PI * 8000 * t + c) : mode == 3 ? .25 * w
        : .5 * exp(-beat * 9) * sin(2 * M_PI * (50 * beat + 12 * (1 - exp(-beat * 30)))) + .12 * sin(2 * M_PI * 110 * t) + .08 * sin(2 * M_PI * 440 * t + c) + .05 * sin(2 * M_PI * 1318 * t) + .5 * lp2 + .1 * w * exp(-fmod(t, .125) * 60);
      a[i * 2 + c] = (i16)lrint(v * 32767);
    }
    adpcm_state st[2] = { { 0, 0 }, { 0, 0 } };
    double t0 = secs(); for (int k = 0; k < N; k++) adpcm_encode(st, a + k * BLK * 2, z + k * ADPCM_BLOCK);
    double t1 = secs(); for (int q = 0; q < 10; q++) for (int k = 0; k < N; k++) adpcm_decode(z + k * ADPCM_BLOCK, b + k * BLK * 2);
    double t2 = secs(), s = 0, e = 0; for (int i = 0; i < N * BLK * 2; i++) { double d = a[i] - b[i]; s += (double)a[i] * a[i]; e += d * d; }
    printf("ADPCM %-20s signal-to-noise %.1f dB  (this PC: encode %.0f, decode %.0f ns/frame)\n", nm[mode], 10 * log10(s / e), (t1 - t0) * 1e9 / N / BLK, (t2 - t1) * 1e8 / N / BLK);
    CHECK(10 * log10(s / e) > (mode == 3 ? 12 : mode == 1 ? 15 : 25), "ADPCM quality");
    // the encoder's idea of the decoder must be the decoder: next block's header = last decoded sample
    for (int k = 1; k < N; k++) { i16 p = (i16)(z[k * ADPCM_BLOCK] | z[k * ADPCM_BLOCK + 1] << 8); if (p != b[k * BLK * 2 - 2]) { CHECK(0, "encoder and decoder differ at block %d", k); break; } }
  }
}
static void t_fetch(void) {
  fA = 700; wav(SR, 2, 16, false, false, false, 50 * BLK + 77, tone); track_t *t = load(0, "f.wav");
  static trk_cache c; static i16 all[60 * BLK * 2], x[700 * 2]; i16 blk[BLK * 2]; u32 r = 9; int e = 0; CHECK(t->state == TRK_READY && t->frames == 50 * BLK + 77, "state %d frames %u", t->state, t->frames);
  for (u32 b = 0; b < t->blocks_ready; b++) { adpcm_decode(t->audio + b * ADPCM_BLOCK, blk); memcpy(all + b * BLK * 2, blk, sizeof blk); }
  for (int i = 0; i < 20000; i++) { i32 f = (i32)(mx_rand(&r) % (53 * BLK)) - 300; int n = 1 + (int)(mx_rand(&r) % 700); trk_fetch(t, &c, f, n, x); for (int k = 0; k < n; k++) for (int q = 0; q < 2; q++) { i32 at = f + k; i16 w = at < 0 || at >= (i32)t->frames ? 0 : all[at * 2 + q]; e += x[k * 2 + q] != w; } }
  trk_fetch(t, &c, INT32_MAX - 5, 700, x); e += x[699] != 0; trk_fetch(t, &c, INT32_MIN, 700, x); e += x[0] != 0;
  CHECK(!e, "trk_fetch: %d wrong samples", e); printf("trk_fetch: 20000 random reads, %d wrong samples\n", e);
}
// ---- regression tests from the review
static bool step_until(bool (*f)(void), int max) { while (max-- > 0) { if (f()) return true; if (!loader_poll()) return f(); } return false; }
static bool b_ready(void) { return loader_track(1)->state == TRK_READY; }
static bool a_playing(void) { return loader_track(0)->state == TRK_LOADING && loader_track(0)->blocks_ready > 4; }
static bool a_ready(void) { return loader_track(0)->state == TRK_READY; }
static void ima_ref(const u8 *b, i16 *o) { // an independent decoder, straight from the IMA description: difference = (nibble + 1/2) * step / 4 with the bits summed one by one
  int ix = b[2]; i32 p = (i16)(b[0] | b[1] << 8);
  static const int fix[89] = { 7,8,9,10,11,12,13,14,16,17,19,21,23,25,28,31,34,37,41,45,50,55,60,66,73,80,88,97,107,118,130,143,157,173,190,209,230,253,279,307,337,371,408,449,494,544,598,658,724,796,876,963,1060,1166,1282,1411,1552,1707,1878,2066,2272,2499,2749,3024,3327,3660,4026,4428,4871,5358,5894,6484,7132,7845,8630,9493,10442,11487,12635,13899,15289,16818,18500,20350,22385,24623,27086,29794,32767 };
  for (int i = 0; i < BLK; i++) { int c = b[4 + i / 2] >> (i % 2 * 4) & 15, s = fix[ix], v = s / 8 + (c & 1 ? s / 4 : 0) + (c & 2 ? s / 2 : 0) + (c & 4 ? s : 0); p += c & 8 ? -v : v; p = p > 32767 ? 32767 : p < -32768 ? -32768 : p; ix += (c & 7) < 4 ? -1 : ((c & 7) - 3) * 2; ix = ix < 0 ? 0 : ix > 88 ? 88 : ix; o[i * 2] = (i16)p; }
}
static void t_review(void) {
  u32 r = 31; int e = 0; u8 z[ADPCM_BLOCK]; i16 a[BLK * 2], b[BLK * 2 + 1];
  for (int k = 0; k < 2000; k++) { for (int i = 0; i < ADPCM_BLOCK; i++) z[i] = (u8)(k % 4 ? mx_rand(&r) : mx_rand(&r) | 0x77); z[2] %= 89; z[134] %= 89; adpcm_decode(z, a); ima_ref(z, b); ima_ref(z + 132, b + 1); e += memcmp(a, b, sizeof a) != 0; }
  CHECK(!e, "adpcm_decode is not IMA ADPCM in %d blocks", e);
  // a small track must not wait until the other deck has loaded a long one
  fA = 440; wav(SR, 2, 16, false, false, false, 60 * SR, tone); put("big.wav", F, Fn); wav(SR, 2, 16, false, false, false, 9000, tone); put("small.wav", F, Fn);
  loader_request(0, "big.wav"); CHECK(step_until(a_playing, 100000), "big.wav does not start"); loader_request(1, "small.wav"); CHECK(step_until(b_ready, 100000) && loader_track(0)->state == TRK_LOADING, "deck B is starved while deck A loads"); 
  printf("both decks loading: the short one is ready when the long one has %u of %u blocks\n", loader_track(0)->blocks_ready, loader_track(0)->frames / BLK); while (loader_poll()) {}
  // silence behind the loaded part, no stale cache after a change of tracks
  static trk_cache c; track_t *t = loader_track(0); loader_request(0, "big.wav"); step_until(a_playing, 100000); u32 edge = t->blocks_ready * BLK; trk_fetch(t, &c, (i32)edge - 100, 200, a); e = 0; for (int i = 0; i < 200; i++) e += i >= 100 && (a[i * 2] || a[i * 2 + 1]); CHECK(!e && (a[0] || a[2]), "not silent behind the loaded part");
  while (loader_poll()) {} trk_fetch(t, &c, 1000, 200, a); djt(30, 0x31); load(0, "n.djt"); trk_fetch(t, &c, 1000, 200, b); adpcm_decode(t->audio + 1000 / BLK * ADPCM_BLOCK, a); CHECK(!memcmp(b, a + 1000 % BLK * 2, (BLK - 1000 % BLK) * 4), "cache kept the old track");
  // a grid corrected by hand survives: a cue saved while the track loads again, and the analysis that ends later
  wav(SR, 2, 16, false, false, false, 60 * SR, tone); t = load(0, "g.wav"); t->bpm = 87; t->beat0 = 4321; loader_save_cues(0); while (loader_poll()) {}
  loader_request(0, "g.wav"); step_until(a_playing, 100000); CHECK(t->bpm == 87, "corrected grid not loaded"); t->cue[3] = 700; loader_save_cues(0); while (loader_poll()) {}
  t = load(0, "g.wav"); CHECK(t->bpm == 87 && t->beat0 == 4321 && t->cue[3] == 700, "cue saved while loading wiped the corrected grid: bpm %.0f beat0 %d cue %u", (double)t->bpm, t->beat0, t->cue[3]);
  put("h.wav", fs[look("g.wav")].d, fs[look("g.wav")].n); loader_request(0, "h.wav"); step_until(a_playing, 100000); t->bpm = 93; t->beat0 = 11; loader_save_cues(0); step_until(a_ready, 100000);
  CHECK(t->bpm == 93 && t->beat0 == 11 && t->key == 5 && t->gain == 1.5f, "analysis overwrote the user's grid: bpm %.0f", (double)t->bpm); while (loader_poll()) {} t = load(0, "h.wav"); CHECK(t->bpm == 93 && t->beat0 == 11, "grid corrected while loading was not saved: bpm %.0f", (double)t->bpm);
  // storage that hands out little at a time, and storage that fails half way
  wav(44100, 2, 24, false, false, false, 44100, tone); short_read = 701; t = load(0, "sr.wav"); CHECK(t->state == TRK_READY && t->frames == SR, "short reads, wav: %u frames", t->frames); mp3(60, 0, true, false); t = load(0, "sr.mp3"); CHECK(t->state == TRK_READY && t->frames == (u32)((u64)(60 * 1152 - ENC - 1200) * SR / 44100), "short reads, mp3: %u", t->frames);
  short_read = 301; djt(40, 0x22); t = load(0, "sr.djt"); CHECK(t->state == TRK_READY && t->blocks_ready == 40 && t->audio[39 * ADPCM_BLOCK + 200] == 0x22, "short reads, djt: %u blocks", t->blocks_ready); short_read = 0;
  wav(44100, 2, 16, false, false, false, 88200, tone); put("re.wav", F, Fn); fail_at = 150000; loader_request(0, "re.wav"); while (loader_poll()) {} fail_at = 0; CHECK(t->state == TRK_READY && t->frames < 2 * SR && t->error[0], "read error is not reported: state %d, %u frames, '%s'", t->state, t->frames, t->error);
  // right channel and channel order through the resampler
  capmax = 30000; cap = malloc(capmax * 4); fA = 1000; double an, no; Fn = 0; wav(44100, 2, 16, false, false, false, 30000, tone); for (u32 i = Fn - 120000; i < Fn; i += 4) F[i] = F[i + 1] = 0; load(0, "right.wav"); fit(cap + 1, 1000, 15000, 1000, &an, &no); e = 0; for (int i = 0; i < 15000; i++) e += cap[i * 2] != 0;
  CHECK(!e && fabs(an - 16383.5) < 20 && db(no / 16383.5) < -65, "right channel: left has %d samples, amplitude %.0f, noise %.1f dB", e, an, db(no / 16383.5)); free(cap); cap = NULL;
}
static void t_resample(void) {
  static const u32 rates[] = { 8000, 11025, 16000, 22050, 24000, 32000, 44100, 48000, 88200, 96000 }; capmax = 200000; cap = malloc(capmax * 4);
  for (int k = 0; k < 10; k++) {
    u32 R = rates[k]; double nyq = (R < SR ? R : SR) / 2.0, a, no, worst = -200, wf = 0, w0 = 0; char line[200]; int o = 0;
    static const double pass[] = { .06, .3, .6, .8, .85, .9 };
    for (int i = 0; i < 6; i++) { fA = pass[i] * nyq; amp = .5; wav(R, 2, 32, true, false, false, R / 2, tone); load(0, "r.wav"); fit(cap, 2000, 10000, fA, &a, &no); if (i < 4 && no > w0) w0 = no; o += snprintf(line + o, 200 - (size_t)o, " %.2f:%+.2f", pass[i], db(a / 16383.5)); if (i < 4) CHECK(fabs(db(a / 16383.5)) < .1, "%u Hz: pass band %.2f dB at %.0f", R, db(a / 16383.5), fA); }
    if (R > SR) for (double f = nyq * 1.06; f < R / 2.0 * .995; f += (R / 2.0 - nyq) / 23) { fA = f; wav(R, 2, 32, true, false, false, R / 2, tone); load(0, "r.wav"); double e = 0; for (u32 i = 2000; i < 12000; i++) e += (double)cap[i * 2] * cap[i * 2]; double l = db(sqrt(e / 10000 * 2) / 16383.5); if (l > worst) worst = l, wf = f; }
    printf("resample %5u Hz: gain dB at share of Nyquist%s; error+images below 0.8: %.1f dB", R, line, db(w0 * sqrt(2) / 16383.5));
    if (R > SR) printf("; worst alias %.1f dB (from %.0f Hz)", worst, wf); puts("");
    CHECK(db(w0 * sqrt(2) / 16383.5) < -65, "resampler noise"); CHECK(R <= SR || worst < -55, "alias rejection");
  }
  fA = 1000; wav(44100, 2, 16, false, false, false, 1200, tone); track_t *t = load(0, "s.wav"); CHECK(t->frames == 1200u * SR / 44100, "length %u", t->frames);
  double e = 0; for (int i = 30; i < 800; i++) { double d = cap[i * 2] - 16383.5 * sin(2 * M_PI * 1000 * i / SR); e = fmax(e, fabs(d)); } CHECK(e < 40, "time shift, error %.0f", e); printf("resampler alignment: largest difference to the exact 1 kHz sine %.1f of 16384\n", e);
  free(cap); cap = NULL; amp = .5;
  wav(44100, 2, 16, false, false, false, 44100 * 60, tone); double t0 = secs(); load(0, "s.wav"); printf("44.1 kHz wav, 60 s: whole loader without analysis %.0f ns per output frame on this PC\n", (secs() - t0) * 1e9 / 60 / SR);
}
static void t_formats(void) {
  static const struct { int ch, bits; bool f, x, odd; } v[] = { { 1, 8, 0, 0, 0 }, { 2, 8, 0, 0, 1 }, { 1, 16, 0, 0, 1 }, { 2, 16, 0, 1, 0 }, { 1, 24, 0, 0, 0 }, { 2, 24, 0, 1, 1 }, { 2, 32, 0, 0, 0 }, { 1, 32, 1, 0, 1 }, { 2, 32, 1, 1, 0 }, { 6, 16, 0, 1, 0 } };
  capmax = 40000; cap = malloc(capmax * 4); fA = 1000;
  for (int i = 0; i < 10; i++) {
    wav(SR, v[i].ch, v[i].bits, v[i].f, v[i].x, v[i].odd, 20000, tone); track_t *t = load(1, "dir/My song.wav"); double a, no; fit(cap, 100, 15000, 1000, &a, &no);
    CHECK(t->state == TRK_READY && t->frames == 20000 && t->wave_ready == t->blocks_ready && fabs(a - 16383.5) < 140 && db(no / a) < (v[i].bits == 8 ? -40 : -75), "wav %d: state %d %s frames %u amp %.0f noise %.0f", i, t->state, t->error, t->frames, a, no);
    CHECK(!strcmp(t->title, v[i].odd ? "Tune" : "My song") && !strcmp(t->artist, v[i].odd ? "Band" : ""), "wav %d title '%s' artist '%s'", i, t->title, t->artist);
    CHECK(t->bpm == 128 && t->beat0 == 77 && t->key == 5 && t->gain == 1.5f, "analysis result");
  }
  static const char *want[4][2] = { { "x", "" }, { "c\xC3\xA9\xF0\x9F\x98\x80", "\xC3\x96lf" }, { "caf\xC3\xA9", "X" }, { "Old title", "Old artist" } };
  for (int tag = 0; tag < 4; tag++) for (int lame = 0; lame < 2; lame++) {
    mp3(60, tag, lame, false); track_t *t = load(1, "x.mp3"); u32 in = lame ? 60 * 1152 - ENC - 1200 : 60 * 1152, len = (u32)((u64)in * SR / 44100);
    if (lame && len > (u32)((u64)(60 * 1152 - ENC - 529) * SR / 44100)) len = 0;
    double e = 0; if (lame) for (int i = 40; i < 30000; i++) e = fmax(e, fabs(cap[i * 2] - src(i * 44100.0 / SR)));
    CHECK(t->state == TRK_READY && t->frames == len && e < 30, "mp3 tag %d lame %d: state %d '%s' frames %u want %u, gapless error %.0f", tag, lame, t->state, t->error, t->frames, len, e);
    CHECK(!strcmp(t->title, want[tag][0]) && !strcmp(t->artist, want[tag][1]), "tag %d: '%s' '%s'", tag, t->title, t->artist);
  }
  mp3(60, 0, false, true); track_t *t = load(1, "x.mp3"); CHECK(t->state == TRK_READY && t->frames == (u32)((u64)60 * 1152 * SR / 44100), "mp3 with junk inside: %u frames", t->frames);
  mp3(3000, 0, false, false); load(1, "long.mp3"); CHECK(fin_calls == 4, "early guesses: %u calls", fin_calls - 1); printf("early analysis guesses in a 78 s track: %u\n", fin_calls - 1);
  free(cap); cap = NULL;
}
static void t_cues(void) {
  djt(100, 3); track_t *t = load(0, "q.djt"); CHECK(t->state == TRK_READY && t->frames == 25500 && t->bpm == 124 && t->beat0 == -50 && t->key == 14 && t->cue[2] == 5000 && t->cue[0] == NO_CUE && t->blocks_ready == 100, "djt fields");
  t->cue[0] = 1234; t->cue[1] = 999999; t->cue[2] = NO_CUE; t->beat0 = 40; loader_save_cues(0); wav(SR, 2, 16, false, false, false, 5000, tone); t = load(0, "other.wav"); // save, then at once another track
  CHECK(t->cue[0] == NO_CUE, "cues of the old track stay"); CHECK(look("q.djt.cue3") >= 0 && look("other.wav.cue3") < 0, "cue file name");
  djt(100, 3); t = load(0, "q.djt"); CHECK(t->cue[0] == 1234 && t->cue[1] == NO_CUE && t->cue[2] == NO_CUE && t->beat0 == 40, "cues not read back: %u %u %u %d", t->cue[0], t->cue[1], t->cue[2], t->beat0);
  loader_eject(0); while (loader_poll()) {} CHECK(t->state == TRK_EMPTY && !t->blocks_ready && !t->title[0], "eject");
}
#endif
static void t_cancel(void) {
  char n[] = "A.djt"; u32 r = 77; int done = 0; for (int i = 0; i < 8; i++) { n[0] = (char)('A' + i); djt(900 + (u32)i * 40, (u8)n[0]); put(n, F, Fn); }
  loader_eject(0); while (loader_poll()) {}
  watch = true; tick = now_us; w_ready = 0; double worst = 0;
  for (int i = 0; i < 3000; i++) {
    n[0] = (char)('A' + mx_rand(&r) % 8); loader_request(0, n); if (mx_rand(&r) % 4 == 0) { n[0] = (char)('A' + mx_rand(&r) % 8); loader_request(0, n); }
    if (mx_rand(&r) % 9 == 0) loader_request(1, "x.mp3");
    int k = (int)(mx_rand(&r) % 60); bool more = true; while (k-- && more) { u64 t0 = now_us; more = loader_poll(); worst = fmax(worst, (double)(now_us - t0)); }
    if (!more) { done++; CHECK(loader_track(0)->state == TRK_READY && !strcmp(loader_track(0)->path, n), "newest request did not win"); }
  }
  while (loader_poll()) {} watch = false; CHECK(!strcmp(loader_track(0)->path, n) && loader_track(0)->state == TRK_READY, "newest request did not win at the end");
  printf("cancellation: 3000 requests, %d finished loads, %d reads by the audio side, %d torn; longest poll %.1f ms (virtual clock)\n", done, w_reads, w_torn, worst / 1000); CHECK(!w_torn && w_reads > 10000, "torn audio");
}
#ifdef REAL
static double sweep(double t, int c) { return .4 * sin(2 * M_PI * (200 * t + 700 * t * t + (c ? .3 : 0))); } // 200 Hz to 3 kHz in 2 s: only one place in time fits
static void t_lame(void) { // real files, when ffmpeg is on this PC (same place as in test_mp3.c): exact length and exact position
  static const struct { u32 rate; int ch; const char *opt; } v[] = { { 44100, 2, "-b:a 192k" }, { 44100, 1, "-q:a 2" }, { 48000, 2, "-q:a 0" }, { 22050, 2, "-b:a 64k" } }; const char *home = getenv("USERPROFILE"); char c[900]; static trk_cache tc;
  for (int k = 0; k < 4; k++) {
    u32 N = v[k].rate * 2 + 123, len = (u32)((u64)N * SR / v[k].rate); wav(v[k].rate, v[k].ch, 16, false, false, false, N, sweep); FILE *f = fopen("build/lt.wav", "wb"); if (!f) return; fwrite(F, 1, Fn, f); fclose(f); remove("build/lt.mp3");
    snprintf(c, sizeof c, "\"\"%s/.stacher/ffmpeg.exe\" -v error -y -threads 1 -i build/lt.wav -c:a libmp3lame %s build/lt.mp3 2>nul\"", home ? home : ".", v[k].opt);
    if (system(c) || !(f = fopen("build/lt.mp3", "rb"))) { puts("no ffmpeg here: real MP3 files not tested"); return; }
    Fn = (u32)fread(F, 1, sizeof F, f); fclose(f); track_t *t = load(0, "lt.mp3"); static i16 x[60000 * 2]; trk_fetch(t, &tc, 4000, 56000, x); int best = 99; double be = 1e30, sig = 0;
    for (int lag = -40; lag <= 40; lag++) { double e = 0; for (int i = 0; i < 50000; i++) { double w = 32767 * sweep((4000.0 + i + lag) / SR, 1), d = x[i * 2 + 1] - (v[k].ch == 1 ? 32767 * sweep((4000.0 + i + lag) / SR, 0) : w); e += d * d; if (!lag) sig += w * w; } if (e < be) be = e, best = lag; }
    printf("LAME %u Hz %d ch %s: %u frames (exact %u), shift %d frames, signal-to-noise with ADPCM %.1f dB\n", v[k].rate, v[k].ch, v[k].opt, t->frames, len, best, 10 * log10(sig / be));
    CHECK(t->state == TRK_READY && t->frames == len && !best && sig / be > 300, "real MP3 is not gapless");
  }
  remove("build/lt.wav"); remove("build/lt.mp3");
}
#endif
static int runs, st_ready, st_err; static trk_cache fc;
static void one(const char *name) {
  track_t *t = load(0, name); static i16 x[600]; runs++; if (t->state == TRK_READY) st_ready++; else st_err++;
  bool ok = (t->state == TRK_READY && t->frames && t->frames <= t->cap_blocks * BLK && t->blocks_ready >= (t->frames + BLK - 1) / BLK) || (t->state == TRK_ERROR && t->error[0] && !t->blocks_ready);
  CHECK(ok && !t->title[63] && !t->artist[63] && !t->error[47], "fuzz %s: state %d '%s' frames %u blocks %u", name, t->state, t->error, t->frames, t->blocks_ready); CHECK(t->title[0], "no title");
  for (int i = 0; i < 4; i++) trk_fetch(t, &fc, (i32)(mx_rand(&rng) % (t->frames + 500)) - 100, 300, x);
}
static void t_fuzz(void) {
  static u8 base[8][80000]; u32 len[8]; const char *nm[8]; u32 r = 4242;
#define KEEP_AS(i, s) do { len[i] = Fn; memcpy(base[i], F, Fn); nm[i] = s; } while (0)
  fA = 500; wav(44100, 2, 16, false, true, true, 3000, tone); KEEP_AS(0, "z0.wav"); wav(48000, 1, 24, false, false, true, 3000, tone); KEEP_AS(1, "z1.wav"); wav(96000, 2, 32, true, true, true, 3000, tone); KEEP_AS(2, "z2.wav");
  djt(60, 0x5A); KEEP_AS(3, "z3.djt"); mp3(30, 1, true, false); KEEP_AS(4, "z4.mp3"); mp3(30, 2, true, true); KEEP_AS(5, "z5.mp3"); mp3(30, 3, false, false); KEEP_AS(6, "z6.mp3"); wav(8000, 2, 8, false, false, false, 900, tone); KEEP_AS(7, "z7.wav");
  for (int f = 0; f < 8 && bad < 20; f++) {
    for (u32 n = 0; n < len[f]; n += n < 700 ? 1500 / FUZZ : 1 + mx_rand(&r) % (len[f] / 40)) { memcpy(F, base[f], n); Fn = n; one(nm[f]); }                                           // truncated
    for (int i = 0; i < FUZZ && bad < 20; i++) { memcpy(F, base[f], len[f]); Fn = len[f]; int k = 1 + (int)(mx_rand(&r) % 6); u32 span = i % 3 ? 300 : Fn; while (k--) { static const u8 nasty[] = { 0, 1, 0x7F, 0x80, 0xFF, 0xFE }; u32 at = mx_rand(&r) % span; F[at] = i & 1 ? nasty[mx_rand(&r) % 6] : (u8)mx_rand(&r); } one(nm[f]); } // changed bytes
  }
  for (int i = 0; i < 300; i++) { Fn = mx_rand(&r) % 5000; for (u32 k = 0; k < Fn; k++) F[k] = (u8)mx_rand(&r); one(i & 1 ? "n.mp3" : "n.wav"); }                                 // noise
  CHECK(guards(), "write outside a buffer"); loader_request(0, "nothing.wav"); while (loader_poll()) {} CHECK(loader_track(0)->state == TRK_ERROR, "missing file");
  printf("fuzz: %d damaged files, %d played, %d refused, guard zones %s\n", runs, st_ready, st_err, !nal ? "not used here" : guards() ? "intact" : "BROKEN");
}
// ---- a helper on a second thread: the result must be the same, bit for bit, also when loads are cancelled half way
#include <process.h>
#include <stdint.h>
void __stdcall Sleep(unsigned long ms);
static volatile int help_run, help_ended; static volatile u32 helped; static void __cdecl help_thread(void *a) { (void)a; while (help_run) if (loader_help()) helped++; help_ended = 1; }
static void t_help(void) {
  fA = 330; wav(44100, 2, 16, false, false, false, 44100 * 12, tone); put("h1.wav", F, Fn); fA = 700; wav(48000, 2, 16, false, false, false, 48000 * 9, tone); put("h2.wav", F, Fn); static u8 *ref[2]; u32 len[2]; static const char *const nm[2] = { "h1.wav", "h2.wav" }; u32 r = 5; int wrong = 0, full = 0;
  for (int i = 0; i < 2; i++) { loader_request(0, nm[i]); while (loader_poll()) {} track_t *t = loader_track(0); len[i] = t->blocks_ready; ref[i] = malloc(len[i] * (ADPCM_BLOCK + 4)); memcpy(ref[i], t->audio, len[i] * ADPCM_BLOCK); memcpy(ref[i] + len[i] * ADPCM_BLOCK, t->wave, len[i] * 4); }
  help_run = 1; help_ended = 0; _beginthread(help_thread, 0, NULL);
  double t0 = secs(); for (int n = 0; n < 400 && secs() - t0 < 8; n++) {
    int d = (int)(mx_rand(&r) & 1), i = (int)(mx_rand(&r) >> 3 & 1); bool cut = mx_rand(&r) % 3 == 0; loader_request(d, nm[i]); if (mx_rand(&r) % 4 == 0) loader_request(!d, nm[!i]);
    if (cut) { for (int k = (int)(mx_rand(&r) % 40); k > 0; k--) loader_poll(); continue; }
    track_t *t = loader_track(d); for (u32 k = 0; (loader_poll() || t->state != TRK_READY || strcmp(t->path, nm[i])) && k < 50000000; k++) {}
    full++; wrong += t->blocks_ready != len[i] || memcmp(t->audio, ref[i], len[i] * ADPCM_BLOCK) || memcmp(t->wave, ref[i] + len[i] * ADPCM_BLOCK, len[i] * 4);
  }
  help_run = 0; while (!help_ended) Sleep(1); while (loader_poll()) {} printf("two threads: %d complete loads, helper worked %u times, %d different from one thread\n", full, helped, wrong); CHECK(!wrong && full > 20 && helped > 100, "loading with a helper"); free(ref[0]); free(ref[1]);
}
#ifndef REAL
// ---- converted copies on the card
static bool cached(int d) { const track_t *t = loader_track(d); int i = look(t->path), n = opened; char p[256]; sx_copy(p, t->path, 256); u8 *a = malloc(t->blocks_ready * ADPCM_BLOCK), *was = fs[i].d; memcpy(a, t->audio, t->blocks_ready * ADPCM_BLOCK); u32 b = t->blocks_ready, f = t->frames, full = fs[i].n; f32 bpm = t->bpm; char ti[64], ar[64]; memcpy(ti, t->title, 64); memcpy(ar, t->artist, 64); (void)n;
  fs[i].d = malloc(full); memcpy(fs[i].d, was, 512); memset(fs[i].d + 512, 0, full - 512); loader_request(d, p); while (loader_poll()) {} // only the head of the music file is there now: the sound can only come from the copy
  bool ok = t->state == TRK_READY && t->blocks_ready == b && t->frames == f && t->bpm == bpm && !memcmp(t->audio, a, b * ADPCM_BLOCK) && !strcmp(t->title, ti) && !strcmp(t->artist, ar); free(fs[i].d); fs[i].d = was; free(a); return ok; }
static void t_keep(void) {
  loader_keep(true); fA = 440; wav(44100, 2, 16, false, false, true, 44100 * 5, tone); track_t *t = load(0, "sdmc:/music/k0.wav"); CHECK(look("sdmc:/3ds/dj3/cache/00.djt") >= 0 && cached(0), "copy is not used");
  mp3(200, 2, true, false); load(1, "sdmc:/music/k1.mp3"); CHECK(cached(1), "copy of an MP3 is not used");
  t->cue[1] = 777; t->bpm = 99; t->beat0 = 5; loader_save_cues(0); while (loader_poll()) {} loader_request(0, "sdmc:/music/k0.wav"); while (loader_poll()) {} CHECK(t->cue[1] == 777 && t->bpm == 99 && t->beat0 == 5, "cue file does not win over the copy");
  // damaged copies, a changed music file, an interrupted copy
  int c = look("sdmc:/3ds/dj3/cache/00.djt"); u32 n = fs[c].n; static const char *const what[4] = { "short", "wrong mark", "empty", "header never written" };
  for (int k = 0; k < 4; k++) { if (k == 0) fs[c].n = n - 1000; else if (k == 1) fs[c].d[210] ^= 1, fs[c].d[208 + 4] ^= 1; else if (k == 2) fs[c].n = 0; else memset(fs[c].d, 0, 512); loader_request(0, "sdmc:/music/k0.wav"); while (loader_poll()) {} CHECK(t->state == TRK_READY && t->frames == 5 * SR && t->audio[5000] && fs[c].n == n && !memcmp(fs[c].d, "DJT1", 4), "copy %s: state %d, %u frames, %u bytes", what[k], t->state, t->frames, fs[c].n); CHECK(cached(0), "not repaired: %s", what[k]); }
  fA = 200; wav(44100, 2, 16, false, false, true, 44100 * 6, tone); t = load(0, "sdmc:/music/k0.wav"); CHECK(t->frames == 6 * SR && cached(0), "changed music file");
  wav(44100, 2, 16, false, false, false, 44100 * 20, tone); put("sdmc:/music/k2.wav", F, Fn); put("sdmc:/music/k3.wav", F, Fn); loader_request(0, "sdmc:/music/k2.wav"); step_until(a_ready, 100000); loader_request(0, "sdmc:/music/k3.wav"); while (loader_poll()) {} loader_request(0, "sdmc:/music/k2.wav"); while (loader_poll()) {} CHECK(t->state == TRK_READY && t->frames == 20 * SR && cached(0), "after an interrupted copy");
  loader_request(0, "sdmc:/music/k2.wav"); loader_request(1, "sdmc:/music/k3.wav"); while (loader_poll()) {} CHECK(cached(0) && cached(1), "both decks");
  free_mb = ~0u; // room unknown: no more than 64 copies
  // 80 tracks in 64 places: the last ones are there, the oldest are gone, and no 65th file appears
  char nm[] = "sdmc:/music/m00.wav"; wav(44100, 1, 16, false, false, false, 9000, tone); for (int i = 0; i < 80; i++) { nm[13] = (char)('0' + i / 10); nm[14] = (char)('0' + i % 10); put(nm, F, Fn); loader_request(i & 1, nm); if (i & 1) while (loader_poll()) {} } CHECK(open_fds == 0, "%d files open", open_fds);
  int have = 0, files = 0; for (int i = 0; i < 80; i++) { nm[13] = (char)('0' + i / 10); nm[14] = (char)('0' + i % 10); int k = 0; for (int f = 0; f < nfs; f++) if (strstr(fs[f].name, "/cache/") && strstr(fs[f].name, ".djt")) { if (!i) files++; if (fs[f].n > 300 && !strcmp((char *)fs[f].d + offsetof(djt_header, title), nm + 12)) k = 1; char tt[4] = { nm[12], nm[13], nm[14], 0 }; if (fs[f].n > 300 && !strcmp((char *)fs[f].d + offsetof(djt_header, title), tt)) k = 1; } have += k; if (i >= 16) CHECK(k, "track %d of 80 has no copy", i); }
  CHECK(files == 64 && have == 64, "%d files, %d tracks of the last 80", files, have);
  free_mb = 5000; // card full in the middle: the track plays, the room is given back, no further attempts
  disk_full = 100000; wav(44100, 2, 16, false, false, false, 44100 * 20, tone); t = load(0, "sdmc:/music/full.wav"); CHECK(t->state == TRK_READY && !t->error[0] && open_fds == 0, "full card"); disk_full = 0; int empty = 0; for (int f = 0; f < nfs; f++) empty += strstr(fs[f].name, "/cache/") && !fs[f].n; CHECK(empty == 1, "%d empty copies after a full card", empty);
  // switched off while a copy is being written (the program ends): file closed, room given back, the copies before stay known
  loader_keep(true); fA = 300; wav(44100, 2, 16, false, false, false, 44100 * 30, tone); put("sdmc:/music/x1.wav", F, Fn); loader_request(0, "sdmc:/music/x1.wav"); while (loader_poll()) {} CHECK(cached(0), "before switching off"); put("sdmc:/music/x2.wav", F, Fn); loader_request(0, "sdmc:/music/x2.wav"); do loader_poll(); while (strcmp(t->path, "sdmc:/music/x2.wav") || t->state != TRK_READY); loader_poll(); CHECK(open_fds == 1, "is not storing"); loader_keep(false); for (int i = 0; i < 3; i++) loader_poll(); CHECK(open_fds == 0, "copy still open"); empty = 0; for (int f = 0; f < nfs; f++) empty += strstr(fs[f].name, "/cache/") && !fs[f].n; CHECK(empty >= 1 && empty <= 2, "%d empty copies after switching off", empty); loader_request(0, "sdmc:/music/x1.wav"); while (loader_poll()) {} CHECK(cached(0), "after switching off");
  loader_keep(false); printf("converted copies: %d files, checks done\n", files);
}
// ---- converting ahead
static void run_idle(const char *what) { int n = 0; while (loader_poll() && n < 3000000) n++; CHECK(n < 3000000, "%s: never idle", what); CHECK(open_fds == 0, "%s: %d files open", what, open_fds); }
static void run_free(int ms) { double t0 = secs(); while (secs() - t0 < ms * .001) loader_poll(); while (loader_poll()) {} }
static bool as_ref(const char *path, const u8 *r, u32 len, u32 frames) { // loads the copy (the music file is blanked behind its head) and compares sound and waveform
  int i = look(path); u8 *was = fs[i].d; fs[i].d = malloc(fs[i].n); memset(fs[i].d, 0, fs[i].n); memcpy(fs[i].d, was, 512); loader_request(0, path); while (loader_poll()) {} free(fs[i].d); fs[i].d = was;
  const track_t *t = loader_track(0); return t->state == TRK_READY && t->blocks_ready == len && t->frames == frames && t->bpm == 128 && t->beat0 == 77 && t->key == 5 && !memcmp(t->audio, r, len * ADPCM_BLOCK) && !memcmp(t->wave, r + len * ADPCM_BLOCK, len * 4); }
static int copies(void) { int n = 0; for (int f = 0; f < nfs; f++) n += strstr(fs[f].name, "/cache/") && strstr(fs[f].name, ".djt") && fs[f].n > 600 && !memcmp(fs[f].d, "DJT1", 4); return n; }
static void no_copies(void) { for (int f = 0; f < nfs; f++) if (strstr(fs[f].name, "/cache/")) fs[f].n = 0; }
static void t_ahead(bool helper) {
  static const char *const nm[5] = { "sdmc:/batch/a.wav", "sdmc:/batch/b.wav", "sdmc:/batch/c.mp3", "sdmc:/batch/d.wav", "sdmc:/batch/e.wav" }; u8 *ref[5]; u32 len[5], fr[5]; const prep_t *p = loader_prep();
  loader_init(4 << 20); loader_keep(false); no_copies(); free_mb = 5000;
  for (int i = 0; i < 5; i++) { fA = 200 + 90 * i; if (i == 2) mp3(500, 2, true, false); else wav(i == 1 ? 48000 : i == 3 ? SR : i == 4 ? 22050 : 44100, 2, 16, false, false, i & 1, (u32)(i == 1 ? 48000 * 25 : 30000 * (i + 5) + 77), tone);
    const track_t *t = load(0, nm[i]); len[i] = t->blocks_ready; fr[i] = t->frames; ref[i] = malloc(len[i] * (ADPCM_BLOCK + 4)); memcpy(ref[i], t->audio, len[i] * ADPCM_BLOCK); memcpy(ref[i] + len[i] * ADPCM_BLOCK, t->wave, len[i] * 4); }
  CHECK(!loader_prepare("sdmc:/batch") && copies() == 0, "switched off, but prepares"); loader_keep(true);
  if (helper) { help_run = 1; help_ended = 0; _beginthread(help_thread, 0, NULL); }
#define WAIT(c) for (double w0 = secs(); !(c) && secs() - w0 < 20;) loader_poll()
#define ALL5(what) for (int i = 0; i < 5; i++) CHECK(as_ref(nm[i], ref[i], len[i], fr[i]), "%s: copy of %s differs from a normal load", what, nm[i])
  // a folder, nothing else going on
  CHECK(loader_prepare("sdmc:/batch"), "refused"); WAIT(p->state == PREP_DONE); while (loader_poll()) {} CHECK(p->done == 5 && p->total == 5 && p->made == 5 && !p->failed && copies() == 5 && open_fds == 0, "folder: %d of %d, %d made, %d failed, %d copies, %d open", p->done, p->total, p->made, p->failed, copies(), open_fds); ALL5("folder");
  loader_prepare("sdmc:/batch"); while (loader_poll()) {} WAIT(p->state == PREP_DONE); CHECK(p->done == 5 && !p->made && copies() == 5, "second time: %d made", p->made);
  // decks load while a folder is being prepared: other files, the very same file, both decks at once
  for (int round = 0; round < 12; round++) { loader_init(4 << 20); no_copies(); loader_prepare("sdmc:/batch"); for (int k = 0; k < round * 3; k++) loader_poll(); int a = round % 5, b = (round * 3 + 1) % 5; loader_request(0, nm[a]); if (round & 1) loader_request(1, nm[b]);
    const track_t *t = loader_track(0), *u = loader_track(1); WAIT(!strcmp(t->path, nm[a]) && t->state == TRK_READY && (!(round & 1) || (!strcmp(u->path, nm[b]) && u->state == TRK_READY))); CHECK(t->blocks_ready == len[a] && !memcmp(t->audio, ref[a], len[a] * ADPCM_BLOCK) && !memcmp(t->wave, ref[a] + len[a] * ADPCM_BLOCK, len[a] * 4), "round %d: deck A", round); if (round & 1) CHECK(u->blocks_ready == len[b] && !memcmp(u->audio, ref[b], len[b] * ADPCM_BLOCK), "round %d: deck B", round);
    WAIT(p->state == PREP_DONE); while (loader_poll()) {} CHECK(copies() == 5 && open_fds == 0, "round %d: %d copies, %d open", round, copies(), open_fds); ALL5("decks at the same time"); }
  // 1, 2, 1: the first track is replaced in the middle, is finished by itself and then comes from its copy
  loader_init(4 << 20); no_copies(); const track_t *t = loader_track(0); loader_request(0, nm[1]); WAIT(!strcmp(t->path, nm[1]) && t->blocks_ready > 1500); CHECK(t->state == TRK_LOADING, "too fast to interrupt"); loader_request(0, nm[0]); WAIT(!strcmp(t->path, nm[0]) && t->state == TRK_READY); run_free(100); CHECK(copies() == 2, "after 1, 2: %d copies", copies()); CHECK(as_ref(nm[1], ref[1], len[1], fr[1]), "1, 2, 1");
  // back to track 1 before it is finished in the background, and an eject instead of a second track
  loader_init(4 << 20); no_copies(); loader_request(0, nm[1]); WAIT(!strcmp(t->path, nm[1]) && t->blocks_ready > 1500); loader_eject(0); WAIT(t->state == TRK_EMPTY); for (int k = 0; k < 12; k++) loader_poll(); loader_request(0, nm[1]); WAIT(!strcmp(t->path, nm[1]) && t->state == TRK_READY); CHECK(t->blocks_ready == len[1] && !memcmp(t->audio, ref[1], len[1] * ADPCM_BLOCK), "back too early"); run_free(100); CHECK(copies() == 1, "back too early: %d copies", copies());
  // stop, a new order, the end of the program in the middle
  for (int k = 0; k < 40; k += 5) { loader_init(4 << 20); loader_keep(true); no_copies(); loader_prepare("sdmc:/batch"); for (int i = 0; i < k; i++) loader_poll(); if (k % 3 == 0) { loader_prepare(NULL); WAIT(p->state == PREP_OFF); while (loader_poll()) {} CHECK(open_fds == 0, "stop: %d files open", open_fds); loader_prepare("sdmc:/batch"); WAIT(p->state == PREP_DONE); while (loader_poll()) {} ALL5("again after a stop"); }
    else { loader_keep(false); double w0 = secs(); while (loader_poll() && secs() - w0 < 5) {} CHECK(!loader_poll() && open_fds == 0 && p->state != PREP_RUN, "end of the program after %d steps: %d files open, state %d", k, open_fds, p->state); loader_keep(true); } }
  // card full while writing; and almost full from the start: a folder stops, an interrupted track may take the place of the oldest copy
  loader_init(4 << 20); no_copies(); disk_full = 400000; loader_prepare("sdmc:/batch"); WAIT(p->state != PREP_RUN && p->state != PREP_OFF); while (loader_poll()) {} CHECK(p->state == PREP_FULL && open_fds == 0, "full card: state %d, %d open", p->state, open_fds); CHECK(!loader_prepare("sdmc:/batch"), "tries again on a full card"); disk_full = 0; loader_keep(true);
  loader_init(4 << 20); no_copies(); loader_prepare("sdmc:/batch"); WAIT(p->state == PREP_DONE); while (loader_poll()) {} put("sdmc:/batch2/z.wav", fs[look(nm[3])].d, fs[look(nm[3])].n); free_mb = 200; loader_prepare("sdmc:/batch2"); WAIT(p->state == PREP_FULL); while (loader_poll()) {} CHECK(p->state == PREP_FULL && copies() == 5 && open_fds == 0, "little room: state %d, %d copies", p->state, copies());
  loader_request(0, "sdmc:/batch2/z.wav"); WAIT(!strcmp(t->path, "sdmc:/batch2/z.wav") && t->state == TRK_READY); while (loader_poll()) {} CHECK(copies() == 5 && as_ref("sdmc:/batch2/z.wav", ref[3], len[3], fr[3]), "little room, deck: %d copies", copies()); free_mb = 5000;
  if (!helper) { // damaged and odd files, more than 16 files, the list's look at a copy, the index of the version before
    char n2[] = "sdmc:/batch3/m00.wav"; wav(44100, 1, 16, false, false, false, 9000, tone); for (int i = 0; i < 40; i++) { n2[14] = (char)('0' + i / 10); n2[15] = (char)('0' + i % 10); put(n2, F, i == 7 ? 3 : i == 20 ? 40 : Fn); } put("sdmc:/batch3/x.djt", F, 100); put("sdmc:/batch3/.y.wav", F, Fn); put("sdmc:/batch3/fake.mp3", F, 0);
    loader_init(4 << 20); no_copies(); loader_prepare("sdmc:/batch3"); WAIT(p->state == PREP_DONE); while (loader_poll()) {} CHECK(p->total == 41 && p->done == 41 && p->made == 38 && p->failed == 3 && copies() == 38 && open_fds == 0, "41 files: %d of %d, %d made, %d failed, %d copies", p->done, p->total, p->made, p->failed, copies());
    djt_header h; u32 q; CHECK(loader_copy("sdmc:/batch3/m05.wav", &h) && h.bpm == 128 && !loader_copy("sdmc:/batch3/m07.wav", &h) && !loader_copy("sdmc:/none.wav", &h), "look at a copy"); CHECK(!strncmp(loader_stored(&q), "sdmc:/batch3/m", 14) && q, "last stored");
    int ix = look("sdmc:/3ds/dj3/cache/index"); u32 now[514], old[130]; CHECK(fs[ix].n == sizeof now, "index has %u bytes", fs[ix].n); memcpy(now, fs[ix].d, sizeof now); memset(old, 0, sizeof old); old[0] = now[0]; old[1] = now[1]; for (int i = 0; i < 10; i++) { old[2 + i] = now[2 + i]; old[66 + i] = now[258 + i]; } char c10[] = "sdmc:/3ds/dj3/cache/10.djt", c0a[] = "sdmc:/3ds/dj3/cache/0A.djt"; put(c10, fs[look(c0a)].d, fs[look(c0a)].n); old[12] = now[12]; old[76] = now[268];
    put("sdmc:/3ds/dj3/cache/index", (const u8 *)old, 520); loader_init(4 << 20); while (loader_poll()) {} int good = 0; for (int i = 0; i < 40; i++) { n2[14] = (char)('0' + i / 10); n2[15] = (char)('0' + i % 10); good += loader_copy(n2, &h); } CHECK(good == 11, "old index: %d of 11 copies found", good); }
  if (helper) { help_run = 0; while (!help_ended) Sleep(1); }
  loader_eject(0); loader_eject(1); while (loader_poll()) {} loader_keep(false); for (int i = 0; i < 5; i++) free(ref[i]); printf("converting ahead%s: checks done\n", helper ? " with a helper" : ""); run_idle("end");
}
static void t_long(void) { // longer than the deck buffer
  track_t *t = loader_track(0); u32 capf = t->cap_blocks * BLK; fA = 300; wav(SR, 1, 8, false, false, false, capf + 5000, tone); load(0, "long.wav"); CHECK(t->state == TRK_READY && t->frames == capf && t->error[0], "too long: %d %u", t->state, t->frames);
  wav(SR * 2, 1, 8, false, false, false, capf * 2 + 9000, tone); load(0, "long2.wav"); CHECK(t->state == TRK_READY && t->frames == capf && t->error[0], "too long, resampled: %d %u", t->state, t->frames); CHECK(guards(), "write outside a buffer"); wav(SR, 1, 8, false, false, false, capf, tone); load(0, "exact.wav"); CHECK(t->state == TRK_READY && t->frames == capf && !t->error[0], "fits exactly, but: %u '%s'", t->frames, t->error); wav(SR, 1, 8, false, false, false, capf + 5000, tone); load(0, "long.wav"); printf("too long track: cut at the buffer's end, note '%s'\n", t->error);
}
static void t_lib(void) {
  static lib_entry e[20]; int n = lib_scan("sdmc:/", e, 20); static const char *w[] = { "alpha", "Zed", "a.wav", "b.MP3", "C.djt", "caf\xC3\xA9.mp3" };
  CHECK(n == 6, "root: %d entries", n); for (int i = 0; i < 6 && i < n; i++) CHECK(!strcmp(e[i].name, w[i]) && e[i].is_dir == (i < 2), "entry %d is %s", i, e[i].name); CHECK(!strcmp(e[2].path, "sdmc:/a.wav"), "path %s", e[2].path);
  n = lib_scan("sdmc:/music/x/", e, 20); CHECK(n == 7 && !strcmp(e[0].name, "..") && !strcmp(e[0].path, "sdmc:/music") && !strcmp(e[3].path, "sdmc:/music/x/a.wav"), "folder: %s %s", e[0].path, e[3].path);
  lib_scan("sdmc:/music", e, 20); CHECK(!strcmp(e[0].path, "sdmc:/"), "up: %s", e[0].path); n = lib_scan("sdmc:/music", e, 3); CHECK(n == 3, "max"); n = lib_scan("sdmc:/", e, 0); CHECK(n == 0, "max 0"); puts("library scan ok");
}
#endif
int main(int argc, char **argv) {
  bool ahead = argc > 1 && !strcmp(argv[1], "ahead"); (void)ahead; // a part of its own, so that both can run at the same time
#if defined REAL || defined REALMATH
  static u8 mem[16 << 20]; arena_init(mem, sizeof mem);
#endif
  loader_init(4 << 20); if (nal) printf("fixed memory per deck without analysis and mp3 state: %u bytes\n", al[0].n); else printf("analysis state %u, mp3 state %u bytes per deck\n", ana_state_size(), mp3_state_size()); track_t *t = loader_track(0); CHECK(t->state == TRK_EMPTY && !loader_poll(), "start"); double t0 = secs();
#ifdef REAL
  mp3(2000, 1, true, false); double t1 = secs(); t = load(1, "x.mp3"); CHECK(t->state == TRK_READY && t->frames == (u32)((u64)(2000 * 1152 - ENC - 1200) * SR / 44100), "real mp3: %d '%s' %u", t->state, t->error, t->frames);
  printf("real decoder: 2000 frames (52 s), title '%s', bpm %.1f, %.0f ns per output frame on this PC\n", t->title, (double)t->bpm, (secs() - t1) * 1e9 / t->frames);
  mp3(60, 0, false, true); t = load(1, "x.mp3"); CHECK(t->state == TRK_READY && t->frames == (u32)((u64)60 * 1152 * SR / 44100), "real mp3 with junk: %u", t->frames);
  t_lame(); t_cancel(); t_help();
#else
  if (ahead) { t_ahead(false); t_ahead(true); printf("%s, %d failures, %.1f s\n", bad ? "FAILED" : "PASSED", bad, secs() - t0); return bad != 0; }
  t_adpcm(); t_fetch(); t_review(); t_formats(); t_cues(); t_lib(); t_long(); t_cancel(); t_resample(); t_keep(); t_help();
#endif
  t_fuzz();
  printf("%s, %d failures, %.1f s\n", bad ? "FAILED" : "PASSED", bad, secs() - t0); return bad != 0;
}
