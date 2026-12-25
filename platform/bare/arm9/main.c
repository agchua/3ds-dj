// ARM9 side: start-up, clock, exceptions, file service for the ARM11 (../pxi_proto.h). Polled; interrupts are never on.
// Reboot and power off: the ARM11 owns the MCU; we finish the files, let the card settle, answer and stop.
#include "a9.h"
#define SAME(a, b) _Static_assert((int)(a) == (int)(b), "error numbers of fat.h and pxi_proto.h differ")
SAME(FE_NOENT, PX_E_NOENT); SAME(FE_DENIED, PX_E_DENIED); SAME(FE_IO, PX_E_IO); SAME(FE_ARG, PX_E_ARG); SAME(FE_NOFD, PX_E_NOFD); SAME(FE_NOSD, PX_E_NOSD); SAME(FE_FULL, PX_E_FULL); SAME(FAT_NFD, PX_NFD);
#define PXI_SYNC 0x10008000u
#define PXI_CNT  0x10008004u
#define PXI_RECV 0x1000800Cu

void *memset(void *d, int v, size_t n) { u8 *p = d; if (!((uintptr_t)p & 3)) { u32 w = (u8)v * 0x01010101u; for (; n >= 4; n -= 4, p += 4) *(u32 *)(void *)p = w; } while (n--) *p++ = (u8)v; return d; }
void *memcpy(void *d, const void *s, size_t n) { u8 *p = d; const u8 *q = s; if (!(((uintptr_t)p | (uintptr_t)q) & 3)) for (; n >= 4; n -= 4, p += 4, q += 4) *(u32 *)(void *)p = *(const u32 *)(const void *)q; while (n--) *p++ = *q++; return d; }
int memcmp(const void *a, const void *b, size_t n) { const u8 *p = a, *q = b; for (; n--; p++, q++) if (*p != *q) return *p - *q; return 0; }

// ---------------------------------------------------------------- called from start.S before the caches are on; .bss is not cleared yet, so all of this lives in .data
static struct { u32 mark, valid, r2, argc, fb[6]; char name[256]; } boot __attribute__((section(".data"))) = { .mark = 1 };
static bool screen_ptr(u32 a) { return !(a & 3) && ((a >= 0x18000000 && a < 0x18600000) || (a >= 0x20000000 && a < 0x28000000)); }
void save_args(u32 argc, const u32 *argv, u32 r2) {
  boot.r2 = r2; if ((r2 & 0xFFFF) != 0xBEEF || !argc || argc > 8 || ((uintptr_t)argv & 3)) return;
  boot.valid = 1; boot.argc = 1; const volatile u8 *s = (const volatile u8 *)(uintptr_t)argv[0]; if (s) for (u32 i = 0; i < 255 && s[i]; i++) boot.name[i] = (char)s[i];
  if (argc < 2 || (argv[1] & 3) || !argv[1]) return;
  const volatile u32 *f = (const volatile u32 *)(uintptr_t)argv[1]; for (int i = 0; i < 6; i++) { boot.fb[i] = f[i]; if (!screen_ptr(boot.fb[i])) { for (int k = 0; k < 6; k++) boot.fb[k] = 0; return; } }
  boot.argc = 2;
}
void exc_und(void); void exc_svc(void); void exc_pab(void); void exc_dab(void);
void early(void) {
  R32(0x10001000) = 0; R32(0x10001004) = 0xFFFFFFFF;                         // IE, IF
  for (u32 n = 0; n < 8; n++) R32(0x1000201C + 0x1C * n) = 0;               // NDMA channels
  for (u32 n = 0; n < 4; n++) R16(0x10003002 + 4 * n) = 0;                  // timers stop
  void (*const h[6])(void) = { halt, halt, exc_svc, exc_und, exc_pab, exc_dab }; // IRQ and FIQ stay masked
  for (u32 n = 0; n < 6; n++) { R32(0x08000000 + 8 * n) = 0xE51FF004; R32(0x08000004 + 8 * n) = (u32)(uintptr_t)h[n]; }
  for (u32 n = 0; n < 4; n++) R16(0x10003000 + 4 * n) = 0;                  // 64-bit clock from four chained timers
  for (u32 n = 1; n < 4; n++) R16(0x10003002 + 4 * n) = 0x84;
  R16(0x10003002) = 0x80;
}
void crash(u32 kind, u32 lr, u32 spsr) __attribute__((noreturn));
void crash(u32 kind, u32 lr, u32 spsr) { PX_RSP->dead_lr = lr; PX_RSP->dead_info = spsr; drain(); PX_RSP->dead = 1 + kind; drain(); halt(); }

// ---------------------------------------------------------------- clock and log
u64 ticks(void) {
  for (;;) {
    u32 d = R16(0x1000300C), c = R16(0x10003008), b = R16(0x10003004), a = R16(0x10003000);
    if (b == R16(0x10003004) && c == R16(0x10003008) && d == R16(0x1000300C)) return (u64)(d << 16 | c) << 32 | (b << 16 | a);
  }
}
void wait_ms(u32 ms) { u64 end = ticks() + MS(ms); while (!late(end)) { } }
static void put1(char c) { u32 n = PX_RSP->log_len; if (n < sizeof PX_RSP->log) { PX_RSP->log[n] = c; drain(); PX_RSP->log_len = n + 1; } }
void say_n(const char *s, u32 v, bool hex, const char *t) {
  while (*s) put1(*s++);
  if (hex) for (int i = 28; i >= 0; i -= 4) put1("0123456789ABCDEF"[v >> i & 15]);
  else { char b[10]; int k = 0; do { b[k++] = (char)('0' + v % 10); v /= 10; } while (v); while (k) put1(b[--k]); }
  while (*t) put1(*t++);
  put1('\n');
}
void say(const char *s) { while (*s) put1(*s++); put1('\n'); }

// ---------------------------------------------------------------- PXI
static u8 heard(void) { return R8(PXI_SYNC); }
static void ring(u8 b) { drain(); R8(PXI_SYNC + 1) = b; }
static void handshake(void) {
  volatile u32 *z = (volatile u32 *)PX_RSP_ADDR; for (u32 i = 0; i < sizeof(px_rsp_t) / 4; i++) z[i] = 0;
  PX_RSP->boot_valid = boot.valid; PX_RSP->boot_r2 = boot.r2; PX_RSP->argc = boot.argc; for (int i = 0; i < 6; i++) PX_RSP->fb[i] = boot.fb[i];
  for (u32 i = 0; i < 255 && boot.name[i]; i++) PX_RSP->argv0[i] = boot.name[i];
  PX_RSP->sd_state = PX_SD_STARTING; PX_RSP->version = PX_VERSION; PX_RSP->magic = PX_MAGIC_RSP; drain();
  R16(PXI_CNT) = 0xC008; ring(PX_BELL_READY);
  u8 v; do v = heard(); while (v != PX_BELL_READY && v != PX_BELL_GO);
  while (!(R16(PXI_CNT) & 0x100)) (void)R32(PXI_RECV);
  ring(PX_BELL_GO);
  do v = heard(); while (v != PX_BELL_GO && !(v & 0x80));                    // the ARM11 may already ring its first command when we look: that means GO as well
}

// ---------------------------------------------------------------- commands
typedef struct { u32 at; } packer;
static bool pack(void *ctx, const char *name, bool is_dir, u32 size) {
  packer *p = ctx; u32 n = 0; while (name[n]) n++;
  u32 rec = (8 + n + 1 + 3) & ~3u; if (p->at + rec > PX_DATA_SIZE) return false;
  px_dirent *d = (px_dirent *)(void *)(PX_DATA + p->at); d->size = size; d->rec = (u16)rec; d->is_dir = is_dir; d->pad = 0; memcpy(d->name, name, n + 1); p->at += rec; return true;
}
static i32 run(u32 cmd, const u32 *a, const char *path, u32 *aux) {
  switch (cmd) {
    case PX_NOP: return 0;
    case PX_OPEN: { if (a[0] > 2) return PX_E_ARG; int fd = fat_open(path, (int)a[0]); if (fd >= 0) fat_size(fd, aux); return fd; }
    case PX_READ: return a[2] > PX_DATA_SIZE || a[0] >= PX_NFD ? PX_E_ARG : fat_read((int)a[0], a[1], PX_DATA, a[2]);
    case PX_WRITE: return a[2] > PX_DATA_SIZE || a[0] >= PX_NFD ? PX_E_ARG : fat_write((int)a[0], a[1], PX_DATA, a[2]);
    case PX_SIZE: return a[0] >= PX_NFD ? PX_E_ARG : fat_size((int)a[0], aux);
    case PX_CLOSE: return a[0] >= PX_NFD ? PX_E_ARG : fat_close((int)a[0]);
    case PX_MKDIR: return fat_mkdir(path);                                  // creates only below sdmc:/3ds/dj3/ (fat_path_writable); an existing folder is fine everywhere
    case PX_LIST: { packer p = { 0 }; bool more; int n = fat_list(path, a[0], pack, &p, &more); *aux = n >= 0 && more; return n; }
    case PX_PREPARE_REBOOT: case PX_PREPARE_POWEROFF: { int e = fat_close_all(); sd_stop(); return e; }
  }
  return PX_E_ARG;
}
static void state(void) { PX_RSP->sd_state = sd_dead() ? PX_SD_FAILED : fat_readonly() || sd_readonly() ? PX_SD_READONLY : PX_SD_READY; }

void main9(void) {
  static char path[sizeof PX_REQ->path]; const char *msg; bool fs = false;
  handshake(); say("ARM9: running");
  if (sd_start()) { PX_RSP->sd_sectors = sd_sectors(); fs = fat_mount(sd_sectors(), sd_readonly(), &msg) == 0; say(msg); }
  if (fs) state(); else PX_RSP->sd_state = PX_SD_FAILED;
  drain();
  for (u8 last = 0;;) {
    u8 b = heard(); if (!(b & 0x80) || b == last) continue;
    last = b; u32 cmd = PX_REQ->cmd, seq = PX_REQ->seq, a[3], aux = 0; for (int i = 0; i < 3; i++) a[i] = PX_REQ->arg[i];
    u32 i = 0; for (; i < sizeof path - 1 && (path[i] = PX_REQ->path[i]); i++) { } path[i] = 0;
    i32 r = run(cmd, a, path, &aux); bool stop = cmd == PX_PREPARE_REBOOT || cmd == PX_PREPARE_POWEROFF;
    if (fs && !stop) state();
    PX_RSP->result = r; PX_RSP->aux = aux; PX_RSP->seq = seq; ring(b);
    if (stop) halt();
  }
}
