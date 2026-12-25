// Memory, MMU/MPU, caches and the devices that the program uses. Written from GBATEK (3DS chapters, ARM CP15 chapters) and 3dbrew, not from our drivers. Whatever these sources do not
// describe, or what would hang or harm a console, ends the run (stop); what works by luck only is counted (wrong) and makes the run fail at the end.
#pragma once
#include "cpu.h"
static struct { bool no_codec, no_mcu, n3ds, screens_off, three60, posreg, real_exc, first11; u32 mul, slow; int model; } O = { .mul = 1, .slow = 1, .posreg = true };
static cpu_t A11 = { .v6 = true, .name = "ARM11" }, A9 = { .name = "ARM9" }, *who = &A11;
static u32 nwrong; static u64 next_ev; static bool idle9; static u32 spin9; static void devices(void); static void finish(int code) __attribute__((noreturn));
static const char *sym(u32 a); static void regs(cpu_t *c);
#define MSNOW ((double)now / 134055.928)
static void stop(const char *fmt, ...) { va_list v; va_start(v, fmt); printf("\nSTOP at %.3f ms, %s in %s: ", MSNOW, who->name, sym(who->pc)); vprintf(fmt, v); va_end(v); printf("\n"); regs(&A11); regs(&A9); finish(3); }
static void wrong(const char *fmt, ...) { static struct { const char *f; u32 pc, n; } seen[64]; static int ns; nwrong++; int i = 0; while (i < ns && !(seen[i].f == fmt && seen[i].pc == who->pc)) i++; if (i == ns && ns < 64) seen[ns++] = (typeof(seen[0])){ fmt, who->pc, 0 }; if (i < 64 && seen[i].n++ > 1) return;
  va_list v; va_start(v, fmt); printf("WRONG at %.3f ms, %s in %s: ", MSNOW, who->name, sym(who->pc)); vprintf(fmt, v); va_end(v); printf("\n"); }

// ---------------------------------------------------------------- memory
#define FC 0x8000000u
static u8 *vram, *axi, *a9ram, *itcm, rom11[4096] __attribute__((aligned(8))), rom9[4096] __attribute__((aligned(8)));
static void mem_init(void) {
  ramlo = calloc(1, FC + 0x700000); vram = ramlo + FC; axi = vram + 0x600000; a9ram = calloc(1, 0x100000); itcm = calloc(1, 0x8000); // one block, so that one array can hold the cache marks
  for (cpu_t *c = &A11;; c = &A9) { c->rp = calloc(1 << 20, sizeof(u8 *)); c->wp = calloc(1 << 20, sizeof(u8 *)); c->xp = calloc(1 << 20, sizeof(u8 *)); c->pa = calloc(1 << 20, 1); if (c == &A9) break; }
  static const u32 v11[8] = { 0, 0x1FFFFFB8, 0x1FFFFFB0, 0x1FFFFFC0, 0x1FFFFFC8, 0, 0x1FFFFFA0, 0x1FFFFFA8 }, v9[8] = { 0, 0x08000018, 0x08000010, 0x08000020, 0x08000028, 0, 0x08000000, 0x08000008 }; // where the boot ROMs' exception vectors lead
  for (int i = 0; i < 8; i++) { ((u32 *)rom11)[i] = ((u32 *)rom9)[i] = 0xE59FF018; ((u32 *)rom11)[i + 8] = v11[i]; ((u32 *)rom9)[i + 8] = v9[i]; }
}
static u8 *phys(const cpu_t *c, u32 a) {
  if (a - 0x20000000u < FC) return ramlo + (a - 0x20000000u); if (a - 0x18000000u < 0x600000) return vram + (a - 0x18000000u); if (a - 0x1FF80000u < 0x80000) return axi + (a - 0x1FF80000u);
  if (!c->v6 && a - 0x08000000u < 0x100000) return a9ram + (a - 0x08000000u); if (a >= 0xFFFF0000u && a < 0xFFFF1000u) return (c->v6 ? rom11 : rom9) + (a & 0xFFF); return NULL;
}
static bool in_io(const cpu_t *c, u32 a) { return c->v6 ? (a >= 0x10100000 && a < 0x10500000) || (a >= 0x17E00000 && a < 0x17E02000) : a >= 0x10000000 && a < 0x10200000; }
static u64 und[2];                                                         // writes to memory that the other side reads, not yet pushed out by a "drain write buffer"
static struct { u32 actlr, ttbr0, ttbcr, dacr, ctxt; bool icinv, dcinv; } M = { .actlr = 0 };
static struct { u32 reg[8], dperm, iperm, dc, ic, wb; bool icinv, dcinv; } U;
static __attribute__((noreturn)) void data_abort(cpu_t *c, u32 a, bool wr, u32 code, const char *why) { if (!O.real_exc) { u8 *x = c->xp[c->pc >> 12]; stop("data abort, %s %08X: %s (instruction %08X)", wr ? "store to" : "load from", a, why, x ? *(u32 *)(x + (c->pc & 0xFFF)) : 0); } c->dfar = a; c->dfsr = code | (u32)wr << 11; raise_exc(c, X_DAB); longjmp(c->jb, 1); }

// ARM11: the page tables are read once, when the MMU is switched on or the TLB is flushed; later changes without a flush are not seen, as on the real thing.
static u32 ptw(u32 a) { u8 *p = phys(&A11, a); if (!p) stop("page table walk to %08X", a); if (dirty[(size_t)(p - ramlo) >> 5] == cgen) stop("page table entry %08X still sits in the data cache", a); return *(u32 *)p; }
static void set_page(u32 v, u32 pp, u32 tex, bool C, bool B, bool S, u32 ap, bool xn) {
  u8 at = 0; u32 i = v >> 12; u8 *p = phys(&A11, pp); bool io = in_io(&A11, pp); bool dc = A11.sctlr >> 2 & 1;
  if (!p && !io) { A11.pa[i] = 0; A11.rp[i] = A11.wp[i] = A11.xp[i] = NULL; if (pp >> 20 != 0x104 && pp >> 20 != 0x17E && pp >> 20 != 0x185 && pp >> 20 != 0x101 && pp >> 20 != 0x1FF /*lower half: memory of the sound processor*/) wrong("page table maps %08X, where there is nothing", pp); return; }
  if (pp != v && io) stop("page table: I/O not mapped one to one is not modelled"); bool dev = (!tex && !C) || (tex == 2 && !C && !B), nc = tex == 1 && !C && !B; if ((tex == 1 && C != B) || (tex == 2 && (C || B)) || tex == 3) stop("page table: reserved memory type at %08X", v);
  if (io && !dev) stop("page table: I/O at %08X mapped as normal memory", v); if (dev) at |= P_DEVICE; else if (nc || !dc) at |= P_UNCACHED; else { at |= P_CACHED; if (S && !(M.actlr & 0x20)) stop("shared cached memory without the SMP bit (ACTLR.5) counts as uncached"); if (!S) wrong("cached memory at %08X not marked as shared", v); }
  if (ap & 3) { at |= P_R; if (!(ap & 4)) at |= P_W; if (!xn) at |= P_X; } if (io && at & P_X) wrong("I/O at %08X is executable", v);
  A11.pa[i] = at; A11.rp[i] = at & P_R && !dev ? p : NULL; A11.wp[i] = at & P_W && at & P_CACHED ? p : NULL; A11.xp[i] = at & P_X ? p : NULL;
}
static void map11(void) {
  if (!(A11.sctlr & 1)) { for (u32 i = 0; i < 1 << 20; i++) { u32 a = i << 12; u8 *p = phys(&A11, a); bool io = in_io(&A11, a); A11.pa[i] = p ? P_R | P_W | P_X | P_SO : io ? P_R | P_W | P_DEVICE : 0; A11.rp[i] = A11.wp[i] = A11.xp[i] = p; } return; }
  if (!(A11.sctlr >> 23 & 1)) stop("MMU on with the old page table format (SCTLR.XP = 0)"); if (A11.sctlr >> 28 & 3) stop("TEX remap or access flag switched on"); if (M.ttbcr) stop("TTBCR %08X", M.ttbcr);
  u32 l1 = M.ttbr0 & 0xFFFFC000;
  for (u32 s = 0; s < 4096; s++) {
    u32 e = ptw(l1 + s * 4), dom = M.dacr >> (e >> 5 & 15) * 2 & 3; for (u32 k = 0; k < 256 && (e & 3) == 0; k++) { u32 i = s << 8 | k; A11.pa[i] = 0; A11.rp[i] = A11.wp[i] = A11.xp[i] = NULL; } if (!(e & 3)) continue; if (dom != 1) stop("page table: domain access %u at %08X", dom, s << 20);
    if ((e & 3) == 2) { if (e >> 18 & 1) stop("supersection"); for (u32 k = 0; k < 256; k++) set_page(s << 20 | k << 12, (e & 0xFFF00000) | k << 12, e >> 12 & 7, e >> 3 & 1, e >> 2 & 1, e >> 16 & 1, (e >> 10 & 3) | (e >> 13 & 4), e >> 4 & 1); }
    else if ((e & 3) == 1) for (u32 k = 0; k < 256; k++) { u32 q = ptw((e & 0xFFFFFC00) + k * 4), i = s << 8 | k; if (!(q & 2)) { if (q & 1) stop("large page"); A11.pa[i] = 0; A11.rp[i] = A11.wp[i] = A11.xp[i] = NULL; continue; } set_page(i << 12, q & 0xFFFFF000, q >> 6 & 7, q >> 3 & 1, q >> 2 & 1, q >> 10 & 1, (q >> 4 & 3) | (q >> 7 & 4), q & 1); }
    else stop("page table: entry %08X", e);
  }
}
static void map9(void) {
  for (u32 i = 0; i < 1 << 20; i++) {
    u32 a = i << 12; u8 at = P_R | P_W | P_X, *p = phys(&A9, a); bool io = in_io(&A9, a), dc = false;
    if (A9.sctlr & 1) { at = 0; for (int r = 7; r >= 0; r--) { u32 g = U.reg[r], sz = (g >> 1 & 31) + 1; if (!(g & 1)) continue; if (sz < 12) stop("MPU region %d smaller than 4 KiB", r); u32 m = sz == 32 ? 0 : ~0u << sz; if ((g & 0xFFFFF000) & ~m) stop("MPU region %d: base %08X is no multiple of its size", r, g & 0xFFFFF000); if ((a & m) != (g & 0xFFFFF000 & m)) continue;
        u32 d = U.dperm >> r * 4 & 15, x = U.iperm >> r * 4 & 15; if (d == 1 || d == 2 || d == 3) at |= P_R | P_W; else if (d == 5 || d == 6) at |= P_R; else if (d) stop("MPU data permission %u", d); if (x == 1 || x == 2 || x == 3 || x == 5 || x == 6) at |= P_X; dc = U.dc >> r & 1 && A9.sctlr >> 2 & 1; if (io && U.dc >> r & 1) stop("MPU: I/O region %d is cacheable", r); break; } }
    if (!p && !io) at = 0; if (io) at |= P_DEVICE; if (dc) at |= P_CACHED; if (dc && p && a >= 0x18000000 && a < 0x28000000) stop("MPU: shared memory %08X is cacheable on the ARM9", a);
    bool own = p && a >= 0x08000000 && a < 0x08100000; if (a >= 0xFFFF0000) at &= (u8)~P_W; A9.pa[i] = at; A9.rp[i] = own && at & P_R ? p : NULL; A9.wp[i] = own && at & P_W ? p : NULL; A9.xp[i] = p && at & P_X ? p : NULL;
  }
}
static u32 io11(u32 a, int sz, bool wr, u32 v), io9(u32 a, int sz, bool wr, u32 v); static void ring_check(u32 a);
static u8 *tcm(cpu_t *c, u32 a) { return !c->v6 && a < 0x08000000 && A9.sctlr >> 18 & 1 ? itcm + (a & 0x7FFF) : NULL; }
static u32 access_(cpu_t *c, u32 a, int sz, bool wr, u32 v, bool fa) { // everything that is not plain fast memory
  now = c->count; who = c; if (now >= next_ev) devices(); u8 at = c->pa[a >> 12], *p;
  if ((p = tcm(c, a))) { if (a & (u32)(sz - 1)) stop("unaligned access %08X", a); if (wr) { memcpy(p, &v, (size_t)sz); return 0; } u32 r = 0; memcpy(&r, p, (size_t)sz); return r; }
  if (!(at & (wr ? P_W : P_R))) data_abort(c, a, wr, c->sctlr & 1 ? 5 : 8, in_io(c, a) ? "no right to touch this device" : phys(c, a) ? "no access right, not mapped" : "nothing there");
  if (at & P_DEVICE) { if (a & (u32)(sz - 1)) data_abort(c, a, wr, 1, "unaligned device access"); return c->v6 ? io11(a, sz, wr, v) : io9(a, sz, wr, v); }
  if (a & (u32)(sz - 1)) { if (!c->v6) stop("unaligned %s at %08X: the ARM946 would rotate or cut it", wr ? "store" : "load", a); if (fa) data_abort(c, a, wr, 1, "ldm/ldrd/vldr/ldrex must be aligned"); if (at & P_SO || !(c->sctlr >> 22 & 1)) data_abort(c, a, wr, 1, "unaligned access while the MMU or SCTLR.U is off");
    u32 r = 0; for (int i = 0; i < sz; i++) { if (wr) wr1(c, a + (u32)i, v >> i * 8 & 255); else r |= rd1(c, a + (u32)i) << i * 8; } return r; }
  p = phys(c, a); if (!p) stop("no memory at %08X", a); size_t off = (size_t)(p - ramlo); bool sh = off < FC + 0x700000;
  if (!c->v6 && sh && dirty[off >> 5] == cgen) wrong("ARM9 %s %08X while the ARM11 holds newer data in its cache", wr ? "writes" : "reads", a);
  if (wr) { memcpy(p, &v, (size_t)sz); if (sh) { und[!c->v6]++; if (c->v6) ring_check(a); } return 0; } u32 r = 0; memcpy(&r, p, (size_t)sz); return r;
}
static u32 slow_ld(cpu_t *c, u32 a, int sz, bool fa) { return access_(c, a, sz, false, 0, fa); }
static void slow_st(cpu_t *c, u32 a, int sz, u32 v, bool fa) { access_(c, a, sz, true, v, fa); }
static u32 slow_fetch(cpu_t *c, u32 a) { now = c->count; who = c; if (!O.real_exc) stop("prefetch abort: no program at %08X (lr %08X = %s)", a, c->r[14], sym(c->r[14])); c->ifsr = 5; raise_exc(c, X_PAB); longjmp(c->jb, 1); }
static void raise_exc(cpu_t *c, int k) {
  static const char *const nm[] = { "undefined instruction", "SVC", "prefetch abort", "data abort" }; static const u8 md[] = { M_UND, M_SVC, M_ABT, M_ABT, M_IRQ, M_FIQ }, vec[] = { 4, 8, 12, 16, 24, 28 }; now = c->count; who = c;
  if (k < X_IRQ) { if (!O.real_exc) { u8 *x = c->xp[c->pc >> 12]; stop("%s (%08X)", nm[k], x ? *(u32 *)(x + (c->pc & 0xFFF)) : 0); } printf("%.3f ms: %s takes the exception \"%s\" in %s\n", MSNOW, c->name, nm[k], sym(c->pc)); }
  u32 old = get_cpsr(c), lr = c->pc + (k == X_DAB ? 8 : 4); set_mode(c, (c->cpsr & ~0x3Fu) | md[k] | 0x80 | (k != X_UND && k != X_SVC ? 0x100 : 0) | (k == X_FIQ ? 0x40 : 0)); c->spsr[bank(md[k])] = old; c->r[14] = lr; c->exclok = false;
  if (!(c->sctlr >> 13 & 1)) stop("exception with low vectors"); c->pc = 0xFFFF0000u + vec[k];
}
static void take_irq(cpu_t *c) { raise_exc(c, X_IRQ); }
static void cp15_11(cpu_t *c, u32 k, bool rd, u32 *v) {
  switch (k) {
    case 0x0005: if (!rd) break; *v = 0; return; case 0x0000: if (!rd) break; *v = 0x410FB024; return;
    case 0x1000: if (rd) { *v = c->sctlr; return; } { u32 n = *v, up = n & ~c->sctlr; if (up & 4 && !M.dcinv) stop("data cache switched on without invalidating it first"); if (up & 0x1000 && !M.icinv && c->sctlr & 1) stop("instruction cache switched on without invalidating it first"); if (~n & c->sctlr & 4 && anydirty) stop("data cache switched off with unsaved data in it"); if (n & 2) wrong("strict alignment checking (SCTLR.A) on: the program relies on unaligned loads"); if ((up & 1) && !(n >> 22 & 1)) wrong("SCTLR.U off");
      c->sctlr = n; map11(); } return;
    case 0x1001: if (rd) *v = M.actlr; else M.actlr = *v; return; case 0x1002: if (rd) *v = c->cpacr; else c->cpacr = *v; return;
    case 0x2000: if (rd) *v = M.ttbr0; else M.ttbr0 = *v; return; case 0x2002: if (rd) *v = M.ttbcr; else M.ttbcr = *v; return; case 0x3000: if (rd) *v = M.dacr; else M.dacr = *v; return;
    case 0x5000: if (rd) *v = c->dfsr; else c->dfsr = *v; return; case 0x5001: if (rd) *v = c->ifsr; else c->ifsr = *v; return; case 0x6000: if (rd) *v = c->dfar; else c->dfar = *v; return;
    case 0xD000: case 0xD001: if (rd) *v = 0; else if (*v) stop("process or context number %u", *v); return; case 0xD002: case 0xD003: case 0xD004: if (rd) *v = M.ctxt; else M.ctxt = *v; return;
  }
  if (rd) stop("CP15 read c%u,c%u,%u", k >> 12, k >> 4 & 15, k & 15);
  switch (k) {
    case 0x8070: if (c->sctlr & 1) map11(); return; case 0x7050: M.icinv = true; return; case 0x7054: case 0x7056: return;
    case 0x7060: case 0x7070: if (anydirty) stop("data cache thrown away with unsaved data in it"); M.dcinv = true; if (k == 0x7070) M.icinv = true; return;
    case 0x70A0: case 0x70E0: cgen++; anydirty = false; M.dcinv = true; und[0]++; return; case 0x70A4: case 0x70A5: und[0] = 0; return; case 0x7004: c->wfi = true; return;
    case 0x7061: case 0x70A1: case 0x70E1: { u8 *p = phys(c, *v & ~31u); if (!p) stop("cache line operation on %08X", *v); u32 i = (u32)((size_t)(p - ramlo) >> 5); if (k == 0x7061 && dirty[i] == cgen) stop("cache line %08X thrown away with unsaved data", *v); dirty[i] = 0; und[0]++; return; }
  }
  stop("CP15 write c%u,c%u,%u", k >> 12, k >> 4 & 15, k & 15);
}
static void cp15_9(cpu_t *c, u32 k, bool rd, u32 *v) {
  if (k >> 8 == 0x60) { u32 r = k >> 4 & 15; if (r > 7 || k & 15) stop("CP15 c6,c%u,%u", r, k & 15); if (rd) *v = U.reg[r]; else { U.reg[r] = *v; if (c->sctlr & 1) map9(); } return; }
#define KEEP(f) do { if (rd) *v = f; else { f = *v; if (c->sctlr & 1) map9(); } return; } while (0)
  switch (k) {
    case 0x1000: if (rd) { *v = c->sctlr; return; } { u32 n = *v, up = n & ~c->sctlr; if (n & 0x8F00) stop("ARM946 control register %08X", n); if ((n & 0x78) != 0x78) stop("ARM946 control register %08X: bits 3-6 must be 1", n); if (up & 4 && !U.dcinv) stop("data cache switched on without invalidating it first"); if (up & 0x1000 && !U.icinv) stop("instruction cache switched on without invalidating it first"); if (n & 0x1004 && !(n & 1)) stop("caches without the protection unit"); c->sctlr = n; map9(); } return;
    case 0x5002: KEEP(U.dperm); case 0x5003: KEEP(U.iperm); case 0x2000: KEEP(U.dc); case 0x2001: KEEP(U.ic); case 0x3000: KEEP(U.wb);
  }
  if (rd) stop("CP15 read c%u,c%u,%u", k >> 12, k >> 4 & 15, k & 15);
  switch (k) { case 0x7050: U.icinv = true; return; case 0x7060: if (c->sctlr & 4) stop("ARM9 data cache thrown away while it is in use"); U.dcinv = true; return; case 0x70A4: und[1] = 0; return; case 0x7004: case 0x7082: if (!(c->cpsr & 0x80)) stop("ARM9 waits for an interrupt, but none is set up"); c->halted = c->wfi = true; idle9 = true; return;
    case 0x70E2: case 0x70A2: case 0x70E1: case 0x70A1: case 0x7061: case 0x7051: return; }
  stop("CP15 write c%u,c%u,%u", k >> 12, k >> 4 & 15, k & 15);
}
static void cp15(cpu_t *c, u32 op, bool rd, u32 *v) { now = c->count; who = c; if (op >> 21 & 7) stop("CP15 opcode1 %u", op >> 21 & 7); u32 k = (op >> 16 & 15) << 12 | (op & 15) << 4 | (op >> 5 & 7); if (c->v6) cp15_11(c, k, rd, v); else cp15_9(c, k, rd, v); }

#include "sd.h"
// ---------------------------------------------------------------- PXI: two SYNC bytes, two FIFOs of 16 words. side 0 = ARM11, 1 = ARM9
static struct { u8 send[2]; u16 cnt[2]; u32 f[2][16]; int n[2]; bool err[2]; } X;
static u32 pxi(int s, u32 o, int sz, bool wr, u32 v) {
  u32 a = (s ? 0x10008000 : 0x10163000) + o;
  switch (o) {
    case 0: case 1: case 2: case 3: if (wr) { if (sz == 1 && o == 1) { if (und[s]) wrong("bell rung while %llu writes may still sit in the write buffer: drain first (c7,c10,4)", (unsigned long long)und[s]); X.send[s] = (u8)v; if (!s) { idle9 = A9.halted; spin9 = 0; slice_end = now + 1; } return 0; } if (sz == 1 && o == 3 && !(v & 0xE0)) return 0; stop("PXI SYNC: store of %d bytes at +%u, value %X; expected is a byte to +1", sz, o, v); }
      return (u32)(((u64)X.send[!s]) >> o * 8);
    case 4: WIDTH(2); if (wr) { if (v & 8) { X.n[!s] = 0; } if (v & 0x4000) X.err[s] = false; if (v & 0x404) wrong("PXI interrupts switched on"); X.cnt[s] = v & 0x8404; return 0; } return X.cnt[s] | (X.n[!s] ? 0 : 1) | (X.n[!s] == 16 ? 2 : 0) | (X.n[s] ? 0 : 0x100) | (X.n[s] == 16 ? 0x200 : 0) | (X.err[s] ? 0x4000 : 0);
    case 8: stop("PXI: nobody may write to the FIFO");
    case 12: WIDTH(4); if (wr) break; if (!(X.cnt[s] & 0x8000)) stop("PXI FIFO read while it is switched off"); if (!X.n[s]) { wrong("PXI FIFO read while it is empty"); X.err[s] = true; return 0; } v = X.f[s][0]; memmove(X.f[s], X.f[s] + 1, 60); X.n[s]--; return v;
  }
  stop("PXI register %08X", a);
}
// ---------------------------------------------------------------- ARM9 devices: interrupt controller, NDMA, timers, SD, PXI
static struct { u16 cnt[4]; u64 t0[4], v0[4]; u32 ie, iflag; } T9;
static u32 t9val(int i) { if (i && T9.cnt[i] & 4) { if (!(T9.cnt[i] & 0x80)) return (u32)T9.v0[i]; u64 p = 0; int k = i; while (k && T9.cnt[k] & 4) k--; if (!(T9.cnt[k] & 0x80)) return (u32)T9.v0[i]; static const u32 ps[4] = { 1, 64, 256, 1024 }; p = (now - T9.t0[k]) / 2 / ps[T9.cnt[k] & 3]; return (u32)(p >> (16 * (i - k))) & 0xFFFF; } if (!(T9.cnt[i] & 0x80)) return (u32)T9.v0[i]; static const u32 ps[4] = { 1, 64, 256, 1024 }; return (u32)((now - T9.t0[i]) / 2 / ps[T9.cnt[i] & 3] + T9.v0[i]) & 0xFFFF; } // exact for start values 0, which is all we use
static u32 io9(u32 a, int sz, bool wr, u32 v) {
  if (a == 0x10008000 && !wr) { static u8 old; u8 r = X.send[0]; if (r == old) { if (++spin9 > 8) { idle9 = true; slice_end = now + 1; } } else spin9 = 0; old = r; return (u32)r | 0; } spin9 = 0;
  if (a >> 12 == 0x10006 || a >> 12 == 0x10007 || a >> 12 == 0x10012 || (a >= 0x10000000 && a < 0x10001000)) { }
  if (a >> 12 == 0x10006) stop("access to %08X: SD/MMC CONTROLLER 1, THE INTERNAL MEMORY. This must never happen", a); if (a >> 12 == 0x10012) stop("access to %08X: OTP. This must never happen", a);
  if (a == 0x10000020) return cfg9_sdmmc(sz, wr, v); if (a >> 12 == 0x10007) return sd_io(a, sz, wr, v); if (a >> 12 == 0x10008) return pxi(1, a & 0xFFF, sz, wr, v);
  if (a == 0x10001000) { WIDTH(4); if (wr) { if (v) stop("ARM9 interrupts switched on"); } return 0; } if (a == 0x10001004) { WIDTH(4); return 0; }
  if (a >= 0x10002000 && a < 0x10002100) { WIDTH(4); if (!wr || (a - 0x1000201C) % 0x1C || v) stop("NDMA register %08X = %08X", a, v); return 0; }
  if (a >= 0x10003000 && a < 0x10003010) { WIDTH(2); int i = (int)(a >> 2 & 3); if (a & 2) { if (wr) { if (v & 0x40) stop("ARM9 timer interrupt"); if (v & 0x80 && !(T9.cnt[i] & 0x80)) { if (T9.v0[i]) stop("ARM9 timer start value %llu not modelled", (unsigned long long)T9.v0[i]); T9.t0[i] = now; } T9.cnt[i] = v & 0xC7; } return T9.cnt[i]; } if (wr) { T9.v0[i] = v; return 0; } return t9val(i); }
  stop("ARM9 %s of %d bytes at %08X (value %08X): not on the list of devices this program may use", wr ? "store" : "load", sz, a, v);
}
// ---------------------------------------------------------------- interrupt controller and private timer of the ARM11 MPCore
static struct { u32 scu, dist, cpu, mask, bin, run, en[4], pend[4], act[4], cfg[8], scucfg; u8 prio[128], tgt[128]; u32 tload, tctrl, tval, tstat, wctrl, wload, wdis; u64 tt, tzero; } G = { .scu = 0x1FFE, .mask = 0xF0, .run = 0xFF };
static int best(void) { int b = 0x3FF, p = 0xF0; for (int i = 0; i < 128; i++) if (G.pend[i / 32] >> (i & 31) & 1 && G.en[i / 32] >> (i & 31) & 1 && !(G.act[i / 32] >> (i & 31) & 1) && G.prio[i] < p) { p = G.prio[i]; b = i; } return b; }
static void irqline(void) { A11.irq = false; if (!(G.dist & 1) || !(G.cpu & 1)) return; int b = best(); if (b == 0x3FF || G.prio[b] >= (G.mask & 0xF0) || G.prio[b] >= G.run) return; A11.irq = true; if (who == &A11 && A11.wfi == false) { } }
static void pend(int id) { G.pend[id / 32] |= 1u << (id & 31); irqline(); }
#define TPER ((u64)((G.tctrl >> 8 & 255) + 1))                              // input clock = half the processor clock
static u32 tcount(void) { if (!(G.tctrl & 1)) return G.tval; if (now < G.tt) return 0; u64 e = (now - G.tt) * O.mul / TPER; if (e <= G.tval) return G.tval - (u32)e; if (!(G.tctrl & 2)) return 0; e -= G.tval + 1ull; return G.tload - (u32)(e % (G.tload + 1ull)); }
static void tsync(void) { if (G.tctrl & 1 && now < G.tt) return; G.tval = tcount(); G.tt = now; }
static u64 tnext(void) { return G.tctrl & 1 ? G.tt + ((u64)G.tval * TPER + O.mul - 1) / O.mul : ~0ull; }
static u32 gic(u32 a, int sz, bool wr, u32 v) {
  u32 o = a & 0x1FFF; if (o < 0x1000) WIDTH(4); 
  switch (o) {
    case 0x000: if (wr) G.scu = v; return G.scu; case 0x004: if (wr) break; return O.n3ds ? 0x5013 : 0x11; case 0x00C: if (!wr) break; if (G.scu & 1) wrong("SCU tags invalidated while it is on"); return 0;
    case 0x100: if (wr) { G.cpu = v; irqline(); } return G.cpu; case 0x104: if (wr) { G.mask = v & 0xF0; irqline(); } return G.mask; case 0x108: if (wr) G.bin = v; return G.bin;
    case 0x10C: { if (wr) break; int b = best(); if (b == 0x3FF || G.prio[b] >= G.mask || G.prio[b] >= G.run) return 0x3FF; G.pend[b / 32] &= ~(1u << (b & 31)); G.act[b / 32] |= 1u << (b & 31); G.run = G.prio[b]; irqline(); return (u32)b; }
    case 0x110: { if (!wr) break; u32 i = v & 0x3FF; if (i > 127 || !(G.act[i / 32] >> (i & 31) & 1)) { wrong("end of interrupt for %u, which is not active", i); return 0; } G.act[i / 32] &= ~(1u << (i & 31)); G.run = 0xFF; irqline(); return 0; }
    case 0x600: tsync(); if (wr) { G.tload = G.tval = v; next_ev = 0; } return G.tload; case 0x604: if (wr) { G.tval = v; G.tt = now; next_ev = 0; } return tcount(); case 0x608: if (wr) { tsync(); if (v & 0xFFFF00F8) stop("private timer control %08X", v); G.tctrl = v; next_ev = 0; } return G.tctrl; case 0x60C: if (wr) { if (v & 1) G.tstat = 0; return 0; } return G.tstat;
    case 0x620: case 0x624: if (wr) G.wload = v; return 0; case 0x628: if (wr) { if (v & 1) stop("watchdog switched on"); G.wctrl = v; } return G.wctrl; case 0x62C: case 0x630: return 0; case 0x634: if (wr) { if (v == 0x12345678) G.wdis = 1; else if (v == 0x87654321 && G.wdis == 1) G.wdis = 2; else wrong("watchdog disable register %08X", v); } return 0;
  }
  if (o >= 0xB00 && o < 0x1000) data_abort(&A11, a, wr, 8, "decode error of the private region"); if (o == 0x1000) { WIDTH(4); if (wr) { G.dist = v; irqline(); } return G.dist; } if (o == 0x1004 && !wr) return 0x63;
  if (o >= 0x1100 && o < 0x1110) { int i = o >> 2 & 3; if (wr) { G.en[i] |= v; irqline(); } return G.en[i]; } if (o >= 0x1180 && o < 0x1190) { int i = o >> 2 & 3; if (wr) { G.en[i] &= ~v; if (!i) G.en[0] |= 0xFFFF; irqline(); } return G.en[i]; }
  if (o >= 0x1200 && o < 0x1210) { int i = o >> 2 & 3; if (wr) { G.pend[i] |= v; irqline(); } return G.pend[i]; } if (o >= 0x1280 && o < 0x1290) { int i = o >> 2 & 3; if (wr) { G.pend[i] &= ~v; irqline(); } return G.pend[i]; }
  if ((o >= 0x1110 && o < 0x1120) || (o >= 0x1190 && o < 0x11A0) || (o >= 0x1210 && o < 0x1220) || (o >= 0x1290 && o < 0x12A0)) return 0;
  if (o >= 0x1400 && o < 0x1480) { u8 *p = G.prio + (o & 127); if (wr) { for (int i = 0; i < sz; i++) p[i] = v >> i * 8 & 0xF0; irqline(); return 0; } u32 r = 0; memcpy(&r, p, (size_t)sz); return r; } if (o >= 0x1800 && o < 0x1880) { u8 *p = G.tgt + (o & 127); if (wr) { memcpy(p, &v, (size_t)sz); return 0; } u32 r = 0; memcpy(&r, p, (size_t)sz); return r; }
  if (o >= 0x1C00 && o < 0x1C20) { if (wr) G.cfg[o >> 2 & 7] = v; return G.cfg[o >> 2 & 7]; } stop("MPCore register %08X (%s %08X)", a, wr ? "store" : "load", v);
}
// ---------------------------------------------------------------- screens
typedef struct { u32 r[40]; u64 t0, latch, frame, flips; u32 ht, vt, div; bool latched, lit; u32 left, right, fmt, step; u64 h; bool valid; } pdc_t;
static pdc_t P[2]; static u32 lcdreg[2], para, duty, gpucnt = 0x1007F; static bool panel = true, bl[2] = { true, true };
static u64 hash(u32 a) { u64 h = 1; u8 *p = phys(&A11, a); if (!p) return 0; for (u32 i = 0; i < 400 * 480 / 8; i++) h = (h ^ ((u64 *)p)[i]) * 0x9E3779B97F4A7C15ull; return h; }
static bool is_dirty(u32 a, u32 n) { u8 *p = phys(&A11, a); if (!p || !anydirty) return false; size_t i = (size_t)(p - ramlo) >> 5; for (u32 k = 0; k < n / 32; k++) if (dirty[i + k] == cgen) return true; return false; }
static u32 width(const pdc_t *p) { return p == P ? 400 : 320; } static u32 bpp(u32 f) { return (f & 7) == 0 ? 4 : (f & 7) == 1 ? 3 : 2; }
static u64 lineT(const pdc_t *p) { return 12ull * (p->vt + 1) / p->div; } static u64 frameT(const pdc_t *p) { return lineT(p) * (p->ht + 1); }
static void pdc_load(pdc_t *p) { p->ht = p->r[9] & 0xFFF; p->vt = p->r[0] & 0xFFF; p->div = p->ht > 600 && O.three60 ? 2 : 1; }
static bool visible(int s) { return panel && bl[s] && !(lcdreg[s] >> 24 & 1) && P[s].r[0x74 / 4] & 1; }
static void pdc_latch(int s) {
  pdc_t *p = P + s; u32 sel = p->r[0x78 / 4] & 1, w = width(p); static const char *const nm[2] = { "top", "bottom" };
  if (p->valid && p->lit && visible(s)) { if (hash(p->left) != p->h) { static int n; if (n++ < 5) wrong("%s screen: the picture was changed while it was being shown (tearing)", nm[s]); } }
  u32 l = p->r[(0x68 + sel * 4) / 4], r = p->r[(0x94 + sel * 4) / 4]; if (l != p->left) p->flips++; p->left = l; p->right = r; p->fmt = p->r[0x70 / 4]; p->step = p->r[0x90 / 4]; p->lit = visible(s); p->valid = (p->fmt & 7) == 2; p->latched = true;
  u32 n = p->step * w; if (n > 0x100000) stop("%s screen: line step %u", nm[s], p->step); bool vr = l >= 0x18000000 && l + n <= 0x18600000, fc = l >= 0x20000000 && l + n <= 0x28000000; if (!vr && !fc) stop("%s screen: buffer at %08X", nm[s], l); if (l & 15 || p->step & 15) stop("%s screen: buffer %08X or step %u is no multiple of 16", nm[s], l, p->step); if (fc && (p->fmt >> 8 & 3) == 3) wrong("%s screen: buffer in FCRAM with DMA burst 3 stays black", nm[s]);
  if (p->lit && (is_dirty(l, n) || ((p->fmt >> 4 & 3) >= 2 && is_dirty(r, n)))) wrong("%s screen shows a buffer whose new contents still sit in the data cache", nm[s]); if (p->valid) p->h = hash(l); if (p->step != 240 * bpp(p->fmt) && p->lit) wrong("%s screen: step %u does not fit colour format %u", nm[s], p->step, p->fmt & 7);
}
static u32 hpos(const pdc_t *p) { return (u32)((now - p->t0) / lineT(p)); }
static void pdc_ev(pdc_t *p) { int s = (int)(p - P); for (;;) { if (!p->latched && now >= p->t0 + lineT(p) * (p->r[0x9C / 4] >> 16 & 0xFFF)) pdc_latch(s); if (now < p->t0 + frameT(p)) break; p->t0 += frameT(p); p->frame++; p->latched = false; pdc_load(p); if (p->ht < 100 || p->vt != 450) stop("screen timing: %u lines, %u clocks: the panel loses sync", p->ht, p->vt); } p->latch = p->latched ? p->t0 + frameT(p) : p->t0 + lineT(p) * (p->r[0x9C / 4] >> 16 & 0xFFF); }
static const u32 T2[2][40] = { { 450, 209, 449, 449, 0, 207, 209, 453u << 16 | 449, 1 << 16, 413, 2, 402, 402, 402, 1, 2, 406u << 16 | 402, 0, 0, 0, 0, 0, 0, 400u << 16 | 240, 449u << 16 | 209, 402u << 16 | 2 }, { 450, 209, 449, 449, 205, 207, 209, 453u << 16 | 449, 1 << 16, 413, 82, 402, 402, 79, 80, 82, 408u << 16 | 404, 0, 0x11, 0, 0, 0, 0, 320u << 16 | 240, 449u << 16 | 209, 402u << 16 | 82 } };
static const u32 T3[][2] = { { 0x24, 827 }, { 0x2C, 802 }, { 0x30, 802 }, { 0x34, 802 }, { 0x40, 806u << 16 | 802 }, { 0x64, 802u << 16 | 2 } }; // [libn3ds pdc_presets.h], the documented 3D timing of the top screen
static u32 pdc_io(u32 a, int sz, bool wr, u32 v) {
  int s = a >> 8 & 1; pdc_t *p = P + s; u32 o = a & 0xFF; if (sz != 4) stop("screen controller %08X: only 32-bit accesses work", a); if (a < 0x10400400 || a >= 0x10400600 || o >= 0xA0) stop("GPU register %08X (%s %08X)", a, wr ? "store" : "load", v); if (!(gpucnt & 1)) stop("GPU registers are switched off: this access hangs");
  if (!wr) { if (o == 0x54) return hpos(p); if (o == 0x50) return (u32)((now - p->t0) % lineT(p) * p->div / 12); if (o == 0x7C) return 0; return p->r[o / 4]; }
  switch (o) {
    case 0x68: case 0x6C: case 0x94: case 0x98: if (v & 15) stop("screen buffer address %08X is no multiple of 16", v); break;
    case 0x70: if ((v & 7) != 2 || v & 0xFFF0FC88 || (v >> 16) != 8) wrong("screen format %08X", v); break; case 0x74: if ((v & ~0x700u) != 0x10001) wrong("screen control %08X", v); break; case 0x78: if (v & ~0x70001u) wrong("screen select %08X", v); v &= 1; break; case 0x90: if (v & 15) stop("line step %u", v); break; case 0x9C: if (v >> 16 > 0x192) wrong("latching point %08X", v); break;
    default: { bool ok = o < 0x68 && v == T2[s][o / 4]; for (int i = 0; i < 6 && !s; i++) if (T3[i][0] == o && T3[i][1] == v) ok = true; if (!ok) stop("screen timing register %08X = %08X is not one of the documented values", a, v); } }
  p->r[o / 4] = v; next_ev = 0; return 0;
}
static u32 lcd_io(u32 a, int sz, bool wr, u32 v) {
  WIDTH(4); if (!wr) return a == 0x10202000 ? para : a == 0x10202004 ? duty : a == 0x10202204 ? lcdreg[0] : a == 0x10202A04 ? lcdreg[1] : 0;
  switch (a) { case 0x10202000: if (v && v != 0x10001) wrong("parallax register %08X", v); para = v; return 0; case 0x10202004: if (v != 0x0A390A39) stop("parallax timing %08X", v); duty = v; return 0; case 0x10202204: case 0x10202A04: if (v >> 25) wrong("fill colour %08X", v); lcdreg[a >> 11 & 1] = v; return 0; }
  stop("LCD register %08X = %08X: brightness, power or unknown; must not be touched", a, v);
}
// ---------------------------------------------------------------- I2C, MCU, C-stick
static struct { u8 data, cnt, dev; u16 ex, scl; u64 until; bool sel, rd, idxok, more, nack; u32 idx, n; } I2[3]; static u32 i2_nth, mcu_mask = 0, mcu_ev; static u8 mcu[256], led[100], keyz; static int leds, script_end; static i16 cstick[2];
static void mcu_put(u32 i, u32 k, u8 v) {
  switch (i) {
    case 0x18: case 0x19: case 0x1A: case 0x1B: { u32 s = (i - 0x18) * 8; mcu_mask = (mcu_mask & ~(255u << s)) | (u32)v << s; mcu[i] = v; return; }
    case 0x20: if (v == 1 || v == 4) { printf("%.3f ms: MCU: %s\n", MSNOW, v == 1 ? "power off" : "restart"); if (K.present && S.busy) wrong("console switched off during an SD command"); if (K.present && K.state == C_PRG && now < K.prg_end) wrong("console switched off while the SD card is still writing"); if (anydirty) { } script_end = v == 1 ? 1 : 2; slice_end = 0; return; } stop("MCU power register 20h = %02X", v);
    case 0x22: if (v & 0xC0) stop("MCU 22h = %02X", v); if (v & 1) { panel = false; bl[0] = bl[1] = false; mcu_ev |= 1u << 24; } if (v & 2) { panel = true; mcu_ev |= 1u << 25; } if (v & 0x28 && !panel) stop("backlight switched on while the panels are off"); if (v & 4) bl[1] = false; if (v & 8) bl[1] = true; if (v & 16) bl[0] = false; if (v & 32) bl[0] = true; return;
    case 0x2C: mcu[i] = v & 15; return; case 0x2D: if (k < 100) { led[k] = v; if (k == 99) leds++; } else wrong("LED array written past its end"); return; case 0x40: if (v & 0xFC) wrong("MCU 40h = %02X", v); mcu[i] = v & 3; return;
  }
  stop("MCU register %02Xh written (%02X): %s", i, v, (i >= 3 && i <= 7) ? "SCREEN VOLTAGE OR FIRMWARE. This must never happen" : "not one of the harmless registers");
}
static u8 mcu_get(u32 i, u32 k) {
  if (i == 5 || i == 6 || i == 7) stop("MCU firmware register read"); if (i >= 0x10 && i < 0x14) { u32 s = (i - 0x10) * 8; u8 v = (u8)(mcu_ev >> s); mcu_ev &= ~(255u << s); return v; }
  if (i == 0x7F) return k == 9 ? (u8)O.model : k < 9 ? (u8)(k * 3) : k < 19 ? 0 : 0xFF; if (i >= 0x45 && i < 0x4B && !(mcu[0x40] & 1)) return 0; if (i == 0x0F) return (u8)((mcu[0x0F] & 0x1D) | (mcu[0x0F] & 2) | (bl[0] ? 0x20 : 0) | (bl[1] ? 0x40 : 0) | (panel ? 0x80 : 0)); return mcu[i];
}
static u32 i2c_io(int b, u32 o, int sz, bool wr, u32 v) {
  static const u32 base[3] = { 0x10161000, 0x10144000, 0x10148000 }; u32 a = base[b] + o; typeof(I2[0]) *q = I2 + b; bool busy = now < q->until;
  if (!b) stop("I2C bus 0 (cameras, DSi devices) %08X", a);
  if (o == 0) { WIDTH(1); if (busy) stop("I2C data register touched during a transfer"); if (wr) q->data = (u8)v; return q->data; } if (o == 2) { WIDTH(2); if (wr) q->ex = v & 0x8002; return q->ex | 1; } if (o == 4) { WIDTH(2); if (wr) { if (v & 0xE0C0) stop("I2C clock %04X", v); q->scl = (u16)v; } return q->scl; } if (o != 1) stop("I2C register %08X", a);
  WIDTH(1); if (!wr) return (q->cnt & 0x7F) | (busy ? 0x80 : 0); if (busy) stop("I2C control register written during a transfer"); if (!(v & 0x80)) { q->cnt = (u8)v; return 0; }
  if (!(q->ex & 2)) wrong("I2C: this chip holds the clock line, CNTEX bit 1 must be set"); q->cnt = (u8)v; q->until = now + 9 * 353 * 2 + (b == 1 ? 4000 : 1000); if (v & 4) { q->sel = false; q->cnt &= ~0x10; return 0; } // stop after an error
  bool ack = false;
  if (v & 0x20) { if (!q->sel || !q->rd) { wrong("I2C read without having addressed a chip for reading"); q->data = 0xFF; } else { if (q->nack) wrong("I2C read after the last byte was refused"); if (b == 1) { q->data = mcu_get(q->idx, q->n++); if (q->idx != 0x29 && q->idx != 0x2D && q->idx != 0x4F && q->idx != 0x61 && q->idx != 0x7F) { q->idx = (q->idx + 1) & 255; q->n = 0; } }
      else { u8 d[4] = { 0x80, keyz, (u8)cstick[0], (u8)cstick[1] }; if (q->n > 3) wrong("C-stick chip: more than its 4 bytes read"); q->data = q->n < 4 ? d[q->n] : 0xFF; q->n++; } } q->nack = !(v & 0x10); if (v & 1 && v & 0x10) wrong("I2C: last byte acknowledged although the transfer ends"); if (v & 1) q->sel = false; return 0; }
  if (v & 2) { q->n = 0; q->nack = false; q->rd = q->data & 1; q->sel = b == 1 ? (q->data & 0xFE) == 0x4A && !O.no_mcu : (q->data & 0xFE) == 0x54 && O.n3ds; if (q->sel && ++i2_nth % 61 == 0) q->sel = false; /* now and then the chip is busy and does not answer */ if (!q->rd) q->idxok = false; if (b == 2 && q->sel && !q->rd) stop("C-stick chip addressed for writing"); ack = q->sel; }
  else if (q->sel && !q->rd) { ack = true; if (!q->idxok) { q->idx = q->data; q->idxok = true; q->n = 0; } else { mcu_put(q->idx, q->n++, q->data); if (q->idx != 0x2D && q->idx != 0x29 && q->idx != 0x4F && q->idx != 0x61) { q->idx++; q->n = 0; } } }
  if (v & 1) q->sel = false; q->cnt = (u8)((q->cnt & ~0x10) | (ack ? 0x10 : 0)); return 0;
}
// ---------------------------------------------------------------- SPI bus 1 with the codec chip
static u8 cd[256][128]; static u32 cpage, creg, ctry; static bool ccs, cfirst, crd; static u64 dac_t, adc_t0; static u32 cfifo; static struct { bool down; int x, y, cx, cy; } In = { .cx = 0 }; static u16 cfg_spi, keys; static u8 speaker, jack; static u16 gd3 = 0x0DFB, gdir3; static u8 gdir1;
static bool page_ok(u32 p, u32 r) { static const struct { u8 p, a, b; } L[] = { { 0, 0, 0 }, { 0, 2, 3 }, { 0, 11, 11 }, { 0, 0x39, 0x39 }, { 0, 0x3F, 0x42 }, { 0, 0x51, 0x52 }, { 0, 0x74, 0x74 }, { 1, 0x2E, 0x31 }, { 4, 8, 13 }, { 5, 8, 0x3F }, { 5, 0x48, 0x7F }, { 8, 12, 0x3D }, { 8, 0x4C, 0x7D }, { 9, 2, 13 }, { 10, 2, 7 }, { 10, 12, 0x3D }, { 11, 2, 0x3D }, { 11, 0x42, 0x7D }, { 12, 2, 0x3D }, { 12, 0x42, 0x7D }, { 100, 1, 1 }, { 100, 0x22, 0x22 }, { 100, 0x25, 0x26 }, { 100, 0x31, 0x31 }, { 100, 0x43, 0x45 }, { 100, 0x76, 0x78 }, { 100, 0x7A, 0x7C }, { 101, 10, 12 }, { 101, 0x11, 0x13 }, { 101, 0x16, 0x17 }, { 101, 0x1B, 0x1C }, { 101, 0x33, 0x33 }, { 101, 0x41, 0x42 }, { 101, 0x77, 0x77 }, { 101, 0x7A, 0x7A }, { 103, 0x17, 0x1B }, { 103, 0x24, 0x27 }, { 103, 0x2B, 0x2B }, { 251, 1, 1 } }; // [GBATEK 3DS TSC register summary] (0:74h: DSi volume control register)
  for (u32 i = 0; i < sizeof L / 3; i++) if (L[i].p == p && r >= L[i].a && r <= L[i].b) return true; return false; }
static void codec_reset(void) { memset(cd, 0, sizeof cd); cd[0][2] = 0x01; cd[0][3] = 0x16; cd[0][0x39] = 0; cd[0][0x3F] = 0xD4; cd[0][0x40] = 0x0C; cd[1][0x30] = cd[1][0x31] = 0x40; cd[100][0x76] = 0x14; cd[100][0x77] = 0x0C; cd[100][0x7C] = 0x0A; cd[101][0x77] = 0x94; cd[103][0x24] = 0x98; cd[103][0x25] = 0x43; }
static void codec_w(u8 v) {
  if (cfirst) { cfirst = false; creg = v >> 1; crd = v & 1; cfifo = 0; return; } if (O.no_codec) return; if (crd) stop("codec: write after a read address"); u32 r = creg; creg = (creg + 1) & 127; if (!r) { cpage = v; return; }
  if (!page_ok(cpage, r)) stop("codec register %u:%02Xh written (%02X): not in the documented list", cpage, r, v); if (cpage == 251 || (cpage == 100 && (r == 0x25 || r == 0x26))) wrong("codec: read-only register %u:%02Xh written", cpage, r);
  if (cpage == 101 && (r == 0x41 || r == 0x42) && ++ctry % 3) return;      // these two take several attempts ("+wait")
  if (cpage == 100 && r == 1 && v & 1) { u32 p = cpage; codec_reset(); cpage = p; return; } if (cpage == 100 && r == 0x76 && (v ^ cd[100][r]) & 0xC0) dac_t = now; if (cpage >= 8 && cpage <= 12 && (cd[100][0x76] & 0xC0) == 0xC0) wrong("codec: filter coefficients written while the converter runs"); cd[cpage & 255][r] = v;
}
static u16 adc_word(u32 i) { bool on = !(cd[103][0x24] & 0x80) && cd[103][0x26] & 0x80 && (cd[103][0x25] & 0x3C) == 0x10; if (!on) return 0; if (i < 10 && !In.down) return 0x1000; int n = (int)(rnd32((u32)(now >> 12) + i) % 7) - 3; int v = i < 5 ? (In.x * 4096 + 2048) / 320 : i < 10 ? (In.y * 4096 + 2048) / 240 : i < 18 ? 2048 + In.cy + 40 : 2048 - In.cx + 25; v += n; return (u16)(v < 0 ? 0 : v > 4095 ? 4095 : v); }
static u8 codec_r(void) {
  if (O.no_codec) return 0xFF; if (!crd) stop("codec: read after a write address"); u32 r = creg; if (cpage == 251 && r == 1) { u32 i = cfifo++; adc_t0 = now; if (i >= 52) wrong("codec: more than 52 bytes read from the touch buffer"); u16 w = adc_word(i / 2 % 26); return (u8)(i & 1 ? w : w >> 8); }
  creg = (creg + 1) & 127; if (!r) return (u8)cpage; if (!page_ok(cpage, r)) stop("codec register %u:%02Xh read: not in the documented list", cpage, r);
  if (cpage == 100 && r == 0x25) return (cd[100][0x76] & 0xC0) == 0xC0 ? now - dac_t > MSs(6) ? 0x88 : 0 : now - dac_t > MSs(6) ? 0 : 0x88; if (cpage == 100 && r == 0x26) return 0x88 | (cd[100][0x77] & 0x0C ? 0x44 : 0); if (cpage == 103 && r == 0x26) return (u8)((cd[103][r] & ~2) | (now - adc_t0 < MSs(3) ? 2 : 0)); if (cpage == 100 && r == 0x22) return (u8)((cd[100][r] & ~1) | (cd[100][r] >> 1 & 1)); return cd[cpage][r];
}
static struct { u32 n, i, mask; bool out, on; u64 ready; } Q;
static u32 spi_io(u32 a, int sz, bool wr, u32 v) {
  u32 o = a - 0x10142800; WIDTH(4); if ((cfg_spi & 7) != 7) stop("SPI: FIFO registers used while CFG11_SPI_CNT = %u selects the old mode", cfg_spi); bool active = Q.on && (Q.i < Q.n || now < Q.ready); if (!active && Q.on && Q.i == Q.n) Q.on = false;
  switch (o) {
    case 0: if (!wr) return active ? 0x8000 : 0; if (active) stop("SPI: control register written during a transfer"); if (v & 0xC0) stop("SPI: device %u on this bus is not the codec (flash or unknown)", v >> 6 & 3); if (v & ~0xA007u || (v & 7) > 5 || !(v & 0x8000)) wrong("SPI: control value %04X", v); if (!Q.n || Q.n > 64) stop("SPI: length %u", Q.n);
      if (!ccs) { ccs = true; cfirst = true; } Q.out = v & 0x2000; Q.i = 0; Q.on = true; Q.ready = now + (Q.out ? 0 : 64 * (Q.n < 32 ? Q.n : 32)) + 20; return 0;
    case 4: if (!wr) return 0; if (active) stop("SPI: chip deselected during a transfer"); if (v) wrong("SPI: DONE = %X", v); ccs = false; return 0;
    case 8: if (wr) { if (active) stop("SPI: length changed during a transfer"); Q.n = v; } return Q.n;
    case 0xC: if (!Q.on || Q.i >= Q.n) stop("SPI: FIFO access without a transfer"); if (!(Q.i & 31) && now < Q.ready) stop("SPI: FIFO accessed without waiting for it (STATUS bit 0)"); if (wr != Q.out) stop("SPI: FIFO direction");
      if (wr) { u32 i0 = Q.i & ~31u; for (int k = 0; k < 4 && Q.i < Q.n; k++) { codec_w((u8)(v >> k * 8)); Q.i++; } if (Q.i == Q.n || !(Q.i & 31)) Q.ready = now + 64 * (Q.i - i0); return 0; } v = 0; for (int k = 0; k < 4 && Q.i < Q.n; k++) { v |= (u32)codec_r() << k * 8; Q.i++; } if (Q.i < Q.n && !(Q.i & 31)) Q.ready = now + 64 * (Q.n - Q.i < 32 ? Q.n - Q.i : 32); return v;
    case 0x10: return now < Q.ready; case 0x18: if (wr) { Q.mask = v; if (!(v & 1)) wrong("SPI interrupt not masked"); } return Q.mask; case 0x1C: return 0; }
  stop("SPI register %08X", a);
}
// ---------------------------------------------------------------- sound: CSND, I2S, microphone
static u16 cs_master, cs_ctl, i2s[2]; static struct { u16 cnt, rate; u32 vol, cap, start, size, loop; u64 t0; bool on; } CH_[32]; static i16 *wav; static u32 nwav, capwav; static u64 snd_next = 4096; static u32 silent_why;
static u64 chpos(int n) { return (now - CH_[n].t0) / 2 / (0x10000u - CH_[n].rate); }
static bool audible(void) { u32 w = 0; if (!(speaker & 2)) w |= 1; if (!(i2s[1] & 0x8000)) w |= 2; if ((cd[100][0x76] & 0xC0) != 0xC0 || now - dac_t < MSs(6)) w |= 4; if ((cd[0][0x3F] & 0xC0) != 0xC0) w |= 8; if (cd[0][0x40]) w |= 16; if (cd[100][0x77] & 0x0C) w |= 32; if ((cd[101][0x11] & 0xC0) != 0xC0) w |= 64; if (O.no_codec) w |= 128; silent_why = w; return !w; }
static void snd_sample(void) {
  i32 l = 0, r = 0; if (cs_ctl & 0x8000 && !(cs_ctl & 1)) for (int n = 0; n < 32; n++) if (CH_[n].on && CH_[n].cnt & 0x4000) { u32 len = CH_[n].size / 2; if (!len) continue; u64 p = chpos(n); u32 a = CH_[n].start + (u32)(p % len) * 2; u8 *q = phys(&A11, a); if (!q) stop("sound channel %d reads %08X", n, a); if (dirty[(size_t)(q - ramlo) >> 5] == cgen) wrong("sound hardware reads %08X, but newer data sit in the cache", a); i32 s = *(i16 *)q; l += (i32)((i64)s * (CH_[n].vol >> 16) >> 15); r += (i32)((i64)s * (CH_[n].vol & 0xFFFF) >> 15); }
  l = (i32)((i64)l * cs_master >> 15); r = (i32)((i64)r * cs_master >> 15); if (!audible()) l = r = 0; if (nwav + 2 > capwav) wav = realloc(wav, (capwav = capwav * 2 + 65536) * 2); wav[nwav++] = (i16)(l > 32767 ? 32767 : l < -32768 ? -32768 : l); wav[nwav++] = (i16)(r > 32767 ? 32767 : r < -32768 ? -32768 : r);
}
static u32 ringhits; static void ring_check(u32 a) { for (int n = 0; n < 2; n++) if (CH_[n].on && a - CH_[n].start < CH_[n].size) { u32 len = CH_[n].size / 2, p = (u32)(chpos(n) % len), w = (a - CH_[n].start) / 2, d = (w - p + len) % len; if (d < 24) { ringhits++; wrong("sound data written %u samples in front of the place that is being played", d); } } }
static u32 csnd_io(u32 a, int sz, bool wr, u32 v) {
  if (a == 0x10103000) { WIDTH(2); if (wr) cs_master = v > 0x8000 ? 0x8000 : (u16)v; return cs_master; } if (a == 0x10103002) { WIDTH(2); if (wr) { if ((v & 0xC000) != 0xC000) wrong("CSND control %04X", v); cs_ctl = v & 0xC001; } return cs_ctl; }
  if (a == 0x10103800 || a == 0x10103810) { WIDTH(2); if (wr && v) wrong("CSND capture started: %04X", v); return 0; }
  if (a < 0x10103400 || a >= 0x10103800) stop("CSND register %08X", a); int n = a >> 5 & 31; u32 o = a & 31; typeof(CH_[0]) *c = CH_ + n;
  switch (o) {
    case 0: WIDTH(2); if (wr) { bool go = v & 0x8000; if (go && !c->on) { if (!(cs_ctl & 0x8000)) stop("CSND: channel started before bit 31 of the main control"); if ((v >> 12 & 3) != 1 || (v >> 10 & 3) != 1) stop("CSND: format/repeat %04X not expected", v); if (c->rate >= 0xFFBF) stop("CSND: rate %04X hangs the console", c->rate); if (c->size < 16 || c->size & 1) stop("CSND: size %u", c->size); if (c->loop != c->start) stop("CSND: loop address"); u8 *p = phys(&A11, c->start), *q = phys(&A11, c->start + c->size - 1); if (!p || !q) stop("CSND: address %08X", c->start); c->t0 = now; } c->on = go; if (go && !(c->cnt & 0x4000) && v & 0x4000) c->t0 = now; c->cnt = (u16)v; return 0; } return (c->cnt & 0x7FFF) | (c->on ? 0x8000 : 0);
    case 2: WIDTH(2); if (wr) c->rate = (u16)v; return 0; case 4: WIDTH(4); if (wr) c->vol = v; return c->vol; case 8: WIDTH(4); if (wr) c->cap = v; return c->cap; case 0xC: WIDTH(4); if (wr) { if (c->on) wrong("CSND: address changed while playing"); c->start = v; } return O.posreg && c->on ? (c->start + (u32)(chpos(n) % (c->size / 2)) * 2) & ~3u : c->start;
    case 0x10: WIDTH(4); if (wr) c->size = v & 0x7FFFFFF; return 0; case 0x14: WIDTH(4); if (wr) c->loop = v; return 0; case 0x18: case 0x1C: WIDTH(4); return 0; }
  stop("CSND register %08X", a);
}
static struct { u16 cnt; u32 f[16]; int n; bool over; u64 next, k; u64 words; } Mi; static double mic_hz = 500;
static bool mic_live(void) { return i2s[1] & 0x8000 && i2s[0] & 0x9000 && cd[0][0x51] & 0x80 && !(cd[0][0x52] & 0x80) && !O.no_codec; }
static void mic_push(void) { u32 w = 0; for (int i = 0; i < 2; i++) { i16 s = mic_live() ? (i16)(6000 * sin(2 * M_PI * mic_hz * (double)Mi.k / 32728.498)) : 0; Mi.k++; w |= (u32)(u16)s << i * 16; } Mi.words++; if (Mi.n == 16) { Mi.over = true; return; } Mi.f[Mi.n++] = w; if ((Mi.n == 8 && Mi.cnt & 0x2000) || (Mi.n == 16 && Mi.cnt & 0x4000)) pend(0x5A); }
static u32 mic_io(u32 a, int sz, bool wr, u32 v) {
  if (a == 0x10162000) { WIDTH(2); if (wr) { bool on = v & 0x8000, was = Mi.cnt & 0x8000; if (v & 0x1000) { if (was) wrong("MIC: FIFO cleared while the unit runs"); Mi.n = 0; Mi.over = false; } if (was && on && (v ^ Mi.cnt) & 0x600F) wrong("MIC: settings changed while the unit runs"); if (on && !was) { if ((v & 3) != 2) wrong("MIC: format %u", v & 3); Mi.next = now + 8192; next_ev = 0; } Mi.cnt = v & 0xE00F; return 0; } return Mi.cnt | (!Mi.n ? 0x100 : 0) | (Mi.n >= 8 ? 0x200 : 0) | (Mi.n == 16 ? 0x400 : 0) | (Mi.over ? 0x800 : 0); }
  if (a == 0x10162004 && !wr) { WIDTH(4); if (!Mi.n) { wrong("MIC: FIFO read while it is empty"); return 0; } v = Mi.f[0]; memmove(Mi.f, Mi.f + 1, 60); Mi.n--; return v; } stop("MIC register %08X", a);
}
// ---------------------------------------------------------------- everything else of the ARM11
static u32 io11(u32 a, int sz, bool wr, u32 v) {
  switch (a >> 12) {
    case 0x10163: return pxi(0, a & 0xFFF, sz, wr, v); case 0x17E00: case 0x17E01: return gic(a, sz, wr, v); case 0x10400: return pdc_io(a, sz, wr, v); case 0x10202: return lcd_io(a, sz, wr, v);
    case 0x10161: return i2c_io(0, a & 0xFFF, sz, wr, v); case 0x10144: return i2c_io(1, a & 0xFFF, sz, wr, v); case 0x10148: return i2c_io(2, a & 0xFFF, sz, wr, v); case 0x10103: return csnd_io(a, sz, wr, v); case 0x10162: return mic_io(a, sz, wr, v);
    case 0x10142: if (a >= 0x10142800 && a < 0x10142820) return spi_io(a, sz, wr, v); stop("SPI bus of another chip or old SPI registers: %08X", a);
    case 0x10146: if (a == 0x10146000 && !wr) { WIDTH(2); return ~(u32)keys & 0xFFF; } break;
    case 0x10145: if (a <= 0x10145002) { WIDTH(2); int i = a >> 1 & 1; if (wr) { if (i2s[i] & 0x8000 && v & 0x8000 && (i2s[i] ^ v) & 0x7000) wrong("I2S: bits 12-14 only change while the unit was off before"); if (v & 0x2000 && !i) wrong("I2S1 at 47 kHz"); i2s[i] = (u16)v; } return i2s[i]; } break;
    case 0x10147: if (a == 0x10147000 && !wr) { WIDTH(2); return 1u | (In.down ? 0 : 2) | (mcu[0x0F] & 2 ? 0 : 4); } if (a == 0x10147010) { WIDTH(1); if (wr) { if (gdir1) stop("GPIO1 output"); return 0; } return jack | 2u; } if (a == 0x10147011) { WIDTH(1); if (wr) { if (v & 1) stop("GPIO: headphone pin as an output"); gdir1 = (u8)v; } return gdir1; }
      if (a == 0x10147020) { WIDTH(2); if (wr) { gd3 = (u16)v; return 0; } return (0x0DFBu & ~gdir3 & ~0x200u) | (gd3 & gdir3) | (mcu_ev & ~mcu_mask ? 0 : 0x200); } if (a == 0x10147022) { WIDTH(2); if (wr) { if (v & 0xFFFE) stop("GPIO3 direction %04X", v); if (O.n3ds && v & 1) stop("GPIO3 bit 0 is the C-stick's interrupt input on this model"); gdir3 = (u16)v; } return gdir3; } break;
    case 0x10140: if (a == 0x10140104) { WIDTH(1); return 0; } if (a == 0x101401C0) { WIDTH(4); if (wr) cfg_spi = (u16)v; return cfg_spi; } if (a == 0x10140FFC && !wr) { WIDTH(2); return O.n3ds ? 7 : 1; } break;
    case 0x10141: if (a == 0x10141220) { WIDTH(1); if (wr) { if (v & ~3u) wrong("SPEAKER_CNT %02X", v); speaker = (u8)v; } return speaker; } if (a == 0x10141200 && !wr) return sz == 4 ? gpucnt : gpucnt & (sz == 1 ? 255 : 65535); break;
  }
  stop("ARM11 %s of %d bytes at %08X (value %08X): not on the list of devices this program may use", wr ? "store" : "load", sz, a, v);
}
static void script_ev(void); static u64 script_next = ~0ull;
static void devices(void) { // everything that happens at a certain time
  if (now >= snd_next) while (snd_next <= now) { u64 k = now; now = snd_next; snd_sample(); now = k; snd_next += 4096; }
  if (now >= P[0].latch) pdc_ev(P); if (now >= P[1].latch) pdc_ev(P + 1);
  for (int i = 0; i < 4 && now >= tnext(); i++) { if (G.tctrl & 2) { G.tt += ((u64)G.tval + 1) * TPER / O.mul; G.tval = G.tload; } else { G.tctrl &= ~1u; G.tval = 0; } if (!G.tstat) { G.tstat = 1; if (G.tctrl & 4) pend(0x1D); } }
  while (Mi.cnt & 0x8000 && now >= Mi.next) { mic_push(); Mi.next += 8192; } if (now >= script_next) script_ev();
  u64 n = snd_next; if (P[0].latch < n) n = P[0].latch; if (P[1].latch < n) n = P[1].latch; u64 t = tnext(); if (t < n) n = t; if (Mi.cnt & 0x8000 && Mi.next < n) n = Mi.next; if (script_next < n) n = script_next; next_ev = n > now ? n : now + 1;
}
