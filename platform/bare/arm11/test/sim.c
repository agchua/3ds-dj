// Test tool for the PC, not part of the program: runs build/bare11/arm11.elf on a simulated ARM11 with the devices we use, written from docs/facts-bare-arm11.md.
// It proves the logic (start code, memory map, interrupts, threads, drivers' register sequences, protocol), not that the facts about the real chips are right.
//   python tools/cc.py bare11/sim.exe -O3 -fno-sanitize=all -Wno-double-promotion platform/bare/arm11/test/sim.c -- build/bare11/arm11.elf SDROOT OUTPREFIX [clock=1..3] [no=codec|mcu|pxi|screens|csndpos] [n3ds] script...
//   script, times in ms after start:  500:key=4  500:touch=160,120  700:up  900:shot=name  900:slider=200  900:mcu=1 (event bits)  2000:end  1999:stack=HEXADDR (never used bytes)
// Every access to an address or with a width that the facts do not list is reported. 1 instruction = 2 CPU clocks = 1 timer step.
#include <stdint.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <dirent.h>
#include <sys/stat.h>
typedef uint8_t u8; typedef uint16_t u16; typedef uint32_t u32; typedef uint64_t u64; typedef int16_t i16; typedef int32_t i32; typedef int64_t i64;
static u8 *fcram, *vram, *axi; static u32 r[16], cpsr = 0x1D3, bsp[6], blr[6], spsr[6], fpscr, fpexc, cpacr, sctlr = 0x54078, ttbr, dacr, actlr, dfsr, ifsr, dfar; static union { float s[32]; double d[16]; u32 w[32]; } v;
static u64 now, next_ev, tstart; static int mul = 1; static u8 *pg[4096]; static bool xn[4096]; static int excs; static const char *no = ""; static bool n3ds; static int warned;
#define MS (134055.928 * mul)
static const char *outp; static void finish(const char *why, int code);
#define WARN(...) do { if (warned++ < 12) { printf("[%8.2f ms pc %08X] ", (double)now / MS, r[15] - 8); printf(__VA_ARGS__); printf("\n"); } } while (0)
static u8 *phys(u32 a) { if (a >= 0x20000000 && a < 0x28000000) return fcram + (a - 0x20000000); if (a >= 0x18000000 && a < 0x18600000) return vram + (a - 0x18000000); if (a >= 0x1FF80000 && a < 0x20000000) return axi + (a - 0x1FF80000); return NULL; }
static void remap(void) {
  memset(pg, 0, sizeof pg);
  if (!(sctlr & 1)) { for (u32 i = 0; i < 4096; i++) { pg[i] = i == 0x1FF ? axi - 0x80000 : phys(i << 20); xn[i] = false; } return; }
  u32 *l1 = (u32 *)phys(ttbr & ~0x3FFFu); if (!l1 || !(sctlr & 1u << 23)) { printf("bad page table base %08X\n", ttbr); exit(3); }
  for (u32 i = 0; i < 4096; i++) { u32 d = l1[i]; if ((d & 3) == 2) { if (d >> 20 != i) { printf("not an identity map: %03X -> %08X\n", i, d); exit(3); } pg[i] = i == 0x1FF ? axi - 0x80000 : phys(i << 20); xn[i] = d >> 4 & 1; if (!pg[i]) pg[i] = (u8 *)1; } }
}
// ---- devices
static u8 pend[128], en[128], act[128]; static u32 gic_on, cpu_on, treload, tctl, tflag; static u8 prio[128], targ[128];
static u32 keys, touch_on, tx, ty; static u8 slider = 0x20, evb[4]; static u32 pdc[2][64], lcd[1024]; static u16 cs[0x400]; static u32 csaddr[32]; static u64 csstart[32]; static u16 mic; static int micn; static u64 micnext; static double micph;
static u16 gpio3 = 0x200, i2s1, i2s2; static u8 clk_i2s, gpio2d;
static u64 tper(void) { return (u64)((tctl >> 8 & 255) + 1) * ((u64)treload + 1); }
static void sched(void) { next_ev = ~0ull; if (tctl & 1) next_ev = tstart + tper(); if (mic & 0x8000 && micnext < next_ev) next_ev = micnext; }
static void events(void) {
  while (tctl & 1 && now >= tstart + tper()) { tstart += tper(); if (tctl & 4) { if (tflag) WARN("a timer tick was lost"); tflag = 1; pend[29] = 1; } }
  while (mic & 0x8000 && now >= micnext) { micnext += 4096ull * mul * 16; if (micn >= 16) mic |= 0x800; else { micn += 8; if (micn >= 8) pend[0x5A] = 1; } }
  sched();
}
static bool irqline(void) { if (!gic_on || !cpu_on) return false; for (int i = 0; i < 128; i++) if (act[i]) return false; for (int i = 0; i < 128; i++) if (pend[i] && en[i] && prio[i] < 0xF0 && (i < 32 || targ[i] & 1)) return true; return false; }
static u32 lcdline(int s) { u32 tot = pdc[s][0x24 / 4] + 1; if (tot < 100) tot = 414; double f = fmod((double)now / (2240568.0 * mul), 1.0); return (u32)(f * tot); }
static u32 shown[2]; static void latch(void) { static u32 l[2]; for (int s = 0; s < 2; s++) { u32 c = lcdline(s); if (c < l[s]) shown[s] = pdc[s][0x78 / 4] & 1; l[s] = c; } }
// codec
static u8 cr[256][128], cpage; static int cph, creg, cfill, clen, crd; static u8 cbuf[128]; static u32 codec_writes; static bool copen;
static void codec_done(void) { int i = 0; if (!copen) { creg = cbuf[0] >> 1; crd = cbuf[0] & 1; copen = true; i = 1; } if (!crd) for (; i < clen; i++) { codec_writes++; if (creg == 0) cpage = cbuf[i]; else cr[cpage][creg & 127] = cbuf[i]; if (cpage == 100 && creg == 1 && cbuf[i] == 1) memset(cr[0], 0, 128); creg++; } else if (i < clen) WARN("codec: data after a read address"); }
static u8 codec_byte(void) {
  int p = cpage, q = creg++; if (!strcmp(no, "codec")) return 0xFF; if (p == 100 && q == 37) return cr[100][118] & 0xC0 ? 0x88 : 0; if (p == 100 && q == 38) return 0xCC;
  if (p == 251) { int i = q - 1, k = i / 2; u32 val; if (k < 5) val = touch_on ? tx * 4096 / 320 + 6 : 0x1000; else if (k < 10) val = touch_on ? ty * 4096 / 240 + 8 : 0x1000; else if (k < 18) val = 2048 + (keys >> 28 & 1 ? 1000 : 0) + 30; else val = 2048 - (keys >> 29 & 1 ? 1000 : 0) + 20; return i & 1 ? val : val >> 8; }
  return cr[p][q & 127];
}
// i2c
static u8 mcu[256]; static struct { u8 dev, reg, data; bool rd, haveg, ack; int k; } ib[2];
static u8 mcu_get(int g) { u8 x; switch (g) { case 0: return 0x12; case 1: return 0x34; case 8: return slider; case 9: return 40; case 0x0B: return 77; case 0x0F: return 0x02 | 0x10; case 0x10: case 0x11: case 0x12: case 0x13: x = evb[g - 0x10]; evb[g - 0x10] = 0; if (!(evb[0] | evb[1] | evb[2] | evb[3])) gpio3 |= 0x200; return x; case 0x49: return 0; case 0x4A: return 0x41; default: return mcu[g & 255]; } }
static void i2c_ctl(int b, u8 c) {
  if (!(c & 0x80)) return; typeof(ib[0]) *t = &ib[b]; bool dead = b == 0 && !strcmp(no, "mcu");
  if (c & 2) { t->dev = t->data & 0xFE; t->rd = t->data & 1; t->k = 0; if (!t->rd) t->haveg = false; t->ack = !dead && (b == 0 ? t->dev == 0x4A : t->dev == 0x54 && n3ds); return; }
  if (c & 0x20) { if (!t->rd) WARN("i2c: reading without a read address"); static const u8 stick[4] = { 0x80, 0, 0, 0 }; if (b == 0) t->data = t->reg == 0x7F ? (t->k == 9 ? (n3ds ? 2 : 0) : 0xFF) : mcu_get(t->reg++); else { t->data = stick[t->k & 3]; if (t->k == 1) t->data = keys >> 12 & 6; } t->k++; if (!!(c & 1) != !(c & 0x10)) WARN("i2c: ack/stop bits %02X", c); return; }
  if (c == 0x85) return;
  if (!t->haveg) { t->reg = t->data; t->haveg = true; t->ack = !dead; return; }
  t->ack = !dead; if (dead) return; u8 g = t->reg; if (g != 0x2D) t->reg++; else if (++t->k < 100) return; else { printf("[%8.2f ms] MCU LED\n", (double)now / MS); return; }
  printf("[%8.2f ms] MCU reg %02X = %02X\n", (double)now / MS, g, t->data); if (!((g >= 0x18 && g <= 0x1B) || g == 0x20 || g == 0x22 || g == 0x2C || g == 0x40)) { printf("FORBIDDEN MCU write\n"); exit(4); } mcu[g] = t->data;
  if (g == 0x20) finish(t->data == 1 ? "POWER OFF through the MCU" : "REBOOT through the MCU", 0);
}
// ARM9 stand-in
#include "../../pxi_proto.h"
static const char *sdroot; static FILE *fd[16]; static u8 sync_in; static u32 hseq; static bool stopped; static u64 due; static u8 duebell; static int cmds[16];
#define RSP ((px_rsp_t *)phys(PX_RSP_ADDR))
#define REQ ((px_req_t *)phys(PX_REQ_ADDR))
#define DAT phys(PX_DATA_ADDR)
static char *hostpath(void) { static char o[2048]; const char *p = REQ->path; if (strncmp(p, "sdmc:/", 6)) { WARN("path %s", p); return NULL; } snprintf(o, sizeof o, "%s/%s", sdroot, p + 6); size_t n = strlen(o); if (o[n - 1] == '/') o[n - 1] = 0; return o; }
static bool own(void) { return !strncasecmp(REQ->path, "sdmc:/3ds/dj3/", 14); }
static void a9log(const char *s) { memcpy(RSP->log + RSP->log_len, s, strlen(s)); RSP->log_len += (u32)strlen(s); }
static void a9init(void) { memset(RSP, 0, sizeof *RSP); RSP->magic = PX_MAGIC_RSP; RSP->version = PX_VERSION; RSP->argc = strcmp(no, "screens") ? 2 : 1; RSP->boot_valid = 1; }
static void command(void) {
  px_req_t *q = REQ; i32 res = PX_E_ARG; u32 a0 = q->arg[0], a1 = q->arg[1], a2 = q->arg[2]; char *h; RSP->aux = 0; if (q->magic != PX_MAGIC_REQ || q->seq != hseq + 1) WARN("mailbox: seq %u after %u", q->seq, hseq); hseq = q->seq; if (q->cmd < 16) cmds[q->cmd]++;
  switch (q->cmd) {
  case PX_NOP: res = 0; break;
  case PX_OPEN: { if (!(h = hostpath())) break; if (a0 && !own()) { res = PX_E_DENIED; WARN("write outside our folder refused: %s", q->path); break; } struct stat st; bool ex = !stat(h, &st); if (ex && S_ISDIR(st.st_mode)) { res = PX_E_NOENT; break; } FILE *f = fopen(h, a0 == 0 ? "rb" : a0 == 1 || !ex ? "wb+" : "rb+"); if (!f) { res = PX_E_NOENT; break; } res = PX_E_NOFD; for (int i = 0; i < 16; i++) if (!fd[i]) { fd[i] = f; res = i; fseek(f, 0, SEEK_END); RSP->aux = (u32)ftell(f); break; } break; }
  case PX_READ: if (a0 < 16 && fd[a0] && a2 <= PX_DATA_SIZE) { fseek(fd[a0], (long)a1, SEEK_SET); res = (i32)fread(DAT, 1, a2, fd[a0]); } break;
  case PX_WRITE: if (a0 < 16 && fd[a0] && a2 <= PX_DATA_SIZE) { fseek(fd[a0], (long)a1, SEEK_SET); res = (i32)fwrite(DAT, 1, a2, fd[a0]); } break;
  case PX_SIZE: if (a0 < 16 && fd[a0]) { fseek(fd[a0], 0, SEEK_END); RSP->aux = (u32)ftell(fd[a0]); res = 0; } break;
  case PX_CLOSE: if (a0 < 16 && fd[a0]) { fclose(fd[a0]); fd[a0] = NULL; res = 0; } break;
  case PX_MKDIR: if (!(h = hostpath())) break; mkdir(h); res = 0; break;
  case PX_LIST: { if (!(h = hostpath())) break; DIR *d = opendir(h); if (!d) { res = PX_E_NOENT; break; } u32 at = 0, k = 0; res = 0; struct dirent *e; while ((e = readdir(d))) { if (e->d_name[0] == '.') continue; if (k++ < a0) continue; u32 n = (u32)strlen(e->d_name) + 1, rec = (8 + n + 3) & ~3u; if (at + rec > 4096) { RSP->aux = 1; break; } char p[4096]; snprintf(p, sizeof p, "%s/%s", h, e->d_name); struct stat st; stat(p, &st); px_dirent *o = (px_dirent *)(DAT + at); o->is_dir = S_ISDIR(st.st_mode); o->size = o->is_dir ? 0 : (u32)st.st_size; o->rec = (u16)rec; memcpy(o->name, e->d_name, n); at += rec; res++; } closedir(d); break; } // small pages on purpose: exercises "more"
  case PX_PREPARE_REBOOT: case PX_PREPARE_POWEROFF: for (int i = 0; i < 16; i++) if (fd[i]) { fclose(fd[i]); fd[i] = NULL; } stopped = true; res = 0; printf("[%8.2f ms] ARM9: stopped for %s\n", (double)now / MS, q->cmd == PX_PREPARE_REBOOT ? "reboot" : "power off"); break;
  }
  RSP->result = res; RSP->seq = q->seq;
}
static void a9poll(void) { if (due && now >= due) { due = 0; if (duebell & 0x80) command(); sync_in = duebell; } static int st; if (sync_in && !st && now > 300 * MS) { st = 1; a9log("SD: card present\nSD: simulated card, FAT32\n"); RSP->sd_state = PX_SD_READY; } }
static void sync_out(u8 b) { if (!strcmp(no, "pxi")) return; if (due) WARN("bell %02X while the last one is still running", b); if (stopped) { WARN("bell after stop"); return; } duebell = b; due = now + (u64)(b & 0x80 ? 0.8 * MS : 0.05 * MS); if (b != PX_BELL_READY && b != PX_BELL_GO && !(b & 0x80)) WARN("bell %02X", b); }
// ---- IO
static u32 io(u32 a, int sz, bool wr, u32 x) {
  if (a >= 0x17E00000 && a < 0x17E02000) {
    u32 o = a & 0x1FFF; if (sz != 4) WARN("GIC access of %d bytes at %08X", sz, a);
    if (o == 0 || o == 0xC) return 0;
    if (o == 0x100) { if (wr) cpu_on = x & 1; return cpu_on; } if (o == 0x104 || o == 0x108) return 0xF0;
    if (o == 0x10C) { events(); if (!irqline()) return 0x3FF; int b = -1; for (int i = 0; i < 128; i++) if (pend[i] && en[i] && prio[i] < 0xF0 && (i < 32 || targ[i] & 1) && (b < 0 || prio[i] < prio[b])) b = i; pend[b] = 0; act[b] = 1; return (u32)b; }
    if (o == 0x110) { if (!act[x & 127]) WARN("EOI of an inactive interrupt"); act[x & 127] = 0; return 0; }
    if (o == 0x600) { if (wr) { treload = x; tstart = now; sched(); } return treload; } if (o == 0x604) { events(); return treload - (u32)((now - tstart) / ((tctl >> 8 & 255) + 1)); }
    if (o == 0x608) { if (wr) { tctl = x; tstart = now; sched(); } return tctl; } if (o == 0x60C) { events(); if (wr && x & 1) tflag = 0; return tflag; } if (o >= 0x620 && o <= 0x634) return 0;
    if (o == 0x1000) { if (wr) gic_on = x & 1; return gic_on; }
    if (o >= 0x1100 && o < 0x1300) { u32 n = (o & 0x7F) / 4 * 32; if (n < 128 && wr) for (int i = 0; i < 32; i++) if (x >> i & 1) { if (o < 0x1180) en[n + i] = 1; else if (o < 0x1200) en[n + i] = 0; else if (o < 0x1280) pend[n + i] = 1; else pend[n + i] = 0; } return 0; }
    if (o >= 0x1400 && o < 0x1480) { if (wr) memcpy(prio + (o - 0x1400), &x, 4); u32 y; memcpy(&y, prio + (o - 0x1400), 4); return y; } if (o >= 0x1800 && o < 0x1880) { if (wr) memcpy(targ + (o - 0x1800), &x, 4); u32 y; memcpy(&y, targ + (o - 0x1800), 4); return y; }
    if (o >= 0x1C00 && o < 0x1C20) return 0; WARN("GIC %08X", a); return 0;
  }
  if (a >= 0x10400400 && a < 0x10400600) { int s = a >> 8 & 1, i = (a & 255) / 4; if (sz != 4) { printf("FORBIDDEN: display controller with %d bytes\n", sz); exit(4); } if (i * 4 == 0x54) return lcdline(s); if (wr) { if (i * 4 == 0x78) x = (x & 1) | shown[s] << 4; pdc[s][i] = x; } else if (i * 4 == 0x78) return (pdc[s][i] & 1) | shown[s] << 4; return pdc[s][i]; }
  if (a >= 0x10202000 && a < 0x10203000) { if (wr && (a == 0x10202244 || a == 0x10202A44 || a == 0x10202240 || a == 0x10202A40)) { printf("FORBIDDEN: backlight\n"); exit(4); } if (wr) lcd[(a & 0xFFF) / 4] = x; return lcd[(a & 0xFFF) / 4]; }
  switch (a) {
  case 0x10146000: return ~keys & 0xFFF; case 0x10147010: return sz == 1 ? gpio2d : 0; case 0x10147011: return 0; case 0x10147020: if (wr) gpio3 = (gpio3 & ~1) | (x & 1); return gpio3; case 0x10147022: return 0;
  case 0x101401C0: return 7; case 0x10140FFC: return n3ds ? 7 : 1; case 0x10140104: return 0; case 0x10141200: return strcmp(no, "screens") ? 0x7F : 1; case 0x10141220: clk_i2s = x; return clk_i2s; case 0x10145000: if (wr) i2s1 = x; return i2s1; case 0x10145002: if (wr) i2s2 = x; return i2s2;
  case 0x10142800: if (wr) { cph = x >> 13 & 1; cfill = 0; if ((x & ~0x2000u) != 0x8005) WARN("SPI control %04X", x); if (clen < 1 || clen > 64) WARN("SPI length %d", clen); } return x & 7; case 0x10142804: if (wr && !x) copen = false; return 0; case 0x10142808: clen = (int)x; return 0; case 0x10142810: return 0; case 0x10142818: case 0x1014281C: return 0;
  case 0x1014280C: if (wr) { if (!cph) WARN("SPI fifo direction"); for (int i = 0; i < 4 && cfill < clen; i++) cbuf[cfill++] = x >> i * 8; if (cfill == clen) codec_done(), cfill = 999; return 0; } else { u32 y = 0; if (cph) WARN("SPI fifo direction"); for (int i = 0; i < 4 && cfill < clen; i++, cfill++) y |= (u32)codec_byte() << i * 8; return y; }
  case 0x10162000: if (wr) { if (!(x & 0x8000)) { mic = 0; if (x & 0x1000) micn = 0; } else if (!(mic & 0x8000)) { mic = x; micnext = now + 4096ull * mul * 16; } sched(); } return (mic & ~0x700u) | (micn == 0 ? 0x100 : 0) | (micn >= 8 ? 0x200 : 0) | (micn >= 16 ? 0x400 : 0);
  case 0x10162004: { if (micn == 0) { WARN("microphone read while empty"); return 0; } micn--; bool on = cr[0][81] == 0x80 && i2s1 == 0xC800; i16 p = on ? (i16)(sin(micph) * 9000) : 0; micph += 0.1; i16 q = on ? (i16)(sin(micph) * 9000) : 0; micph += 0.1; return (u16)p | (u32)(u16)q << 16; }
  case 0x10163000: a9poll(); return sync_in; case 0x10163001: if (sz != 1) WARN("bell width"); if (wr) sync_out(x); return 0; case 0x10163004: return 0xC108; case 0x1016300C: WARN("PXI receive read while empty"); return 0;
  }
  if ((a & 0xFFFFFF00) == 0x10144000 || (a & 0xFFFFFF00) == 0x10148000) { int b = a >> 15 & 1; switch (a & 255) { case 0: if (sz != 1) WARN("i2c width"); if (wr) ib[b].data = x; return ib[b].data; case 1: if (wr) i2c_ctl(b, x); return ib[b].ack ? 0x10 : 0; case 2: case 4: return 0; } }
  if (a >= 0x10103000 && a < 0x10103800) {
    u32 o = a & 0x7FF; if (o < 4) { if (wr) cs[o / 2] = x; return cs[o / 2]; } if (o >= 0x400) { u32 c = (o - 0x400) / 32, g = o & 31; if (g == 0xC && !wr) { if (!strcmp(no, "csndpos") || !(cs[0x200 + c * 16] & 0x4000)) return csaddr[c]; return csaddr[c] + (u32)((now - csstart[c]) / (4096ull * mul)) * 2 % (cs[0x200 + c * 16 + 8] | (u32)cs[0x200 + c * 16 + 9] << 16); }
      if (wr) { if (g == 0) { if (x & 0x4000 && !(cs[o / 2] & 0x4000)) csstart[c] = now; } if (g == 0xC) csaddr[c] = x; if (sz == 4) { cs[o / 2] = x; cs[o / 2 + 1] = x >> 16; } else cs[o / 2] = x; } return sz == 4 ? cs[o / 2] | (u32)cs[o / 2 + 1] << 16 : cs[o / 2]; } }
  WARN("unknown IO %s %08X (%d) %08X", wr ? "write" : "read", a, sz, x); return 0;
}
// ---- sound recorder: what the chip would play, taken at the play position
static FILE *wav; static u64 recpos; static u32 wavn; static void record(void) { if (!(cs[0x200] & 0x4000) || !cs[0]) return; u64 p = (now - csstart[0]) / (4096ull * mul); if (p > recpos + 4096) recpos = p; for (; recpos < p; recpos++) { i16 q[2]; for (int c = 0; c < 2; c++) { u32 n = (cs[0x208 + c * 16] | (u32)cs[0x209 + c * 16] << 16) / 2; u8 *m = phys(csaddr[c]); q[c] = m && n ? ((i16 *)m)[recpos % n] : 0; } fwrite(q, 4, 1, wav); wavn++; } }
static void shot(const char *name) { // bottom right part of a picture file without compression: top (both eyes) over bottom, converted by run.py
  char p[512]; snprintf(p, sizeof p, "%s%s.raw", outp, name); FILE *f = fopen(p, "wb"); if (!f) return; bool d3 = (pdc[0][0x70 / 4] >> 4 & 3) == 2; u32 h[2] = { d3, 0 }; fwrite(h, 8, 1, f);
  for (int s = 0; s < 2; s++) for (int eye = 0; eye < 2; eye++) { u32 b = shown[s]; u32 a = pdc[s][(eye ? 0x94 : 0x68) / 4 + b]; int w = s ? 320 : 400; u8 *m = phys(a); u32 fill = lcd[(s ? 0xA04 : 0x204) / 4]; for (int i = 0; i < w * 240; i++) { u16 c = m ? ((u16 *)m)[i] : 0xF81F; if (fill >> 24 & 1) c = (u16)((fill & 0xF8) << 8 | (fill >> 5 & 0x7E0) | (fill >> 19 & 0x1F)); fwrite(&c, 2, 1, f); } }
  fclose(f); printf("[%8.2f ms] picture %s (3D %d, barrier %X, brightness fill %08X)\n", (double)now / MS, name, d3, lcd[0], lcd[0x204 / 4]);
}

static void finish(const char *why, int code) { printf("[%8.2f ms] %s. %llu instructions, %d exceptions, commands:", (double)now / MS, why, (unsigned long long)now, excs); for (int i = 0; i < PX_CMD_COUNT; i++) printf(" %d", cmds[i]); printf(", codec writes %u\n", codec_writes); if (wav) { u8 h[44]; memcpy(h, "RIFF____WAVEfmt \x10\0\0\0\1\0\2\0____----\4\0\x10\0data____", 44); u32 n = wavn * 4, m = n + 36, sr = 32728, br = sr * 4; memcpy(h + 4, &m, 4); memcpy(h + 24, &sr, 4); memcpy(h + 28, &br, 4); memcpy(h + 40, &n, 4); fseek(wav, 0, SEEK_SET); fwrite(h, 44, 1, wav); fclose(wav); } fflush(stdout); exit(code); }
// ---- CPU
static int bank(u32 m) { switch (m & 31) { case 16: case 31: return 0; case 19: return 1; case 23: return 2; case 27: return 3; case 18: return 4; case 17: return 5; } printf("bad mode %02X pc %08X\n", m & 31, r[15]); exit(3); }
static void setcpsr(u32 x) { int a = bank(cpsr), b = bank(x); if (a != b) { bsp[a] = r[13]; blr[a] = r[14]; r[13] = bsp[b]; r[14] = blr[b]; } cpsr = x; if (x & 0x20) { printf("Thumb state\n"); exit(3); } }
static bool jumped; static void enter(u32 mode, u32 off, u32 lr) { u32 o = cpsr; setcpsr((cpsr & ~0x1Fu) | mode | 0x80 | (mode == 0x12 || mode == 0x17 ? 0x100 : 0)); r[14] = lr; spsr[bank(mode)] = o; r[15] = (sctlr & 0x2000 ? 0xFFFF0000u : 0) + off; jumped = true; }
#include <setjmp.h>
static jmp_buf jb; static u32 curpc;
static void _Noreturn dabort(u32 a, u32 st) { dfar = a; dfsr = st; printf("[%8.2f ms] data abort: pc %08X address %08X\n", (double)now / MS, curpc, a); excs++; enter(0x17, 0x10, curpc + 8); longjmp(jb, 1); }
static void _Noreturn undef(u32 op) { printf("[%8.2f ms] undefined: pc %08X op %08X; the simulator may not know it\n", (double)now / MS, curpc, op); excs++; enter(0x1B, 4, curpc + 4); longjmp(jb, 1); }
static inline u8 *mp(u32 a, int sz, bool wr) { (void)wr; u8 *p = pg[a >> 20]; if ((uintptr_t)p > 1) { if (a & (u32)(sz - 1) && !(sctlr >> 22 & 1)) dabort(a, 1); return p + (a & 0xFFFFF); } if ((a >> 12) == 0xFFFF0 && sctlr & 1) { u32 d = *(u32 *)(phys(((u32 *)phys(ttbr & ~0x3FFFu))[0xFFF] & ~0x3FFu) + 0xF0 * 4); return phys(d & ~0xFFFu) + (a & 0xFFF); } if (sctlr & 1 && !p) dabort(a, 5); return NULL; }
static inline u32 rd(u32 a, int sz) { u8 *p = mp(a, sz, false); u32 x = 0; if (!p) { if (a & (u32)(sz - 1)) dabort(a, 1); return io(a, sz, false, 0); } memcpy(&x, p, (size_t)sz); return x; }
static inline void wrm(u32 a, int sz, u32 x) { u8 *p = mp(a, sz, true); if (!p) { if (a & (u32)(sz - 1)) dabort(a, 1); io(a, sz, true, x); return; } memcpy(p, &x, (size_t)sz); }
static inline u32 r4(u32 a) { if (a & 3) dabort(a, 1); return rd(a, 4); } static inline void w4(u32 a, u32 x) { if (a & 3) dabort(a, 1); wrm(a, 4, x); }
static inline u32 ror(u32 x, u32 n) { n &= 31; return n ? x >> n | x << (32 - n) : x; }
#define F_N (cpsr >> 31)
#define F_Z (cpsr >> 30 & 1)
#define F_C (cpsr >> 29 & 1)
#define F_V (cpsr >> 28 & 1)
static inline bool cond(u32 c) { bool q; switch (c >> 1) { case 0: q = F_Z; break; case 1: q = F_C; break; case 2: q = F_N; break; case 3: q = F_V; break; case 4: q = F_C && !F_Z; break; case 5: q = F_N == F_V; break; case 6: q = !F_Z && F_N == F_V; break; default: return true; } return c & 1 ? !q : q; }
static inline void nzcv(u32 n, u32 z, u32 c, u32 o) { cpsr = (cpsr & 0x0FFFFFFF) | n << 31 | z << 30 | c << 29 | o << 28; }
static u32 shifter(u32 op, u32 *co) {
  if (op >> 25 & 1) { u32 n = (op >> 8 & 15) * 2, x = ror(op & 255, n); *co = n ? x >> 31 : F_C; return x; }
  u32 rm = op & 15, x = r[rm], t = op >> 5 & 3, n; if (op >> 4 & 1) { n = r[op >> 8 & 15] & 255; if (rm == 15) x += 4; if (!n) { *co = F_C; return x; } } else { n = op >> 7 & 31; if (!n) { if (t == 0) { *co = F_C; return x; } if (t == 3) { *co = x & 1; return x >> 1 | F_C << 31; } n = 32; } }
  switch (t) { case 0: *co = n <= 32 ? x >> (32 - n) & 1 : 0; return n < 32 ? x << n : 0; case 1: *co = n <= 32 ? x >> (n - 1) & 1 : 0; return n < 32 ? x >> n : 0; case 2: if (n > 31) { *co = x >> 31; return (u32)((i32)x >> 31); } *co = x >> (n - 1) & 1; return (u32)((i32)x >> n); default: x = ror(x, n); *co = x >> 31; return x; }
}
static inline void branch(u32 a) { if (a & 1) { printf("branch to Thumb %08X from %08X\n", a, curpc); exit(3); } r[15] = a & ~3u; jumped = true; }
static void setspsr_ret(u32 pc) { u32 s = spsr[bank(cpsr)]; setcpsr(s); r[15] = pc & ~3u; jumped = true; }
static i32 toint(double x, bool z, bool sg) { if (x != x) return 0; if (!z) x = nearbyint(x); if (sg) return x >= 2147483647.0 ? 2147483647 : x <= -2147483648.0 ? (i32)0x80000000 : (i32)x; return x >= 4294967295.0 ? -1 : x <= 0 ? 0 : (i32)(u32)x; }
static inline float ftz(float x) { return fabsf(x) < 1.17549435e-38f ? copysignf(0, x) : x; }
static void vcmp(double a, double b) { u32 f = a != a || b != b ? 3 : a == b ? 6 : a < b ? 8 : 2; fpscr = (fpscr & 0x0FFFFFFF) | f << 28; }
static void vfp(u32 op) {
  if ((!(fpexc >> 30 & 1) && (op & 0x0FEF0FFF) != 0x0EE80A10) || (cpacr >> 20 & 15) != 15) undef(op);
  bool dbl = op >> 8 & 1; u32 Dn, Nn, Mn; if (dbl) { Dn = op >> 12 & 15; Nn = op >> 16 & 15; Mn = op & 15; } else { Dn = (op >> 12 & 15) << 1 | (op >> 22 & 1); Nn = (op >> 16 & 15) << 1 | (op >> 7 & 1); Mn = (op & 15) << 1 | (op >> 5 & 1); }
  if ((op >> 25 & 7) == 6) { // load, store, two registers
    if ((op & 0x0FE00000) == 0x0C400000) { u32 a = op >> 12 & 15, b = op >> 16 & 15; u32 k = dbl ? Mn * 2 : Mn; if (op >> 20 & 1) { r[a] = v.w[k]; r[b] = v.w[k + 1]; } else { v.w[k] = r[a]; v.w[k + 1] = r[b]; } return; }
    u32 rn = op >> 16 & 15, imm = (op & 255) * 4, a = r[rn]; bool P = op >> 24 & 1, U = op >> 23 & 1, W = op >> 21 & 1, L = op >> 20 & 1;
    if (P && !W) { a = U ? a + imm : a - imm; u32 k = dbl ? Dn * 2 : Dn; for (int i = 0; i < 1 + dbl; i++) if (L) v.w[k + i] = r4(a + i * 4); else w4(a + i * 4, v.w[k + i]); return; }
    u32 n = imm / 4, k = dbl ? Dn * 2 : Dn; if (dbl) n &= ~1u; if (!U) a -= imm; if (k + n > 32) undef(op); u32 q = a; for (u32 i = 0; i < n; i++, q += 4) if (L) v.w[k + i] = r4(q); else w4(q, v.w[k + i]); if (W) r[rn] = U ? r[rn] + imm : r[rn] - imm; return;
  }
  if (op >> 4 & 1) { // core register transfers
    if ((op & 0x0FF00FFF) == 0x0EE00A10 || (op & 0x0FF00FFF) == 0x0EF00A10) { u32 g = op >> 16 & 15, t = op >> 12 & 15; if (op >> 20 & 1) { u32 x = g == 1 ? fpscr : g == 8 ? fpexc : 0; if (t == 15) cpsr = (cpsr & 0x0FFFFFFF) | (x & 0xF0000000); else r[t] = x; } else if (g == 1) fpscr = r[t]; else if (g == 8) fpexc = r[t]; return; }
    u32 k = dbl ? (op >> 16 & 15) * 2 + (op >> 21 & 1) : Nn; if (op >> 20 & 1) r[op >> 12 & 15] = v.w[k]; else v.w[k] = r[op >> 12 & 15]; return;
  }
  u32 o = (op >> 23 & 1) << 3 | (op >> 21 & 1) << 2 | (op >> 20 & 1) << 1 | (op >> 6 & 1);
#define ARITH(T, R, Z) { T n = v.R[Nn], m = v.R[Mn], d = v.R[Dn], q; switch (o) { case 0: q = d + Z(n * m); break; case 1: q = d - Z(n * m); break; case 2: q = -d + Z(n * m); break; case 3: q = -d - Z(n * m); break; case 4: q = n * m; break; case 5: q = -(n * m); break; case 6: q = n + m; break; case 7: q = n - m; break; case 8: q = n / m; break; default: undef(op); } if (q != q) q = (T)NAN; v.R[Dn] = Z(q); return; }
#define ID_(x) (x)
  if (o < 14) { if (dbl) ARITH(double, d, ID_) else ARITH(float, s, ftz) }
  u32 e = op >> 16 & 15, b7 = op >> 7 & 1; u32 di = (op >> 12 & 15) << 1 | (op >> 22 & 1), mi = (op & 15) << 1 | (op >> 5 & 1); if (o == 14) undef(op);
  switch (e) {
  case 0: if (dbl) v.d[Dn] = b7 ? fabs(v.d[Mn]) : v.d[Mn]; else v.w[Dn] = b7 ? v.w[Mn] & 0x7FFFFFFF : v.w[Mn]; return;
  case 1: if (dbl) v.d[Dn] = b7 ? sqrt(v.d[Mn]) : -v.d[Mn]; else if (b7) v.s[Dn] = sqrtf(v.s[Mn]); else v.w[Dn] = v.w[Mn] ^ 0x80000000u; return;
  case 4: if (dbl) vcmp(v.d[Dn], v.d[Mn]); else vcmp(v.s[Dn], v.s[Mn]); return; case 5: if (dbl) vcmp(v.d[Dn], 0); else vcmp(v.s[Dn], 0); return;
  case 7: if (dbl) v.s[di] = ftz((float)v.d[Mn]); else v.d[op >> 12 & 15] = v.s[Mn]; return;
  case 8: { double x = b7 ? (double)(i32)v.w[mi] : (double)v.w[mi]; if (dbl) v.d[Dn] = x; else v.s[Dn] = b7 ? (float)(i32)v.w[mi] : (float)v.w[mi]; return; }
  case 12: case 13: { double x = dbl ? v.d[Mn] : v.s[Mn]; v.w[di] = (u32)toint(x, b7, e & 1); return; }
  }
  undef(op);
}
static void uncond(u32 op) {
  if ((op & 0xFD70F000) == 0xF550F000) return; // pld
  if (op == 0xF57FF01F) return; // clrex
  if ((op & 0xFFF10020) == 0xF1000000) { u32 c = cpsr; if (op >> 18 & 2) { u32 m = (op >> 6 & 7) << 6; c = op >> 18 & 1 ? c | m : c & ~m; } if (op >> 17 & 1) c = (c & ~31u) | (op & 31); setcpsr(c); return; }
  if ((op & 0xFE5FFFE0) == 0xF84D0500) { u32 m = op & 31; int b = bank(m), cb = bank(cpsr); u32 s = b == cb ? r[13] : bsp[b]; bool P = op >> 24 & 1, U = op >> 23 & 1; u32 a = U ? (P ? s + 4 : s) : (P ? s - 8 : s - 4); w4(a, r[14]); w4(a + 4, spsr[cb]); if (op >> 21 & 1) { s = U ? s + 8 : s - 8; if (b == cb) r[13] = s; else bsp[b] = s; } return; }
  if ((op & 0xFE50FFFF) == 0xF8100A00) { u32 n = op >> 16 & 15; bool P = op >> 24 & 1, U = op >> 23 & 1; u32 s = r[n], a = U ? (P ? s + 4 : s) : (P ? s - 8 : s - 4); u32 pc = r4(a), c = r4(a + 4); if (op >> 21 & 1) r[n] = U ? s + 8 : s - 8; setcpsr(c); branch(pc); return; }
  undef(op);
}
static bool wfi_; static u32 excl; static bool exclv;
static void step(void) {
  u32 pc = r[15]; curpc = pc; if (xn[pc >> 20]) { printf("execute from a no-execute area %08X\n", pc); ifsr = 0xD; enter(0x17, 0xC, pc + 4); excs++; return; }
  u8 *pp = pg[pc >> 20]; if ((uintptr_t)pp <= 1 && !(sctlr & 1 && pc >> 12 == 0xFFFF0)) { printf("[%8.2f ms] prefetch abort at %08X, lr %08X\n", (double)now / MS, pc, r[14]); excs++; if (excs > 20) finish("too many exceptions", 5); ifsr = 5; enter(0x17, 0xC, pc + 4); return; }
  u32 op; if ((uintptr_t)pp > 1) op = *(u32 *)(pp + (pc & 0xFFFFF)); else op = r4(pc);
  r[15] = pc + 8; jumped = false; u32 c = op >> 28; if (c == 15) { uncond(op); goto done; } if (c != 14 && !cond(c)) goto done;
  switch (op >> 25 & 7) {
  case 0: if ((op & 0x90) == 0x90) { // multiplies, extra loads
      u32 rd_ = op >> 12 & 15, rn = op >> 16 & 15, rs = op >> 8 & 15, rm = op & 15;
      if (!(op & 0x60)) {
        u32 k = op >> 20 & 31; if (k >= 16) { if ((k & 0x1E) >= 0x18) { bool L = k & 1; int sz = (k & 6) == 0 ? 4 : (k & 6) == 2 ? 8 : (k & 6) == 4 ? 1 : 2; u32 a = r[rn]; if (a & (u32)(sz - 1)) dabort(a, 1); if (L) { excl = a; exclv = true; r[rd_] = rd(a, sz == 8 ? 4 : sz); if (sz == 8) r[rd_ + 1] = r4(a + 4); } else if (exclv && excl == a) { exclv = false; wrm(a, sz == 8 ? 4 : sz, r[rm]); if (sz == 8) w4(a + 4, r[rm + 1]); r[rd_] = 0; } else r[rd_] = 1; break; } if ((k & 0x1B) == 0x10) { u32 a = r[rn]; int sz = k & 4 ? 1 : 4; u32 t = rd(a, sz); wrm(a, sz, r[rm]); r[rd_] = t; break; } undef(op); }
        bool S = k & 1; switch (k >> 1) { case 0: r[rn] = r[rm] * r[rs]; if (S) nzcv(r[rn] >> 31, !r[rn], F_C, F_V); break; case 1: r[rn] = r[rm] * r[rs] + r[rd_]; if (S) nzcv(r[rn] >> 31, !r[rn], F_C, F_V); break;
          case 2: { u64 x = (u64)r[rm] * r[rs] + r[rd_] + r[rn]; r[rd_] = (u32)x; r[rn] = (u32)(x >> 32); break; }
          case 4: case 5: case 6: case 7: { u64 x = k >> 1 & 2 ? (u64)((i64)(i32)r[rm] * (i32)r[rs]) : (u64)r[rm] * r[rs]; if (k >> 1 & 1) x += (u64)r[rn] << 32 | r[rd_]; r[rd_] = (u32)x; r[rn] = (u32)(x >> 32); if (S) nzcv((u32)(x >> 63), !x, F_C, F_V); break; } default: undef(op); }
        break; }
      bool P = op >> 24 & 1, U = op >> 23 & 1, I = op >> 22 & 1, W = op >> 21 & 1, L = op >> 20 & 1; u32 off = I ? (rs << 4 | rm) : r[rm], b = r[rn], a = P ? (U ? b + off : b - off) : b; u32 h = op >> 5 & 3, x = 0, y = 0; bool two = !L && h >= 2, ld = L || h == 2;
      if (two) { if (rd_ & 1) undef(op); if (h == 2) { x = r4(a); y = r4(a + 4); } else { w4(a, r[rd_]); w4(a + 4, r[rd_ + 1]); } } else if (L) x = h == 1 ? rd(a, 2) : h == 2 ? (u32)(i32)(int8_t)rd(a, 1) : (u32)(i32)(i16)rd(a, 2); else wrm(a, 2, r[rd_]);
      if (!P || W) r[rn] = P ? a : (U ? b + off : b - off); if (ld) { r[rd_] = x; if (two) r[rd_ + 1] = y; } break;
    }
    if ((op & 0x01900000) == 0x01000000) { // miscellaneous
      u32 k = op >> 4 & 15, o2 = op >> 21 & 3; if (k == 0) { if (o2 & 1) goto msr; r[op >> 12 & 15] = o2 & 2 ? spsr[bank(cpsr)] : cpsr; break; }
      if (k == 1 && o2 == 1) { branch(r[op & 15]); break; } if (k == 3 && o2 == 1) { u32 a = r[op & 15]; r[14] = pc + 4; branch(a); break; } if (k == 1 && o2 == 3) { u32 x = r[op & 15]; r[op >> 12 & 15] = x ? (u32)__builtin_clz(x) : 32; break; }
      if (k & 8) { u32 rm = r[op & 15], rs = r[op >> 8 & 15], n = op >> 12 & 15, d = op >> 16 & 15; i32 a = (i16)(k & 2 ? rm >> 16 : rm), b = (i16)(k & 4 ? rs >> 16 : rs); if (o2 == 0) r[d] = (u32)(a * b) + r[n]; else if (o2 == 3) r[d] = (u32)(a * b); else if (o2 == 1) { i32 q = (i32)(((i64)(i32)rm * b) >> 16); r[d] = (u32)q + (k & 2 ? 0 : r[n]); } else { i64 q = (i64)((u64)r[d] << 32 | r[n]) + a * b; r[n] = (u32)q; r[d] = (u32)((u64)q >> 32); } break; }
      undef(op); }
    goto dp;
  case 1: if ((op & 0x01900000) == 0x01000000) { if ((op & 0x0FFFFF00) == 0x0320F000) { if ((op & 255) == 3) wfi_ = true; break; } if (op >> 21 & 1) goto msr; undef(op); }
  dp: { u32 co, b = shifter(op, &co), a = r[op >> 16 & 15], d = op >> 12 & 15, o = op >> 21 & 15, x; if ((op >> 16 & 15) == 15 && !(op >> 25 & 1) && op >> 4 & 1) a += 4; bool S = op >> 20 & 1, w = true; u32 cc = co, vv = F_V;
#define ADD(p, q, c) { u64 t = (u64)(p) + (q) + (c); x = (u32)t; cc = (u32)(t >> 32); vv = (~((p) ^ (q)) & ((p) ^ x)) >> 31; }
      switch (o) { case 0: x = a & b; break; case 1: x = a ^ b; break; case 2: ADD(a, ~b, 1) break; case 3: ADD(b, ~a, 1) break; case 4: ADD(a, b, 0) break; case 5: ADD(a, b, F_C) break; case 6: ADD(a, ~b, F_C) break; case 7: ADD(b, ~a, F_C) break; case 8: x = a & b; w = false; break; case 9: x = a ^ b; w = false; break; case 10: ADD(a, ~b, 1) w = false; break; case 11: ADD(a, b, 0) w = false; break; case 12: x = a | b; break; case 13: x = b; break; case 14: x = a & ~b; break; default: x = ~b; }
      if (w && d == 15) { if (S) setspsr_ret(x); else branch(x); break; } if (w) r[d] = x; if (S) nzcv(x >> 31, !x, cc, vv); break; }
  msr: { u32 co, x = op >> 25 & 1 ? shifter(op, &co) : r[op & 15], m = 0; for (int i = 0; i < 4; i++) if (op >> (16 + i) & 1) m |= 0xFFu << i * 8; if (op >> 22 & 1) { int b = bank(cpsr); spsr[b] = (spsr[b] & ~m) | (x & m); } else setcpsr((cpsr & ~(m & ~0x20u)) | (x & m & ~0x20u)); break; }
  case 3: if (op >> 4 & 1) { // media
      u32 k = op >> 20 & 31, q = op >> 5 & 7, d = op >> 12 & 15, n = op >> 16 & 15, rs = r[op >> 8 & 15], m = r[op & 15];
      if (k >= 24) undef(op);
      if (k >= 16) { if (k == 0x15 && (q & 6) == 0) { i64 t = (i64)(i32)m * (i32)rs; if (d != 15) t += (i64)((u64)r[d] << 32); if (q & 1) t += 0x80000000ll; r[n] = (u32)((u64)t >> 32); break; } if (k == 0x10 && !(q & 4)) { if (q & 1) rs = ror(rs, 16); i32 a = (i32)(i16)m * (i16)rs, b = (i32)(i16)(m >> 16) * (i16)(rs >> 16); r[n] = (u32)a + (u32)(q & 2 ? -b : b) + (d != 15 ? r[d] : 0); break; } undef(op); }
      if ((k & 0x1A) == 0x0A && (q & 1) == 0) { u32 sat = n | (k & 1) << 4, sh = op >> 7 & 31; i32 x = q & 2 ? (i32)m >> (sh ? sh : 31) : (i32)(m << sh); if (k & 4) { i64 mx = (1ll << sat) - 1; r[d] = x < 0 ? 0 : x > mx ? (u32)mx : (u32)x; } else { i64 mx = 1ll << sat; r[d] = x > mx - 1 ? (u32)(mx - 1) : x < -mx ? (u32)-mx : (u32)x; } break; }
      if (k == 8 && !(q & 1)) { u32 sh = op >> 7 & 31; r[d] = q & 2 ? (r[n] & 0xFFFF0000) | ((u32)((i32)m >> (sh ? sh : 31)) & 0xFFFF) : (r[n] & 0xFFFF) | (m << sh & 0xFFFF0000); break; }
      if (k >= 8 && q == 3) { u32 x = ror(m, (op >> 10 & 3) * 8); switch (k & 7) { case 2: x = (u32)(i32)(int8_t)x; break; case 3: x = (u32)(i32)(i16)x; break; case 6: x &= 255; break; case 7: x &= 0xFFFF; break; default: undef(op); } r[d] = n == 15 ? x : r[n] + x; break; }
      if (k == 0x0B && q == 1) { r[d] = __builtin_bswap32(m); break; } if (k == 0x0B && q == 5) { r[d] = (m >> 8 & 0xFF00FF) | (m & 0xFF00FF) << 8; break; } if (k == 0x0F && q == 5) { r[d] = (u32)(i32)(i16)__builtin_bswap16((u16)m); break; }
      undef(op); } // fall through: register offset
  case 2: { u32 n = op >> 16 & 15, d = op >> 12 & 15, off = op & 4095, co; if (op >> 25 & 1) off = shifter(op & ~(1u << 25), &co); bool P = op >> 24 & 1, U = op >> 23 & 1, B = op >> 22 & 1, W = op >> 21 & 1, L = op >> 20 & 1; u32 b = r[n], a = P ? (U ? b + off : b - off) : b, x = 0; if (L) x = rd(a, B ? 1 : 4); else wrm(a, B ? 1 : 4, d == 15 ? pc + 8 : r[d]); if (!P || W) r[n] = P ? a : (U ? b + off : b - off); if (L) { if (d == 15) branch(x); else r[d] = x; } break; }
  case 4: { u32 n = op >> 16 & 15, l = op & 0xFFFF, k = (u32)__builtin_popcount(l), b = r[n]; bool P = op >> 24 & 1, U = op >> 23 & 1, H = op >> 22 & 1, W = op >> 21 & 1, L = op >> 20 & 1; u32 a = U ? (P ? b + 4 : b) : (P ? b - k * 4 : b - k * 4 + 4), e = U ? b + k * 4 : b - k * 4, npc = 0; if (a & 3) dabort(a, 1); u32 t[16]; if (L) { for (int i = 0; i < 16; i++) if (l >> i & 1) { t[i] = r4(a); a += 4; } if (W) r[n] = e; for (int i = 0; i < 15; i++) if (l >> i & 1) { if (H && !(l >> 15) && i > 12 && bank(cpsr)) (i == 13 ? bsp : blr)[0] = t[i]; else r[i] = t[i]; } if (l >> 15) { npc = t[15]; if (H) setspsr_ret(npc); else branch(npc); } } else { for (int i = 0; i < 16; i++) if (l >> i & 1) { w4(a, i == 15 ? pc + 8 : H && i > 12 && bank(cpsr) ? (i == 13 ? bsp : blr)[0] : r[i]); a += 4; } if (W) r[n] = e; } break; }
  case 5: if (op >> 24 & 1) r[14] = pc + 4; branch(pc + 8 + (u32)((i32)(op << 8) >> 6)); break;
  case 6: if ((op >> 9 & 7) != 5) undef(op); vfp(op); break;
  case 7: if (op >> 24 & 1) { printf("SVC at %08X\n", pc); excs++; enter(0x13, 8, pc + 4); break; } if ((op >> 9 & 7) == 5) { vfp(op); break; } if ((op >> 8 & 15) == 15 && op >> 4 & 1) { // system registers
      u32 g = (op >> 16 & 15) << 8 | (op >> 21 & 7) << 0 | (op & 15) << 4, o2 = op >> 5 & 7, t = op >> 12 & 15; if (op >> 20 & 1) { u32 x = 0; if (g == 0 && o2 == 5) x = 0; else if (g == 0x100) x = o2 == 0 ? sctlr : o2 == 1 ? actlr : cpacr; else if (g == 0x500) x = o2 ? ifsr : dfsr; else if (g == 0x600) x = dfar; else WARN("mrc %03X %d", g, o2); r[t] = x; }
      else { u32 x = r[t]; if (g == 0x100) { if (o2 == 0) { sctlr = x; remap(); } else if (o2 == 1) actlr = x; else cpacr = x; } else if (g == 0x200) { if (o2 == 0) ttbr = x; } else if (g == 0x300) dacr = x; else if (g == 0x870) remap(); else if (g >> 8 == 7 || g >> 8 == 13) { } else WARN("mcr %03X %d", g, o2); } break; } undef(op);
  }
done: if (!jumped) r[15] = pc + 4;
}
static struct { double t; char w[80]; } sc[200]; static int nsc, isc;
int main(int ac, char **av) {
  fcram = calloc(1, 0x8000000); vram = calloc(1, 0x600000); axi = malloc(0x80000); memset(axi, 0xCD, 0x80000); memset(fcram + 0x1000000, 0xCD, 0x7000000); setvbuf(stdout, NULL, _IOLBF, 4096);
  FILE *f = fopen(av[1], "rb"); static u8 e[8 << 20]; size_t n = fread(e, 1, sizeof e, f); fclose(f); (void)n; u32 entry = *(u32 *)(e + 24), ph = *(u32 *)(e + 28); for (int i = 0; i < *(u16 *)(e + 44); i++) { u32 *p = (u32 *)(e + ph + 32 * i); if (p[0] == 1) memcpy(phys(p[2]), e + p[1], p[4]); }
  sdroot = av[2]; outp = av[3]; for (int i = 4; i < ac; i++) { if (!strncmp(av[i], "clock=", 6)) mul = atoi(av[i] + 6); else if (!strncmp(av[i], "no=", 3)) no = av[i] + 3; else if (!strcmp(av[i], "n3ds")) n3ds = true; else { sc[nsc].t = atof(av[i]); snprintf(sc[nsc++].w, 80, "%s", strchr(av[i], ':') + 1); } }
  char wn[512]; snprintf(wn, sizeof wn, "%ssound.wav", outp); wav = fopen(wn, "wb"); u8 z[44] = { 0 }; fwrite(z, 44, 1, wav);
  static const u32 t2[] = { 450, 209, 449, 449, 0, 207, 209, 453u << 16 | 449, 65536, 413, 2, 402, 402, 402, 1, 2, 406u << 16 | 402 }; for (int s = 0; s < 2; s++) { memcpy(pdc[s], t2, sizeof t2); pdc[s][0x64 / 4] = 402u << 16 | 2; } if (strcmp(no, "pxi")) a9init();
  r[15] = entry; remap(); setjmp(jb); u64 chk = now;
  for (;;) {
    if (now >= chk) { chk = now + 1024; latch(); record(); a9poll(); while (isc < nsc && now >= sc[isc].t * MS) { char *w = sc[isc++].w; if (!strncmp(w, "key=", 4)) keys = strtoul(w + 4, 0, 16); else if (!strncmp(w, "touch=", 6)) { touch_on = 1; sscanf(w + 6, "%u,%u", &tx, &ty); } else if (!strcmp(w, "up")) touch_on = 0; else if (!strncmp(w, "shot=", 5)) shot(w + 5); else if (!strncmp(w, "slider=", 7)) slider = atoi(w + 7); else if (!strncmp(w, "mcu=", 4)) { evb[0] |= strtoul(w + 4, 0, 16); gpio3 &= ~0x200; } else if (!strncmp(w, "stack=", 6)) { u32 a = strtoul(w + 6, 0, 16), k = 0; u32 *m = (u32 *)phys(a); while (m[k] == m[0]) k++; printf("stack at %08X: %u bytes never used\n", a, k * 4); } else if (!strcmp(w, "crash")) { r[15] = 0x40; } else if (!strcmp(w, "end")) finish("end of the script", 0); } }
    if (now >= next_ev) { events(); }
    if ((pend[29] | pend[0x5A]) && !(cpsr & 0x80) && irqline()) { wfi_ = false; enter(0x12, 0x18, r[15] + 4); }
    if (wfi_) { if (pend[29] | pend[0x5A]) wfi_ = false; else { u64 t = next_ev < chk ? next_ev : chk; if (t > now) now = t; else now++; continue; } }
    step(); now++;
  }
}
