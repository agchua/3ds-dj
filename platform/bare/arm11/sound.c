// Sound output through CSND (facts section 11): two looping mono channels, rings of 8 blocks in uncached memory, paced by our timer (both run from the same clock). Microphone unit (12).
#include "hw.h"
#define CS 0x10103000u
#define CH(n) (CS + 0x400u + (u32)(n) * 0x20u)
#define RINGF 2048u
#define RL 0x27F80000u
#define RR 0x27F84000u
#define MIC 0x10162000u
void (*volatile snd_fill)(i16 *, int); bool snd_ok, snd_posreg; volatile u32 snd_late, snd_blocks; volatile i32 snd_drift; static u64 t0;
static u32 pos(void) { return R32(CH(0) + 0xC) - RL; }
bool snd_init(void) {
  memset((void *)RL, 0, RINGF * 2); memset((void *)RR, 0, RINGF * 2); dsb();
  R16(CS + 2) = 0xC000; R16(CS) = 0x8000; for (int i = 0; i < 32; i++) R16(CH(i)) = 0;
  R16(CS + 0x800) = 0; R16(CS + 0x810) = 0;                                         // the two capture units: off, whatever the loader left
  for (int i = 0; i < 2; i++) {
    u32 a = i ? RR : RL; R16(CH(i) + 2) = 0xF800; R32(CH(i) + 4) = i ? 0x00008000u : 0x80000000u; R32(CH(i) + 8) = 0; R32(CH(i) + 0xC) = a; R32(CH(i) + 0x10) = RINGF * 2;
    R32(CH(i) + 0x14) = a; R32(CH(i) + 0x18) = 0; R32(CH(i) + 0x1C) = 0; R16(CH(i)) = 0x9400;
  }
  u32 c = irq_off(); R16(CH(0)) = 0xD400; R16(CH(1)) = 0xD400; t0 = ticks64(); irq_back(c);
  udelay(3000); u32 a = pos(); udelay(3000); u32 b = pos(); snd_posreg = a < RINGF * 2 && b < RINGF * 2 && a != b; // does the address register show the position? If not, the timer alone does
  return snd_ok = (R16(CH(0)) & 0x8000) != 0;
}
void snd_thread(void) {
  static i16 buf[BLK * 2] __attribute__((aligned(32))); u32 w = 0; int off = 0;
  for (;;) {
    thr_wait_block();
    for (int k = 0; k < 3; k++) {
      u32 f = (u32)((ticks64() - t0) >> 12), p = f / BLK;
      if (snd_posreg && !k) { i32 d = (i32)((pos() / 2 - f + RINGF / 2) & (RINGF - 1)) - (i32)(RINGF / 2); snd_drift = d; if (d > 64 || d < -64) { if (++off > 16) { off = 0; t0 -= (i64)d * 4096; continue; } } else off = 0; }
      if ((i32)(w - p) < 1) { if (w) snd_late++; w = p + 2; }                        // too late: leave the gap behind and go on
      if ((i32)(w - p) > 2) break;                                                  // two to three blocks ahead: 16 to 23 ms
      void (*fn)(i16 *, int) = snd_fill; if (fn) fn(buf, BLK); else memset(buf, 0, sizeof buf);
      volatile u32 *l = (volatile u32 *)(RL + (w & 7) * BLK * 2), *r = (volatile u32 *)(RR + (w & 7) * BLK * 2);
      for (int i = 0; i < BLK * 2; i += 4) { *l++ = (u16)buf[i] | (u32)(u16)buf[i + 2] << 16; *r++ = (u16)buf[i + 1] | (u32)(u16)buf[i + 3] << 16; }
      dsb(); w++; snd_blocks++;
    }
  }
}
void snd_off(void) { snd_fill = NULL; R16(CS) = 0; for (int i = 0; i < 32; i++) R16(CH(i)) = 0; mic_off(); }
void mic_off(void) { R32(0x17E01180 + 0x5A / 32 * 4) = 1u << (0x5A & 31); R16(MIC) = 0; codec_mic(false); }
u32 mic_rate;
bool mic_on(void) {
  if (!codec_ok) return false;
  codec_mic(true); u32 w0 = mic_w; irq_on(0x5A); R16(MIC) = 0; R16(MIC) = 0x1000; R16(MIC) = 0xE002; u64 t = ticks64(); msleep(100);
  u32 n = mic_w - w0; mic_rate = (u32)((u64)n * HZ / (ticks64() - t)); bool live = false; for (u32 i = 0; i < n && i < MIC_N; i++) { i16 s = mic_buf[(w0 + i) & (MIC_N - 1)]; if (s != 0 && s != -1) live = true; }
  if (n > 1000 && live) return true;                                                // expected: about 3200
  mic_off(); return false;
}
