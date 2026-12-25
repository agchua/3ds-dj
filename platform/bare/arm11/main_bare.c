// Start-up with a visible log, self-test page (hold SELECT), the three threads, power menu, exception screen.
#include "hw.h"
void app_init(void); f32 ui_depth(void);
extern u8 audio_stack[], audio_stack_end[], loader_stack[], loader_stack_end[];
#define C_BG RGB(8,8,12)
#define C_TX RGB(224,228,232)
#define C_DIM RGB(136,144,156)
#define C_OK RGB(80,220,120)
#define C_BAD RGB(255,72,56)
#define C_NOTE RGB(255,184,40)
static char *cat(char *e, const char *s) { while (*s) *e++ = *s++; *e = 0; return e; }
static char *hex(char *e, u32 v, int n) { while (n--) *e++ = "0123456789ABCDEF"[v >> n * 4 & 15]; *e = 0; return e; }

// ---- boot log
#define LN 21
static char lt[LN][54]; static u8 lc[LN]; static int ln; static bool boot_done; static int bad; static char lf[2400] BIGBSS; static u32 lfn; // lf: the whole log as text, for the file
static void log_draw(void) {
  surf_t s = lcd_over(); g_rect(&s, 0, 0, 320, 240, C_BG); g_text(&s, 6, 5, "DJ3 bare metal: starting", C_NOTE, 1);
  static const u16 col[4] = { C_TX, C_OK, C_BAD, C_NOTE }; for (int i = 0; i < ln; i++) g_text(&s, 6, 19 + i * 10, lt[i], col[lc[i]], 1);
  lcd_over_show(true);
}
void blog(const char *t, int st) {
  if (ln == LN) { memmove(lt[0], lt[1], sizeof lt - sizeof lt[0]); memmove(lc, lc + 1, LN - 1); ln--; }
  static const char *const pre[4] = { "   ", "ok ", "-- ", " ! " }; char *e = cat(lt[ln], pre[st]); sx_copy(e, t, 50); if (lfn < sizeof lf - 60) lfn = (u32)(cat(cat(lf + lfn, lt[ln]), "\r\n") - lf); lc[ln++] = (u8)st; if (st == 2) bad++;
  if (lcd_ok && !boot_done) log_draw();
}
static void arm9_log(void) { static char l[54]; static int n; char b[256]; while (px_log(b, sizeof b)) for (char *p = b; *p; p++) if (*p == '\n' || n > 46) { l[n] = 0; blog(l, 0); n = 0; if (*p != '\n') l[n++] = *p; } else l[n++] = *p >= 32 ? *p : ' '; }
static char *tenth(char *e, u32 v) { e = sx_int(e, (i32)(v / 10)); return sx_int(cat(e, "."), (i32)(v % 10)); }
static u32 rate10(u32 four) { return four ? (u32)(40ull * HZ / four) : 0; } // pictures per second x 10
static bool has3d(void) { return mcu_model != 3 && mcu_model != 5 && mcu_model != 0xFF; }
static void facts(bool p) { // what only the console itself can tell
  char b[100], *e;
  if (p) { e = hex(cat(b, PX_RSP->boot_valid ? "loader " : "unknown loader, "), PX_RSP->boot_r2, 8); e = sx_int(cat(e, ", arguments "), (i32)PX_RSP->argc); blog(b, 0); }
  e = sx_int(cat(b, "model "), mcu_model == 0xFF ? -1 : mcu_model); e = sx_int(cat(e, ", MCU "), mcu_ver[0] - 0x10); e = sx_int(cat(e, "."), mcu_ver[1]); cat(e, R16(0x10140FFC) & 4 ? ", New 3DS" : ", Old 3DS"); blog(b, 0);
}
static void facts2(u32 fr4) {
  char b[100], *e; e = cat(tenth(cat(b, "pictures a second: "), rate10(fr4)), " in 2D");
  if (has3d()) { lcd_3d(true); u32 t = lcd_measure(); lcd_3d(false); e = cat(tenth(cat(e, ", "), rate10(t)), " in 3D"); } blog(b, 0);
  if (codec_ok) { bool ok = mic_on(); if (ok) mic_off(); e = cat(sx_int(cat(b, ok ? "microphone works, " : "microphone: no signal, "), (i32)mic_rate), " Hz (32728)"); blog(b, ok ? 1 : 3); }
}
static void log_save(void) { int fd = hal_open("sdmc:/3ds/dj3/bootlog.txt", 1); if (fd < 0) return; hal_write(fd, 0, lf, lfn); hal_close(fd); }
static void step(const char *what, bool ok, const char *else_) { char b[100]; cat(cat(cat(b, what), ok ? "" : ": "), ok ? "" : else_); blog(b, ok ? 1 : 2); }

// ---- exceptions
void NORET_exc(u32 kind, u32 *f) {
  static u32 again; sys_crashed = true;
  if (again++) { if (lcd_ok) lcd_fill(0x2020FF); for (;;) udelay(1000000); }          // a crash inside this function: plain red screens
  R16(0x10103000) = 0;                                                              // sound off
  u32 dfsr, ifsr, dfar; __asm__ volatile("mrc p15,0,%0,c5,c0,0\n\tmrc p15,0,%1,c5,c0,1\n\tmrc p15,0,%2,c6,c0,0" : "=r"(dfsr), "=r"(ifsr), "=r"(dfar));
  static const char *const name[6] = { "undefined instruction", "SVC", "prefetch abort", "data abort", "FIQ", "reset" }, *const who[4] = { "sound", "main", "loader", "idle" };
  u32 pc = f[16] - (kind == 3 ? 8 : 4); if (lcd_ok) lcd_black(false);
  surf_t s = lcd_over(); g_rect(&s, 0, 0, 320, 240, RGB(72, 8, 16)); g_text(&s, 6, 6, "THE PROGRAM CRASHED", C_TX, 2);
  char b[80], *e = cat(cat(cat(cat(b, name[kind % 6]), " in the "), who[thr_self() & 3]), " thread"); g_text(&s, 6, 28, b, C_NOTE, 1);
  hex(cat(b, "address "), pc, 8); g_text(&s, 6, 42, b, C_TX, 1); hex(cat(b, "data    "), dfar, 8); g_text(&s, 6, 52, b, C_TX, 1); e = hex(cat(b, "status  "), dfsr, 4); e = hex(cat(e, " "), ifsr, 4); e = hex(cat(e, "  cpsr "), f[0], 8); g_text(&s, 6, 62, b, C_TX, 1);
  for (int i = 0; i < 15; i++) { u32 v = i == 0 ? f[15] : i < 13 ? f[2 + i] : f[i - 12]; e = i < 13 ? sx_int(cat(b, "r"), i) : cat(b, i == 13 ? "sp" : "lr"); while (e < b + 4) e = cat(e, " "); hex(e, v, 8); g_text(&s, 6 + i % 3 * 104, 78 + i / 3 * 10, b, C_TX, 1); }
  u32 *sp = (u32 *)f[1]; if (!(f[1] & 3) && ((f[1] >= 0x1FF80000u && f[1] < 0x1FFFFB00u) || (f[1] >= 0x21000000u && f[1] < 0x22000000u))) for (int i = 0; i < 24; i++) { hex(b, sp[i], 8); g_text(&s, 6 + i % 4 * 78, 136 + i / 4 * 10, b, C_DIM, 1); }
  g_text(&s, 6, 204, "Please take a photo of this screen.", C_TX, 1); g_text(&s, 6, 218, "START: restart the console", C_NOTE, 1);
  lcd_over_show(true); mcu_led(255, 0, 0); udelay(1000000);
  for (;;) { udelay(20000); if (!(R16(0x10146000) & K_START)) { u8 v = 1; if (lcd_ok) lcd_black(true); mcu_write(0x22, &v, 1); udelay(100000); v = 4; mcu_write(0x20, &v, 1); udelay(1000000); } }
}

// ---- self test
static volatile f32 t_l, t_r;
static void tone(i16 *lr, int n) { static f32 a, b, gl, gr; for (int i = 0; i < n; i++) { gl += (t_l - gl) * 0.005f; gr += (t_r - gr) * 0.005f; a += 440.0f / SR; b += 660.0f / SR; if (a >= 1) a -= 1; if (b >= 1) b -= 1; lr[i * 2] = (i16)(mx_sin(a) * gl * 8000); lr[i * 2 + 1] = (i16)(mx_sin(b) * gr * 8000); } }
static u32 files; static void count_cb(void *c, const char *n, bool d, u32 s) { (void)c; (void)n; (void)d; (void)s; files++; }
static const char *write_test(void) {
  static const char p[] = "sdmc:/3ds/dj3/test.txt"; static u8 w[1000], r[1000]; for (int i = 0; i < 1000; i++) { w[i] = (u8)(i * 7 + (i >> 8)); r[i] = 0; }
  int fd = hal_open(p, 2); if (fd < 0) return "cannot create a file"; i32 k = hal_write(fd, 0, w, 1000); hal_close(fd); if (k != 1000) return "cannot write";
  fd = hal_open(p, 0); if (fd < 0) return "cannot open it again"; k = hal_read(fd, 0, r, 1000); hal_close(fd); return k == 1000 && !memcmp(w, r, 1000) ? "write and read: ok" : "the data came back wrong";
}
static void self_test(void) {
  static const char kn[12][7] = { "A", "B", "SELECT", "START", "RIGHT", "LEFT", "UP", "DOWN", "R", "L", "X", "Y" }; const char *sd = "X: write test"; bool mic = false, asked = false; u32 seen = 0, old = 0xFFF; int fr = 0; i32 pk = 0; u16 i2s = 0xE000; u32 r3 = 0;
  snd_fill = tone; files = 0; if (!px_dead()) hal_list("sdmc:/", count_cb, NULL);
  for (;;) {
    input_t in; input_poll(&in); u32 dn = in.held & ~old; old = in.held; seen |= in.held; t_l = in.held & K_L || in.held & K_A; t_r = in.held & K_R || in.held & K_A;
    if (dn & K_X) sd = write_test(); if (dn & K_Y) { if (mic) { hal_mic_stop(); mic = false; } else { mic = hal_mic_start() >= 0; asked = !mic; } } if (dn & K_START) break;
    if (dn & K_B && has3d()) { lcd_3d(!lcd_is3d); r3 = rate10(lcd_measure()); }
    if (dn & K_DOWN && codec_ok) { i2s ^= 0x4000; R16(0x10145002) = 0; R16(0x10145002) = i2s; } // the documents disagree about this bit: 0xE000 (libn3ds) or 0xA000 (GBATEK)
    surf_t s = lcd_back(BOT, 0); g_rect(&s, 0, 0, 320, 240, C_BG); char b[120], *e; int y = 6; g_text(&s, 6, y, "SELF TEST", C_NOTE, 2); g_text(&s, 140, y + 4, "START: go on to the player", C_DIM, 1); y = 28;
#define LINE(c) do { g_text(&s, 6, y, b, c, 1); y += 12; } while (0)
    for (int i = 0, x = 6; i < 12; i++) { u16 c = in.held >> i & 1 ? C_NOTE : seen >> i & 1 ? C_OK : C_DIM; g_text(&s, x, y, kn[i], c, 1); x += g_textw(kn[i], 1) + 6; } y += 12;
    e = cat(b, "ZL/ZR "); e = cat(e, in.held & K_ZL ? "ZL " : "-- "); e = cat(e, in.held & K_ZR ? "ZR" : "--"); e = sx_int(cat(e, "   circle pad "), in.cx); e = sx_int(cat(e, " "), in.cy); LINE(C_TX);
    e = cat(b, "touch "); if (in.touch) { e = sx_int(e, in.tx); e = sx_int(cat(e, " "), in.ty); } else e = cat(e, "up"); e = sx_int(cat(e, "   tilt "), in.ax); e = sx_int(cat(e, " "), in.ay); e = sx_int(cat(e, " "), in.az); LINE(C_TX);
    e = sx_int(cat(b, "3D slider "), hw_slider); e = sx_int(cat(e, "   volume "), hw_volume); e = sx_int(cat(e, "   battery "), hw_battery % 1000); e = cat(e, hw_battery >= 1000 ? "% charging" : "%"); LINE(C_TX);
    e = sx_int(cat(b, "model "), mcu_model == 0xFF ? -1 : mcu_model); e = sx_int(cat(e, "  MCU "), mcu_ver[0] - 0x10); e = sx_int(cat(e, "."), mcu_ver[1]); e = sx_int(cat(e, "  clock 268 x "), (i32)clk_mul); e = cat(e, codec_phones ? "  headphones" : "  speakers"); LINE(C_TX);
    e = sx_int(cat(b, "sound blocks "), (i32)snd_blocks); e = sx_int(cat(e, " late "), (i32)snd_late); e = cat(e, snd_posreg ? " drift " : " (no position)"); if (snd_posreg) e = sx_int(e, snd_drift); LINE(snd_ok ? C_OK : C_BAD);
    hex(cat(b, "A: tone   L: left   R: right   DOWN: clock "), i2s, 4); LINE(C_NOTE);
    if (mic) { i16 q[512]; int n; while ((n = hal_mic_read(q, 512)) > 0) for (int i = 0; i < n; i++) { i32 v = q[i] < 0 ? -q[i] : q[i]; if (v > pk) pk = v; } }
    e = cat(b, mic ? "Y: microphone off, level " : asked ? "microphone: no signal" : "Y: microphone on"); if (mic) { sx_int(e, pk); g_rect(&s, 210, y, mx_iclamp(pk * 100 / 32768, 1, 100), 8, C_OK); pk = pk * 7 / 8; } LINE(asked ? C_BAD : C_NOTE);
    if (px_dead()) { sx_copy(b, "SD card service: not running", 60); LINE(C_BAD); } else { e = sx_int(cat(b, "SD: "), (i32)files); e = cat(cat(e, " entries, state "), PX_RSP->sd_state == PX_SD_READY ? "ready" : PX_RSP->sd_state == PX_SD_READONLY ? "read only" : "failed"); LINE(PX_RSP->sd_state == PX_SD_READY ? C_OK : C_BAD); cat(cat(b, "    "), sd); LINE(C_NOTE); }
    e = cat(b, "B: 3D picture on/off (top screen)"); if (r3) tenth(cat(e, "  a second: "), r3); LINE(C_NOTE); e = sx_int(cat(b, "scan lines "), (i32)lcd_line(TOP)); e = sx_int(cat(e, " "), (i32)lcd_line(BOT)); e = sx_int(cat(e, "   thread switches "), (i32)sys_switches); LINE(C_DIM);
    if (in.touch) { g_rect(&s, in.tx - 6, in.ty, 13, 1, C_TX); g_rect(&s, in.tx, in.ty - 6, 1, 13, C_TX); }
    lcd_show(BOT);
    for (int eye = 0; eye < 1 + lcd_is3d; eye++) { surf_t t = lcd_back(TOP, eye); int d = eye ? -4 : 4; g_rect(&t, 0, 0, 400, 240, C_BG); if (!lcd_is3d) d = 0; for (int i = 0; i < 8; i++) g_rect(&t, i * 50, 180, 50, 60, RGB(i & 1 ? 255 : 0, i & 2 ? 255 : 0, i & 4 ? 255 : 0)); g_rect(&t, fr * 3 % 400, 160, 6, 12, C_TX); g_textc(&t, 200 + d, 60, eye ? "RIGHT EYE" : lcd_is3d ? "LEFT EYE" : "TOP SCREEN", C_NOTE, 3); g_frame(&t, 0, 0, 400, 240, C_DIM); }
    lcd_show(TOP); fr++; lcd_wait(TOP); lcd_wait(BOT); thr_yield_tick();
  }
  if (mic) hal_mic_stop();
  lcd_3d(false); t_l = t_r = 0; msleep(60); snd_fill = NULL;
}

// ---- power menu over the bottom screen (POWER or HOME); the music goes on
static int menu(const char *title, const char *l1) { // -1 back, else as hal_power
  u32 old = 0xFFF; int sel = -2;
  surf_t s = lcd_over(); g_rect(&s, 0, 0, 320, 240, C_BG); g_text(&s, 16, 14, title, C_NOTE, 2); g_text(&s, 16, 38, l1, C_DIM, 1);
  static const char *const t[3][2] = { { "A  RESTART", "back to Nintendo's system" }, { "X  SWITCH OFF", "power off" }, { "B  BACK", "go on playing" } };
  for (int i = 0; i < 3; i++) { g_round(&s, 16, 62 + i * 56, 288, 48, 6, RGB(40, 44, 54)); g_text(&s, 28, 70 + i * 56, t[i][0], i == 1 ? C_BAD : C_TX, 2); g_text(&s, 28, 92 + i * 56, t[i][1], C_DIM, 1); }
  lcd_over_show(true); bool was = true;
  while (sel == -2) { input_t in; msleep(25); input_poll(&in); u32 dn = in.held & ~old; old = in.held; int row = in.touch && !was && in.ty >= 62 && in.ty < 230 ? (in.ty - 62) / 56 : -1; was = in.touch; if (dn & K_A || row == 0) sel = 1; else if (dn & K_X || row == 1) sel = 2; else if (dn & K_B || row == 2) sel = -1; }
  lcd_over_show(false); hw_ev.power = hw_ev.home = false; return sel;
}

// ---- threads
static volatile bool ld_busy;
static void loader_thread(void) { for (;;) { bool a = loader_poll(), b = eng_background(); ld_busy = a || b; if (!ld_busy) msleep(4); } }
static u8 viz_stack[32768] __attribute__((aligned(8))); static void viz_thread(void) { for (;;) if (!viz_work(false)) msleep(4); }
static u8 ahead_stack[32768] __attribute__((aligned(8))); static void ahead_thread(void) { for (;;) if (!viz_work(true)) msleep(8); } static void ahead_boost(bool on) { thr_ahead_first = on; } // those that will probably be chosen next
 // prepares visuals below the main thread, so that buttons and the lower screen stay alive
static void run(void) {
  static eng_view v; u32 frame = 0; int leave = 0; bool dark = false, told = false; input_t in; memset(&in, 0, sizeof in); u32 next = sys_ticks;
  u32 swallow = 0xFFF;                                                              // keys held during start-up or a menu do not count until released
  for (;;) {
    input_poll(&in); swallow &= in.held; in.held &= ~swallow;
    if (hw_ev.closed != dark) { dark = hw_ev.closed; u8 b = dark ? 0x14 : 0x28; mcu_write(0x22, &b, 1); }
    if (hw_ev.power || hw_ev.home) { int w = menu("POWER", "The music goes on until you choose."); swallow = 0xFFF; if (w >= 0) power_want = w; }
    if (px_ok && PX_RSP->dead && !told) { told = true; char b[60]; hex(cat(hex(cat(b, "Loaded songs still play. Code "), PX_RSP->dead, 2), " "), PX_RSP->dead_lr, 8); int w = menu("SD CARD STOPPED", b); swallow = 0xFFF; if (w >= 0) power_want = w; }
    if (leave) in.us += 4000000;                                                     // the interface writes its settings 2 s after a change: let that time have passed
    ui_input(&in);
    if (ui_wants_exit() && power_want < 0) power_want = 0;
    if (power_want >= 0) { if (!leave++ && v.recording) eng_cmd(C_REC, 0, 0, 0); if (leave > 15 && (leave > 90 || !ld_busy)) power_go(power_want); } // half a second to end the recording and save the settings
    if (dark) { surf_t s = lcd_back(BOT, 0); ui_draw(&s); lcd_show(BOT); msleep(30); next = sys_ticks; continue; }
    lcd_wait(BOT); surf_t s = lcd_back(BOT, 0); ui_draw(&s); lcd_show(BOT);
    f32 depth = in.slider3d * ui_depth(); bool want3 = has3d() && depth > (lcd_is3d ? 0.03f : 0.08f); if (want3 != lcd_is3d) lcd_3d(want3);
    eng_read(&v); lcd_wait(TOP); surf_t l = lcd_back(TOP, 0), r = lcd_back(TOP, 1); viz_draw(&l, lcd_is3d ? &r : NULL, &v, ui_viz_mode(), depth, frame++, in.us); lcd_show(TOP); { int h[14]; for (int i = 0; i < 14; i++) h[i] = ui_viz_next(i); viz_hints(h, 14); }
    next += 34; i32 rest = (i32)(next - sys_ticks), least = ld_busy ? 4 : 1; if (rest < least) { rest = least; next = sys_ticks + (u32)rest; } // 30 pictures a second; the loader always gets some time
    while (rest-- > 0) thr_yield_tick();
  }
}
void main_bare(void);
void main_bare(void) {
  sys_init(); bool m = mcu_init(); if (m) mcu_led(0, 0, 255);                        // blue light: the ARM11 is alive
  bool p = px_start(); bool on = (p && PX_RSP->argc == 2) || R8(0x10141200) != 1; bool d = lcd_init(on);
  if (!d) { if (m) mcu_led(255, 0, 0); for (;;) { msleep(20); if (~R16(0x10146000) & (K_A | K_START)) power_go(1); } } // red light, dark screens: A or START restarts
  u32 fr4 = lcd_measure(), mul = (fr4 + 4481136) / 8962272; bool mulok = mul >= 1 && mul <= 3 && fr4 > mul * 8693000 && fr4 < mul * 9232000; if (mulok) clk_set(mul); // before anything is shown: the waits depend on it
  blog("processor, memory, timer", 1); step("MCU (battery, POWER, HOME)", m, "no answer"); step("ARM9 (SD card service)", p, "no answer; no files"); blog("screens", 1); facts(p);
  { char b[60]; sx_int(cat(b, mulok ? "clock 268 MHz x " : "clock looks odd: "), (i32)(mulok ? mul : fr4)); blog(b, mulok ? 1 : 3); }
  bool c = codec_init(); if (c) step("sound chip, touch, circle pad", true, ""); else if (codec_ok) { char b[60]; sx_int(cat(b, "sound chip answers with errors: "), codec_err); blog(b, 3); } else blog("sound chip: no answer; no sound, no touch", 2);
  step("sound output", snd_init(), "the player runs, but silent"); if (snd_ok) blog(snd_posreg ? "sound position is readable" : "sound position by timer only", 0);
  facts2(fr4); input_init(); if (R16(0x10140FFC) & 4) { u8 e[4]; step("New 3DS buttons ZL ZR", ext_read(e), "no answer"); }
  thr_start(T_AUDIO, snd_thread, audio_stack, (u32)(audio_stack_end - audio_stack));
  if (p) {
    blog("SD card:", 0); u32 t = sys_ticks; while (PX_RSP->sd_state == PX_SD_STARTING && !PX_RSP->dead && sys_ticks - t < 25000) { arm9_log(); msleep(20); }
    msleep(20); arm9_log(); u32 q = PX_RSP->sd_state; if (PX_RSP->dead) blog("the ARM9 program crashed", 2); else if (q == PX_SD_READONLY) blog("SD card: read only, nothing can be saved", 3); else step("SD card", q == PX_SD_READY, "not usable; synth and effects still work");
    if (q == PX_SD_READY && hal_mkdir("sdmc:/3ds/dj3") < 0) { blog("the folder 3ds/dj3 is missing on the SD card.", 2); blog("Make it on a PC, else nothing can be saved.", 3); } // the ARM9 writes inside this folder only, so it does not make the folder itself
  }
  if (p && !PX_RSP->dead && PX_RSP->sd_state == PX_SD_READY) log_save();
  bool test = ~R16(0x10146000) & K_SELECT; if (bad && !test) { blog("press A to go on, SELECT for the test page", 3); while (!((~(u32)R16(0x10146000)) & (K_A | K_SELECT))) msleep(20); test = ~R16(0x10146000) & K_SELECT; }
  if (test) { boot_done = true; lcd_over_show(false); self_test(); boot_done = false; blog("test page done", 1); }
  blog("loading the player ...", 0);
  arena_init((void *)0x22000000, 64u << 20); app_init();
  snd_fill = eng_render; thr_start(T_LOADER, loader_thread, loader_stack, (u32)(loader_stack_end - loader_stack)); thr_start(T_VIZ, viz_thread, viz_stack, sizeof viz_stack); thr_start(T_AHEAD, ahead_thread, ahead_stack, sizeof ahead_stack); viz_threads(ahead_boost);
  for (int i = 0; i < 2; i++) { surf_t s = lcd_back(BOT, 0); g_rect(&s, 0, 0, 320, 240, 0); lcd_show(BOT); lcd_wait(BOT); s = lcd_back(TOP, 0); g_rect(&s, 0, 0, 400, 240, 0); lcd_show(TOP); lcd_wait(TOP); }
  boot_done = true; lcd_over_show(false); if (m) mcu_led(0, 0, 0);
  run();
}
