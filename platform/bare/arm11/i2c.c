// I2C (facts 10.1) and the MCU behind it (10.2). Polled, every wait has a limit. One mutex: main thread and, rarely, the loader thread.
#include "hw.h"
static const u32 base[4] = { 0, 0x10161000, 0x10144000, 0x10148000 }; static mtx lock;
static bool idle(u32 b) { for (int i = 0; i < 5000; i++) { if (!(R8(b + 1) & 0x80)) return true; udelay(2); } return false; }
static bool put(u32 b, u8 v, u8 how) { R8(b) = v; R8(b + 1) = 0x80 | how; if (!idle(b)) return false; if (R8(b + 1) & 0x10) return true; R8(b + 1) = 0x85; idle(b); return false; }
static bool begin(u32 b, u8 dev, int reg, bool rd) {
  for (int k = 0; k < 8; k++) {
    if (!idle(b)) return false;
    if (reg >= 0) { if (!put(b, dev, 2)) continue; if (!put(b, (u8)reg, 0)) continue; if (!rd) return true; }
    if (put(b, dev | 1, 2)) return true;
  }
  return false;
}
bool i2c_read(int bus, u8 dev, int reg, u8 *o, int n) {
  if (!mtx_lock(&lock, 200)) return false;
  u32 b = base[bus]; bool ok = begin(b, dev, reg, true);
  for (int i = 0; ok && i < n; i++) { R8(b + 1) = i == n - 1 ? 0xA1 : 0xB0; ok = idle(b); o[i] = R8(b); }
  mtx_unlock(&lock); return ok;
}
bool mcu_read(u8 reg, u8 *o, int n) { return i2c_read(2, 0x4A, reg, o, n); }
bool mcu_write(u8 reg, const u8 *d, int n) { // SAFETY: only these registers, with these lengths. Never 0x03..0x07 (panel voltage, firmware), never anything about the battery or its charging
  bool fine = (reg == 0x18 && n == 4) || (reg == 0x20 && n == 1 && (d[0] == 1 || d[0] == 4)) || (reg == 0x22 && n == 1 && (d[0] == 0x01 || d[0] == 0x14 || d[0] == 0x28)) ||
              (reg == 0x2C && n == 1) || (reg == 0x2D && n == 100) || (reg == 0x40 && n == 1); // 0x22: panels off, both backlights off, both on
  if (!fine) return false;
  mtx_lock(&lock, 200);                                                             // power off must work even when somebody hangs in here
  u32 b = base[2]; bool ok = begin(b, 0x4A, reg, false);
  for (int i = 0; ok && i < n; i++) ok = put(b, d[i], i == n - 1 ? 1 : 0);
  mtx_unlock(&lock); return ok;
}
bool mcu_ok; u8 mcu_model = 0xFF, mcu_ver[2];
bool mcu_init(void) {
  if (!idle(base[2])) return false;
  R16(base[2] + 2) = 2; R16(base[2] + 4) = 0x0500;
  u8 b[19]; if (!mcu_read(0, mcu_ver, 2)) return false;
  if (mcu_read(0x7F, b, 19)) mcu_model = b[9] <= 5 ? b[9] : 0xFF;
  if (mcu_read(0x18, b, 4) && b[0] & 0x6F) { b[0] &= (u8)~0x6F; mcu_write(0x18, b, 4); } // let POWER, HOME, shell events through
  mcu_read(0x10, b, 4);                                                             // forget old events
  return mcu_ok = true;
}
void mcu_led(u8 r, u8 g, u8 b) { u8 p[100]; p[0] = p[1] = 0; p[2] = 0xFF; p[3] = 0; memset(p + 4, r, 32); memset(p + 36, g, 32); memset(p + 68, b, 32); mcu_write(0x2D, p, 100); }
void mcu_acc(bool on) { u8 v; if (mcu_read(0x40, &v, 1)) { v = (u8)((v & ~1) | on); mcu_write(0x40, &v, 1); } }
bool ext_init(void) { if (!idle(base[3])) return false; R16(base[3] + 2) = 2; R16(base[3] + 4) = 0x0500; u8 b[4]; for (int i = 0; i < 5; i++) { if (ext_read(b)) return true; msleep(5); } return false; }
bool ext_read(u8 o[4]) { return i2c_read(3, 0x54, -1, o, 4) && (o[0] & 0xFC) == 0x80; } // exactly 4 bytes: the chip hangs on very long reads. Nothing is ever written to it
