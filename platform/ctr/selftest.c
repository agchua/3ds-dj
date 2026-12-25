// Test page: hold SELECT while the program starts. Everything a photo of both screens can tell us; the numbers also go to log.txt.
#include "rt.h"
#define W RGB(232,236,240)
#define D RGB(140,150,164)
#define OK RGB(80,220,110)
#define BAD RGB(255,70,60)
#define HI RGB(255,190,40)
static f32 ph[2];
static void tones(i16 *lr, int n) { // 3 s cycle: left 440 Hz, right 660 Hz, silence; soft edges
  static u32 at; for (int i = 0; i < n; i++, at++) { u32 t = at % (SR * 3), s = t / SR, k = t % SR; f32 a = s < 2 ? 5000 : 0; if (k < 400) a *= (f32)k / 400; if (SR - k < 400) a *= (f32)(SR - k) / 400;
    int c = s == 1; ph[c] += c ? 660.0f / SR : 440.0f / SR; if (ph[c] >= 1) ph[c] -= 1; lr[i * 2] = lr[i * 2 + 1] = 0; if (s < 2) lr[i * 2 + c] = (i16)(a * mx_sin(ph[c])); } }
static u8 buf[32768] __attribute__((aligned(32))); static i32 sd_err; static f32 sd[3]; static int sd_step; static const char *sd_at = "";
static void sd_test(void) { // write 1 MB, read it back in 32 KB and in 4 KB pieces, compare every byte; one part per picture
  static const char *const P_ = "sdmc:/3ds/dj3/selftest.tmp"; const u32 N = 1u << 20; int k = sd_step++; if (k > 3 || sd_err) return; sd_at = k == 0 ? "write" : k == 1 ? "read 32K" : "read 4K";
  if (k == 3) { int fd = hal_open(P_, 1); if (fd >= 0) hal_close(fd); sd_at = "ok"; return; }
  int fd = hal_open(P_, k == 0 ? 1 : 0); if (fd < 0) { sd_err = fd; return; } u32 step = k == 2 ? 4096 : 32768; u64 spent = 0;
  for (u32 o = 0; o < N && !sd_err; o += step) { u32 *q = (u32 *)buf; if (k == 0) for (u32 i = 0; i < step / 4; i++) q[i] = (o + i * 4) * 2654435761u;
    u64 t = hal_us(); i32 r = k == 0 ? hal_write(fd, o, buf, step) : hal_read(fd, o, buf, step); spent += hal_us() - t; if (r != (i32)step) sd_err = r < 0 ? r : -10;
    if (k) for (u32 i = 0; i < step / 4; i++) if (q[i] != (o + i * 4) * 2654435761u) { sd_err = -11; break; } }
  u64 t = hal_us(); hal_close(fd); spent += hal_us() - t; sd[k] = (f32)N / (f32)(u32)spent * (1000000.0f / 1048576.0f); }
static thread_t side; static u8 side_stack[2048] __attribute__((aligned(8))); static volatile bool side_ran; static i32 side_err, am_err; static u32 am_n; extern const u32 prm_flags;
static void side_run(void *a) { (void)a; side_ran = true; }
static int nums(char *e, const volatile u8 *v) { char *a = e; for (int i = 0; i < APT_SEEN; i++) { *e++ = ' '; e = sx_int(e, v[i]); } *e = 0; return (int)(e - a); }
static char *t_clock(char *e) { u32 c = snd.clock; e = cat(e, "sound clock "); if (!c) return cat(e, "measuring"); if (c == 0xFFFFFFFFu) return cat(e, "never ended"); e = sx_fix(e, (f32)c * 0.1f, 1); return cat(e, " (8192.0)"); }
static char *t_place(char *e) { e = cat(e, "play address "); if (!snd.nplace) return cat(e, "not given"); e = sx_int(e, snd.place0); e = cat(e, " now "); return sx_int(e, snd.place); }
static char *t_side(char *e) { e = cat(e, "core "); e = sx_int(e, side.core); e = cat(e, side_ran ? " runs " : " no "); return hex8(e, (u32)side_err); }
static char *t_am(char *e) { e = cat(e, "SD titles "); e = sx_int(e, (i32)am_n); *e++ = ' '; return hex8(e, (u32)am_err); }
// What no source and no simulation can settle: everything here depends on the real system modules
static void console_only(surf_t *s, int x, int y) { char b[80]; g_text(s, x, y, "only a real console can tell:", D, 1);
  t_clock(b); g_text(s, x, y + 10, b, snd.clock && (snd.clock < 81900 || snd.clock > 81940) ? BAD : snd.clock ? OK : W, 1);
  t_place(b); i32 d = snd.place - snd.place0; g_text(s, x, y + 20, b, snd.nplace && (d > 64 || d < -64) ? BAD : W, 1);
  t_side(b); g_text(s, x, y + 30, b, side_ran ? OK : BAD, 1); t_am(b); g_text(s, x, y + 40, b, am_err < 0 ? BAD : OK, 1);
  hex8(cat(b, "start flags "), prm_flags); g_text(s, x, y + 50, b, W, 1);
  nums(cat(b, "signals"), apt_seen[0]); g_text(s, x, y + 60, b, W, 1); nums(cat(b, "commands"), apt_seen[1]); g_text(s, x, y + 70, b, W, 1); }
static void top(surf_t *s, int eye) { char b[80], *e; g_clear(s, 0); g_frame(s, 0, 0, 400, 240, W);
  static const u16 bar[8] = { RGB(255,255,255), RGB(255,255,0), RGB(0,255,255), RGB(0,255,0), RGB(255,0,255), RGB(255,0,0), RGB(0,0,255), RGB(0,0,0) };
  for (int i = 0; i < 8; i++) g_rect(s, 4 + i * 28, 4, 28, 14, bar[i]); for (int i = 0; i < 64; i++) g_rect(s, 232 + i * 2, 4, 2, 14, RGB(i * 4, i * 4, i * 4));
  int sh = vid.stereo ? (eye ? -4 : 4) : 0; g_rect(s, 372 + sh, 4, 16, 14, HI); g_text(s, 4, 22, "SELF-TEST: photograph both screens", W, 1); g_text(s, 256, 22, vid.stereo ? "3D on: square floats" : "3D off", D, 1);
  for (int i = 0; i < nsteps; i++) { int x = 4, y = 34 + i * 10; if (i >= 13) break; g_text(s, x, y, steps[i].what, D, 1); hex8(b, (u32)steps[i].r); g_text(s, x + 140, y, b, steps[i].r < 0 ? BAD : OK, 1); }
  console_only(s, 206, 34); int y = 168; u32 k = *(volatile u32 *)0x1FF80000;
  e = cat(b, vid.n3ds ? "New 3DS" : "Old 3DS"); e = cat(e, "  kernel "); e = sx_int(e, (i32)(k >> 24)); e = cat(e, "."); e = sx_int(e, (i32)(k >> 16 & 255)); e = cat(e, "-"); e = sx_int(e, (i32)(k >> 8 & 255)); e = cat(e, "  core "); e = sx_int(e, (i32)*(volatile u32 *)0x1FF80010); e = cat(e, "  app memory "); hex8(e, *(volatile u32 *)0x1FF80040); g_text(s, 4, y, b, W, 1);
  e = cat(b, "free "); e = sx_int(e, (i32)(vid.free_bytes >> 10)); e = cat(e, "K  heap "); e = sx_int(e, (i32)(vid.heap_bytes >> 10)); e = cat(e, "K  linear "); e = hex8(e, vid.linear); e = cat(e, apt_homebrew() ? "  3dsx" : "  installed"); cat(e, gsp_first_user ? "  first user" : ""); g_text(s, 4, y + 10, b, W, 1);
  e = cat(b, "sound mask "); e = hex8(e, snd.mask); e = cat(e, " ch "); e = sx_int(e, snd.chl); e = cat(e, ","); e = sx_int(e, snd.chr); e = cat(e, " core "); e = sx_int(e, snd.core); e = cat(e, " late "); e = sx_int(e, (i32)snd.late); e = cat(e, " err "); hex8(e, (u32)snd.err); g_text(s, 4, y + 20, b, snd.err ? BAD : W, 1);
  e = cat(b, "channel "); for (int i = 0; i < 3; i++) { e = hex8(e, snd.info[i]); e = cat(e, " "); } e = cat(e, " blocks "); sx_int(e, (i32)snd.blocks); g_text(s, 4, y + 30, b, W, 1);
  e = cat(b, "SD "); e = cat(e, sd_at); if (sd_err) { e = cat(e, " error "); hex8(e, (u32)sd_err); } else { e = cat(e, "  write "); e = sx_fix(e, sd[0], 2); e = cat(e, "  read "); e = sx_fix(e, sd[1], 2); e = cat(e, "  small "); e = sx_fix(e, sd[2], 2); cat(e, " MB/s"); } g_text(s, 4, y + 40, b, sd_err ? BAD : W, 1);
  g_text(s, 4, y + 54, "log: sdmc:/3ds/dj3/log.txt", D, 1); }
static void report(u32 mt, int peak, int rate) { char b[120], *e;
  e = cat(b, "sd write/read/small KB/s "); for (int i = 0; i < 3; i++) { e = sx_int(e, (i32)(sd[i] * 1024)); e = cat(e, " "); } hex8(e, (u32)sd_err); log_text(b);
  e = cat(b, "sound mask/ch/late/err "); e = hex8(e, snd.mask); e = cat(e, " "); e = sx_int(e, snd.chl); e = cat(e, " "); e = sx_int(e, (i32)snd.late); e = cat(e, " "); hex8(e, (u32)snd.err); log_text(b);
  e = cat(b, "channel info "); for (int i = 0; i < 3; i++) { e = hex8(e, snd.info[i]); e = cat(e, " "); } log_text(b); t_clock(b); log_text(b); t_place(b); log_text(b); t_side(b); log_text(b); t_am(b); log_text(b);
  hex8(cat(b, "start flags "), prm_flags); log_text(b); e = cat(b, "kernel/linear/limit/first user "); e = hex8(e, *(volatile u32 *)0x1FF80000); e = cat(e, " "); e = hex8(e, vid.linear); e = cat(e, " "); e = hex8(e, *(volatile u32 *)0x1FF80040); cat(e, gsp_first_user ? " yes" : " no"); log_text(b);
  e = cat(b, "mic err/ticks per sample/peak "); e = hex8(e, (u32)mic_err); e = cat(e, " "); e = sx_int(e, (i32)mt); e = cat(e, " "); sx_int(e, peak); log_text(b); e = cat(b, "pictures/s x10 "); sx_int(e, rate); log_text(b); }
void selftest(void) {
  static const struct { const char *n; u16 k; } B[14] = { { "A", K_A }, { "B", K_B }, { "X", K_X }, { "Y", K_Y }, { "L", K_L }, { "R", K_R }, { "ZL", K_ZL }, { "ZR", K_ZR }, { "UP", K_UP }, { "DOWN", K_DOWN }, { "LEFT", K_LEFT }, { "RIGHT", K_RIGHT }, { "SEL", K_SELECT }, { "START", K_START } };
  static i16 m[2048]; u32 seen = 0, f = 0, m0 = 0, mt = 0; u64 t0 = 0, tv = svc_tick(); int peak = 0, tx = -1, ty = 0, rate = 0, nv = 0; bool armed = false, logged = false; char b[80], *e;
  log_text("self-test"); hal_mic_start(); snd_source = tones; extern f32 mx_sin(f32); snd_clock();
  // The core the loader will use later: 2 on a New 3DS, else the system core, of which we ask for a share
  if (!side.fn) { side_err = vid.n3ds ? 0 : apt_cpu_limit(30); if (side_err >= 0) side_err = thread_start(&side, side_run, side_stack, sizeof side_stack, 0x31, vid.n3ds ? 2 : 1); else side.core = 1; if (side.handle) { svc_wait(side.handle, 0, MS(500)); svc_close(side.handle); side.handle = 0; }
    am_err = am_list(1, (u64 *)(void *)buf, 300, &am_n); }
  while (apt_step()) {
    vid_begin(); const input_t *in = &vid.in; seen |= in->held; surf_t *s = &vid.bot;
    if (!(in->held & K_START)) armed = true; else if (armed) { vid_end(1); break; }
    if (f > 30) sd_test(); if (f % 60 == 30) snd_probe();
    int n, pk = 0; while ((n = hal_mic_read(m, 2048)) > 0) for (int i = 0; i < n; i++) { int v = m[i] < 0 ? -m[i] : m[i]; if (v > pk) pk = v; } peak = pk > peak ? pk : peak * 15 / 16;
    static u32 ev; if (ev != apt_events) { ev = apt_events; t0 = 0; nv = 0; tv = svc_tick(); } // HOME or sleep in between: the time away must not count
    if (mic_total() && !t0 && f > 60) { t0 = svc_tick(); m0 = mic_total(); } if (t0 && mic_total() - m0 > SR) mt = (u32)((svc_tick() - t0) / (mic_total() - m0));
    top(&vid.top, 0); if (vid.stereo) top(&vid.topr, 1);
    g_clear(s, RGB(8,10,16)); g_frame(s, 0, 0, 320, 240, W); g_text(s, 6, 5, "press every button, draw on the screen", W, 1);
    for (int i = 0; i < 14; i++) { int x = 6 + i % 7 * 44, y = 16 + i / 7 * 20; bool h = in->held & B[i].k; g_rect(s, x, y, 42, 18, h ? HI : seen & B[i].k ? RGB(30,90,50) : RGB(40,46,58)); g_textc(s, x + 21, y + 5, B[i].n, h ? 0 : W, 1); }
    g_frame(s, 6, 60, 64, 64, D); g_disc(s, 38 + mx_iclamp(in->cx, -155, 155) / 5, 92 - mx_iclamp(in->cy, -155, 155) / 5, 4, HI); e = sx_int(b, in->cx); e = cat(e, ","); sx_int(e, in->cy); g_text(s, 6, 128, b, W, 1);
    int y = 62; e = cat(b, "touch "); if (in->touch) { tx = in->tx; ty = in->ty; } if (tx >= 0) { e = sx_int(e, tx); e = cat(e, ","); sx_int(e, ty); } else cat(e, "-"); g_text(s, 80, y, b, W, 1);
    e = cat(b, "3D slider "); sx_fix(e, in->slider3d, 2); g_text(s, 80, y + 12, b, W, 1);
    e = cat(b, "tilt "); e = sx_int(e, in->ax); e = cat(e, " "); e = sx_int(e, in->ay); e = cat(e, " "); sx_int(e, in->az); g_text(s, 80, y + 24, b, W, 1);
    int bat = ptm_battery(); e = cat(b, "battery "); e = sx_int(e, bat % 1000); e = cat(e, bat >= 1000 ? "% charging, mcu " : "%, mcu "); hex8(e, (u32)mcu_err); g_text(s, 80, y + 36, b, W, 1);
    u32 ph3 = snd.blocks * BLK / SR % 3; e = cat(b, "tone: "); cat(e, ph3 == 0 ? "<< LEFT 440 Hz" : ph3 == 1 ? "RIGHT 660 Hz >>" : "silence"); g_text(s, 80, y + 48, b, HI, 1);
    nv++; if (svc_tick() - tv > TICK_HZ) { rate = (int)((u64)nv * TICK_HZ * 10 / (svc_tick() - tv)); nv = 0; tv = svc_tick(); } e = cat(b, "pictures/s "); e = sx_fix(e, (f32)rate * 0.1f, 1); e = cat(e, "  draw "); e = sx_int(e, (i32)vid.draw_us); cat(e, " us"); g_text(s, 80, y + 60, b, W, 1);
    e = cat(b, "microphone "); if (mic_err) hex8(cat(e, "error "), (u32)mic_err); else { e = sx_int(e, peak); e = cat(e, "  ticks/sample "); e = sx_int(e, (i32)mt); cat(e, " (8192)"); } g_text(s, 6, 146, b, mic_err ? BAD : W, 1); g_frame(s, 6, 158, 308, 12, D); g_rect(s, 8, 160, peak * 304 / 32768, 8, OK);
    g_text(s, 6, 180, "tone left and right, 3D square, every button green,", D, 1); g_text(s, 6, 192, "cross under the pen, microphone bar moves; HOME and", D, 1); g_text(s, 6, 204, "back, lid shut and open: nothing red = all good", D, 1); g_text(s, 6, 224, "START: go on to the player", HI, 1);
    if (in->touch) { g_rect(s, 1, in->ty, 318, 1, BAD); g_vline(s, in->tx, 1, 238, BAD); g_ring(s, in->tx, in->ty, 9, W); }
    vid_end(1); f++;
    if (f == 420) { logged = true; report(mt, peak, rate); } }
  if (!logged) report(mt, peak, rate);
  snd_source = NULL; hal_mic_stop(); }
