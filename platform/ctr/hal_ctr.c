// The rest of the platform interface of core/dj.h, plus log and threads.
#include "rt.h"
volatile bool exit_asked; int exit_kind; u64 exit_title; step_t steps[40]; int nsteps; static int logf = -1; static u32 log_at;
u64 hal_us(void) { u64 t = svc_tick(), s = t / TICK_HZ; return s * 1000000 + (t - s * TICK_HZ) * 1000000 / TICK_HZ; } // in two parts: the product would overflow after 19 hours
void hal_dmb(void) { u32 z = 0; __asm__ volatile("mcr p15,0,%0,c7,c10,5" :: "r"(z) : "memory"); }
bool hal_is_n3ds(void) { return vid.n3ds; }
int hal_battery(void) { return ptm_battery(); }
void hal_power(int w) { exit_kind = w == 1 ? EXIT_REBOOT : w == 2 ? EXIT_OFF : EXIT_BACK; exit_asked = true; }
bool hal_app_launch(u64 id) { if (!apt_menu_there()) return false; exit_kind = EXIT_JUMP; exit_title = id; exit_asked = true; return true; }
int hal_apps(hal_app *out, int max) { // cartridge, SD card, then the built-in applications. The medium is kept in the top byte of the id
  static u64 ids[300]; int n = 0; static const u8 media[3] = { 2, 1, 0 };
  for (int m = 0; m < 3; m++) { u32 c; if (am_list(media[m], ids, 300, &c) < 0) continue;
    for (u32 i = 0; i < c && n < max; i++) { u32 hi = (u32)(ids[i] >> 32); if (hi != 0x00040000 && hi != 0x00040002 && hi != 0x00040010) continue; hal_app *a = &out[n]; a->id = ids[i] | (u64)media[m] << 56;
      if (fs_title_name(ids[i], media[m], a->name, sizeof a->name) < 0 || !a->name[0]) { if (hi == 0x00040010) continue; hex8(cat(a->name, "title "), (u32)ids[i]); } n++; } }
  return n; }
i32 thread_start_arg(thread_t *t, void (*fn)(void *), void *arg, void *stack, u32 n, i32 prio, i32 core) { t->fn = fn; t->arg = arg; t->core = core; hal_dmb(); i32 r = svc_create_thread(&t->handle, thread_entry, t, (u8 *)stack + (n & ~7u), prio, core); if (r < 0) t->handle = 0; return r; }
char *cat(char *d, const char *s) { while (*s) *d++ = *s++; *d = 0; return d; }
char *hex8(char *d, u32 v) { for (int i = 28; i >= 0; i -= 4) *d++ = "0123456789ABCDEF"[v >> i & 15]; *d = 0; return d; }
void log_open(void) { hal_mkdir("sdmc:/3ds"); hal_mkdir("sdmc:/3ds/dj3"); logf = hal_open("sdmc:/3ds/dj3/log.txt", 1); log_at = 0; }
void log_text(const char *s) { // main thread only; written through at once, so that the file is complete even after a crash
  u32 n = (u32)strlen(s); svc_debug(s, n); if (logf < 0) return; char b[200], *e = sx_int(b, (i32)(hal_us() / 1000)); *e++ = ' '; if (n > 170) n = 170; memcpy(e, s, n); e += n; *e++ = '\r'; *e++ = '\n'; i32 w = hal_write(logf, log_at, b, (u32)(e - b)); if (w > 0) log_at += (u32)w; fs_sync(logf); }
void log_step(const char *what, i32 r) { if (nsteps < 40) { steps[nsteps].what = what; steps[nsteps++].r = r; } char b[100], *e = cat(b, what); e = cat(e, r < 0 ? " FAILED " : " ok "); hex8(e, (u32)r); log_text(b); }
void log_close(void) { if (logf >= 0) hal_close(logf); logf = -1; }
int __aeabi_idiv0(int x); int __aeabi_idiv0(int x) { return x; } long long __aeabi_ldiv0(long long x); long long __aeabi_ldiv0(long long x) { return x; }
