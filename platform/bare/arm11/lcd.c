// Both screens (facts section 6). The loader has switched them on; we only change buffer addresses, stride, colour format and, for 3D, the timing of the top screen.
// Buffers lie in VRAM, mapped as cached; showing a picture cleans the data cache first. The display controllers accept 32-bit accesses only.
#include "hw.h"
#define PDC(s) (0x10400400u + (u32)(s) * 0x100u)
static u32 fb_at(int s, int i, int eye) { return s == TOP ? (eye ? 0x180C0000u : 0x18000000u) + (u32)i * 0x30000u : 0x18060000u + (u32)i * 0x30000u; }
#define OVER(i) (0x18120000u + (u32)(i) * 0x30000u)
bool lcd_ok, lcd_is3d; static bool over; static int over_i; static u8 back[2] = { 1, 1 }; static u32 at_line[2]; static u64 at_time[2]; static bool pending[2]; static u32 keep[8];
static const u16 t3reg[8] = { 0x24, 0x2C, 0x30, 0x34, 0x40, 0x64, 0x70, 0x9C };       // registers that differ in 3D (6.5)
static const u32 t3val[8] = { 827, 802, 802, 802, 806u << 16 | 802, 802u << 16 | 2, 0x00080322, 0 };
u32 lcd_line(int s) { return R32(PDC(s) + 0x54); }
static u32 blank(int s) { return s == TOP && lcd_is3d ? 802 : 402; }
void lcd_black(bool on) { R32(0x10202204) = R32(0x10202A04) = on ? 0x01000000 : 0; }
void lcd_fill(u32 c) { R32(0x10202204) = R32(0x10202A04) = c == 0xFFFFFFFFu ? 0 : 0x01000000u | (c & 0xFFFFFF); }
static void addr(void) {
  for (int s = 0; s < 2; s++) for (int i = 0; i < 2; i++) { R32(PDC(s) + 0x68 + (u32)i * 4) = fb_at(s, i, 0); R32(PDC(s) + 0x94 + (u32)i * 4) = fb_at(s, i, s == TOP && lcd_is3d); }
  if (over) for (u32 r = 0; r < 4; r++) R32(PDC(BOT) + (r < 2 ? 0x68 + r * 4 : 0x8C + r * 4)) = OVER(over_i);
}
bool lcd_init(bool on) {
  if (!on) return false;                                                            // without the loader's set-up the controllers may have no clock: do not touch them
  lcd_black(true);
  memset((void *)0x18000000, 0, 0x180000); cache_clean_all();
  over = false; lcd_is3d = false; addr();
  for (int s = 0; s < 2; s++) { R32(PDC(s) + 0x90) = 480; R32(PDC(s) + 0x70) = s == TOP ? 0x00080342 : 0x00080302; R32(PDC(s) + 0x74) = 0x00010501; R32(PDC(s) + 0x78) = 0x00070000; }
  R32(0x10202000) = 0;                                                              // parallax barrier off
  msleep(40); lcd_black(false);
  u32 a = lcd_line(TOP), moved = 0; for (int i = 0; i < 100 && !moved; i++) { udelay(100); moved = lcd_line(TOP) != a; } // the controller really scans
  for (int i = 0; i < 8; i++) keep[i] = R32(PDC(TOP) + t3reg[i]);
  return lcd_ok = moved != 0;
}
u32 lcd_measure(void) { // timer steps for 4 pictures (expected 4 x 2240568 at 268 MHz)
  u64 lim = ticks64() + HZ, t0 = 0, t = 0; u32 l = lcd_line(TOP);
  for (int n = 0; n < 5;) { u32 c = lcd_line(TOP); t = ticks64(); if (t > lim) return 0; if (c < l) { if (!n) t0 = t; n++; } l = c; }
  return (u32)(t - t0);
}
surf_t lcd_back(int s, int eye) { return (surf_t){ (u16 *)fb_at(s, back[s], eye), s == TOP ? 400 : 320, 240 }; }
static void flip(int s, bool whole) { // whole: new addresses (the extra picture), else the other buffer
  for (int i = 0;; i++) {                                                           // not inside the blanking and without interruption, so that "the next blanking" is unambiguous
    u32 c = irq_off(), l = lcd_line(s);
    if (l < blank(s) - 2 || i >= 100) { if (whole) addr(); else { R32(PDC(s) + 0x78) = 0x00070000u | back[s]; back[s] ^= 1; } at_line[s] = lcd_line(s); at_time[s] = ticks64(); pending[s] = true; irq_back(c); return; }
    irq_back(c); udelay(20);
  }
}
void lcd_show(int s) { cache_clean_all(); if (lcd_ok) flip(s, false); }
void lcd_wait(int s) { // the shown picture has changed when the scan position started again
  if (!lcd_ok) { pending[s] = false; return; }
  while (pending[s]) { if (lcd_line(s) < at_line[s] || ticks64() - at_time[s] > (s == TOP && lcd_is3d ? HZ / 28 : HZ / 57)) pending[s] = false; else thr_yield_tick(); }
}
void lcd_3d(bool on) {
  if (!lcd_ok || on == lcd_is3d) return;
  lcd_wait(TOP); R32(0x10202204) = 0x01000000; msleep(18); lcd_is3d = on; addr();
  for (int i = 0; i < 8; i++) R32(PDC(TOP) + t3reg[i]) = on ? t3val[i] : keep[i];
  if (on) R32(0x10202004) = 0x0A390A39;
  R32(0x10202000) = on ? 0x00010001 : 0;
  u8 v = on; mcu_write(0x2C, &v, 1); msleep(35); R32(0x10202204) = 0;
}
surf_t lcd_over(void) { if (!sys_crashed) lcd_wait(BOT); return (surf_t){ (u16 *)OVER(over_i ^ 1), 320, 240 }; }
void lcd_over_show(bool on) { cache_clean_all(); if (!sys_crashed) lcd_wait(BOT); over = on; if (on) over_i ^= 1; if (lcd_ok) flip(BOT, true); }
