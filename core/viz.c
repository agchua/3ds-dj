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
static vctx C; static i16 tap[TAP_N * 2]; static int total; static u64 last_us, start_us; static f32 re[512], im[512], win[512], lastbass, agc = 0.1f, freebeat; static int obeat, obar; static eng_view dummy;
#ifdef VIZ_N3DS
extern bool hal_is_n3ds(void);
#endif
int viz_total(void) { if (!total) for (int i = 0; viz_sets[i]; i++) for (int j = 0; viz_sets[i][j].name; j++) total++; return total; }
const viz_t *viz_get(int n) { int t = viz_total(); if (!t) return NULL; n = ((n % t) + t) % t; for (int i = 0; viz_sets[i]; i++) for (int j = 0; viz_sets[i][j].name; j++) if (!n--) return &viz_sets[i][j]; return NULL; }
const char *viz_title(int m, const char **set, const char **cr) { const viz_t *z = viz_get(m); if (set) *set = z ? z->set : ""; if (cr) *cr = z && z->credit ? z->credit : ""; return z ? z->name : ""; }
// ---- slots. Preparing a visual (its init()) can take over a second on an Old 3DS. Every visual gets a slot: its memory and its own copy of the variables of its set file.
// A platform with threads calls viz_threads() once, then viz_work(false) from a thread just below the main one and viz_work(true) from one below everything else, all on ONE core.
// The first prepares what was just chosen, meanwhile viz_draw() fades the old picture out and shows the name. The second prepares what will probably be chosen next (viz_hints).
// The variables of a set file exist once; own() brings in the copy of a slot. A thread that is interrupted finds its own copy again: whoever interrupts it puts it back.
#define MAXS 40
#define ORDER() __asm__ volatile("" ::: "memory")
typedef struct { int mode, set; volatile int st; u32 used; f32 t; u32 rng; const viz_t *z; u8 *mem, *img; vctx c; } slot_t; // st: 0 empty, 1 being prepared, 2 ready
static slot_t sl[MAXS], *curs, *owner[16]; static int nsl; static slot_t *volatile jobs[2]; static volatile bool moving; static bool threaded, boosted, waiting; static void (*boost)(bool);
static int hint[16], nhint, wait_mode; static u64 wait_us; static u32 longest, stamp;
#ifdef VIZ_SLOTS
#define V(x) extern u8 __vb_##x[], __ve_##x[];
#include "viz_sets.inc"
#undef V
#define V(x) { __vb_##x, __ve_##x },
static u8 *const vars[][2] = {
#include "viz_sets.inc"
};
#undef V
static u32 var_n(int set) { return (u32)(vars[set][1] - vars[set][0]); }
#define VAR(set) vars[set][0]
#else
static u32 var_n(int set) { (void)set; return 0; }
#define VAR(set) ((u8 *)0)
#endif
static void own(slot_t *s) { u32 n = var_n(s->set); if (!n) return; moving = true; ORDER(); slot_t *o = owner[s->set]; if (o != s) { if (o) memcpy(o->img, VAR(s->set), n); memcpy(VAR(s->set), s->img, n); owner[s->set] = s; } ORDER(); moving = false; } // moving first: from there on nobody above touches owner
void viz_init(void) { sl[0].mem = arena_alloc(VMEM, 16); nsl = 1; for (int i = 0; i < 512; i++) win[i] = 0.5f - 0.5f * mx_cos(i / 512.0f); C.v = &dummy; }
void viz_threads(void (*b)(bool)) { // after app_init(), before the first viz_draw(): takes what memory is left, except 3 MB
  u32 big = 0; for (int i = 0; viz_sets[i]; i++) if (var_n(i) > big) big = var_n(i); if (!big) return; big = (big + 63) & ~31u;
  if (!(sl[0].img = arena_alloc(big, 32))) return; while (nsl < MAXS && arena_left() > VMEM + big + (3u << 20)) { slot_t *s = &sl[nsl]; if (!(s->mem = arena_alloc(VMEM, 32)) || !(s->img = arena_alloc(big, 32))) break; nsl++; }
  if (nsl >= 4) { threaded = true; boost = b; } else nsl = 1; }
int viz_slots(void) { return nsl; }
void viz_hints(const int *m, int n) { nhint = 0; int most = nsl - 3; for (int i = 0; i < n && nhint < 16 && nhint < most; i++) if (m[i] >= 0) hint[nhint++] = m[i]; }
u32 viz_longest(void) { u32 w = longest; longest = 0; return w; } // ms from choosing to seeing a visual, the longest since the last call
static slot_t *find(int mode) { for (int i = 0; i < nsl; i++) if (sl[i].st && sl[i].mode == mode) return &sl[i]; return NULL; }
static slot_t *take(int mode, bool ahead) { // main thread. An empty slot, else the one not shown for the longest time
  slot_t *b = NULL; if (mode < 0) return NULL; for (int i = 0; i < nsl; i++) { slot_t *s = &sl[i]; if (!s->st) { b = s; break; } if (s->st != 2 || (s == curs && nsl > 1)) continue; if (ahead) { bool keep = false; for (int k = 0; k < nhint; k++) keep |= hint[k] == s->mode; if (keep) continue; } if (!b || s->used < b->used) b = s; }
  if (!b) return NULL; for (int i = 0; i < 16; i++) if (owner[i] == b) owner[i] = NULL; if (b == curs) curs = NULL;
  b->mode = mode; b->z = viz_get(mode); b->set = 0; for (int i = 0, k = mode; viz_sets[i]; i++) { int n = 0; while (viz_sets[i][n].name) n++; if (k < n) { b->set = i; break; } k -= n; }
  b->t = 0; b->used = stamp; b->c = C; b->c.mem = b->mem; b->c.rng = 0x1234567u + (u32)mode * 7919u; b->c.t = 0; b->c.ahead = ahead; b->st = 1; ORDER(); return b; }
static void prepare(slot_t *s) { if (owner[s->set] == s) owner[s->set] = NULL; /* a reused slot may have been put back by a thread that still knew the old visual: do not keep those variables */ memset(s->mem, 0, VMEM); u32 n = var_n(s->set); if (n) memset(s->img, 0, n); slot_t *o = owner[s->set]; own(s); if (s->z->init) s->z->init(&s->c); s->rng = s->c.rng; if (o && o->st == 1) own(o); ORDER(); s->st = 2; }
bool viz_waiting(void) { return waiting; }
bool viz_work(bool ahead) { slot_t *s = jobs[ahead]; if (!s || moving) return false; ORDER(); prepare(s); jobs[ahead] = NULL; return true; } // moving: this thread has interrupted the other one at a bad moment. Sleep, try again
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
static void curtain(surf_t *L, surf_t *R, const viz_t *z, u64 us) { // the buffers still hold the last pictures: each goes to black in a few steps, then the name of the next visual
  int ms = (int)((us - wait_us) / 1000); static int dark; if (ms < 60) dark = 0; u32 *p = (u32 *)(void *)L->px; int from = 0, to = 48000; if (dark > 24) { from = 128 * 120; to = 272 * 120; } else dark++; // black by then: only the middle with the name changes
  for (int i = from; i < to; i++) p[i] = (p[i] >> 1 & 0x7BEF7BEFu) - (p[i] >> 3 & 0x18E318E3u);
  if (ms > 250) { int k = mx_iclamp((ms - 250) / 3, 0, 110); u16 c = RGB(k, k, k + k / 5); g_textc(L, 200, 104, z->name, c, 2); int x = ms / 6 % 140; g_rect(L, 130, 134, 140, 2, RGB(k / 5, k / 5, k / 4)); g_rect(L, 130 + (x > 110 ? 110 : x), 134, 30, 2, c); }
  if (R) memcpy(R->px, L->px, 400 * 240 * 2); }
void viz_draw(surf_t *L, surf_t *R, const eng_view *v, int mode, f32 depth, u32 frame, u64 us) {
  const viz_t *z = viz_get(mode); if (!z) { g_clear(L, 0); if (R) g_clear(R, 0); return; } int t = viz_total(); mode = ((mode % t) + t) % t;
  f32 dt = last_us && us > last_us ? (f32)(u32)(us - last_us) * 1e-6f : 1 / 60.0f; last_us = us; C.dt = mx_clamp(dt, 0.001f, 0.1f); C.v = v; C.frame = frame; C.playing = v->d[0].playing || v->d[1].playing || v->seq_run;
#ifdef VIZ_N3DS
  C.n3ds = hal_is_n3ds();
#endif
  for (int i = 0; i < NDECK; i++) C.trk[i] = loader_track(i);
  if (C.playing && v->bpm > 1) freebeat = 0; else freebeat += C.dt * 2; { double b = C.playing && v->bpm > 1 ? v->beat : (double)freebeat; if (b < 0) b = 0; i32 ib = (i32)b; C.beat = (f32)(ib & 0xFFFF) + (f32)(b - ib); C.phase = (f32)(b - ib); C.bar = ((ib & 3) + C.phase) * 0.25f; C.on_beat = ib != obeat; C.on_bar = (ib >> 2) != obar; obeat = ib; obar = ib >> 2; }
  stamp = frame; if (moving) return;                          // a thread is just moving variables (under a millisecond): leave this picture as it is
  if (!jobs[1] && boosted) { boosted = false; boost(false); }
  if (!curs || curs->mode != mode) {
    if (!waiting || wait_mode != mode) { waiting = true; wait_mode = mode; wait_us = us; } slot_t *s = find(mode);
    if (!s && !jobs[0] && (s = take(mode, false))) { if (threaded) jobs[0] = s; else prepare(s); }
    if (s && s == jobs[1] && !boosted) { boosted = true; boost(true); }    // it is being prepared already: now somebody waits for it
    if (!s || s->st != 2) { curtain(L, R, z, us); return; }
    if (curs) { curs->rng = C.rng; curs->t = C.t; } curs = s; C.mem = s->mem; C.rng = s->rng; start_us = us - (u64)(s->t * 1e6f); waiting = false; u32 w = (u32)((us - wait_us) / 1000); if (w > longest) longest = w; }
  listen(); curs->used = frame; C.t = (f32)(u32)((us - start_us) / 1000) * 0.001f;
  slot_t *o = owner[curs->set]; own(curs);
  if (z->step) z->step(&C);
  C.eye = 0; C.depth = R ? depth : 0; z->draw(&C, L); if (R) { C.eye = 1; z->draw(&C, R); }
  if (o && o != curs && o->st == 1) own(o);                   // a thread below was working with them
  if (threaded && !jobs[1]) for (int i = 0; i < nhint; i++) { slot_t *s = find(hint[i]); if (s) continue; if ((s = take(hint[i], true))) jobs[1] = s; break; } }
