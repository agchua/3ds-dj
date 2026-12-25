// hal_* of core/dj.h on the bare machine, input, power.
#include "hw.h"
#define APP "sdmc:/3ds/dj3/"
struct ev_s hw_ev; u8 hw_volume, hw_slider; int hw_battery = -1; volatile int power_want = -1;
u64  hal_us(void) { return ticks64() * 1000000 / HZ; }
void hal_dmb(void) { dmb(); }
bool hal_is_n3ds(void) { return clk_mul >= 3; }       // "the faster console": a New 3DS at the old clock is not faster
int  hal_apps(hal_app *o, int m) { (void)o; (void)m; return 0; } bool hal_app_launch(u64 id) { (void)id; return false; } // Nintendo's system is not running
int  hal_battery(void) { return hw_battery; }
void hal_power(int what) { power_want = what; }      // the main loop ends the recording, lets the settings be saved and then calls power_go

// Files. The ARM9 only writes below sdmc:/3ds/dj3/, so the cue points that the player keeps beside a song ("<song>.cue3") go to sdmc:/3ds/dj3/cues/<hash>.cu3 here.
static bool own(const char *p) { static const char a[] = APP; for (int i = 0; a[i]; i++) { char c = p[i]; if (c >= 'A' && c <= 'Z') c = (char)(c + 32); if (c != a[i]) return false; } return true; }
static bool cue_path(const char *p, char o[64]) {
  if (own(p) || !sx_ends(p, ".cue3")) return false;
  u32 h = 2166136261u; for (; *p; p++) { u8 c = (u8)*p; if (c >= 'A' && c <= 'Z') c = (u8)(c + 32); h = (h ^ c) * 16777619u; }
  char *e = o + sx_copy(o, APP "cues/", 64); for (int i = 28; i >= 0; i -= 4) *e++ = "0123456789abcdef"[h >> i & 15]; sx_copy(e, ".cu3", 8); return true;
}
int hal_open(const char *path, int write) {
  char q[64]; int r;
  if (cue_path(path, q)) { if (write) { px_call(PX_MKDIR, APP "cues", 0, 0, 0, NULL, 0, NULL, NULL); r = px_call(PX_OPEN, q, (u32)write, 0, 0, NULL, 0, NULL, NULL); return r < 0 ? -1 : r; }
    r = px_call(PX_OPEN, q, 0, 0, 0, NULL, 0, NULL, NULL); if (r >= 0) return r; }
  r = px_call(PX_OPEN, path, (u32)write, 0, 0, NULL, 0, NULL, NULL); return r < 0 ? -1 : r;
}
#define STEP 65536u  // per request, so that the other thread gets its turn
i32 hal_read(int fd, u32 off, void *buf, u32 n) {
  u32 done = 0; if (fd < 0) return -1;
  while (done < n) { u32 k = n - done > STEP ? STEP : n - done; int r = px_call(PX_READ, NULL, (u32)fd, off + done, k, NULL, 0, (u8 *)buf + done, NULL); if (r < 0) return done ? (i32)done : -1; done += (u32)r; if ((u32)r < k) break; }
  return (i32)done;
}
i32 hal_write(int fd, u32 off, const void *buf, u32 n) {
  u32 done = 0; if (fd < 0) return -1;
  while (done < n) { u32 k = n - done > STEP ? STEP : n - done; int r = px_call(PX_WRITE, NULL, (u32)fd, off + done, k, (const u8 *)buf + done, k, NULL, NULL); if (r < 0) return done ? (i32)done : -1; done += (u32)r; if ((u32)r < k) break; }
  return (i32)done;
}
u32  hal_size(int fd) { u32 s = 0; return fd >= 0 && px_call(PX_SIZE, NULL, (u32)fd, 0, 0, NULL, 0, NULL, &s) >= 0 ? s : 0; }
void hal_close(int fd) { if (fd >= 0) px_call(PX_CLOSE, NULL, (u32)fd, 0, 0, NULL, 0, NULL, NULL); }
int  hal_mkdir(const char *p) { return px_call(PX_MKDIR, p, 0, 0, 0, NULL, 0, NULL, NULL) < 0 ? -1 : 0; }
int  hal_list(const char *dir, void (*cb)(void *, const char *, bool, u32), void *ctx) {
  static u8 buf[PX_DATA_SIZE] BIGBSS; static mtx lock; u32 skip = 0, more = 1; int r = 0; mtx_lock(&lock, 0);
  while (more && r >= 0) {
    more = 0; r = px_list(dir, skip, buf, sizeof buf, &more); const u8 *p = buf;
    for (int i = 0; i < r; i++) { const px_dirent *d = (const px_dirent *)p; ((char *)p)[d->rec - 1] = 0; cb(ctx, d->name, d->is_dir, d->size); p += d->rec; }
    if (r <= 0) more = 0; else skip += (u32)r;
  }
  mtx_unlock(&lock); return r < 0 ? -1 : 0;
}
static u32 mic_r;
int  hal_mic_start(void) { if (!mic_on()) return -1; mic_r = mic_w; return 0; }
void hal_mic_stop(void) { mic_off(); }
int  hal_mic_read(i16 *o, int max) { u32 w = mic_w, n = w - mic_r; if (n > MIC_N - 64) { mic_r = w - MIC_N / 2; n = MIC_N / 2; } if (max < 0) max = 0; if (n > (u32)max) n = (u32)max; for (u32 i = 0; i < n; i++) o[i] = mic_buf[(mic_r + i) & (MIC_N - 1)]; mic_r += n; return (int)n; }

// ---- input
static bool ext, acc; static int cx0, cy0, reach = 1400;
void input_init(void) {
  if (mcu_ok) { u8 b; if (mcu_read(0x0F, &b, 1)) { hw_ev.closed = !(b & 2); u8 c; if (mcu_read(0x0B, &c, 1) && c <= 100) hw_battery = c + (b & 0x10 ? 1000 : 0); } mcu_acc(true); u8 t[6]; msleep(20); acc = mcu_read(0x45, t, 6); }
  if (R32(0x10140FFC) & 4) ext = ext_init();
  int n = 0, sx = 0, sy = 0; for (int i = 0; i < 16 && n < 8; i++) { adc_t a; codec_adc(&a); if (a.ok) { n++; sx += a.cx; sy += a.cy; } msleep(3); }
  if (n) { sx /= n; sy /= n; if (sx > -300 && sx < 300 && sy > -300 && sy < 300) { cx0 = sx; cy0 = sy; } } // not calibrated: the rest position at start is the centre
}
static i16 stick(int v) { int d = reach * 15 / 100, a = v < 0 ? -v : v; if (a <= d) return 0; a = (a - d) * 155 / (reach - d); if (a > 155) a = 155; return (i16)(v < 0 ? -a : a); }
void input_poll(input_t *in) {
  static u32 n; static adc_t a; static i16 ax, ay, az; u8 b[6]; n++;
  in->held = ~(u32)R16(0x10146000) & 0xFFF;
  if (ext && ext_read(b)) in->held |= (b[1] & 4 ? K_ZL : 0) | (b[1] & 2 ? K_ZR : 0);
  adc_t c; codec_adc(&c); if (c.ok) { if (!c.pen) { c.x = a.x; c.y = a.y; } a = c; }  // finger up: keep the last place
  in->touch = a.pen; in->tx = a.x; in->ty = a.y;
  int x = a.cx - cx0, y = a.cy - cy0, m = x < 0 ? -x : x, k = y < 0 ? -y : y; if (k > m) m = k; if (m > reach && m < 2000) reach = m;
  in->cx = stick(x); in->cy = stick(y); codec_jack();
  if (mcu_ok) {                                       // I2C is slow: spread the readings over the frames
    if ((!(R16(0x10147020) & 0x200) || n % 8 == 0) && mcu_read(0x10, b, 4)) { if (b[0] & 1) hw_ev.power = true; if (b[0] & 4) hw_ev.home = true; if (b[0] & 0x20) hw_ev.closed = true; if (b[0] & 0x40) hw_ev.closed = false; }
    if (n % 4 == 1 && mcu_read(8, b, 2)) { hw_slider = b[0]; hw_volume = b[1]; }
    if (acc && n % 2 == 0 && mcu_read(0x45, b, 6)) { ax = (i16)(b[0] | b[1] << 8); ay = (i16)(b[2] | b[3] << 8); az = (i16)(b[4] | b[5] << 8); }
    if (n % 64 == 3) { u8 s; if (mcu_read(0x0B, b, 1) && b[0] <= 100 && mcu_read(0x0F, &s, 1)) hw_battery = b[0] + (s & 0x10 ? 1000 : 0); }
  }
  in->ax = (i16)(ax >> 5); in->ay = (i16)(ay >> 5); in->az = (i16)(az >> 5);          // one g = about 520, close to what the application version delivers
  in->slider3d = mx_clamp(((f32)hw_slider - 0x20) * (1 / 192.0f), 0, 1); in->us = hal_us();
}

// ---- power (10.4). There is no way back into a running Nintendo system: leaving means restarting, which brings the HOME menu
void power_go(int what) {
  u8 v = 1;
  snd_off(); if (!px_dead()) px_call(what == 2 ? PX_PREPARE_POWEROFF : PX_PREPARE_REBOOT, NULL, 0, 0, 0, NULL, 0, NULL, NULL);
  codec_off(); if (lcd_ok) lcd_black(true); msleep(40);
  mcu_write(0x22, &v, 1); msleep(100); v = what == 2 ? 1 : 4; cache_clean_all();
  for (;;) { mcu_write(0x20, &v, 1); msleep(1500); }
}
