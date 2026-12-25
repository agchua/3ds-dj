// Battery, New 3DS speed, reboot and power off, list of installed titles. Nothing here writes settings; am is only asked for lists.
#include "rt.h"
static u32 sysm, mcu, am; i32 mcu_err;
void ptm_init(void) { srv_get(&sysm, "ptm:sysm"); mcu_err = srv_get(&mcu, "mcu::HWC"); if (srv_get(&am, "am:net") < 0) srv_get(&am, "am:u"); }
void ptm_speed(void) { if (sysm && vid.n3ds) CALL(sysm, 0x08180040, NULL, 3); }                    // 804 MHz and the second level cache; again after every wake-up
i32 ptm_power(bool off) { if (!sysm) return -1; u32 lo = 0, hi = 0; return off ? CALL(sysm, 0x040700C0, NULL, 0, lo, hi) : CALL(sysm, 0x04090080, NULL, lo, hi); }
int ptm_battery(void) {
  static const u8 map[8] = { 0, 3, 8, 20, 45, 80, 80, 80 }; u32 rep[16], s = *(volatile u8 *)0x1FF81085; int p = map[s >> 2 & 7]; // level 0..5 in the shared page
  if (mcu) { i32 r = CALL0(mcu, 0x00050000, rep); if (r >= 0 && (rep[2] & 0xFF) <= 100) p = (int)(rep[2] & 0xFF); else mcu_err = r; }
  return p + (s & 2 ? 1000 : 0); }
i32 am_list(u32 media, u64 *ids, u32 max, u32 *n) {
  u32 rep[16]; *n = 0; if (!am) return -1; i32 r = CALL(am, 0x00010040, rep, media); if (r < 0) return r; u32 c = rep[2] > max ? max : rep[2]; if (!c) return 0;
  r = CALL(am, 0x00020082, rep, c, media, D_WRITE(c * 8), P(ids)); if (r >= 0) *n = rep[2] > c ? c : rep[2]; return r; }
void ptm_exit(void) { if (mcu) svc_close(mcu); if (am) svc_close(am); if (sysm) svc_close(sysm); mcu = am = sysm = 0; }
