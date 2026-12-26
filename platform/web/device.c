// The whole player in the browser (wasm32-freestanding): the same core/ as on the console, with a file system in memory and generated music.
#include "../demo/demo.h"
#include "viz.h"
#define X(n) __attribute__((export_name(#n)))
__attribute__((import_module("env"), import_name("now"))) extern double js_now(void); // microseconds
void app_init(void);
#define PG 65536u
#define NF 64
typedef struct { char path[160]; u8 *pg[1024]; u32 size; u8 used, dir, song; } file_t;
static file_t F[NF]; static u8 mem[60u << 20] __attribute__((aligned(16))); static u16 fbT[96000], fbB[76800]; static u8 rgba[2][384000]; static i16 out[16384 * 2]; static u8 xfer[PG]; static eng_view V; static u32 fr; static input_t in;
static int find(const char *p) { for (int i = 0; i < NF; i++) if (F[i].used && !sx_cmp_nocase(F[i].path, p)) return i; return -1; }
static int make(const char *p, int dir) { int i = find(p); if (i >= 0) return i; for (i = 0; i < NF; i++) if (!F[i].used) { F[i].used = 1; F[i].dir = (u8)dir; F[i].size = 0; F[i].song = 0; sx_copy(F[i].path, p, 160); return i; } return -1; }
int hal_open(const char *p, int w) { int i = find(p); if (i >= 0 && F[i].dir) return -1; if (i < 0) { if (!w) return -1; i = make(p, 0); } if (w == 1 && i >= 0) F[i].size = 0; return i; }
static u8 *page(file_t *f, u32 k) { if (k >= 1024) return NULL; if (!f->pg[k]) { size_t q = __builtin_wasm_memory_grow(0, 1); if (q == (size_t)-1) return NULL; f->pg[k] = (u8 *)(q * PG); } return f->pg[k]; }
static const struct { const char *path; f32 bpm; int tr; u32 seed, secs; } SONG[3] = { { "sdmc:/music/Low Tide.wav", 124, 0, 76, 124 }, { "sdmc:/music/Night Shift.wav", 126, -5, 77, 122 }, { "sdmc:/music/Paper Lanterns.wav", 118, 5, 78, 130 } };
static char addp[160]; static u32 done[3]; static int cur = -1; // a song is generated as it is read, one after the other
i32 hal_write(int fd, u32 off, const void *b, u32 n) { if (fd < 0 || fd >= NF || !F[fd].used) return -1; file_t *f = &F[fd]; const u8 *s = b; u32 left = n; while (left) { u8 *p = page(f, off / PG); u32 k = PG - off % PG; if (!p) return -1; if (k > left) k = left; memcpy(p + off % PG, s, k); s += k; off += k; left -= k; } if (off > f->size) f->size = off; return (i32)n; }
static void song_fill(int i, u32 end) { file_t *f = &F[i]; int s = f->song - 1; if (cur != s) { if (cur >= 0) demo_keep(cur); if (done[s]) demo_back(s); else demo_song(SONG[s].bpm, SONG[s].tr, SONG[s].seed); cur = s; } u32 want = end > 44 ? (end - 44 + 3) / 4 : 0, all = SONG[s].secs * SR; if (want > all) want = all; u32 sz = f->size; while (done[s] < want) { u32 n = 4096; if (n > all - done[s]) n = all - done[s]; demo_make(done[s] + n); const i16 *r = demo_ring(); hal_write(i, 44 + done[s] * 4, r + (done[s] & 262143) * 2, n * 4); done[s] += n; } if (done[s] == all) f->song = 0; f->size = sz; }
i32 hal_read(int fd, u32 off, void *b, u32 n) { if (fd < 0 || fd >= NF || !F[fd].used) return -1; file_t *f = &F[fd]; if (off >= f->size) return 0; if (n > f->size - off) n = f->size - off; if (f->song) song_fill(fd, off + n); u8 *d = b; u32 left = n; while (left) { u8 *p = page(f, off / PG); u32 k = PG - off % PG; if (!p) return -1; if (k > left) k = left; memcpy(d, p + off % PG, k); d += k; off += k; left -= k; } return (i32)n; }
u32 hal_size(int fd) { return fd >= 0 && fd < NF ? F[fd].size : 0; }
void hal_close(int fd) { (void)fd; }
u32 hal_free_mb(void) { return 0xFFFFFFFFu; }
int hal_mkdir(const char *p) { return make(p, 1) < 0 ? -1 : 0; }
int hal_list(const char *dir, void (*cb)(void *, const char *, bool, u32), void *ctx) { u32 n = (u32)strlen(dir); while (n && dir[n - 1] == '/') n--; int c = 0; for (int i = 0; i < NF; i++) if (F[i].used && !memcmp(F[i].path, dir, n) && F[i].path[n] == '/' && F[i].path[n + 1]) { const char *q = F[i].path + n + 1; bool sub = false; for (const char *z = q; *z; z++) if (*z == '/') sub = true; if (!sub) { cb(ctx, q, F[i].dir, F[i].size); c++; } } return c || find(dir) >= 0 || dir[n ? n - 1 : 0] == ':' ? 0 : -1; }
u64 hal_us(void) { return (u64)js_now(); }
void hal_dmb(void) {}
int hal_mic_start(void) { return -1; } void hal_mic_stop(void) {} int hal_mic_read(i16 *o, int m) { (void)o; (void)m; return 0; }
int hal_apps(hal_app *o, int m) { (void)o; (void)m; return 0; } bool hal_app_launch(u64 id) { (void)id; return false; } void hal_power(int w) { (void)w; } int hal_battery(void) { return 87; } bool hal_is_n3ds(void) { return false; }
static void conv(const u16 *fb, int w, u8 *to) { for (int x = 0; x < w; x++) { const u16 *c = fb + x * 240 + 239; u8 *p = to + x * 4; for (int y = 0; y < 240; y++, p += w * 4) { u16 q = *c--; p[0] = (u8)((q >> 11) * 255 / 31); p[1] = (u8)((q >> 5 & 63) * 255 / 63); p[2] = (u8)((q & 31) * 255 / 31); p[3] = 255; } } }
X(init) void d_init(void) { arena_init(mem, sizeof mem); hal_mkdir("sdmc:/music"); for (int i = 0; i < 3; i++) { int k = make(SONG[i].path, 0); u32 by = SONG[i].secs * SR * 4, h[11] = { 0x46464952, by + 36, 0x45564157, 0x20746D66, 16, 0x00020001, SR, SR * 4, 0x00100004, 0x61746164, by }; hal_write(k, 0, h, 44); F[k].size = by + 44; F[k].song = (u8)(i + 1); } app_init(); }
X(load) void d_load(int d, int song) { loader_request(d, SONG[song].path); }
X(open) void d_open(int d, int z) { (void)z; loader_request(d, addp); }
X(cmd) void d_cmd(int op, int a, int b, double f) { eng_cmd(op, a, b, (f32)f); }
X(state) int d_state(int d) { return loader_track(d)->state; }
X(pos) double d_pos(int d) { eng_read(&V); return V.d[d].pos; }
X(audio) const i16 *d_audio(int n) { eng_render(out, n & ~(BLK - 1)); return out; }
X(work) int d_work(void) { bool a = loader_poll(), b = eng_background(); return a || b; }
X(buf) u8 *d_buf(void) { return xfer; }
X(add) int d_add(u32 off, u32 n, int first) { static int fd; char *p = addp; if (first) { sx_copy(p, "sdmc:/music/", 160); sx_copy(p + 12, (const char *)xfer, 148); fd = hal_open(p, 1); return fd; } return hal_write(fd, off, xfer, n); } // own music: name first, then the bytes
X(key) void d_key(u32 held, int cx, int cy, int touch, int tx, int ty) { in.held = held; in.cx = (i16)cx; in.cy = (i16)cy; in.touch = touch; in.tx = (i16)tx; in.ty = (i16)ty; }
X(frame) void d_frame(void) { in.us = hal_us(); in.slider3d = 0; ui_input(&in); surf_t T = { fbT, 400, 240 }, B = { fbB, 320, 240 }; ui_draw(&B); eng_read(&V); viz_draw(&T, NULL, &V, ui_viz_mode(), 0, fr++, in.us); conv(fbT, 400, rgba[0]); conv(fbB, 320, rgba[1]); }
X(top) u8 *d_top(void) { return rgba[0]; } X(bottom) u8 *d_bottom(void) { return rgba[1]; }
X(line) int d_line(void) { static eng_view v; eng_read(&v); return v.outmode == OUT_SYNC || v.outmode == OUT_MIDI; } // the right side carries clicks or data, not music
X(title) const char *d_title(void) { return viz_title(ui_viz_mode(), NULL, NULL); }
// ---- film: a 960x540 picture made of both screens or one large visual, with captions (tools/film.mjs)
static u16 cv[960 * 540]; static u8 rgb[960 * 540 * 3]; static int vmode = -1; static u64 vus = 1000000; static u32 vfr;
X(film_viz) void d_film_viz(int m, int warm) { vmode = m; surf_t T = { fbT, 400, 240 }; eng_read(&V); for (int i = 0; i < warm; i++) { vus += 33333; viz_draw(&T, NULL, &V, m, 0, vfr++, vus); } }
X(film_text) void d_film_text(int x, int y, int size, int col, int right) { surf_t C = { cv, 960, 540 }; const char *t = (const char *)xfer; g_text(&C, right ? x - g_textw(t, size) : x, y, t, (u16)col, size); }
X(film_begin) void d_film_begin(void) { surf_t C = { cv, 960, 540 }; g_clear(&C, RGB(10, 9, 12)); }
X(film_device) void d_film_device(int x0, int tx, int ty) { surf_t C = { cv, 960, 540 }; g_round(&C, x0 - 16, 12, 432, 252, 10, RGB(42, 39, 48)); g_round(&C, x0 - 16, 270, 432, 256, 10, RGB(42, 39, 48)); for (int x = 0; x < 400; x++) memcpy(cv + (x + x0) * 540 + 540 - 18 - 240, fbT + x * 240, 480); for (int x = 0; x < 320; x++) memcpy(cv + (x + x0 + 40) * 540 + 540 - 278 - 240, fbB + x * 240, 480);
  if (tx >= 0) { for (int r = 13; r < 16; r++) g_ring(&C, x0 + 40 + tx, 278 + ty, r, 0xFFFF); g_disc(&C, x0 + 40 + tx, 278 + ty, 5, 0xFFFF); } }
X(film_big) void d_film_big(double done) { surf_t C = { cv, 960, 540 }; surf_t T = { fbT, 400, 240 }; eng_read(&V); vus += 33333; viz_draw(&T, NULL, &V, vmode, 0, vfr++, vus); for (int x = 0; x < 800; x++) { u16 *o = cv + (x + 80) * 540 + 540 - 12 - 480; const u16 *p = fbT + x / 2 * 240; for (int y = 0; y < 240; y++) { *o++ = p[y]; *o++ = p[y]; } } g_rect(&C, 80, 496, (int)(800 * done), 2, RGB(255, 90, 54)); }
X(film_out) const u8 *d_film_out(void) { for (int x = 0; x < 960; x++) { const u16 *c = cv + x * 540 + 539; u8 *p = rgb + x * 3; for (int y = 0; y < 540; y++, p += 2880) { u16 q = *c--; p[0] = (u8)((q >> 11) * 255 / 31); p[1] = (u8)((q >> 5 & 63) * 255 / 63); p[2] = (u8)((q & 31) * 255 / 31); } } return rgb; }
X(viz_total) int d_viz_total(void) { return viz_total(); } X(viz_name) const char *d_viz_name(int i) { return viz_title(i, NULL, NULL); } X(viz_set) const char *d_viz_set(int i) { const char *s; viz_title(i, &s, NULL); return s; }
