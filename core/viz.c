// Visual framework: turns the audio tap and the engine view into a vctx, then calls the chosen plug-in.
#include "viz.h"
#ifdef ONESET
extern const viz_t ONESET[]; const viz_t *const viz_sets[] = { ONESET, NULL };
#else
#define V(x) extern const viz_t viz_##x[];
#include "viz_sets.inc"
#undef V
#define V(x) viz_##x,
const viz_t *const viz_sets[] = {
#include "viz_sets.inc"
  NULL };
#undef V
#endif
static vctx C; static i16 tap[TAP_N * 2]; static int cur = -1, total; static u64 last_us, start_us; static f32 re[512], im[512], win[512], lastbass, agc = 0.1f, freebeat; static int obeat, obar; static eng_view dummy;
#ifdef VIZ_N3DS
extern bool hal_is_n3ds(void);
#endif
int viz_total(void) { if (!total) for (int i = 0; viz_sets[i]; i++) for (int j = 0; viz_sets[i][j].name; j++) total++; return total; }
const viz_t *viz_get(int n) { int t = viz_total(); if (!t) return NULL; n = ((n % t) + t) % t; for (int i = 0; viz_sets[i]; i++) for (int j = 0; viz_sets[i][j].name; j++) if (!n--) return &viz_sets[i][j]; return NULL; }
const char *viz_title(int m, const char **set, const char **cr) { const viz_t *z = viz_get(m); if (set) *set = z ? z->set : ""; if (cr) *cr = z && z->credit ? z->credit : ""; return z ? z->name : ""; }
void viz_init(void) { C.mem = arena_alloc(VMEM, 16); for (int i = 0; i < 512; i++) win[i] = 0.5f - 0.5f * mx_cos(i / 512.0f); C.v = &dummy; }
static void fft(void) { // 512 points, radix 2, in place
  for (int i = 1, j = 0; i < 512; i++) { int b = 256; for (; j & b; b >>= 1) j ^= b; j ^= b; if (i < j) { f32 t = re[i]; re[i] = re[j]; re[j] = t; t = im[i]; im[i] = im[j]; im[j] = t; } }
  for (int L = 2; L <= 512; L <<= 1) { int h = L >> 1; for (int k = 0; k < h; k++) { f32 a = -(f32)k / L, wr = mx_cos(a), wi = mx_sin(a); for (int i = k; i < 512; i += L) { int j = i + h; f32 xr = re[j] * wr - im[j] * wi, xi = re[j] * wi + im[j] * wr; re[j] = re[i] - xr; im[j] = im[i] - xi; re[i] += xr; im[i] += xi; } } } }
static void listen(void) {
  eng_tap(tap); C.wave = tap; C.wave_at = 0; for (int i = 1; i < TAP_N - 800; i++) if (tap[i * 2 - 2] < 0 && tap[i * 2] >= 0) { C.wave_at = i; break; }
  const i16 *p = tap + (TAP_N - 1024) * 2; f32 rms = 0; for (int i = 0; i < 512; i++) { f32 x = (p[0] + p[1] + p[2] + p[3]) * (1 / 131072.0f); p += 4; rms += x * x; re[i] = x * win[i]; im[i] = 0; } // 16 kHz rate, 32 Hz bins
  rms = mx_sqrt(rms / 512); agc += ((rms > agc ? rms : agc * 0.9985f) - agc) * (rms > agc ? 0.3f : 1.0f); if (agc < 0.02f) agc = 0.02f; fft();
  static const u8 edge[33] = {1,2,3,4,5,6,7,8,9,10,12,14,16,18,21,24,28,32,37,43,50,58,67,78,90,104,120,139,161,186,212,234,255}; f32 g = 1 / (agc * 90); f32 b = 0, m = 0, h = 0;
  for (int i = 0; i < 32; i++) { f32 e = 0; for (int k = edge[i]; k < edge[i + 1]; k++) { f32 q = re[k] * re[k] + im[k] * im[k]; if (q > e) e = q; } f32 x = mx_sqrt(e) * g * (1 + i * 0.12f); x = mx_clamp(mx_sqrt(x), 0, 1); C.band[i] += (x - C.band[i]) * (x > C.band[i] ? 0.7f : 0.2f); if (i < 5) b += x; else if (i < 20) m += x; else h += x; }
  b /= 5; m /= 15; h /= 12; f32 on = b - lastbass; lastbass += (b - lastbass) * 0.35f; C.kick *= mx_exp2(-C.dt * 8); if (on > 0.18f && b > 0.35f && C.kick < 0.5f) C.kick = 1;
  C.bass += (b - C.bass) * 0.4f; C.mid += (m - C.mid) * 0.4f; C.high += (h - C.high) * 0.4f; f32 lv = mx_clamp(rms / agc, 0, 1) * (rms > 0.001f); C.level += (lv - C.level) * 0.3f; C.energy += (mx_clamp(rms * 4, 0, 1) - C.energy) * mx_clamp(C.dt * 0.5f, 0, 1); }
// Preparing a visual can take over a second on an Old 3DS. A platform with threads calls viz_threaded() once and viz_work() from a thread BELOW the main one, on the same core:
// init() then runs there, while viz_draw() fades the old picture out and shows the name. Without it init() runs inside viz_draw(). One init() at a time; it cannot be stopped half way.
static vctx J; static const viz_t *volatile jz; static volatile int job; static bool threaded; static u64 wait_us; static u32 longest; // job: 0 none, 1 to do, 2 ready
#define ORDER() __asm__ volatile("" ::: "memory")
void viz_threaded(void) { threaded = true; }
bool viz_busy(void) { return job == 1; }
u32 viz_longest(void) { u32 w = longest; longest = 0; return w; } // ms from choosing to seeing a visual, the longest since the last call
bool viz_work(void) { if (job != 1) return false; ORDER(); memset(J.mem, 0, VMEM); const viz_t *z = jz; if (z->init) z->init(&J); ORDER(); job = 2; return true; }
static void curtain(surf_t *L, surf_t *R, const viz_t *z, u64 us) { // the buffers still hold the last pictures: each goes to black in a few steps, then the name of the next visual
  u32 *p = (u32 *)(void *)L->px; for (int i = 0; i < 48000; i++) p[i] = (p[i] >> 1 & 0x7BEF7BEFu) - (p[i] >> 3 & 0x18E318E3u);
  int ms = (int)((us - wait_us) / 1000); if (ms > 250) { int k = mx_iclamp((ms - 250) / 3, 0, 110); u16 c = RGB(k, k, k + k / 5); g_textc(L, 200, 104, z->name, c, 2); int x = ms / 6 % 140; g_rect(L, 130, 134, 140, 2, RGB(k / 5, k / 5, k / 4)); g_rect(L, 130 + (x > 110 ? 110 : x), 134, 30, 2, c); }
  if (R) memcpy(R->px, L->px, 400 * 240 * 2); }
void viz_draw(surf_t *L, surf_t *R, const eng_view *v, int mode, f32 depth, u32 frame, u64 us) {
  const viz_t *z = viz_get(mode); if (!z) { g_clear(L, 0); if (R) g_clear(R, 0); return; } int t = viz_total(); mode = ((mode % t) + t) % t;
  f32 dt = last_us && us > last_us ? (f32)(u32)(us - last_us) * 1e-6f : 1 / 60.0f; last_us = us; C.dt = mx_clamp(dt, 0.001f, 0.1f); C.v = v; C.frame = frame; C.playing = v->d[0].playing || v->d[1].playing || v->seq_run;
#ifdef VIZ_N3DS
  C.n3ds = hal_is_n3ds();
#endif
  for (int i = 0; i < NDECK; i++) C.trk[i] = loader_track(i);
  if (C.playing && v->bpm > 1) freebeat = 0; else freebeat += C.dt * 2; { double b = C.playing && v->bpm > 1 ? v->beat : (double)freebeat; if (b < 0) b = 0; i32 ib = (i32)b; C.beat = (f32)(ib & 0xFFFF) + (f32)(b - ib); C.phase = (f32)(b - ib); C.bar = ((ib & 3) + C.phase) * 0.25f; C.on_beat = ib != obeat; C.on_bar = (ib >> 2) != obar; obeat = ib; obar = ib >> 2; }
  listen();
  if (mode != cur) { if (job != 1) { cur = mode; wait_us = us; C.t = 0; C.rng = 0x1234567u + (u32)mode * 7919u; J = C; jz = z; ORDER(); job = 1; if (!threaded) viz_work(); } } // while another one is being prepared this one waits
  if (job == 2 && mode == cur) { job = 0; ORDER(); C.rng = J.rng; start_us = us; u32 w = (u32)((us - wait_us) / 1000); if (w > longest) longest = w; }
  if (job) { curtain(L, R, z, us); return; } C.t = (f32)(u32)((us - start_us) / 1000) * 0.001f;
  if (z->step) z->step(&C);
  C.eye = 0; C.depth = R ? depth : 0; z->draw(&C, L); if (R) { C.eye = 1; z->draw(&C, R); } }
