// SD card (fs:USER). Archive 9 (SD) is the only archive opened for data; title icons are read (never written) through archive 0x2345678A.
#include "rt.h"
#define SD 9u
#define NFD 24
typedef struct { volatile u32 used; u32 h; bool wrote; } fd_t;
static u32 fs, arc[2], lock; static bool open_arc; static fd_t F[NFD];
i32 fs_init(void) {
  u32 rep[16]; i32 r = srv_get(&fs, "fs:USER"); if (r < 0) return r; r = CALL(fs, 0x08010002, NULL, 0x20, 0); if (r < 0) return r;
  r = CALL(fs, 0x080C00C2, rep, SD, 1, 1, D_STATIC(1, 0), P("")); if (r < 0) return r; arc[0] = rep[2]; arc[1] = rep[3]; open_arc = true;
  return svc_create_mutex(&lock, 0); }
void fs_exit(void) { for (int i = 0; i < NFD; i++) if (F[i].used) hal_close(i); if (open_arc) CALL(fs, 0x080E0080, NULL, arc[0], arc[1]); open_arc = false; if (fs) svc_close(fs); fs = 0; }
static u32 wide(u16 *d, const char *s, u32 cap) { // UTF-8 -> UTF-16 without "sdmc:"; returns bytes including the terminator, 0 = too long
  if (!memcmp(s, "sdmc:", 5)) s += 5; u32 n = 0; const u8 *p = (const u8 *)s; if (*p != '/') d[n++] = '/';
  while (*p) { u32 c = *p++; int k = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : c >= 0xC0 ? 1 : 0; if (k) { c &= 0x3Fu >> k; while (k-- && (*p & 0xC0) == 0x80) c = c << 6 | (*p++ & 0x3F); }
    if (n + 3 > cap) return 0; if (c >= 0x10000) { c -= 0x10000; d[n++] = (u16)(0xD800 | c >> 10); d[n++] = (u16)(0xDC00 | (c & 0x3FF)); } else d[n++] = (u16)c; }
  if (n > 1 && d[n - 1] == '/') n--;
  d[n++] = 0; return n * 2; }
static void narrow(char *d, const u16 *s, int max, int cap) { int n = 0;
  for (int i = 0; i < max && s[i]; i++) { u32 c = s[i]; if ((c & 0xFC00) == 0xD800 && i + 1 < max && (s[i + 1] & 0xFC00) == 0xDC00) c = 0x10000 + ((c & 0x3FF) << 10) + (s[++i] & 0x3FF);
    int k = c < 0x80 ? 1 : c < 0x800 ? 2 : c < 0x10000 ? 3 : 4; if (n + k >= cap) break;
    if (k == 1) d[n++] = (char)c; else { d[n++] = (char)((0xF00u >> k & 0xFF) | c >> 6 * (k - 1)); for (int j = k - 2; j >= 0; j--) d[n++] = (char)(0x80 | (c >> 6 * j & 0x3F)); } }
  d[n] = 0; }
static bool get(int fd) { return fd >= 0 && fd < NFD && F[fd].h; }
int hal_open(const char *path, int write) {
  u16 p[300]; u32 n = wide(p, path, 300), rep[16]; if (!n || !open_arc) return -1;
  int i = 0; for (; i < NFD; i++) { u32 v; do v = ldrex(&F[i].used); while (!v && strex(&F[i].used, 1)); if (!v) break; clrex(); }
  if (i == NFD) return -2;
  i32 r = CALL(fs, 0x080201C2, rep, 0, arc[0], arc[1], 4, n, write == 0 ? 1 : write == 1 ? 6 : 7, 0, D_STATIC(n, 0), P(p));
  if (r < 0) { F[i].used = 0; return r; }
  F[i].h = rep[3]; F[i].wrote = false;
  if (write == 1 && (r = CALL(rep[3], 0x08050080, NULL, 0, 0)) < 0) { hal_close(i); return r; }
  return i; }
i32 hal_read(int fd, u32 off, void *buf, u32 n) { u32 rep[16]; if (!get(fd)) return -1; if (!n) return 0; i32 r = CALL(F[fd].h, 0x080200C2, rep, off, 0, n, D_WRITE(n), P(buf)); return r < 0 ? r : (i32)rep[2]; }
i32 hal_write(int fd, u32 off, const void *buf, u32 n) { u32 rep[16]; if (!get(fd)) return -1; if (!n) return 0; F[fd].wrote = true; i32 r = CALL(F[fd].h, 0x08030102, rep, off, 0, n, 0, D_READ(n), P(buf)); return r < 0 ? r : (i32)rep[2]; }
u32 hal_size(int fd) { u32 rep[16]; if (!get(fd) || CALL0(F[fd].h, 0x08040000, rep) < 0) return 0; return rep[3] ? 0xFFFFFFFFu : rep[2]; }
void hal_close(int fd) { if (!get(fd)) return; u32 h = F[fd].h; if (F[fd].wrote) CALL0(h, 0x08090000, NULL); CALL0(h, 0x08080000, NULL); svc_close(h); F[fd].h = 0; hal_dmb(); F[fd].used = 0; }
void fs_sync(int fd) { if (get(fd)) CALL0(F[fd].h, 0x08090000, NULL); }
u32 hal_free_mb(void) { u32 rep[16]; if (!open_arc || CALL0(fs, 0x08140000, rep) < 0 || !rep[3]) return 0xFFFFFFFFu; return (u32)((u64)rep[3] * rep[5] >> 20); } // GetSdmcArchiveResource: sector size, cluster size, clusters, free clusters
int hal_mkdir(const char *path) { u16 p[300]; u32 n = wide(p, path, 300); if (!n || !open_arc) return -1; return CALL(fs, 0x08090182, NULL, 0, arc[0], arc[1], 4, n, 0, D_STATIC(n, 0), P(p)); }
int hal_list(const char *dir, void (*cb)(void *, const char *, bool, u32), void *ctx) {
  static u8 ent[32][0x228] __attribute__((aligned(8))); u16 p[300]; u32 n = wide(p, dir, 300), rep[16]; if (!n || !open_arc) return -1;
  i32 r = CALL(fs, 0x080B0102, rep, arc[0], arc[1], 4, n, D_STATIC(n, 0), P(p)); if (r < 0) return r; u32 h = rep[3];
  svc_wait(lock, 0, FOREVER);
  for (;;) { r = CALL(h, 0x08010042, rep, 32, D_WRITE(sizeof ent), P(ent)); if (r < 0 || !rep[2]) break; u32 got = rep[2] > 32 ? 32 : rep[2];
    for (u32 i = 0; i < got; i++) { static char name[800]; const u8 *e = ent[i]; u32 attr = *(const u32 *)(e + 0x21C); if (attr & 0x100) continue; // hidden
      narrow(name, (const u16 *)e, 262, sizeof name); u32 lo = *(const u32 *)(e + 0x220), hi = *(const u32 *)(e + 0x224); cb(ctx, name, attr & 1, hi ? 0xFFFFFFFFu : lo); } }
  svc_release_mutex(lock); CALL0(h, 0x08020000, NULL); svc_close(h); return r < 0 ? r : 0; }
i32 fs_title_name(u64 tid, u32 media, char *out, int cap) { // English short name out of the title's icon file
  const u32 a[4] = { (u32)tid, (u32)(tid >> 32), media, 0 }, f[5] = { 0, 0, 2, 0x6E6F6369, 0 }; u32 rep[16]; u16 t[64];
  i32 r = CALL(fs, 0x08030204, rep, 0, 0x2345678A, 2, 16, 2, 20, 1, 0, D_STATIC(16, 2), P(a), D_STATIC(20, 0), P(f)); if (r < 0) return r; u32 h = rep[3];
  r = CALL(h, 0x080200C2, rep, 0x208, 0, 128, D_WRITE(128), P(t)); if (r >= 0 && rep[2] == 128) { narrow(out, t, 64, cap); for (char *c = out; *c; c++) if (*c == '\n' || *c == '\r') *c = ' '; } else if (r >= 0) r = -1;
  CALL0(h, 0x08080000, NULL); svc_close(h); return r; }
