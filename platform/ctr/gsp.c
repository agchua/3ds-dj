// Screens: gsp::Gpu. We draw in RGB565 with the CPU and only tell the service which buffer to show.
#include "rt.h"
#define SHARED 0x10002000u
u32 gsp_handle; bool gsp_first_user; static u32 event, block, id; static bool right, queue;
static void reg(u32 off, u32 v) { u32 d = v; CALL(gsp_handle, 0x00010082, NULL, 0x400000 + off, 4, D_STATIC(4, 0), P(&d)); __asm__ volatile("" :: "m"(d)); }
static void regm(u32 off, u32 v, u32 m) { u32 d[2] = { v, m }; CALL(gsp_handle, 0x00020084, NULL, 0x400000 + off, 4, D_STATIC(4, 0), P(&d[0]), D_STATIC(4, 1), P(&d[1])); __asm__ volatile("" :: "m"(d)); }
// Only when no program has used the screens since power on (never when started from HOME or the Homebrew Launcher): the same register values as libctru.
static void first_user(void) {
  static const u32 A[][2] = { { 0x1000, 0 }, { 0x1080, 0x12345678 }, { 0x10C0, 0xFFFFFFF0 }, { 0x10D0, 1 }, { 0x1914, 1 },
    { 0x400, 0x1C2 }, { 0x404, 0xD1 }, { 0x408, 0x1C1 }, { 0x40C, 0x1C1 }, { 0x410, 0 }, { 0x414, 0xCF }, { 0x418, 0xD1 }, { 0x41C, 0x01C501C1 }, { 0x420, 0x10000 }, { 0x424, 0x19D }, { 0x428, 2 }, { 0x42C, 0x192 }, { 0x430, 0x192 }, { 0x434, 0x192 }, { 0x438, 1 }, { 0x43C, 2 }, { 0x440, 0x01960192 }, { 0x444, 0 }, { 0x448, 0 }, { 0x45C, 0x019000F0 }, { 0x460, 0x01C100D1 }, { 0x464, 0x01920002 }, { 0x470, 0x80340 }, { 0x49C, 0 },
    { 0x500, 0x1C2 }, { 0x504, 0xD1 }, { 0x508, 0x1C1 }, { 0x50C, 0x1C1 }, { 0x510, 0xCD }, { 0x514, 0xCF }, { 0x518, 0xD1 }, { 0x51C, 0x01C501C1 }, { 0x520, 0x10000 }, { 0x524, 0x19D }, { 0x528, 0x52 }, { 0x52C, 0x192 }, { 0x530, 0x192 }, { 0x534, 0x4F }, { 0x538, 0x50 }, { 0x53C, 0x52 }, { 0x540, 0x01970193 }, { 0x544, 0 }, { 0x548, 0x11 }, { 0x55C, 0x014000F0 }, { 0x560, 0x01C100D1 }, { 0x564, 0x01920052 }, { 0x570, 0x80300 }, { 0x59C, 0 },
    { 0x468, 0x18300000 }, { 0x46C, 0x18300000 }, { 0x568, 0x18300000 }, { 0x56C, 0x18300000 }, { 0x494, 0x18300000 }, { 0x498, 0x18300000 }, { 0x478, 1 }, { 0x578, 1 } };
  for (u32 i = 0; i < sizeof A / sizeof *A; i++) reg(A[i][0], A[i][1]);
  regm(0xC18, 0, 0xFF00); reg(4, 0x70100); regm(0x1C, 0, 0xFF); regm(0x2C, 0, 0xFF); reg(0x50, 0x22221200); regm(0x54, 0xFF2, 0xFFFF); reg(0x474, 0x10501); reg(0x574, 0x10501); }
i32 gsp_init(void) {
  u32 rep[16]; i32 r = srv_get(&gsp_handle, "gsp::Gpu"); if (r < 0) return r;
  r = CALL(gsp_handle, 0x00160042, NULL, 0, 0, CUR_PROCESS); if (r < 0) return r; right = true;
  r = svc_create_event(&event, 0); if (r < 0) return r;
  r = CALL(gsp_handle, 0x00130042, rep, 1, 0, event); if (r < 0) return r; queue = true; id = rep[2] & 3; block = rep[4]; gsp_first_user = r == 0x2A07;
  r = svc_map_block(block, SHARED, 3, DONT_CARE); if (r < 0) return r;
  *(volatile u32 *)(SHARED + 0x800 + id * 0x200) = 0;
  if (gsp_first_user) first_user();
  return 0; }
void gsp_flush(const void *p, u32 n) { CALL(gsp_handle, 0x00080082, NULL, P(p), n, 0, CUR_PROCESS); }
void gsp_black(int on) { CALL(gsp_handle, 0x000B0040, NULL, (u32)on); }
void gsp_present(int screen, const void *l, const void *r, u32 fmt) {
  volatile u32 *h = (volatile u32 *)(SHARED + 0x200 + id * 0x80 + (u32)screen * 0x40); u32 k = (*h & 1) ^ 1; volatile u32 *e = h + 1 + k * 7;
  e[0] = k; e[1] = P(l); e[2] = P(r ? r : l); e[3] = 480; e[4] = fmt; e[5] = k; e[6] = 0; dsb();
  u32 v; do v = (ldrex(h) & 0xFFFF0000u) | k | 1u << 8; while (strex(h, v)); }
static int pop(void) { volatile u32 *h = (volatile u32 *)(SHARED + id * 0x40); u32 v, i; int e; // the event is read before the entry is given back
  do { v = ldrex(h); if (!(v >> 8 & 0xFF)) { clrex(); return -1; } i = v & 0xFF; if (i >= 0x34) i = 0; e = ((volatile u8 *)h)[0xC + i]; u32 c = (v >> 8 & 0xFF) - 1, j = i + 1 == 0x34 ? 0 : i + 1; v = (v & 0xFF000000u) | c << 8 | j; } while (strex(h, v));
  return e; }
int gsp_vblanks(void) { int n = 0; for (int e; (e = pop()) >= 0;) n += e == 2; return n; }  // vertical blanks of the top screen since the last call
bool gsp_pending(void) { u32 b = SHARED + 0x200 + id * 0x80; return (*(volatile u32 *)b | *(volatile u32 *)(b + 0x40)) >> 8 & 1; } // a screen has not switched to its new picture yet
bool gsp_wait(int ms) { return svc_wait(event, 0, MS(ms)) == 0; }
// Around the HOME menu: the right to the screens goes away and comes back; gsp_exit must know whether we hold it
void gsp_right_away(void) { CALL0(gsp_handle, 0x00170000, NULL); right = false; }
void gsp_right_back(void) { if (CALL(gsp_handle, 0x00160042, NULL, 0, 0, CUR_PROCESS) >= 0) right = true; CALL0(gsp_handle, 0x001A0000, NULL); }
void gsp_exit(void) {
  if (right && queue) { gsp_vblanks(); for (int i = 0; i < 5 && gsp_wait(20) && !gsp_vblanks(); i++) { } gsp_black(1); } // the pictures are freed next: nothing may show them any more
  if (queue) { CALL0(gsp_handle, 0x00140000, NULL); svc_unmap_block(block, SHARED); svc_close(block); svc_close(event); queue = false; } if (right) { CALL0(gsp_handle, 0x00170000, NULL); right = false; } if (gsp_handle) svc_close(gsp_handle); gsp_handle = 0; }
