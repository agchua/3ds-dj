// The whole player without a console: all real modules, files on disk, loader and audio in threads of their own, a scripted DJ session.
//   python tests/run_all.py all        builds and runs it (and `python tests/run_all.py` runs every other test before it)
// The script (main thread) hands out blocks: the audio thread renders up to the block it is told, then waits, so every command arrives at a known block while the
// loader thread runs freely. The part "chaos" lets go of that: commands and touches arrive whenever they like. Checks use the true beat times of tests/song.h.
#include "../platform/host/host.h"
#include "../bridge/decode.h"
#include "seq.h"
#include "sampler.h"
#include "song.h"
#include "spy.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define WIN32_LEAN_AND_MEAN
#ifdef _WIN32
#include <windows.h>
typedef HANDLE thr;
static thr spawn(DWORD (WINAPI *f)(void *)) { return CreateThread(NULL, 1 << 20, f, NULL, 0, NULL); }
typedef HANDLE ev_t; static void ev_init(ev_t *e) { *e = CreateEventA(NULL, FALSE, FALSE, NULL); } static void ev_set(ev_t *e) { SetEvent(*e); } static void ev_wait(ev_t *e, int ms) { WaitForSingleObject(*e, (DWORD)ms); }
#define THREAD(n) static DWORD WINAPI n(void *arg_)
#else
#include <pthread.h>
#include <time.h>
typedef pthread_t thr;
static thr spawn(void *(*f)(void *)) { pthread_t t; pthread_create(&t, NULL, f, NULL); return t; }
typedef struct { pthread_mutex_t m; pthread_cond_t c; bool on; } ev_t; static void ev_init(ev_t *e) { pthread_mutex_init(&e->m, NULL); pthread_cond_init(&e->c, NULL); e->on = false; }
static void ev_set(ev_t *e) { pthread_mutex_lock(&e->m); e->on = true; pthread_cond_signal(&e->c); pthread_mutex_unlock(&e->m); }
static void ev_wait(ev_t *e, int ms) { struct timespec t; clock_gettime(CLOCK_REALTIME, &t); t.tv_nsec += ms * 1000000L; t.tv_sec += t.tv_nsec / 1000000000; t.tv_nsec %= 1000000000; pthread_mutex_lock(&e->m); while (!e->on && !pthread_cond_timedwait(&e->c, &e->m, &t)) {} e->on = false; pthread_mutex_unlock(&e->m); }
#define THREAD(n) static void *n(void *arg_)
#endif
void app_init(void);
#define MAXB 125000                   // blocks of capture, 16 minutes
#define SD "build/sd"
typedef struct { double beat, pos[2]; f32 bpm, dspeed[2], dbpm[2]; u8 play[2], outmode, rec, voices, limited; u16 pad_on, pad_full; u32 rec_frames, ns, xruns; i32 bar; } log_t;
static log_t *lg; static i16 *cap, *mas; static volatile u32 done, goal, ticks; static volatile bool quit, freerun; static u32 slow_waits; static ev_t e_go, e_done, e_load, e_tick; // wake the audio thread, the script, the loader thread; a loader round is over
static u32 (*part_ns)[SP_N]; static eng_view v; static int fails, passes; static u8 *arena; static char what[80] = "start";
static struct { u32 at; char name[40]; } sec[64]; static int nsec; static u32 rec_at = 0xFFFFFFFFu;

static void check(bool ok, const char *f, ...) { va_list a; va_start(a, f); printf(ok ? "  ok   " : "  FAIL "); vprintf(f, a); puts(""); va_end(a); if (ok) passes++; else fails++; fflush(stdout); }
u64 spy_ns(void) {
#ifdef _WIN32
  static LARGE_INTEGER f; LARGE_INTEGER t; if (!f.QuadPart) QueryPerformanceFrequency(&f); QueryPerformanceCounter(&t); return (u64)((double)t.QuadPart * 1e9 / (double)f.QuadPart);
#else
  struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (u64)t.tv_sec * 1000000000u + (u64)t.tv_nsec;
#endif
}

// ------------------------------------------------------------------ threads
THREAD(audio_main) {
  (void)arg_; static eng_view w; u32 seen = 0, last = 0;
  while (!quit) {
    if (done >= MAXB - 1 || (!freerun && done >= goal)) { ev_set(&e_done); ev_wait(&e_go, 2); continue; }
    if (ticks != seen) { seen = ticks; last = done; }
    else if (done - last > 8) { u64 t = hal_us(); while (ticks == seen && hal_us() - t < 50000) { ev_set(&e_load); ev_wait(&e_tick, 2); } slow_waits++; } // this renders far faster than real time: the loader gets a turn at least every 8 blocks (62 ms of sound)
    u32 b = done; hal_dmb(); memset(spy.now, 0, sizeof spy.now); spy.mas = mas + b * BLK * 2; spy.blocks = b;
    u64 t = spy_ns(); eng_render(cap + b * BLK * 2, BLK); u32 ns = (u32)(spy_ns() - t);
    eng_read(&w); log_t *g = &lg[b]; g->beat = w.beat; g->bar = (i32)w.bar; g->bpm = w.bpm; g->outmode = w.outmode; g->rec = w.recording; g->voices = w.voices; g->pad_on = w.pad_on; g->pad_full = w.pad_full; g->rec_frames = w.rec_frames; g->ns = ns; g->xruns = w.xruns; g->limited = w.limiter_gain < 1;
    for (int d = 0; d < 2; d++) { g->pos[d] = w.d[d].pos; g->dspeed[d] = w.d[d].speed; g->dbpm[d] = w.d[d].bpm; g->play[d] = w.d[d].playing; }
    memcpy(part_ns[b], spy.now, sizeof spy.now); hal_dmb(); done = b + 1; if (b % 2 == 0) ev_set(&e_done);
  }
  return 0;
}
THREAD(loader_main) { (void)arg_; while (!quit) { bool a = loader_poll(), b = eng_background(); ticks++; ev_set(&e_tick); if (!(a || b)) ev_wait(&e_load, 2); } return 0; }
static u32 mic_clock(void) { return done * BLK; }

// ------------------------------------------------------------------ script helpers
static struct { u32 frames; double beat, pos[2]; } *vw; static int nvw; static u32 views, vbad; static double vbeat; static i16 tp[TAP_N * 2];
static bool fin(f32 x) { return x > -1e9f && x < 1e9f; }
static void look_view(void) {
  eng_read(&v); views++; bool ok = v.bar == (u32)(i32)(v.beat * .25) && v.rec_frames % BLK == 0 && fin(v.bpm) && fin(v.cpu) && fin(v.peak_l) && fin(v.peak_r) && fin(v.limiter_gain) && v.beat >= vbeat && v.master <= 2 && v.voices <= 60;
  for (int c = 0; c < NCH; c++) { ok &= fin(v.level[c]); for (int p = 0; p < P_COUNT; p++) ok &= v.param[c][p] >= 0 && v.param[c][p] <= 4; }
  for (int d = 0; d < 2; d++) ok &= fin(v.d[d].beat) && fin(v.d[d].bpm) && fin(v.d[d].speed) && fin(v.d[d].level) && v.d[d].loop_b >= v.d[d].loop_a && v.d[d].pos > -4. * SR && v.d[d].pos < 1e8;
  if (!ok) vbad++;
  vbeat = v.beat;
  if (v.recording && v.rec_frames && nvw < 100000) { vw[nvw].frames = v.rec_frames; vw[nvw].beat = v.beat; vw[nvw].pos[0] = v.d[0].pos; vw[nvw++].pos[1] = v.d[1].pos; }
  if (views % 16 == 0) eng_tap(tp);
}
static void go(u32 blocks) { goal += blocks; ev_set(&e_go); while (done < goal) { look_view(); ev_wait(&e_done, 2); } look_view(); }
static void secs(double s) { go((u32)(s * SR / BLK + .5)); }
static void beats(double b) { secs(b * 60 / (v.bpm > 20 ? (double)v.bpm : 120)); }
#define C eng_cmd
static void par(int ch, int p, f32 x) { C(C_PARAM, ch, p, x); }
static void slide(int ch, int p, f32 a, f32 b, double nbeats) { int n = (int)(nbeats * 60 / (double)v.bpm * SR / BLK / 4); for (int i = 1; i <= n; i++) { par(ch, p, a + (b - a) * (f32)i / (f32)n); go(4); } }
static void begin(const char *s) { snprintf(what, sizeof what, "%s", s); sec[nsec].at = goal; snprintf(sec[nsec++].name, 40, "%s", s); printf("%s  (at %.1f s)\n", s, goal * (double)BLK / SR); fflush(stdout); }
static bool wait_state(int d, int state, double limit) { double t = 0; for (; loader_track(d)->state != state && t < limit; t += .125) secs(.125); return loader_track(d)->state == state; }
static struct { u32 a, b; char why[40]; } loud[64]; static int nloud; // places where hard edges are intended
static void rough(const char *why) { loud[nloud].a = goal; loud[nloud].b = 0xFFFFFFFFu; snprintf(loud[nloud].why, 40, "%s", why); }
static void smooth(void) { loud[nloud++].b = goal; }

// ------------------------------------------------------------------ truth
static const song_t *on[2]; // what the script put on the decks
static const song_t *song_of(int d) { const char *p = loader_track(d)->path; for (int i = 0; i < NSONG; i++) if (strstr(p, SONG[i].file)) return &SONG[i]; return NULL; }
static double tbeat(const song_t *s, double pos) { return (pos / SR - s->b0) * s->bpm / 60; }
static double wrap(double x) { return x - floor(x + .5); }
static double phase_ms(u32 b, const song_t *x, const song_t *y) { return wrap(tbeat(x, lg[b].pos[0]) - tbeat(y, lg[b].pos[1])) * 60000 / (double)lg[b].bpm; } // how far deck A's true beat is ahead of deck B's
static double worst_phase(u32 a, u32 b) { double w = 0; for (u32 i = a; i < b; i++) if (lg[i].play[0] && lg[i].play[1]) w = fmax(w, fabs(phase_ms(i, on[0], on[1]))); return w; }
static double clock_ms(u32 a, u32 b, int d) { double w = 0; for (u32 i = a; i < b; i++) w = fmax(w, fabs(wrap(lg[i].beat - tbeat(on[d], lg[i].pos[d]))) * 60000 / (double)lg[i].bpm); return w; }
static double mono(const i16 *x, i64 f) { return f < 0 || f >= (i64)MAXB * BLK ? 0 : (x[f * 2] + x[f * 2 + 1]) * (.5 / 32768); }
static double gap_ms(u32 a, u32 b, u32 *where) { int run = 0, best = 0; for (i64 f = (i64)a * BLK; f < (i64)b * BLK; f++) { if (abs(mas[f * 2]) < 16 && abs(mas[f * 2 + 1]) < 16) { if (++run > best) { best = run; if (where) *where = (u32)f; } } else run = 0; } return best * 1000. / SR; }
static double low_level(u32 a, u32 b) { double y1 = 0, y2 = 0, e = 0; const double k = 1 - exp(-2 * M_PI * 90 / SR); for (i64 f = (i64)a * BLK; f < (i64)b * BLK; f++) { y1 += k * (mono(mas, f) - y1); y2 += k * (y1 - y2); e += y2 * y2; } return 10 * log10(e / ((b - a) * (double)BLK) + 1e-12); }
static double level(const i16 *x, u32 a, u32 b, int c) { double e = 0; for (i64 f = (i64)a * BLK; f < (i64)b * BLK; f++) { double y = x[f * 2 + c] / 32768.; e += y * y; } return 10 * log10(e / ((b - a) * (double)BLK) + 1e-12); }
// sound against position: the kick of deck d, found in the master by comparing with the known kick at the deck's speed. Returns the mean delay in ms, *spread the largest distance from it
static double kick_delay(u32 a, u32 b, int d, bool keylock, double *spread, int *hits, double *bpm) {
  const song_t *s = on[d]; double sum = 0, lo = 1e9, hi = -1e9, sx = 0, sy = 0, sxx = 0, sxy = 0; int n = 0; enum { W = 700, R = 330 };
  for (u32 i = a; i + 4 < b; i++) {
    double p = tbeat(s, lg[i].pos[d]), q = tbeat(s, lg[i + 1].pos[d]); if (floor(p) == floor(q)) continue;
    double at = (i + 1 + (floor(q) - p) / (q - p)) * BLK, sp = keylock ? 1 : (double)lg[i].dspeed[d], best = -1e9, c[2 * R + 1]; int bk = 0; i64 f0 = (i64)floor(at);
    for (int k = -R; k <= R; k++) { double z = 0; for (int j = 0; j < W; j++) z += s_kick(j / (double)SR * sp) * mono(mas, f0 + j + k); c[k + R] = z; if (z > best) best = z, bk = k; }
    double x = bk; if (bk > -R && bk < R) { double l = c[bk + R - 1], m = c[bk + R], r = c[bk + R + 1]; x += .5 * (l - r) / (l - 2 * m + r); }
    double t = (double)f0 + x, ms = (t - at) * 1000 / SR; sum += ms; lo = fmin(lo, ms); hi = fmax(hi, ms); double u = floor(q); sx += u; sy += t; sxx += u * u; sxy += u * t; n++;
  }
  *hits = n; if (!n) return 1e9;
  double m = sum / n; *spread = fmax(hi - m, m - lo); if (bpm) *bpm = 60. * SR / ((n * sxy - sx * sy) / (n * sxx - sx * sx)); return m;
}
// a click: the second difference stands far above its surroundings. Returns the number, prints the first few
static bool intended(u32 b) { for (int i = 0; i < nloud; i++) if (b >= loud[i].a && b <= loud[i].b + 1) return true; return false; }
static const char *name_at(u32 b) { const char *n = ""; for (int i = 0; i < nsec; i++) if (sec[i].at <= b) n = sec[i].name; return n; }
static int clicks(const i16 *x, i64 a, i64 b, bool skip, f32 *top, bool print) {
  int n = 0; double e = 0; enum { H = 256 }; *top = 0; i64 last = -10000; static f32 q[H * 2 + 1]; int at = 0; memset(q, 0, sizeof q);
  for (i64 f = a + 2; f < b; f++) { // q: ring of |d2|^2 around the frame in the middle
    double d = mono(x, f) - 2 * mono(x, f - 1) + mono(x, f - 2); f32 y = (f32)(d * d); e += (double)y - (double)q[at]; q[at] = y; at = (at + 1) % (H * 2 + 1);
    f32 m = q[(at + H) % (H * 2 + 1)]; i64 c = f - H; double close_ = 0; if (m < 4e-4f || c < a + 2) continue; // under 0.02: nobody hears it
    if (skip && intended((u32)(c / BLK))) continue;
    for (int k = -6; k <= 6; k++) close_ += (double)q[(at + H + k + H * 2 + 1) % (H * 2 + 1)];
    double rms2 = fmax((e - close_) / (H * 2 - 12), 1e-9); f32 r = (f32)sqrt((double)m / rms2); if (r > *top) *top = r;
    if (r > 9 && c - last > 500) { last = c; if (print && n < 12) printf("       click at %.4f s (%s), step %.3f, %.0f times its surroundings\n", c / (double)SR, name_at((u32)(c / BLK)), sqrt((double)m), (double)r); n++; }
  }
  return n;
}

// ------------------------------------------------------------------ files
static void put(u8 *p, u32 x, int n) { while (n--) *p++ = (u8)x, x >>= 8; }
static bool wav_write(const char *name, u32 rate, int ch, const i16 *x, u32 frames) {
  FILE *f = fopen(name, "wb"); if (!f) return false; u8 h[44]; u32 n = frames * (u32)ch * 2; memcpy(h, "RIFF....WAVEfmt ", 16); put(h + 4, n + 36, 4); put(h + 16, 16, 4); put(h + 20, 1, 2); put(h + 22, (u32)ch, 2); put(h + 24, rate, 4); put(h + 28, rate * (u32)ch * 2, 4); put(h + 32, (u32)ch * 2, 2); put(h + 34, 16, 2); memcpy(h + 36, "data", 4); put(h + 40, n, 4);
  bool ok = fwrite(h, 44, 1, f) == 1 && fwrite(x, 1, n, f) == n; return !fclose(f) && ok;
}
static i16 to16(double x) { x = floor(x * 32767 + .5); return (i16)(x > 32767 ? 32767 : x < -32768 ? -32768 : x); }
static bool exists(const char *p) { FILE *f = fopen(p, "rb"); if (f) fclose(f); return f != NULL; }
static bool have_mp3;
static void make_files(void) { // kept between runs: only made when missing (delete build/sd to make them again)
  const char *dirs[] = { "build", SD, SD "/music", SD "/3ds", SD "/3ds/dj3", SD "/3ds/dj3/rec", SD "/3ds/dj3/samples", SD "/3ds/dj3/samples/rec" };
  for (int i = 0; i < 8; i++) {
#ifdef _WIN32
    CreateDirectoryA(dirs[i], NULL);
#else
    char c[200]; snprintf(c, sizeof c, "mkdir -p %s", dirs[i]); if (system(c)) return;
#endif
  }
  char p[300], q[900]; for (int i = 0; i < NSONG; i++) { snprintf(p, sizeof p, SD "/music/%s.cue3", SONG[i].file); remove(p); }
  for (int i = 1; i < 20; i++) { snprintf(p, sizeof p, SD "/3ds/dj3/rec/mix%03d.wav", i); remove(p); snprintf(p, sizeof p, SD "/3ds/dj3/samples/rec/%02d.wav", i); remove(p); }
  remove(SD "/3ds/dj3/ui.cfg"); u64 t = hal_us(); int made = 0;
  for (int i = 0; i < NSONG; i++) {
    const song_t *s = &SONG[i]; snprintf(p, sizeof p, SD "/music/%s", s->file); bool mp3 = strstr(p, ".mp3") != NULL; if (exists(p)) { have_mp3 |= mp3; continue; }
    u32 n = (u32)(song_len(s) * s->rate); i16 *x = malloc(((size_t)n + BLK) * 4); memset(x, 0, ((size_t)n + BLK) * 4); for (u32 k = 0; k < n; k++) { double l, r; song_at(s, k / (double)s->rate, &l, &r); x[k * 2] = to16(l); x[k * 2 + 1] = to16(r); } made++;
    if (strstr(p, ".wav")) wav_write(p, (u32)s->rate, 2, x, n);
    else if (mp3) {
      wav_write("build/ta.wav", (u32)s->rate, 2, x, n); const char *h = getenv("USERPROFILE"), *ff = getenv("FFMPEG"); if (ff) snprintf(q, sizeof q, "\"\"%s\"", ff); else snprintf(q, sizeof q, "\"\"%s/.stacher/ffmpeg.exe\"", h ? h : ".");
      size_t k = strlen(q); snprintf(q + k, sizeof q - k, " -v error -y -threads 1 -i build/ta.wav -c:a libmp3lame -b:a 192k %s\"", p); have_mp3 = !system(q) && exists(p); remove("build/ta.wav");
    } else { // .djt, with the same steps as tools/djprep.c
      u32 bl = (n + BLK - 1) / BLK; void *an = malloc(ana_state_size()); ana_init(an); adpcm_state st[2] = { { 0, 0 }, { 0, 0 } }; u8 *au = malloc((size_t)bl * ADPCM_BLOCK); wave_pt *w = malloc((size_t)bl * sizeof *w);
      for (u32 b = 0; b < bl; b++) { ana_block(an, x + b * BLK * 2, &w[b]); adpcm_encode(st, x + b * BLK * 2, au + b * ADPCM_BLOCK); }
      djt_header d = { .magic = DJT_MAGIC, .version = 1, .header_bytes = sizeof d, .rate = SR, .frames = n, .blocks = bl, .wave_off = sizeof d, .audio_off = (u32)(sizeof d + bl * sizeof *w) }; ana_finish(an, n, &d.bpm, &d.beat0, &d.key, &d.energy, &d.gain);
      for (int c = 0; c < 8; c++) d.cue[c] = NO_CUE;
      snprintf(d.title, 64, "%s", s->title); snprintf(d.artist, 64, "Test"); FILE *f = fopen(p, "wb"); if (f) { fwrite(&d, sizeof d, 1, f); fwrite(w, sizeof *w, bl, f); fwrite(au, ADPCM_BLOCK, bl, f); fclose(f); }
      free(an); free(au); free(w);
    }
    free(x);
  }
  { u32 n = SR * 7 / 2; i16 *x = malloc((size_t)n * 2); for (u32 k = 0; k < n; k++) { double z = k / (double)SR - .6; x[k] = to16(.18 * s_env(z, .01, 1.5) * (sin(2 * M_PI * 440 * z) + .2 * sin(2 * M_PI * 880 * z)) + .004); } wav_write("build/mic.wav", SR, 1, x, n); free(x); } // quiet, with an offset and silence around it
  if (made) printf("%d tracks made in %.1f s\n", made, (double)(hal_us() - t) * 1e-6);
}
static void load(int d, int song) { char p[200]; snprintf(p, sizeof p, "sdmc:/music/%s", SONG[song].file); u32 g = loader_track(d)->generation; loader_request(d, p); on[d] = &SONG[song]; for (int i = 0; i < 400 && loader_track(d)->generation == g; i++) go(1); }
static void check_track(int d) {
  const track_t *t = loader_track(d); const song_t *s = on[d]; double e = wrap(tbeat(s, t->beat0)) * 60000 / s->bpm; long n = lround(tbeat(s, t->beat0)); int rel = s->key > 11 ? (s->key - 12 + 3) % 12 : (s->key + 9) % 12 + 12; // the relative key has the same notes, analyze.c cannot always tell them apart
  check(t->state == TRK_READY && fabs((double)t->bpm - s->bpm) < .02 && fabs(e) < 3 && (t->key == s->key || t->key == rel) && !(n & 3) && labs((long)t->frames - (long)(song_len(s) * SR)) < 3,
    "%s: state %d, %.3f bpm (true %.0f), first beat %+.2f ms off, bar start %s, key %d (true %d%s), %u frames %s", s->file, t->state, (double)t->bpm, s->bpm, e, n & 3 ? "WRONG" : "right", t->key, s->key, t->key == rel ? ", this is the relative one" : "", t->frames, t->error);
}

// ------------------------------------------------------------------ the session
static int cmp32(const void *a, const void *b) { u32 x = *(const u32 *)a, y = *(const u32 *)b; return x < y ? -1 : x > y; }
#include "test_all_session.h"
int main(int c, char **a) {
  setvbuf(stdout, NULL, _IONBF, 0); bool quick = c > 1 && !strcmp(a[1], "quick");
  lg = calloc(MAXB, sizeof *lg); cap = calloc((size_t)MAXB * BLK, 4); mas = calloc((size_t)MAXB * BLK, 4); part_ns = calloc(MAXB, sizeof *part_ns); vw = calloc(100000, sizeof *vw); arena = malloc(40u << 20);
  if (!lg || !cap || !mas || !part_ns || !vw || !arena) return puts("out of memory on this PC"), 1;
  memset(arena, 0xA5, 40u << 20); arena_init(arena, 40u << 20); host_init(SD, NULL); make_files(); host_init(SD, "build/mic.wav"); host_mic_clock = mic_clock;
  u64 t = hal_us(); app_init();
  printf("arena: 40.000 MB, %.3f MB used, %.3f MB left after app_init (%.2f s on this PC). Each deck holds %.0f s\n", 40 - arena_left() / 1048576., arena_left() / 1048576., (double)(hal_us() - t) * 1e-6, loader_track(0)->cap_blocks * (double)BLK / SR);
  if (!have_mp3) puts("NOTE: no ffmpeg here, so the MP3 track is missing and the WAV track is used in its place");
  ev_init(&e_go); ev_init(&e_done); ev_init(&e_load); ev_init(&e_tick); thr h1 = spawn(audio_main), h2 = spawn(loader_main); t = hal_us(); session(quick);
  double wall = (double)(hal_us() - t) * 1e-6; quit = true;
#ifdef _WIN32
  WaitForSingleObject(h1, 5000); WaitForSingleObject(h2, 5000);
#else
  pthread_join(h1, NULL); pthread_join(h2, NULL);
#endif
  report(); printf("%.0f s of sound in %.1f s, the audio thread waited %u times for the loader thread\n%s: %d checks passed, %d failed\n", done * (double)BLK / SR, wall, slow_waits, fails ? "FAILED" : "all passed", passes, fails); return fails ? 1 : 0;
}
