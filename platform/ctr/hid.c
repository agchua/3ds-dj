// Buttons, circle pad, touch, accelerometer (hid:USER) and the extra keys of the New 3DS (ir:rst). Shared memory, no calls while running.
#include "rt.h"
#define HMEM 0x10000000u
#define IMEM 0x10001000u
static u32 hid, mem, ir, irmem; static bool acc, extra;
i32 hid_init(bool n3ds) {
  u32 rep[16]; i32 r = srv_get(&hid, "hid:USER"); if (r < 0) return r; r = CALL0(hid, 0x000A0000, rep); if (r < 0) return r; mem = rep[3]; for (int i = 4; i <= 8; i++) svc_close(rep[i]); // the five events are not needed
  r = svc_map_block(mem, HMEM, 1, DONT_CARE); if (r < 0) return r;
  if (n3ds && srv_get(&ir, "ir:rst") >= 0 && CALL0(ir, 0x00010000, rep) >= 0) { irmem = rep[3]; svc_close(rep[4]); if (CALL(ir, 0x00020080, NULL, 10, 0) >= 0 && svc_map_block(irmem, IMEM, 1, DONT_CARE) >= 0) extra = true; }
  return 0; }
void hid_accel(bool on) { if (hid && on != acc && (on ? CALL0(hid, 0x00110000, NULL) : CALL0(hid, 0x00120000, NULL)) >= 0) acc = on; }
static u32 at(u32 base, u32 sec, u32 last) { u32 i = *(volatile u32 *)(base + sec + 0x10); return i > last ? last : i; }
static bool fresh(u32 base, u32 sec) { // libctru's test: entry 0 with two equal or negative time stamps has never been filled (after start and sleep)
  if (*(volatile u32 *)(base + sec + 0x10)) return true; const volatile u32 *t = (const volatile u32 *)(base + sec); u32 a = t[0], b = t[1], c = t[2], d = t[3];
  return !((a == c && b == d) || (i32)b < 0 || (i32)d < 0); }
void hid_read(input_t *in) {
  memset(in, 0, sizeof *in); in->us = hal_us(); in->slider3d = mx_clamp(*(volatile f32 *)0x1FF81080, 0, 1); if (!mem) return;
  u32 e = HMEM + 0x28 + at(HMEM, 0, 7) * 16, k = 0; if (fresh(HMEM, 0)) { k = *(volatile u32 *)e; in->cx = *(volatile i16 *)(e + 12); in->cy = *(volatile i16 *)(e + 14); }
  if (extra && fresh(IMEM, 0)) k |= *(volatile u32 *)(IMEM + 0x18 + at(IMEM, 0, 7) * 16);
  in->held = k & 0xCFFF;                                      // buttons only; bits above are software bits
  e = HMEM + 0xC8 + at(HMEM, 0xA8, 7) * 8; u32 xy = *(volatile u32 *)e; if (fresh(HMEM, 0xA8) && *(volatile u32 *)(e + 4)) { in->touch = true; in->tx = (i16)(xy & 0xFFFF); in->ty = (i16)(xy >> 16); }
  if (acc && fresh(HMEM, 0x108)) { e = HMEM + 0x128 + at(HMEM, 0x108, 7) * 6; in->ax = *(volatile i16 *)e; in->ay = *(volatile i16 *)(e + 2); in->az = *(volatile i16 *)(e + 4); } }
void hid_exit(void) { hid_accel(false); if (extra) { CALL0(ir, 0x00030000, NULL); svc_unmap_block(irmem, IMEM); svc_close(irmem); extra = false; } if (ir) svc_close(ir); if (mem) { svc_unmap_block(mem, HMEM); svc_close(mem); mem = 0; } if (hid) svc_close(hid); hid = ir = 0; }
