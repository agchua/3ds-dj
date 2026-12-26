// Start-up, loader thread, main loop, exit. Order and reasons: docs/facts-app.md sections 2, 4, 6, 7.
#include "rt.h"
#define TOP_BYTES (400 * 240 * 2)
#define BOT_BYTES (320 * 240 * 2)
#define FB_TOP 0x30000u                    // room per buffer, 4 KB aligned
#define FB_BOT 0x26000u
#define LINEAR (4 * FB_TOP + 2 * FB_BOT + SND_LINEAR)
#define MIC_BYTES 0x10000u
extern void app_init(void); extern f32 ui_depth(void); void ctr_main(void);
video_t vid; static u16 *top[2][2], *bot[2]; static bool video, shown, keep_top /*the upper screen keeps its picture this time*/; static u32 page, tpage; static u64 t_begin;
static thread_t loader; static u8 loader_stack[98304] __attribute__((aligned(8))); static volatile bool loader_quit, loader_busy;
// Old 3DS: a second worker on core 0, below the main thread. Only one of the two reads and decodes at a time (lock); the main loop chooses by how idle core 0 is. The other one encodes and analyses what is decoded
static thread_t loader2; static u8 loader2_stack[98304] __attribute__((aligned(8))); static u32 work_lock; static volatile bool on_core0;

// Prepares visuals: core 0, below the main thread, so that buttons and the lower screen stay alive meanwhile
static thread_t vizt; static u8 viz_stack[32768] __attribute__((aligned(8))); static void viz_prep(void *arg) { (void)arg; while (!loader_quit) if (!viz_work(false)) svc_sleep(MS(4)); }
// and those that will probably be chosen next: below everything else, even the loader, unless somebody is waiting for that one already
static thread_t aheadt; static u8 ahead_stack[32768] __attribute__((aligned(8))); static void viz_ahead(void *arg) { (void)arg; while (!loader_quit) if (!viz_work(true)) svc_sleep(MS(8)); }
static void viz_boost(bool on) { svc_set_priority(aheadt.handle, on ? 0x31 : 0x33); }

// How much converted music a playing deck still has in hand, seconds; large when nothing is short
static f32 in_hand(const eng_view *v) { f32 m = 1000; for (int d = 0; d < NDECK; d++) { const track_t *t = loader_track(d); if (!v->d[d].playing || t->state != TRK_LOADING) continue; f32 s = ((f32)(t->blocks_ready * BLK) - (f32)v->d[d].pos) * (1.f / SR); if (s < m) m = s; } return m; }

static volatile bool init_done; static void init(void *arg) { (void)arg; app_init(); hal_dmb(); init_done = true; }
static void work(void *arg) { bool me0 = arg != NULL; while (!loader_quit) { if (loader2.handle && me0 != on_core0) { if (!loader_help()) svc_sleep(MS(2)); continue; }
  svc_wait(work_lock, 0, FOREVER); hal_dmb(); bool a = loader_poll(), b = eng_background(); loader_busy = a || b; hal_dmb(); svc_release_mutex(work_lock); if (!(a || b)) svc_sleep(MS(5)); } }

void vid_begin(void) {
  gsp_vblanks(); hid_read(&vid.in); vid.back = page; vid.stereo = vid.in.slider3d > 0.03f; t_begin = svc_tick();
  keep_top = false; vid.top = (surf_t){ top[tpage][0], 400, 240 }; vid.topr = (surf_t){ top[tpage][1], 400, 240 }; vid.bot = (surf_t){ bot[page], 320, 240 }; }
void vid_end(int blanks) {
  if (!keep_top) { gsp_flush(top[tpage][0], TOP_BYTES); if (vid.stereo) gsp_flush(top[tpage][1], TOP_BYTES); } gsp_flush(bot[page], BOT_BYTES);
  u32 us = (u32)((svc_tick() - t_begin) / 268); vid.draw_us = us; int late = gsp_vblanks();
  if (!keep_top) gsp_present(0, top[tpage][0], vid.stereo ? top[tpage][1] : NULL, vid.stereo ? FMT_TOP3D : FMT_TOP2D); gsp_present(1, bot[page], NULL, FMT_BOTTOM);
  int need = blanks - late; if (need < 1) need = 1;                                                // at least one, so that the old picture is really off the screen
  for (int i = 0; (need > 0 || gsp_pending()) && i < 20; i++) { // the lower screen switches at its own blank, not at that of the top screen
    gsp_wait(20); need -= gsp_vblanks(); }
  vid.behind = late; if (!shown) { shown = true; gsp_black(0); }
  page ^= 1; if (!keep_top) tpage ^= 1; }

static void both(void (*paint)(void *), void *ctx) { vid_begin(); vid.stereo = false; paint(ctx); vid_end(1); }
typedef struct { const char *what; i32 r; bool go; } err_t;
static void paint_error(void *p) { const err_t *x = p; char b[80], *e; surf_t *s = &vid.bot; u16 w = RGB(240,240,240), d = RGB(150,160,175);
  g_clear(&vid.top, RGB(20,8,8)); g_textc(&vid.top, 200, 90, "DJ3 could not start", w, 2); g_textc(&vid.top, 200, 122, "take a photo of the lower screen", d, 1);
  g_clear(s, 0); g_rect(s, 0, 0, 320, 18, RGB(170,30,24)); e = cat(b, "This step failed: "); cat(e, x->what); g_text(s, 6, 5, b, w, 1);
  u32 r = (u32)x->r; e = cat(b, "result "); e = hex8(e, r); e = cat(e, "  module "); e = sx_int(e, (i32)(r >> 10 & 255)); e = cat(e, "  description "); sx_int(e, (i32)(r & 1023)); g_text(s, 6, 26, b, w, 1);
  int from = nsteps > 15 ? nsteps - 15 : 0; for (int i = from; i < nsteps; i++) { int y = 42 + (i - from) * 10; g_text(s, 6, y, steps[i].what, d, 1); hex8(b, (u32)steps[i].r); g_text(s, 200, y, b, steps[i].r < 0 ? RGB(255,80,70) : RGB(80,220,110), 1); }
  g_text(s, 6, 204, "log file: sdmc:/3ds/dj3/log.txt", d, 1); g_text(s, 6, 222, x->go ? "A: go on without it     START: leave" : "START: leave", RGB(255,190,40), 1); }
bool error_page(const char *what, i32 r, bool can_go_on) {
  if (!video) return can_go_on; err_t e = { what, r, can_go_on }; bool armed = false;
  while (apt_step()) { both(paint_error, &e); if (!(vid.in.held & (K_START | K_A))) armed = true; else if (armed && (vid.in.held & K_START)) return false; else if (armed && can_go_on) return true; }
  return false; }
static void paint_wait(void *p) { g_clear(&vid.top, RGB(8,8,12)); g_textc(&vid.top, 200, 100, "DJ3", RGB(255,140,24), 3); g_textc(&vid.top, 200, 134, p, RGB(150,160,175), 1); g_clear(&vid.bot, RGB(8,8,12)); u32 t = (u32)(hal_us() / 8000) % 200; g_rect(&vid.top, 100, 154, 200, 4, RGB(30,34,42)); g_rect(&vid.top, 100 + (int)(t > 170 ? 170 : t), 154, 30, 4, RGB(32,200,240)); g_textc(&vid.bot, 160, 226, "hold SELECT at the start: self-test", RGB(90,98,110), 1); }

static i32 memory(void) { // linear memory for pictures and sound, the rest as one block for the arena
  u32 rl, a; i64 max, now; static const u32 commit[1] = { 1 }; i32 r = svc_resource_limit(&rl, CUR_PROCESS); if (r < 0) return r;
  if ((r = svc_limit_max(&max, rl, commit, 1)) < 0 || (r = svc_limit_now(&now, rl, commit, 1)) < 0) return r; svc_close(rl); vid.free_bytes = (u32)(max - now);
  if ((r = svc_control_memory(&vid.linear, 0, 0, (LINEAR + 4095) & ~4095u, 0x10003, 3)) < 0) return r; u8 *p = (u8 *)vid.linear; memset(p, 0, LINEAR);
  for (int i = 0; i < 2; i++) { for (int k = 0; k < 2; k++, p += FB_TOP) top[i][k] = (u16 *)p; bot[i] = (u16 *)p; p += FB_BOT; }
  u32 left = (u32)(max - now) - ((LINEAR + 4095) & ~4095u); a = left > 0x180000 ? (left - 0x100000) & ~0xFFFFFu : 0; if (a > 72u << 20) a = 72u << 20; r = -1; // 1 MB stays free for the system
  for (; a >= 12u << 20; a -= 1u << 20) if ((r = svc_control_memory(&vid.heap, 0x08000000, 0, a, 3, 3)) >= 0) break;
  if (r < 0) return r; vid.heap_bytes = a; mic_memory((void *)vid.heap, MIC_BYTES); arena_init((u8 *)vid.heap + MIC_BYTES, a - MIC_BYTES); return 0; }

static void leave(void) {
  loader_quit = true; if (loader.handle) { svc_wait(loader.handle, 0, MS(3000)); svc_close(loader.handle); } if (loader2.handle) { svc_wait(loader2.handle, 0, MS(3000)); svc_close(loader2.handle); }
  if (aheadt.handle) { viz_boost(true); svc_wait(aheadt.handle, 0, MS(4000)); svc_close(aheadt.handle); }
  if (vizt.handle) { svc_wait(vizt.handle, 0, MS(4000)); svc_close(vizt.handle); }
  if (nsteps) log_text("leaving"); snd_exit(); mic_exit(); log_close(); fs_exit();                  // from here on no file is open
  if (exit_kind == EXIT_REBOOT || exit_kind == EXIT_OFF) { if (ptm_power(exit_kind == EXIT_OFF) >= 0) svc_sleep(MS(10000)); exit_kind = EXIT_BACK; }
  hid_exit(); gsp_exit(); ptm_exit();
  u32 x; if (vid.heap) svc_control_memory(&x, vid.heap, 0, vid.heap_bytes, 1, 0); if (vid.linear) svc_control_memory(&x, vid.linear, 0, (LINEAR + 4095) & ~4095u, 1, 0);
  apt_leave(exit_kind, exit_title); }

static bool must(const char *what, i32 r) { log_step(what, r); if (r >= 0) return true; error_page(what, r, false); leave(); return false; }
static void may(const char *what, i32 r, bool ask) { log_step(what, r); if (r < 0 && ask && !error_page(what, r, true)) leave(); }

void ctr_main(void) {
  i32 r = srv_init(); if (r < 0) svc_exit_process(); i32 rf = fs_init(); if (rf >= 0) log_open(); log_step("service manager", r); log_step("SD card", rf);
  r = apt_init(); log_step("APT (HOME, sleep)", r); if (r < 0) { log_close(); svc_exit_process(); }
  vid.n3ds = apt_is_n3ds(); ptm_init(); ptm_speed(); log_step("battery service", mcu_err);
  r = gsp_init(); log_step("GSP (screens)", r); if (r < 0) leave();
  r = memory(); log_step("memory", r); if (r < 0) { if (!vid.linear) leave(); static u8 small[4096]; arena_init(small, sizeof small); }
  video = true; if (r < 0) { error_page("memory", r, false); leave(); }
  both(paint_wait, "starting");
  must("SD card, checked", rf); must("HID (buttons)", hid_init(vid.n3ds)); hid_accel(true); vid_begin(); bool test = vid.in.held & K_SELECT;
  may("CSND (sound)", snd_init(top[0][0] + 2 * (FB_TOP * 2 + FB_BOT) / 2, vid.n3ds), !test);
  // app_init may take several seconds (tables, built-in sounds): it runs in a thread of its own, so that the screen moves and HOME works
  static thread_t ini; r = -1; if (vid.n3ds) r = thread_start(&ini, init, loader_stack, sizeof loader_stack, 0x31, 2);
  if (r < 0) r = thread_start(&ini, init, loader_stack, sizeof loader_stack, 0x32, -2);
  if (r < 0) init(NULL); else { while (!init_done && apt_step()) { both(paint_wait, "loading, one moment"); if (vid.in.held & K_SELECT) test = true; svc_sleep(MS(60)); } if (!init_done) { log_text("told to close while loading"); log_close(); snd_exit(); hid_exit(); gsp_exit(); apt_leave(EXIT_BACK, 0); } svc_wait(ini.handle, 0, MS(1000)); svc_close(ini.handle); }
  log_step("player ready", (i32)(arena_left() >> 10));
  if (test) selftest();
  snd_source = eng_render;
  if ((r = svc_create_mutex(&work_lock, 0)) < 0) { error_page("loader lock", r, false); leave(); }
  loader_keep(true);
  vid.loader_core = 0; r = -1; // New 3DS: core 2, below the audio thread. Old 3DS: the system core, of which we may use 30 %. Else core 0, below the main thread
  if (vid.n3ds) r = thread_start(&loader, work, loader_stack, sizeof loader_stack, 0x31, 2);
  if (r < 0) { i32 q = apt_cpu_limit(30); log_step("share of core 1", q); if (q >= 0) r = thread_start(&loader, work, loader_stack, sizeof loader_stack, 0x31, 1); }
  if (r < 0) r = thread_start(&loader, work, loader_stack, sizeof loader_stack, 0x32, -2);
  vid.loader_core = loader.core; if (r >= 0 && loader.core == 1) log_step("second loader thread", thread_start_arg(&loader2, work, (void *)1, loader2_stack, sizeof loader2_stack, 0x32, -2)); log_step("loader thread", r); if (r < 0) { error_page("loader thread", r, false); leave(); }

  r = thread_start(&vizt, viz_prep, viz_stack, sizeof viz_stack, 0x31, -2); if (r >= 0) r = thread_start(&aheadt, viz_ahead, ahead_stack, sizeof ahead_stack, 0x33, -2); log_step("visuals threads", r); if (r >= 0) viz_threads(viz_boost); log_step("places for visuals", viz_slots());
  static eng_view v; u32 frame = 0, avg = 16000; int blanks = 1, calm = 0; bool shared = loader.core == -2; u64 next_log = hal_us() + 10000000; u32 late0 = 0, shown = 0; u64 since = hal_us();
  while (apt_step() && !exit_asked && !ui_wants_exit()) {
    vid_begin(); ui_input(&vid.in); eng_read(&v); apt_busy = v.d[0].playing || v.d[1].playing || v.seq_run || v.recording || v.autodj || loader_prep()->state == PREP_RUN;
    ui_draw(&vid.bot); f32 depth = vid.in.slider3d * ui_depth(); if (depth < 0.03f) vid.stereo = false;
    // The music comes first: while a playing deck has little converted music in hand, the visual (often most of the work of core 0) gets a fifth of the time, then a third. The lower screen goes on as usual
    static u64 viz_at; static u32 viz_us; f32 hand = vid.n3ds ? 1000 : in_hand(&v); u32 rest = viz_us * (hand < 4 ? 5 : 3); if (rest > 400000) rest = 400000;
    if (hand < 10 && vid.in.us - viz_at < rest) keep_top = true;
    else { viz_at = vid.in.us; viz_draw(&vid.top, vid.stereo ? &vid.topr : NULL, &v, ui_viz_mode(), depth, frame++, vid.in.us); viz_us = (u32)(hal_us() - viz_at); } { int h[14]; for (int i = 0; i < 14; i++) h[i] = ui_viz_next(i); viz_hints(h, 14); }
    // Picture rate: as many vertical blanks per picture as drawing needs, plus room for the loader and for a busy audio engine on the same core
    vid_end(blanks < 2 && !vid.n3ds && viz_waiting() ? 2 : blanks); u32 d = vid.draw_us; if (d > avg * 2 + 4000) d = avg * 2 + 4000; avg += ((i32)d - (i32)avg) / 4; // one slow picture (a folder being read) must not lower the rate for long
    f32 idle = 1 - (f32)avg / (f32)(blanks * 16715) - (snd.core == 2 ? 0 : v.cpu); if (idle > 0.45f) on_core0 = true; else if (idle < 0.3f) on_core0 = false;
    u32 room = 15500; bool tight = snd.core != 2 && v.cpu > 0.7f; u32 cost = avg + (shared && loader_busy ? 5000 : 0) + (tight ? 4000 : 0) + (snd.late != late0 ? 8000 : 0); late0 = snd.late;
    int want = (int)((cost + room - 1) / room); if (want < 1) want = 1; if (want > 6) want = 6;
    if (want < 2 && !vid.n3ds && avg > 8000 && loader_converting()) want = 2; // a heavy picture would leave the loader hardly any time: every second blank until the track is converted
    if (want < 2 && hand < 10) want = 2;
    if (want > blanks) { blanks = want; calm = 0; } else if (want < blanks) { if (++calm > 15) { blanks--; calm = 0; } } else calm = 0;
    if (cost > 90000) svc_sleep(MS(3));
    if (vid.in.us > next_log) { static int logs; next_log = vid.in.us + (logs < 6 ? 10000000u : 120000000u); logs++; char b[160], *e = cat(b, "draw us "); e = sx_int(e, (i32)avg); e = cat(e, " blanks "); e = sx_int(e, blanks); e = cat(e, " audio % "); e = sx_int(e, (i32)(v.cpu * 100)); e = cat(e, " late "); e = sx_int(e, (i32)snd.late); e = cat(e, " lead "); e = sx_int(e, (i32)snd.lead); e = cat(e, " picture "); e = sx_int(e, ui_viz_mode()); e = cat(e, " per 10 s "); sx_int(e, (i32)((u64)(frame - shown) * 10000000u / (vid.in.us - since + 1))); e = b; while (*e) e++; e = cat(e, " longest wait ms "); sx_int(e, (i32)viz_longest()); shown = frame; since = vid.in.us; log_text(b); } }
  // Orderly end: close a running recording, let the settings page write its file (it waits 2 s after a change), then leave
  loader_keep(false); if (v.recording) eng_cmd(C_REC, 0, 0, 0); input_t none = { .us = hal_us() + 4000000 }; ui_input(&none); svc_sleep(MS(60)); for (int i = 0; i < 80 && loader_busy; i++) svc_sleep(MS(50));
  leave(); }
