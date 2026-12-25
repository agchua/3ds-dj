// The codec chip on SPI bus 2: touch, circle pad, sound path (facts section 9; order and values are those of 9.3, 9.4, 9.6, 12). Every wait has a limit; failures are counted, never fatal.
#include "hw.h"
#define SPI 0x10142800u
#define PR(p, r) ((u32)(p) << 8 | (u32)(r))
bool codec_ok, codec_phones; u8 codec_err; static mtx lock; static u32 page = 0x63; static bool depop;
static void lim(u32 reg, u32 bit) { for (int i = 0; i < 20000; i++) if (!(R32(reg) & bit)) return; if (codec_err < 255) codec_err++; }
static void spi(const u8 *out, u8 *in, u32 n, bool release) { // one phase, up to 64 bytes
  R32(SPI + 8) = n; R32(SPI) = out ? 0xA005u : 0x8005u;
  for (u32 i = 0; i < n; i += 4) {
    if (!(i & 31)) lim(SPI + 0x10, 1);
    if (out) { u32 w = 0; for (u32 k = 0; k < 4 && i + k < n; k++) w |= (u32)out[i + k] << (k * 8); R32(SPI + 0xC) = w; }
    else { u32 w = R32(SPI + 0xC); for (u32 k = 0; k < 4 && i + k < n; k++) in[i + k] = (u8)(w >> (k * 8)); }
  }
  lim(SPI, 0x8000); if (release) R32(SPI + 4) = 0;
}
static void sel(u32 pr) { if (page != pr >> 8) { page = pr >> 8; u8 b[2] = { 0, (u8)page }; spi(b, NULL, 2, true); } }
static void rda(u32 pr, u8 *o, u32 n) { sel(pr); u8 b = (u8)(pr << 1 | 1); spi(&b, NULL, 1, false); spi(NULL, o, n, true); }
static u8 rd(u32 pr) { u8 v; rda(pr, &v, 1); return v; }
static void wr(u32 pr, u8 v) { sel(pr); u8 b[2] = { (u8)(pr << 1), v }; spi(b, NULL, 2, true); }
static void wra(u32 pr, const u8 *d, u32 n) { sel(pr); u8 b = (u8)(pr << 1); spi(&b, NULL, 1, false); spi(d, NULL, n, true); }
static void mask(u32 pr, u8 v, u8 m) { wr(pr, (u8)((rd(pr) & ~m) | (v & m))); }
static bool until(u32 pr, u8 m, u8 v, int ms) { for (int i = 0; i < ms; i++) { if ((rd(pr) & m) == v) return true; msleep(1); } if (codec_err < 255) codec_err++; return false; }
static void sticky(u32 pr, u8 v, u8 m) { for (int i = 0; i < 64; i++) { mask(pr, v, m); if ((rd(pr) & m) == v) return; } }
static void coef(u32 pr, const i16 *c, u32 n) { u8 b[64]; for (u32 i = 0; i < n; i++) { b[i * 2] = (u8)((u16)c[i] >> 8); b[i * 2 + 1] = (u8)c[i]; } wra(pr, b, n * 2); } // big endian
#define ID 32767, 0, 0, 0, 0
static const i16 f_iir[3] = { 32767, 0, 0 }, f_free[25] = { -12959, -8785, 32767, 8785, 12959, -12959, -8785, 32767, 8785, 12959, -12959, -8785, 32767, 8785, 12959, ID, ID };
static const i16 f_hp32[15] = { ID, ID, 32736, -16368, 0, 16352, 0 }, f_hp47[15] = { ID, ID, 32745, -16372, 0, 16361, 0 };
static const i16 f_sp32[15] = { 32767, -27535, 22413, 30870, -29096, -14000, 30000, -14000, 0, 0, 32736, -16368, 0, 16352, 0 };
static const i16 f_sp47[15] = { 32767, -28995, 25277, 31456, -30200, -14402, 30000, -14402, 0, 0, 32745, -16372, 0, 16361, 0 };
static const i16 f_mic10[3] = { 32737, -32737, 32705 }, f_mic[28] = { 32767, 0, 0, ID, ID, ID, ID, ID };
static void pop_pin(bool high, u32 ms) { if (!depop) return; R16(0x10147020) = (u16)((R16(0x10147020) & ~1) | high); msleep(ms); } // Old 3DS only: on a New 3DS this pin is an input
static void touch_init(void) { // 9.3
  static const u8 s[][2] = { { 36, 0x98 }, { 38, 0 }, { 37, 0x43 }, { 36, 0x18 }, { 23, 0x43 }, { 25, 0x69 }, { 27, 0x80 }, { 39, 0x11 }, { 38, 0xEC }, { 36, 0x18 }, { 37, 0x53 } };
  for (u32 i = 0; i < sizeof s / 2; i++) wr(PR(103, s[i][0]), s[i][1]);
  mask(PR(103, 38), 0x80, 0x80); mask(PR(103, 36), 0, 0x80); mask(PR(103, 37), 0x10, 0x3C);
}
static void jack(void) { codec_phones = R8(0x10147010) & 1; mask(PR(100, 69), codec_phones ? 0x30 : 0x20, 0x30); }
bool codec_init(void) { // 9.4
  codec_err = 0; page = 0x63; depop = mcu_model == 0;
  R32(0x101401C0) = 7; R32(SPI + 0x18) = 1; R32(SPI + 0x1C) = 7;
  R8(0x10141220) = 2; wr(PR(100, 1), 1); msleep(40); sel(0);
  if (codec_err) return codec_ok = false;                                           // nobody there: do not spend seconds on time-outs
  wr(PR(100, 67), 0x11); mask(PR(101, 119), 1, 1); mask(PR(0, 57), 0x66, 0x66); wr(PR(101, 122), 1); mask(PR(100, 34), 0x18, 0x18);
  R8(0x10147011) = (u8)(R8(0x10147011) & ~1); jack(); mask(PR(100, 67), 0, 0x80); mask(PR(100, 67), 0x80, 0x80);
  wr(PR(0, 11), 0x87); mask(PR(100, 124), 0, 1);
  mask(PR(100, 49), 0x44, 0x44); wr(PR(0, 65), 0xFD); wr(PR(0, 66), 0xFD); wr(PR(100, 123), 0xEC);
  if (depop) { R16(0x10147022) = (u16)(R16(0x10147022) | 1); pop_pin(true, 10); }
  R16(0x10145000) = 0; R16(0x10145002) = 0; R16(0x10145000) = 0xC800; R16(0x10145002) = 0xE000;
  mask(PR(101, 17), 0x10, 0x1C); wr(PR(100, 122), 0); wr(PR(100, 120), 0);
  mask(PR(0, 63), 0, 0xC0); wr(PR(0, 64), 0x0C); mask(PR(100, 119), 0x0C, 0x0C); u8 e = codec_err; until(PR(100, 38), 0x44, 0x44, 100); until(PR(100, 38), 0x88, 0x88, 100); codec_err = e; // muted either way
  coef(PR(9, 2), f_iir, 3); coef(PR(8, 12), f_free, 25); coef(PR(9, 8), f_iir, 3); coef(PR(8, 76), f_free, 25); coef(PR(10, 2), f_iir, 3); coef(PR(10, 12), f_free, 25);
  coef(PR(12, 2), f_sp32, 15); coef(PR(12, 66), f_sp32, 15); coef(PR(12, 32), f_sp47, 15); coef(PR(12, 96), f_sp47, 15);
  coef(PR(11, 2), f_hp32, 15); coef(PR(11, 66), f_hp32, 15); coef(PR(11, 32), f_hp47, 15); coef(PR(11, 96), f_hp47, 15);
  mask(PR(100, 118), 0xC0, 0xC0); msleep(10); bool dac = until(PR(100, 37), 0x88, 0x88, 100);
  wr(PR(101, 10), 0x0A); mask(PR(0, 63), 0xC0, 0xC0); wr(PR(0, 64), 0); mask(PR(100, 119), 0, 0x0C);
  wr(PR(101, 11), (rd(PR(0, 2)) & 0x0F) <= 1 && (rd(PR(0, 3)) & 0x70) >> 4 <= 2 ? 0x3C : 0x1C); wr(PR(101, 12), 0x04); wr(PR(101, 22), 0); wr(PR(101, 23), 0);
  mask(PR(101, 17), 0xC0, 0xC0); wr(PR(101, 18), 6); wr(PR(101, 19), 6); wr(PR(101, 27), 7); wr(PR(101, 28), 7); msleep(38);
  pop_pin(false, 18);
  mask(PR(0, 116), 0x80, 0x80);                                                     // volume follows the slider (9.5)
  u8 a = rd(PR(0, 11)), b = rd(PR(0, 64)), c = rd(PR(101, 122)), d = rd(PR(103, 36));  // four registers with different contents: all FF or all 00 means that nobody answers
  if ((a & b & c & d) == 0xFF || !(a | b | c | d)) return codec_ok = false;
  touch_init(); codec_ok = true; return dac && !codec_err;
}
static int mid(const u8 *b, int n) { int v[8]; for (int i = 0; i < n; i++) { int x = (b[i * 2] << 8 | b[i * 2 + 1]) & 0xFFF, k = i; for (; k && v[k - 1] > x; k--) v[k] = v[k - 1]; v[k] = x; } return v[n / 2]; }
void codec_adc(adc_t *a) {
  a->ok = false; if (!codec_ok || !mtx_lock(&lock, 100)) return;
  if (!(rd(PR(103, 38)) & 2)) {
    u8 b[52]; rda(PR(251, 1), b, 52); a->ok = true; a->pen = !(b[0] & 0x10);        // bit 12 of the first X sample: 0 = pen down
    a->x = (i16)(mid(b, 5) * 320 >> 12); a->y = (i16)(mid(b + 10, 5) * 240 >> 12);
    int cx = 0, cy = 0; for (int i = 0; i < 8; i++) { cy += (b[20 + i * 2] << 8 | b[21 + i * 2]) & 0xFFF; cx += (b[36 + i * 2] << 8 | b[37 + i * 2]) & 0xFFF; }
    a->cx = (i16)(2048 - cx / 8); a->cy = (i16)(cy / 8 - 2048);
  }
  mtx_unlock(&lock);
}
void codec_jack(void) { static u8 n; if (!codec_ok) return; if ((R8(0x10147010) & 1) == codec_phones) { n = 0; return; } if (++n > 4 && mtx_lock(&lock, 100)) { n = 0; jack(); mtx_unlock(&lock); } }
void codec_mic(bool on) { // 12, steps 1 and 2
  if (!codec_ok || !mtx_lock(&lock, 500)) return;
  if (on) {
    mask(PR(100, 34), 0, 4); coef(PR(4, 8), f_mic10, 3); coef(PR(5, 8), f_mic, 28); coef(PR(5, 72), f_mic, 28);
    mask(PR(1, 48), 0x40, 0xC0); mask(PR(1, 49), 0x40, 0xC0); wr(PR(101, 51), 3); sticky(PR(101, 65), 0, 0x3F); sticky(PR(101, 66), 2, 3); wr(PR(1, 47), 43);
  }
  wr(PR(0, 81), on ? 0x80 : 0); wr(PR(0, 82), on ? 0 : 0x80); mtx_unlock(&lock);
}
void codec_off(void) { // 9.6
  if (!codec_ok) return;
  mtx_lock(&lock, 300); codec_ok = false; pop_pin(true, 10);
  mask(PR(103, 37), 0, 3); mask(PR(103, 38), 0, 0x80); mask(PR(103, 36), 0x80, 0x80); mask(PR(100, 118), 0, 0xC0); msleep(30); until(PR(100, 37), 0x88, 0, 100);
  mask(PR(100, 34), 2, 2); msleep(30); for (int i = 0; i < 64 && !(rd(PR(100, 34)) & 1); i++) msleep(1); // the chip reports that it is down; if it does not, go on
  R16(0x10145000) = 0; R16(0x10145002) = 0; R8(0x10141220) = 0; pop_pin(false, 18); mtx_unlock(&lock);
}
