// Runs the finished ARM9 program (build/bare9/arm9.elf) from its first instruction on a small ARMv5TE interpreter with models of the MPU, timers, PXI, the SD
// controller and an SD card, and plays the ARM11's part of platform/bare/pxi_proto.h. The models follow docs/facts-bare-arm9.md; they prove the logic, not the console.
//   python tools/cc.py test_arm9.exe tests/test_arm9.c -- build/bare9/arm9.elf build/fat/fat32.img [more images]
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdbool.h>
#include "../platform/bare/pxi_proto.h"
typedef uint8_t u8; typedef uint16_t u16; typedef uint32_t u32; typedef uint64_t u64; typedef int32_t i32; typedef int64_t i64;
static int fails; static const char *what = "start"; static void dump(void);
#define FAIL(...) do { if (fails++ < 20) { printf("FAIL [%s] ", what); printf(__VA_ARGS__); printf("\n"); dump(); } } while (0)
#define CHECK(c, ...) do { if (!(c)) FAIL(__VA_ARGS__); } while (0)

// ---------------------------------------------------------------- machine
static u8 ram[1 << 20], fcram[2 << 20], itcm[0x8000]; static u32 r[16], cpsr, spsr, cp_ctl, cp_reg[8], cp_dp, cp_ip; static u64 now, instr; static bool N, Z, C, V, halted, aborted;
static u16 tmr_cnt[4], tmr_val[4]; static u64 tmr_start; static u8 to9, to11; static u16 pxicnt; static int leftover;
static void dump(void) { printf("   pc %08X lr %08X sp %08X r0-3 %08X %08X %08X %08X, %llu instructions\n", r[15], r[14], r[13], r[0], r[1], r[2], r[3], (unsigned long long)instr); }
// ---- SD card and controller
static u8 *img; static u32 cards; static struct { u16 cfg, port, clk, blk, stop, opt, f32, blk32, bl, bl32, datactl, rst; u32 arg, st, resp[4]; int wpos, left; bool in, out; u32 sec, fifo[128]; u64 t_resp, t_blk, t_ready, t_end, t_det; bool resp_due, blk_due, end_due; u32 cmds, wr; } S;
static struct { int state; bool app, v2, hc; int acmd41; u16 rca; bool bus4, wp, gone; u32 fail_read, fail_write, stat; bool dead_write; } K; static u64 ncmd; static u32 logwr;
static void sdreset(bool v2, bool hc) { memset(&S, 0, sizeof S); memset(&K, 0, sizeof K); K.v2 = v2; K.hc = hc; S.cfg = 0x0200; S.port = 0; S.t_det = ~0ull; }
static u32 r1(void) { u32 v = (u32)K.state << 9 | (now >= S.t_ready ? 0x100 : 0) | (K.app ? 0x20 : 0) | K.stat; K.stat = 0; return v; }
static void sdcmd(u16 v) {
  ncmd++; S.cmds++; u32 a = S.arg, i = v & 63; bool app = v & 64, answer = true; u32 q = 0; if (now >= S.t_ready && K.state == 7) K.state = 4;
  CHECK((S.port & 3) == 0 && !(S.cfg & 0x301), "command %04X with port %X, slot switch %X", v, S.port, S.cfg); CHECK(S.rst == 1 && (S.clk & 0x100), "command %04X without clock or in reset", v); CHECK(S.stop == 0x100 && S.bl == 512 && S.bl32 == 512, "block set-up");
  CHECK(S.f32 & 2 && S.datactl & 2, "32-bit FIFO is off"); CHECK(S.blk == S.blk32 && S.blk, "block counts differ"); CHECK(!S.resp_due && !S.left && !S.end_due, "command %04X while busy", v);
  if (K.state < 4 && i != 7) CHECK((S.clk & 0xFF) == 0x40 || i == 9 || i == 13, "command %u at high speed too early", i);
  CHECK(((S.opt & 0x8000) == 0) == K.bus4 || i == 0 || app, "bus width of card and controller differ"); CHECK(app == (K.app && app), "application command %u without CMD55", i);
  if (K.gone) answer = false; else if (app) switch (i) {
    case 41: CHECK(K.state == 0 && (v & 0x700) == 0x700, "ACMD41"); CHECK(!(a & 0x01000000), "1.8 V asked for"); K.acmd41++; q = 0x00FF8000; if (K.acmd41 > 3) { q |= 0x80000000 | (K.hc && (a & 0x40000000) ? 0x40000000 : 0); K.state = 1; if (K.hc && !(a & 0x40000000)) q = 0x00FF8000, K.state = 0; } break;
    case 6: CHECK(K.state == 4 && a == 2, "ACMD6"); q = r1(); K.bus4 = true; break;
    default: FAIL("ACMD%u", i); }
  else switch (i) {
    case 0: CHECK((v & 0x700) == 0x300, "CMD0 type"); K.state = 0; K.bus4 = false; K.acmd41 = 0; break;
    case 8: CHECK(a == 0x1AA, "CMD8"); if (K.v2) q = a; else { answer = false; K.stat = 1 << 22; } break;
    case 55: CHECK(a >> 16 == (K.state >= 3 ? K.rca : 0), "CMD55 address"); K.app = true; q = r1(); goto done;
    case 2: CHECK(K.state == 1 && (v & 0x700) == 0x600, "CMD2"); K.state = 2; break;
    case 3: CHECK(K.state == 2, "CMD3"); K.state = 3; K.rca = 0xB368; q = 0xB3680500; break;
    case 9: { CHECK(K.state == 3 && a >> 16 == K.rca, "CMD9"); u32 w[4] = { 0 }; if (K.hc) { u32 cs = cards / 1024 - 1; w[0] = 1u << 30; w[1] = cs >> 16; w[2] = cs << 16; } else { u32 cs = cards / 256 - 1; /* mult 6 -> 256 blocks of 512 */ w[1] = 9u << 16 | cs >> 2; w[2] = cs << 30 | 6u << 15; }
      S.resp[3] = w[0] >> 8; S.resp[2] = w[0] << 24 | w[1] >> 8; S.resp[1] = w[1] << 24 | w[2] >> 8; S.resp[0] = w[2] << 24 | w[3] >> 8; } break;
    case 7: CHECK(K.state == 3 && a >> 16 == K.rca, "CMD7"); q = r1(); K.state = 4; break;
    case 16: CHECK(K.state == 4 && a == 512, "CMD16"); q = r1(); break;
    case 13: CHECK(a >> 16 == K.rca, "CMD13"); q = r1(); break;
    case 12: q = r1(); K.state = 4; break;
    case 17: case 18: CHECK(K.state == 4 && now >= S.t_ready, "read in state %d", K.state); q = r1(); S.sec = K.hc ? a : a / 512; CHECK(K.hc || !(a & 511), "byte address"); CHECK(i == 18 || S.blk == 1, "CMD17 with %u blocks", S.blk); CHECK(S.sec + S.blk <= cards, "read past the card"); S.in = true; S.out = false; S.left = S.blk; S.blk_due = true; S.t_blk = now + 3000; S.wpos = 0; break;
    case 24: case 25: CHECK(K.state == 4 && now >= S.t_ready, "write in state %d", K.state); CHECK(!K.wp, "write to a protected card"); q = r1(); S.sec = K.hc ? a : a / 512; CHECK(i == 25 || S.blk == 1, "CMD24 with %u blocks", S.blk); S.out = true; S.in = false; S.left = S.blk; S.wpos = 0; S.wr++; break;
    default: FAIL("command %u is not allowed (value %04X)", i, v); }
  K.app = false;
done:
  if (answer) { if ((v & 0x700) != 0x600 && (v & 0x700) != 0x300) S.resp[0] = q; }
  else { S.left = 0; S.blk_due = false; }
  S.resp_due = true; S.t_resp = now + (answer ? 500 : 5000); if (!answer) K.stat |= 0; S.in = S.in && answer; S.end_due = false; logwr = answer; if (!(v & 0x800)) S.left = 0;
}
static void sdtime(void) {
  if (S.resp_due && now >= S.t_resp) { S.resp_due = false; S.st |= 1; if (!logwr) { S.st |= 1u << 22; } }
  if (S.blk_due && !S.resp_due && now >= S.t_blk && !(S.f32 & 0x100)) {
    S.blk_due = false; if (K.fail_read && !--K.fail_read) { S.st |= 1u << 17 | 4; S.left = 0; K.state = 4; return; }
    memcpy(S.fifo, img + (size_t)S.sec * 512, 512); S.f32 |= 0x300; S.wpos = 0; if (S.blk == 1) S.st |= 4; // the trap: "data end" comes before the block has been read
  }
  if (S.end_due && now >= S.t_end) { S.end_due = false; S.st |= 4; }
}
static u32 sdr(u32 o, int w) {
  sdtime();
  switch (o) {
    case 0x02: return S.port | 0x0200; case 0x1C: { bool det = now >= S.t_det && !K.gone; if (K.gone) S.st |= 8; u32 v = S.st | (det ? 0x20 : 0) | (K.wp ? 0 : 0x80) | (now >= S.t_ready ? 1u << 23 : 0) | (S.resp_due || S.left || S.end_due ? 1u << 30 : 0); return w == 2 ? v & 0xFFFF : v; }
    case 0x0C: case 0x10: case 0x14: case 0x18: return S.resp[(o - 12) / 4]; case 0x100: return S.f32; case 0x24: return S.clk; case 0x28: return S.opt;
    case 0x10C: { CHECK(w == 4, "FIFO width"); if (!(S.f32 & 0x200)) { FAIL("reading an empty FIFO"); return 0; } u32 v = S.fifo[S.wpos++]; S.f32 &= ~0x100; if (S.wpos == 128) { S.f32 &= ~0x200; S.sec++; if (--S.left) { S.blk_due = true; S.t_blk = now + 800; } else if (S.blk > 1) { S.end_due = true; S.t_end = now + 600; } } return v; }
  }
  FAIL("read of SD register %03X", o); return 0;
}
static void sdw(u32 o, u32 v, int w) {
  sdtime(); if (o == 0x1C) { CHECK(w == 4, "STATUS width"); S.st &= v; return; }
  if (o == 0x04) { CHECK(w == 4, "ARG width"); S.arg = v; return; } if (o == 0x20) { CHECK(w == 4 && !v, "IRQ mask"); return; }
  if (o == 0x10C) { CHECK(w == 4 && S.out && S.left && !S.resp_due, "FIFO write"); if (!S.left) return; S.fifo[S.wpos++] = v; S.f32 |= 0x200; if (S.wpos == 128) { S.wpos = 0; if (K.fail_write && !--K.fail_write) { S.st |= 1u << 17 | 4; S.left = 0; K.state = 4; S.f32 &= ~0x200; return; } if (S.sec < cards) memcpy(img + (size_t)S.sec * 512, S.fifo, 512); else FAIL("write past the card"); S.sec++; S.f32 &= ~0x200; if (!--S.left) { S.end_due = true; S.t_end = now + 900; K.state = 7; S.t_ready = now + 20000; } } return; }
  CHECK(w == 2, "SD register %03X written with width %d", o, w);
  switch (o) {
    case 0x00: sdcmd((u16)v); return; case 0x02: CHECK(v == 0, "PORT SELECT = %X", v); S.port = (u16)v; return; case 0x08: S.stop = (u16)v; return; case 0x0A: S.blk = (u16)v; return; case 0x24: S.clk = (u16)v; return; case 0x26: S.bl = (u16)v; return; case 0x28: S.opt = (u16)v; return;
    case 0xD8: S.datactl = (u16)v; return; case 0xE0: if (!(v & 1)) { S.st = 0; S.clk = S.opt = S.stop = 0; } else if (!S.rst) S.t_det = now + 500000; S.rst = v & 1; return; case 0x100: S.f32 = (S.f32 & (v & 0x400 ? 0 : 0x300)) | (v & 0x1802); if (v & 0x400) S.wpos = 0; return; case 0x104: S.bl32 = (u16)v; return; case 0x108: S.blk32 = (u16)v; return;
    case 0x34: case 0x38: case 0xF4: case 0xFC: case 0xFE: return;
  }
  FAIL("write to SD register %03X", o);
}
// ---- MPU and bus
static int region(u32 a) { for (int n = 8; n--;) if (cp_reg[n] & 1) { u32 sz = cp_reg[n] >> 1 & 31; u32 m = sz >= 31 ? 0 : ~((2u << sz) - 1); if ((a & m) == (cp_reg[n] & m & ~0xFFFu)) return n; } return -1; }
static bool may(u32 a, bool wr, bool code) { if (!(cp_ctl & 1)) return true; int n = region(a); if (n < 0) return false; u32 p = (code ? cp_ip : cp_dp) >> (4 * n) & 15; return code ? p == 1 || p == 3 || p == 5 : p == 1 || p == 3 || (p == 5 && !wr); }
static u8 *mem(u32 a) { if (a - 0x08000000u < sizeof ram) return ram + (a & 0xFFFFF); if (a - 0x27E00000u < sizeof fcram) return fcram + (a - 0x27E00000u); if (a - 0x01FF8000u < sizeof itcm && !(cp_ctl & 1)) return itcm + (a - 0x01FF8000u); return NULL; }
static u32 io(u32 a, u32 v, int w, bool wr) {
  if (a - 0x10007000u < 0x200) { if (wr) sdw(a & 0x1FF, v, w); else return sdr(a & 0x1FF, w); return 0; }
  if (a == 0x10000020) { CHECK(w == 2, "SDMMCCTL width"); if (wr) { CHECK(v == 0x48 || v == 0x49, "SDMMCCTL = %X", v); S.cfg = (u16)v; } return S.cfg; }
  if (a - 0x10003000u < 16) { u32 n = (a & 15) / 4; CHECK(w == 2, "timer width"); if (wr) { if (a & 2) { tmr_cnt[n] = (u16)v; if (!n) tmr_start = now; } else tmr_val[n] = (u16)v; return 0; } u64 t = tmr_cnt[0] & 0x80 ? now - tmr_start : 0; return a & 2 ? tmr_cnt[n] : (u32)(t >> (16 * n)) & 0xFFFF; }
  if (a == 0x10008000 && !wr) { CHECK(w == 1, "SYNC width"); return to9; } if (a == 0x10008001 && wr) { CHECK(w == 1, "SYNC width"); to11 = (u8)v; return 0; }
  if (a == 0x10008004) { if (wr) pxicnt = (u16)v; return (leftover ? 0 : 0x100) | 0x8001; } if (a == 0x1000800C && !wr) { if (leftover) leftover--; return 0xDEADBEEF; }
  if (wr && (a == 0x10001000 || a == 0x10001004 || (a >= 0x1000201C && a < 0x10002100 && (a - 0x1000201C) % 0x1C == 0))) return 0;
  FAIL("%s of %08X, value %X", wr ? "write" : "read", a, v); return 0;
}
static void exception(u32 vec, u32 mode, u32 lr) { spsr = cpsr | (u32)N << 31 | (u32)Z << 30 | (u32)C << 29 | (u32)V << 28; cpsr = (cpsr & ~0x3Fu) | mode | 0x80; r[14] = lr; u32 a; memcpy(&a, ram + vec, 4); CHECK(a == 0xE51FF004, "vector %X", vec); memcpy(&r[15], ram + vec + 4, 4); aborted = true; }
static u32 rd(u32 a, int w) { if (aborted) return 0; if (a & (u32)(w - 1)) FAIL("unaligned read of %08X", a); if (!may(a, false, false)) { exception(0x28, 0x17, r[15] + 8); return 0; } u8 *p = mem(a); if (p) { u32 v = 0; memcpy(&v, p, (size_t)w); return v; } if (a >> 24 == 0x10) return io(a, 0, w, false); FAIL("read of %08X", a); return 0; }
static void wrt(u32 a, u32 v, int w) { if (aborted) return; if (a & (u32)(w - 1)) FAIL("unaligned write of %08X", a); if (!may(a, true, false)) { exception(0x28, 0x17, r[15] + 8); return; } u8 *p = mem(a); if (p) { memcpy(p, &v, (size_t)w); return; } if (a >> 24 == 0x10) { io(a, v, w, true); return; } FAIL("write of %08X", a); }
// ---- CPU: r[15] = address of the instruction while it runs
static u32 rg(int n) { return n == 15 ? r[15] + 8 : r[n]; }
static u32 shift(u32 v, int t, u32 n, bool imm, bool *co) { *co = C; if (imm && !n) { if (t == 1 || t == 2) n = 32; else if (t == 3) { *co = v & 1; return (u32)C << 31 | v >> 1; } else return v; } if (!n) return v;
  switch (t) { case 0: *co = n <= 32 ? v >> (32 - n) & 1 : 0; return n < 32 ? v << n : 0; case 1: *co = n <= 32 ? v >> (n - 1) & 1 : 0; return n < 32 ? v >> n : 0; case 2: if (n > 31) { *co = v >> 31; return (u32)((i32)v >> 31); } *co = v >> (n - 1) & 1; return (u32)((i32)v >> n); } n &= 31; if (n) v = v >> n | v << (32 - n); *co = v >> 31; return v; }
static u32 addc(u32 a, u32 b, u32 c, bool f) { u64 s = (u64)a + b + c; u32 v = (u32)s; if (f) { C = s >> 32; V = (~(a ^ b) & (a ^ v)) >> 31; N = v >> 31; Z = !v; } return v; }
static void jump(u32 a) { CHECK(!(a & 3), "Thumb or crooked jump to %08X", a); r[15] = a - 4; }
static void step(void) {
  aborted = false; u32 pc = r[15]; instr++; now++; if (!may(pc, false, true) || !mem(pc)) { FAIL("no code at %08X", pc); halted = true; return; } u32 o; memcpy(&o, mem(pc), 4); bool co; int c = (int)(o >> 28);
  bool ok; switch (c >> 1) { case 0: ok = Z; break; case 1: ok = C; break; case 2: ok = N; break; case 3: ok = V; break; case 4: ok = C && !Z; break; case 5: ok = N == V; break; case 6: ok = !Z && N == V; break; default: ok = true; } if ((c & 1) && c != 15) ok = !ok;
  if (c == 14 || c == 15) ok = true; if (c == 15) { if ((o & 0x0D70F000) == 0x0550F000) { r[15] += 4; return; } FAIL("instruction %08X at %08X", o, pc); halted = true; return; }
  if (!ok) { r[15] += 4; return; }
  int rn = o >> 16 & 15, rdn = o >> 12 & 15, rs = o >> 8 & 15, rm = o & 15;
  if ((o & 0x0FFFFFD0) == 0x012FFF10) { u32 t = rg(rm); if (o & 0x20) r[14] = pc + 4; jump(t); }
  else if ((o & 0x0FFF0FF0) == 0x016F0F10) { u32 v = r[rm]; int n = 0; while (n < 32 && !(v >> (31 - n) & 1)) n++; r[rdn] = (u32)n; }
  else if ((o & 0x0FBF0FFF) == 0x010F0000) r[rdn] = o & 0x00400000 ? spsr : cpsr | (u32)N << 31 | (u32)Z << 30 | (u32)C << 29 | (u32)V << 28;
  else if ((o & 0x0DB0F000) == 0x0120F000) { u32 v = o & 0x02000000 ? (o & 255) >> (2 * rs) | (rs ? (o & 255) << (32 - 2 * rs) : 0) : r[rm]; CHECK(!(o & 0x00400000), "msr spsr"); if (o & 0x00010000) { cpsr = (cpsr & ~0xFFu) | (v & 0xFF); CHECK((v & 0xC0) == 0xC0, "interrupts on"); } if (o & 0x00080000) { N = v >> 31; Z = v >> 30 & 1; C = v >> 29 & 1; V = v >> 28 & 1; } }
  else if ((o & 0x0FC000F0) == 0x00000090) { u32 v = r[rm] * r[rs] + (o & 0x00200000 ? r[rdn] : 0); r[rn] = v; if (o & 0x00100000) { N = v >> 31; Z = !v; } }
  else if ((o & 0x0F8000F0) == 0x00800090) { u64 v = o & 0x00400000 ? (u64)((i64)(i32)r[rm] * (i32)r[rs]) : (u64)r[rm] * r[rs]; if (o & 0x00200000) v += (u64)r[rn] << 32 | r[rdn]; r[rdn] = (u32)v; r[rn] = (u32)(v >> 32); if (o & 0x00100000) { N = v >> 63; Z = !v; } }
  else if ((o & 0x0F900090) == 0x01000080) { i32 x = o & 0x20 ? (i32)r[rm] >> 16 : (int16_t)r[rm], y = o & 0x40 ? (i32)r[rs] >> 16 : (int16_t)r[rs]; int k = o >> 21 & 3; if (k == 3) r[rn] = (u32)(x * y); else if (k == 0) r[rn] = (u32)(x * y) + r[rdn]; else { FAIL("DSP multiply %08X", o); halted = true; } }
  else if ((o & 0x0E000090) == 0x00000090 && (o & 0x60)) { // halfword, signed, double
    u32 of = o & 0x00400000 ? (o >> 4 & 0xF0) | (o & 15) : r[rm], b = rg(rn), a = o & 0x01000000 ? (o & 0x00800000 ? b + of : b - of) : b, e = o & 0x00800000 ? b + of : b - of; int k = o >> 5 & 3; bool ld = o & 0x00100000; u32 v = 0, v2 = 0;
    if (ld) { v = k == 1 ? rd(a, 2) : k == 2 ? (u32)(i32)(int8_t)rd(a, 1) : (u32)(i32)(int16_t)rd(a, 2); } else if (k == 1) wrt(a, rg(rdn) & 0xFFFF, 2); else if (k == 2) { v = rd(a, 4); v2 = rd(a + 4, 4); } else { wrt(a, r[rdn], 4); wrt(a + 4, r[rdn + 1], 4); }
    if (aborted) return; if (!(o & 0x01000000) || (o & 0x00200000)) r[rn] = e; if (ld) r[rdn] = v; else if (k == 2) { r[rdn] = v; r[rdn + 1] = v2; } }
  else if ((o & 0x0C000000) == 0) {
    u32 b; if (o & 0x02000000) { b = o & 255; int n = 2 * rs; co = C; if (n) { b = b >> n | b << (32 - n); co = b >> 31; } } else { bool im = !(o & 0x10); u32 v = rm == 15 ? pc + (im ? 8 : 12) : r[rm]; b = shift(v, o >> 5 & 3, im ? o >> 7 & 31 : r[rs] & 255, im, &co); }
    int op = o >> 21 & 15; bool f = o & 0x00100000; u32 a = rg(rn), v = 0; if (!f && op >= 8 && op < 12) { FAIL("instruction %08X at %08X", o, pc); halted = true; return; }
    switch (op) { case 0: case 8: v = a & b; break; case 1: case 9: v = a ^ b; break; case 2: case 10: v = addc(a, ~b, 1, f); break; case 3: v = addc(b, ~a, 1, f); break; case 4: case 11: v = addc(a, b, 0, f); break; case 5: v = addc(a, b, C, f); break; case 6: v = addc(a, ~b, C, f); break; case 7: v = addc(b, ~a, C, f); break; case 12: v = a | b; break; case 13: v = b; break; case 14: v = a & ~b; break; case 15: v = ~b; }
    if (f && !(op >= 2 && op <= 7) && op != 10 && op != 11) { N = v >> 31; Z = !v; C = co; } if (op < 8 || op > 11) { if (rdn == 15) jump(v); else r[rdn] = v; } }
  else if ((o & 0x0C000000) == 0x04000000) {
    if ((o & 0x02000010) == 0x02000010) { FAIL("undefined %08X", o); halted = true; return; } u32 of = o & 0x02000000 ? shift(r[rm], o >> 5 & 3, o >> 7 & 31, true, &co) : o & 0xFFF, b = rg(rn), e = o & 0x00800000 ? b + of : b - of, a = o & 0x01000000 ? e : b; int w = o & 0x00400000 ? 1 : 4; bool ld = o & 0x00100000; u32 v = 0;
    if (ld) v = rd(a, w); else wrt(a, w == 1 ? rg(rdn) & 255 : rdn == 15 ? pc + 12 : r[rdn], w); if (aborted) return; if (!(o & 0x01000000) || (o & 0x00200000)) r[rn] = e; if (ld) { if (rdn == 15) jump(v); else r[rdn] = v; } }
  else if ((o & 0x0E000000) == 0x08000000) { int n = 0; for (int i = 0; i < 16; i++) n += o >> i & 1; u32 b = r[rn], a = o & 0x00800000 ? (o & 0x01000000 ? b + 4 : b) : (o & 0x01000000 ? b - 4 * (u32)n : b - 4 * (u32)n + 4), e = o & 0x00800000 ? b + 4 * (u32)n : b - 4 * (u32)n; CHECK(!(o & 0x00400000), "ldm^"); u32 t[16] = { 0 };
    if (o & 0x00100000) { for (int i = 0; i < 16; i++) if (o >> i & 1) { t[i] = rd(a, 4); a += 4; } if (aborted) return; if (o & 0x00200000) r[rn] = e; for (int i = 0; i < 15; i++) if (o >> i & 1) r[i] = t[i]; if (o >> 15 & 1) jump(t[15]); }
    else { for (int i = 0; i < 16; i++) if (o >> i & 1) { wrt(a, i == 15 ? pc + 12 : r[i], 4); a += 4; } if (aborted) return; if (o & 0x00200000) r[rn] = e; } }
  else if ((o & 0x0E000000) == 0x0A000000) { u32 t = pc + 8 + (u32)((i32)(o << 8) >> 6); if (o & 0x01000000) r[14] = pc + 4; jump(t); }
  else if ((o & 0x0F000F10) == 0x0E000F10) { int op2 = o >> 5 & 7; u32 v = r[rdn]; CHECK(!(o & 0x00100000), "mrc"); if (rn == 1) cp_ctl = v; else if (rn == 6) cp_reg[rm] = v; else if (rn == 5) { if (op2 == 2) cp_dp = v; else if (op2 == 3) cp_ip = v; else FAIL("cp15 5"); } else if (rn == 7 && rm == 0 && op2 == 4) halted = true; else if (rn != 7 && rn != 2 && rn != 3) FAIL("cp15 register %d", rn); }
  else if ((o & 0x0F000000) == 0x0F000000) { exception(0x10, 0x13, pc + 4); return; }
  else { exception(0x18, 0x1B, pc + 4); return; }
  if (!aborted) r[15] += 4;
}
// ---------------------------------------------------------------- the ARM11's side
#define Q ((px_req_t *)(void *)(fcram + (PX_REQ_ADDR - 0x27E00000u)))
#define P ((px_rsp_t *)(void *)(fcram + (PX_RSP_ADDR - 0x27E00000u)))
#define D (fcram + (PX_DATA_ADDR - 0x27E00000u))
static u32 seq; static u64 longest;
static bool until(bool (*f)(void), u32 ms) { u64 end = now + (u64)ms * 67028; while (!f()) { if (halted || now > end) return f(); step(); } return true; }
static u8 want; static bool answered(void) { return to11 == want && P->seq == seq; } static bool heardready(void) { return to11 == PX_BELL_READY || to11 == PX_BELL_GO; } static bool heardgo(void) { return to11 == PX_BELL_GO; } static bool sddone(void) { return P->sd_state != PX_SD_STARTING; } static bool never(void) { return false; }
static int call(u32 cmd, const char *path, u32 a, u32 b, u32 c) { if (path) strcpy(Q->path, path); Q->cmd = cmd; Q->arg[0] = a; Q->arg[1] = b; Q->arg[2] = c; Q->seq = ++seq; want = (u8)(0x80 | (seq & 0x7F)); to9 = want; u64 t = now; if (!until(answered, 15000)) { FAIL("no answer to command %u %s", cmd, path ? path : ""); return -99; } if (now - t > longest) longest = now - t; return P->result; }
static u8 *elf; static u32 entry;
static bool boot(int args, int order, u32 r2) { // order 0 ARM11 first, 1 ARM9 first, 2 ARM11 rings its first command at once
  for (u32 i = 0; i < sizeof ram; i++) ram[i] = (u8)(i * 7 + 13); for (u32 i = 0; i < sizeof fcram; i++) fcram[i] = (u8)(i * 5 + 1); memset(itcm, 0x5A, sizeof itcm); memset(cp_reg, 0, sizeof cp_reg); cp_ctl = 0x00052078; cp_dp = cp_ip = 0; halted = false; cpsr = 0xD3; now += 1000; to9 = 0x99; to11 = 0x11; leftover = 5; seq = 0; memset(tmr_cnt, 0x80, sizeof tmr_cnt);
  u32 ph; memcpy(&ph, elf + 28, 4); u32 p[8]; memcpy(p, elf + ph, 32); memcpy(ram + (p[2] & 0xFFFFF), elf + p[1], p[4]); memcpy(&entry, elf + 24, 4);
  for (int i = 0; i < 16; i++) r[i] = 0xE0000000u + (u32)i; u32 t[8] = { 0x01FFB100, 0x01FFB180, 0x18300000, 0x18300000, 0x18346500, 0x18400000, 0x18400000, 0x18446500 }; memcpy(itcm + 0x3000, t, 8); memcpy(itcm + 0x3180, t + 2, 24); strcpy((char *)itcm + 0x3100, "sdmc:/luma/payloads/dj3.firm");
  r[0] = (u32)args; r[1] = 0x01FFB000; r[2] = r2; r[15] = entry;
  if (order == 1) { until(never, 30); CHECK(to11 == PX_BELL_READY, "ARM9 does not wait for the ARM11"); CHECK(!S.cmds, "card touched before the handshake"); }
  memset(Q, 0, sizeof *Q); Q->magic = PX_MAGIC_REQ; Q->version = PX_VERSION; to9 = PX_BELL_READY; if (!until(heardready, 5000)) { FAIL("no READY"); return false; } to9 = PX_BELL_GO; if (!until(heardgo, 5000)) { FAIL("no GO"); return false; }
  CHECK(!leftover, "FIFO not emptied"); CHECK(P->magic == PX_MAGIC_RSP && P->version == PX_VERSION, "mailbox");
  if (order == 2) CHECK(call(PX_NOP, NULL, 0, 0, 0) == 0, "first command");
  return until(sddone, 5000);
}
static void show(void) { fwrite(P->log, 1, P->log_len, stdout); }
static u8 pat(u32 i) { return (u8)(i * 2654435761u >> 23); }
int main(int argc, char **argv) {
  if (argc < 3) return 2; FILE *f = fopen(argv[1], "rb"); if (!f) { printf("no %s\n", argv[1]); return 2; } elf = calloc(1, 4 << 20); if (!fread(elf, 1, 4 << 20, f)) return 2; fclose(f);
  for (int k = 2; k < argc; k++) {
    f = fopen(argv[k], "rb"); if (!f) { printf("no %s\n", argv[k]); return 2; } fseek(f, 0, SEEK_END); long sz = ftell(f); rewind(f); cards = ((u32)(sz / 512) + 1023) / 1024 * 1024; u8 *base = calloc(cards, 512); if (!fread(base, 1, (size_t)sz, f)) return 2; fclose(f); img = malloc((size_t)cards * 512);
    static const struct { const char *n; int args, order; u32 r2; bool v2, hc; } T[] = { { "SDHC, ARM11 first", 2, 0, 0x0004BEEF, true, true }, { "SDSC v2, ARM9 first", 1, 1, 0x0001BEEF, true, false }, { "SDSC v1, command at once, no loader magic", 2, 2, 0x1234, false, false } };
    for (int t = 0; t < 3; t++) {
      what = T[t].n; memcpy(img, base, (size_t)cards * 512); sdreset(T[t].v2, T[t].hc); u64 i0 = instr; longest = 0; if (!boot(T[t].args, T[t].order, T[t].r2)) { FAIL("start"); show(); continue; }
      if (!t && k == 2) show();
      CHECK(P->sd_state == PX_SD_READY, "sd_state %u", P->sd_state); CHECK(P->sd_sectors == cards, "size %u, not %u", P->sd_sectors, cards); CHECK(P->boot_valid == (t < 2) && P->argc == (t == 0 ? 2u : t == 1 ? 1u : 0u) && (t || (P->fb[0] == 0x18300000 && P->fb[5] == 0x18446500 && !strcmp(P->argv0, "sdmc:/luma/payloads/dj3.firm"))), "boot fields %u %u %X %s", P->boot_valid, P->argc, P->fb[0], P->argv0);
      CHECK((cp_ctl & 0x51005) == 0x1005 && !may(0x10006000, false, false) && !may(0x10006FFF, true, false) && !may(0x10012000, false, false) && may(0x10007000, true, false) && may(0x10005FFC, true, false) && may(0x1000FFFF, true, false) && !may(0x10010000, false, false) && !may(0x10144000, false, false) && !may(0x10160000, false, false) && !may(0x10161000, false, false) && !may(0x20000000, true, false) && !may(0x1FF80000, true, false) && may(0x27FFFFFF, true, false) && !may(0, false, false), "MPU"); CHECK(K.bus4, "4-bit bus"); CHECK((S.clk & 0x1FF) == 0x101, "clock %X", S.clk);
      // files
      int fd = call(PX_OPEN, "sdmc:/boot.firm", 0, 0, 0); CHECK(fd >= 0 && P->aux == 30000, "open %d", fd); CHECK(call(PX_READ, NULL, (u32)fd, 0, PX_DATA_SIZE) == 30000, "read"); static u8 a[30000]; memcpy(a, D, 30000); CHECK(call(PX_READ, NULL, (u32)fd, 1237, 5555) == 5555 && !memcmp(D, a + 1237, 5555), "crooked read"); CHECK(call(PX_READ, NULL, (u32)fd, 30000, 10) == 0 && call(PX_READ, NULL, 77, 0, 1) == PX_E_ARG && call(PX_READ, NULL, (u32)fd, 0, PX_DATA_SIZE + 1) == PX_E_ARG, "limits"); CHECK(call(PX_CLOSE, NULL, (u32)fd, 0, 0) == 0, "close");
      u32 w0 = S.wr; CHECK(call(PX_OPEN, "sdmc:/boot.firm", 2, 0, 0) == PX_E_DENIED && call(PX_OPEN, "sdmc:/3ds/dj3/../../boot.firm", 1, 0, 0) == PX_E_DENIED && call(PX_MKDIR, "sdmc:/new", 0, 0, 0) == PX_E_DENIED && S.wr == w0, "write protection of other folders"); CHECK(call(PX_MKDIR, "sdmc:/3ds", 0, 0, 0) == 0 && call(PX_MKDIR, "sdmc:/3ds/dj3", 0, 0, 0) == 0 && S.wr == w0, "existing folders"); CHECK(call(PX_MKDIR, "sdmc:/3ds/dj3/rec", 0, 0, 0) == 0, "mkdir");
      int n = call(PX_LIST, "sdmc:/music", 0, 0, 0); CHECK(n == 8 && P->aux == 0, "list %d", n); u32 at = 0; bool seen = false; for (int i = 0; i < n; i++) { px_dirent *d = (px_dirent *)(void *)(D + at); CHECK(d->rec >= 12 && !(d->rec & 3), "record"); seen |= !strcmp(d->name, "Übergröße – Straße.wav") && d->size == 41000 && !d->is_dir; at += d->rec; } CHECK(seen, "long name in the list");
      if (t == 0) K.fail_read = 9; if (t == 1) K.fail_write = 20; // one bad block in the middle: the driver has to repeat
      fd = call(PX_OPEN, "sdmc:/3ds/dj3/rec/mix000.wav", 1, 0, 0); CHECK(fd >= 0, "create %d", fd); u32 tot = 0; for (int i = 0; i < 3; i++) { u32 m = 60000 + (u32)i; for (u32 j = 0; j < m; j++) D[j] = pat(tot + j); CHECK(call(PX_WRITE, NULL, (u32)fd, 44 + tot, m) == (i32)m, "write %d", P->result); tot += m; } memset(D, 9, 44); CHECK(call(PX_WRITE, NULL, (u32)fd, 0, 44) == 44, "header"); CHECK(call(PX_SIZE, NULL, (u32)fd, 0, 0) == 0 && P->aux == tot + 44, "size"); CHECK(call(PX_CLOSE, NULL, (u32)fd, 0, 0) == 0, "close");
      fd = call(PX_OPEN, "SDMC:/3ds/DJ3/rec/MIX000.WAV", 0, 0, 0); CHECK(fd >= 0 && call(PX_READ, NULL, (u32)fd, 44, tot) == (i32)tot, "read back"); u32 bad = 0; for (u32 j = 0; j < tot; j++) bad += D[j] != pat(j); CHECK(!bad, "%u bytes wrong", bad); CHECK(!K.fail_read && !K.fail_write, "error injection not reached"); CHECK(P->sd_state == PX_SD_READY, "state after an error");
      fd = call(PX_OPEN, "sdmc:/3ds/dj3/rec/open.bin", 2, 0, 0); memset(D, 0x77, 700); CHECK(call(PX_WRITE, NULL, (u32)fd, 0, 700) == 700, "write"); // not closed on purpose
      if (t == 2) { K.gone = true; CHECK(call(PX_OPEN, "sdmc:/boot.firm", 0, 0, 0) < 0 && P->sd_state == PX_SD_FAILED, "card pulled out"); K.gone = false; CHECK(call(PX_OPEN, "sdmc:/boot.firm", 0, 0, 0) < 0, "goes on with another card"); }
      else { CHECK(call(t ? PX_PREPARE_REBOOT : PX_PREPARE_POWEROFF, NULL, 0, 0, 0) == 0, "prepare"); u32 c0 = S.cmds; until(never, 50); CHECK(halted && S.cmds == c0, "does not stop"); CHECK(P->dead == 0, "crashed: %u at %08X", P->dead, P->dead_lr);
        memcpy(base, base, 0); u32 c = 0; for (size_t i = 0; i + 700 < (size_t)cards * 512 && !c; i += 512) c = img[i] == 0x77 && !memcmp(img + i, img + i + 1, 699) && img[i + 700] == 0; CHECK(c, "open file was not finished"); }
      printf("%-40s %s: %u SD commands, %.1f million instructions, longest answer %.0f ms, %s\n", T[t].n, argv[k], S.cmds, (double)(instr - i0) / 1e6, (double)longest / 67028, fails ? "FAIL" : "ok"); fflush(stdout);
    }
    // no card, protected card, card that dies
    what = "no card"; memcpy(img, base, (size_t)cards * 512); sdreset(true, true); K.gone = true; CHECK(boot(1, 0, 0xBEEF) && P->sd_state == PX_SD_FAILED, "state %u", P->sd_state); CHECK(call(PX_OPEN, "sdmc:/boot.firm", 0, 0, 0) == PX_E_NOSD && call(PX_LIST, "sdmc:/", 0, 0, 0) == PX_E_NOSD && call(PX_PREPARE_REBOOT, NULL, 0, 0, 0) == 0, "answers without a card"); if (k == 2) show();
    what = "protected card"; sdreset(true, true); K.wp = true; CHECK(boot(1, 0, 0xBEEF) && P->sd_state == PX_SD_READONLY, "state %u", P->sd_state); CHECK(call(PX_OPEN, "sdmc:/3ds/dj3/config.bin", 1, 0, 0) == PX_E_DENIED && !S.wr, "write to a protected card"); CHECK(call(PX_OPEN, "sdmc:/3ds/dj3/config.bin", 0, 0, 0) >= 0, "read of a protected card");
    what = "exception"; exception(0x28, 0x17, 0x08001234); until(never, 5); CHECK(halted && P->dead == 4 && P->dead_lr == 0x08001234, "abort handler: %u", P->dead);
    free(base); free(img);
  }
  printf("%s\n", fails ? "FAILED" : "all good"); return fails != 0;
}
