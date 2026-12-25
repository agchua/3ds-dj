// One interpreter for both processors of the console: ARM946E-S (ARMv5TE, no VFP) and ARM11 MPCore (ARMv6K, VFPv2). Own code, written from the ARM instruction encodings.
// run_cpu() is compiled twice, once per processor (constant argument v6), so that each one only knows its own instructions. What a processor does not know, or what the
// architecture calls "unpredictable", ends the simulation with a message instead of doing something plausible.
#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <setjmp.h>
#include <math.h>
typedef uint8_t u8; typedef uint16_t u16; typedef uint32_t u32; typedef uint64_t u64; typedef int8_t i8; typedef int16_t i16; typedef int32_t i32; typedef int64_t i64;
enum { M_USR = 0x10, M_FIQ = 0x11, M_IRQ = 0x12, M_SVC = 0x13, M_ABT = 0x17, M_UND = 0x1B, M_SYS = 0x1F };
enum { X_UND, X_SVC, X_PAB, X_DAB, X_IRQ, X_FIQ };
enum { P_CACHED = 1, P_DEVICE = 2, P_UNCACHED = 4, P_R = 8, P_W = 16, P_X = 32, P_SO = 64 }; // page attributes
typedef struct cpu {
  u32 r[16], pc, cpsr /*without the condition flags*/, f /*NZCV in bits 3..0*/, spsr[6], b13[6], b14[6], low[2][5]; bool jmp;
  union { float s[32]; double d[16]; u32 w[32]; u64 q[16]; } v; u32 fpscr, fpexc, cpacr;
  bool v6, wfi, irq, halted; const char *name; u32 excl; bool exclok; jmp_buf jb; u64 count /*time in steps*/, ins;
  u8 **rp, **wp, **xp, *pa; u32 sctlr, dfsr, ifsr, dfar;                  // pages of 4 KiB: where to read, write, execute directly; NULL = look closer
} cpu_t;
static u64 now;                                                           // timer steps of 134.055928 MHz since start
static void stop(const char *fmt, ...) __attribute__((noreturn, format(printf, 1, 2)));
static void wrong(const char *fmt, ...) __attribute__((format(printf, 1, 2)));   // counted as an error, the run goes on
static u32 slow_ld(cpu_t *c, u32 a, int sz, bool force_align); static void slow_st(cpu_t *c, u32 a, int sz, u32 v, bool force_align);
static u32 slow_fetch(cpu_t *c, u32 a); static void cp15(cpu_t *c, u32 op, bool read, u32 *v); static void raise_exc(cpu_t *c, int kind);
static u32 dirty[(0x8000000 + 0x600000 + 0x100000) / 32], cgen = 1; static bool anydirty; static u8 *ramlo; // one mark per cache line of 32 bytes: written through the ARM11's cache and not cleaned yet

static int bank(u32 cpsr) { switch (cpsr & 31) { case M_USR: case M_SYS: return 0; case M_FIQ: return 1; case M_IRQ: return 2; case M_SVC: return 3; case M_ABT: return 4; case M_UND: return 5; } return -1; }
static void set_mode(cpu_t *c, u32 n) {
  int o = bank(c->cpsr), b = bank(n); if (b < 0) stop("change to processor mode %02X, which does not exist", n & 31);
  if (o != b) { c->b13[o] = c->r[13]; c->b14[o] = c->r[14]; if ((o == 1) != (b == 1)) { memcpy(c->low[o == 1], c->r + 8, 20); memcpy(c->r + 8, c->low[b == 1], 20); } c->r[13] = c->b13[b]; c->r[14] = c->b14[b]; }
  if (n & 0x20) stop("change to Thumb state: not built for that"); if (n & 0x200) stop("big-endian data (CPSR.E): not built for that");
  c->cpsr = n & 0x0FFFFFFF;
}
static u32 get_cpsr(cpu_t *c) { return c->f << 28 | c->cpsr; }
static void set_cpsr(cpu_t *c, u32 v) { set_mode(c, v); c->f = v >> 28; }

#define INL static inline __attribute__((always_inline))
INL u32 rd4(cpu_t *c, u32 a) { u8 *p = c->rp[a >> 12]; if (p && !(a & 3)) return *(u32 *)(p + (a & 0xFFF)); return slow_ld(c, a, 4, false); }
INL u32 rd4x(cpu_t *c, u32 a) { u8 *p = c->rp[a >> 12]; if (p && !(a & 3)) return *(u32 *)(p + (a & 0xFFF)); return slow_ld(c, a, 4, true); } // ldm, ldrd, vldr: must be aligned on every architecture
INL u32 rd2(cpu_t *c, u32 a) { u8 *p = c->rp[a >> 12]; if (p && !(a & 1)) return *(u16 *)(p + (a & 0xFFF)); return slow_ld(c, a, 2, false); }
INL u32 rd1(cpu_t *c, u32 a) { u8 *p = c->rp[a >> 12]; if (p) return p[a & 0xFFF]; return slow_ld(c, a, 1, false); }
INL void mark(cpu_t *c, u32 a, u8 *q) { if (c->v6 && c->pa[a >> 12] & P_CACHED) { dirty[(size_t)(q - ramlo) >> 5] = cgen; anydirty = true; } }
INL void wr4(cpu_t *c, u32 a, u32 v) { u8 *p = c->wp[a >> 12]; if (p && !(a & 3)) { p += a & 0xFFF; *(u32 *)p = v; mark(c, a, p); } else slow_st(c, a, 4, v, false); }
INL void wr4x(cpu_t *c, u32 a, u32 v) { u8 *p = c->wp[a >> 12]; if (p && !(a & 3)) { p += a & 0xFFF; *(u32 *)p = v; mark(c, a, p); } else slow_st(c, a, 4, v, true); }
INL void wr2(cpu_t *c, u32 a, u32 v) { u8 *p = c->wp[a >> 12]; if (p && !(a & 1)) { p += a & 0xFFF; *(u16 *)p = (u16)v; mark(c, a, p); } else slow_st(c, a, 2, v & 0xFFFF, false); }
INL void wr1(cpu_t *c, u32 a, u32 v) { u8 *p = c->wp[a >> 12]; if (p) { p += a & 0xFFF; *p = (u8)v; mark(c, a, p); } else slow_st(c, a, 1, v & 0xFF, false); }

static u16 condtab[16];                                                   // bit n of condtab[cond]: true with flags NZCV = n
static void cpu_tables(void) { for (int n = 0; n < 16; n++) { bool N = n >> 3 & 1, Z = n >> 2 & 1, C = n >> 1 & 1, V = n & 1, t[16] = { Z, !Z, C, !C, N, !N, V, !V, C && !Z, !C || Z, N == V, N != V, !Z && N == V, Z || N != V, 1, 0 }; for (int i = 0; i < 16; i++) if (t[i]) condtab[i] |= (u16)(1 << n); } }
INL u32 ror(u32 x, u32 n) { n &= 31; return n ? x >> n | x << (32 - n) : x; }
INL void jump(cpu_t *c, u32 a) { c->pc = a & ~3u; c->jmp = true; }
static void bxto(cpu_t *c, u32 a) { if (a & 1) stop("bx/pop to %08X: Thumb code, there is none in this program", a); if (a & 2) stop("jump to the unaligned address %08X", a); jump(c, a); }
static __attribute__((noinline, noreturn)) void undef(cpu_t *c, u32 op) { (void)op; raise_exc(c, X_UND); longjmp(c->jb, 1); }
static __attribute__((noinline, noreturn)) void unpred(u32 op, const char *what) { stop("instruction %08X: %s (unpredictable by the architecture)", op, what); }

INL u32 shift(cpu_t *c, u32 op, u32 *co) { // operand 2; *co = carry out
  u32 C = c->f >> 1 & 1;
  if (op >> 25 & 1) { u32 n = op >> 7 & 30, x = ror(op & 255, n); *co = n ? x >> 31 : C; return x; }
  u32 m = c->r[op & 15], t = op >> 5 & 3, n;
  if (op >> 4 & 1) {
    if ((op & 15) == 15 || (op >> 8 & 15) == 15) unpred(op, "pc in a shift by register"); n = c->r[op >> 8 & 15] & 255; if (!n) { *co = C; return m; }
    switch (t) { case 0: *co = n < 33 ? m >> (32 - n) & 1 : 0; return n < 32 ? m << n : 0; case 1: *co = n < 33 ? m >> (n - 1) & 1 : 0; return n < 32 ? m >> n : 0;
      case 2: if (n > 31) { *co = m >> 31; return (u32)((i32)m >> 31); } *co = m >> (n - 1) & 1; return (u32)((i32)m >> n); default: *co = m >> ((n - 1) & 31) & 1; return ror(m, n); }
  }
  n = op >> 7 & 31;
  switch (t) { case 0: if (!n) { *co = C; return m; } *co = m >> (32 - n) & 1; return m << n; case 1: if (!n) { *co = m >> 31; return 0; } *co = m >> (n - 1) & 1; return m >> n;
    case 2: if (!n) { *co = m >> 31; return (u32)((i32)m >> 31); } *co = m >> (n - 1) & 1; return (u32)((i32)m >> n); default: if (!n) { *co = m & 1; return C << 31 | m >> 1; } *co = m >> (n - 1) & 1; return ror(m, n); }
}
INL void nz(cpu_t *c, u32 x) { c->f = (c->f & 3) | (x >> 31) << 3 | (u32)!x << 2; }

// ---- VFPv2. Only flush-to-zero + default-NaN ("RunFast") is accepted for arithmetic: in every other setting the VFP11 hands denormals and NaNs to support code that a bare program does not have.
static float fz32(float x) { union { float f; u32 u; } k = { x }; if (!(k.u & 0x7F800000)) k.u &= 0x80000000; else if ((k.u & 0x7FFFFFFF) > 0x7F800000) k.u = 0x7FC00000; return k.f; }
static double fz64(double x) { union { double f; u64 u; } k = { x }; if (!(k.u & 0x7FF0000000000000ull)) k.u &= 0x8000000000000000ull; else if ((k.u & 0x7FFFFFFFFFFFFFFFull) > 0x7FF0000000000000ull) k.u = 0x7FF8000000000000ull; return k.f; }
static void vfp_flags(cpu_t *c, double a, double b) { u32 f = isnan(a) || isnan(b) ? 3 : a == b ? 6 : a < b ? 8 : 2; c->fpscr = (c->fpscr & 0x0FFFFFFF) | f << 28; }
static u32 to_int(double x, bool sig, bool trunc_) { if (isnan(x)) return 0; if (!trunc_) x = nearbyint(x); else x = trunc(x); if (sig) return x >= 2147483647.0 ? 0x7FFFFFFFu : x <= -2147483648.0 ? 0x80000000u : (u32)(i32)x; return x >= 4294967295.0 ? 0xFFFFFFFFu : x <= 0 ? 0 : (u32)x; }
static void vfp(cpu_t *c, u32 op) {
  bool dbl = op >> 8 & 1; u32 dn = op >> 12 & 15, D = op >> 22 & 1, sd = dn << 1 | D;
  if (((c->cpacr >> 20 & 15) != 15) || !(c->fpexc >> 30 & 1)) { bool sys = (op & 0x0F000F10) == 0x0E000A10 && (op >> 21 & 7) == 7 && (op >> 16 & 15) != 1; if (!sys || (c->cpacr >> 20 & 15) != 15) undef(c, op); }
  if ((op >> 25 & 7) == 6) {                                              // load, store
    u32 n = op >> 16 & 15, imm = (op & 255) * 4, P = op >> 24 & 1, U = op >> 23 & 1, W = op >> 21 & 1, L = op >> 20 & 1, b = n == 15 ? c->pc + 8 : c->r[n];
    if (!P && !U && !W) { if ((op & 0x0FE000D0) != 0x0C400010) undef(c, op); u32 m = op & 15, t = dn, t2 = n; if (dbl) { if (L) { c->r[t] = c->v.w[m * 2]; c->r[t2] = c->v.w[m * 2 + 1]; } else { c->v.w[m * 2] = c->r[t]; c->v.w[m * 2 + 1] = c->r[t2]; } } else { m = m << 1 | (op >> 5 & 1); if (m == 31) unpred(op, "s31 pair"); if (L) { c->r[t] = c->v.w[m]; c->r[t2] = c->v.w[m + 1]; } else { c->v.w[m] = c->r[t]; c->v.w[m + 1] = c->r[t2]; } } return; }
    if (P && !W) { u32 a = U ? b + imm : b - imm; if (dbl) { if (D) undef(c, op); if (L) { u32 lo = rd4x(c, a), hi = rd4x(c, a + 4); c->v.w[dn * 2] = lo; c->v.w[dn * 2 + 1] = hi; } else { wr4x(c, a, c->v.w[dn * 2]); wr4x(c, a + 4, c->v.w[dn * 2 + 1]); } } else if (L) c->v.w[sd] = rd4x(c, a); else wr4x(c, a, c->v.w[sd]); return; }
    if (P && U) undef(c, op); u32 k = op & 255, a = P ? b - imm : b, first = dbl ? dn * 2 : sd, cnt = dbl ? k & ~1u : k; if (!cnt || first + cnt > 32 || (dbl && D)) unpred(op, "vldm/vstm register list"); if (n == 15 && W) unpred(op, "write back to pc");
    for (u32 i = 0; i < cnt; i++, a += 4) { if (L) c->v.w[first + i] = rd4x(c, a); else wr4x(c, a, c->v.w[first + i]); }
    if (W) c->r[n] = U ? b + imm : b - imm; return;
  }
  if (op >> 4 & 1) {                                                      // between the register files
    u32 t = dn, n = op >> 16 & 15, o = op >> 21 & 7, L = op >> 20 & 1;
    if (o == 7 && !dbl) { if (L) { u32 x; if (n == 1) { if (t == 15) { c->f = c->fpscr >> 28; return; } x = c->fpscr; } else if (n == 8) x = c->fpexc; else if (n == 0) x = 0x410120B4; else { unpred(op, "vmrs of this system register"); } c->r[t] = x; }
      else { if (n == 1) { if (c->r[t] & 0x00370000) stop("VFP vector mode in FPSCR (%08X): not used on purpose here", c->r[t]); if (c->r[t] & 0x00001F00) stop("VFP exceptions switched on in FPSCR (%08X)", c->r[t]); c->fpscr = c->r[t]; } else if (n == 8) c->fpexc = c->r[t] & 0x40000000; else unpred(op, "vmsr of this system register"); } return; }
    if (!dbl && o == 0) { u32 s = n << 1 | (op >> 7 & 1); if (L) c->r[t] = c->v.w[s]; else c->v.w[s] = c->r[t]; return; }
    if (dbl && o < 2) { u32 s = n << 1 | o; if (L) c->r[t] = c->v.w[s]; else c->v.w[s] = c->r[t]; return; }
    undef(c, op);
  }
  if ((c->fpscr & 0x03000000) != 0x03000000) stop("VFP arithmetic (%08X) with FPSCR %08X: without flush-to-zero and default-NaN a denormal would jump to support code that does not exist", op, c->fpscr);
  if (c->fpscr >> 22 & 3) stop("VFP rounding mode in FPSCR %08X is not round-to-nearest", c->fpscr);
  u32 k = (op >> 23 & 1) << 3 | (op >> 20 & 3) << 1 | (op >> 6 & 1), n = op >> 16 & 15, m = op & 15, sn = n << 1 | (op >> 7 & 1), sm = m << 1 | (op >> 5 & 1);
  if (k == 15 || k == 14) {                                               // extension group
    u32 e = n << 1 | (op >> 7 & 1); if (k == 14 || (dbl && D && e != 15 && e < 24)) undef(c, op);   // only d0..d15 exist
    if (dbl) { double x = c->v.d[m];
      switch (e) { case 0: c->v.d[dn] = x; return; case 1: c->v.q[dn] = c->v.q[m] & ~(1ull << 63); return; case 2: c->v.q[dn] = c->v.q[m] ^ 1ull << 63; return; case 3: c->v.d[dn] = fz64(sqrt(fz64(x))); return;
        case 8: case 9: vfp_flags(c, fz64(c->v.d[dn]), fz64(x)); return; case 10: case 11: vfp_flags(c, fz64(c->v.d[dn]), 0); return; case 15: c->v.s[sd] = fz32((float)fz64(x)); return;
        case 16: c->v.d[dn] = (double)c->v.w[sm]; return; case 17: c->v.d[dn] = (double)(i32)c->v.w[sm]; return; case 24: case 25: c->v.w[sd] = to_int(fz64(x), false, e & 1); return; case 26: case 27: c->v.w[sd] = to_int(fz64(x), true, e & 1); return; }
    } else { float x = c->v.s[sm];
      switch (e) { case 0: c->v.w[sd] = c->v.w[sm]; return; case 1: c->v.w[sd] = c->v.w[sm] & 0x7FFFFFFF; return; case 2: c->v.w[sd] = c->v.w[sm] ^ 0x80000000; return; case 3: c->v.s[sd] = fz32(sqrtf(fz32(x))); return;
        case 8: case 9: vfp_flags(c, (double)fz32(c->v.s[sd]), (double)fz32(x)); return; case 10: case 11: vfp_flags(c, (double)fz32(c->v.s[sd]), 0); return; case 15: if (D) undef(c, op); c->v.d[dn] = (double)fz32(x); return;
        case 16: c->v.s[sd] = (float)c->v.w[sm]; return; case 17: c->v.s[sd] = (float)(i32)c->v.w[sm]; return; case 24: case 25: c->v.w[sd] = to_int((double)fz32(x), false, e & 1); return; case 26: case 27: c->v.w[sd] = to_int((double)fz32(x), true, e & 1); return; }
    }
    undef(c, op);
  }
  // the multiply-accumulate instructions of VFPv2 round the product first
  if (dbl) { if (D || (op >> 7 & 1) || (op >> 5 & 1)) undef(c, op); double a = fz64(c->v.d[n]), b = fz64(c->v.d[m]), d = fz64(c->v.d[dn]), p; switch (k) { case 0: p = fz64(a * b); d = d + p; break; case 1: p = fz64(a * b); d = d - p; break; case 2: p = fz64(a * b); d = -d + p; break; case 3: p = fz64(a * b); d = -d - p; break; case 4: d = a * b; break; case 5: d = -fz64(a * b); break; case 6: d = a + b; break; case 7: d = a - b; break; case 8: d = a / b; break; default: undef(c, op); } c->v.d[dn] = fz64(d); }
  else { float a = fz32(c->v.s[sn]), b = fz32(c->v.s[sm]), d = fz32(c->v.s[sd]), p; switch (k) { case 0: p = fz32(a * b); d = d + p; break; case 1: p = fz32(a * b); d = d - p; break; case 2: p = fz32(a * b); d = -d + p; break; case 3: p = fz32(a * b); d = -d - p; break; case 4: d = a * b; break; case 5: d = -fz32(a * b); break; case 6: d = a + b; break; case 7: d = a - b; break; case 8: d = a / b; break; default: undef(c, op); } c->v.s[sd] = fz32(d); }
}
static i32 sat(i64 x, int bits, bool *q) { i64 mx = (1ll << (bits - 1)) - 1; if (x > mx) { *q = true; return (i32)mx; } if (x < -mx - 1) { *q = true; return (i32)(-mx - 1); } return (i32)x; }
#define SETQ (c->cpsr |= 1u << 27)
static void media(cpu_t *c, u32 op) { // ARMv6 only: bits 27-25 = 011, bit 4 = 1
  u32 *r = c->r, k = op >> 20 & 31, q = op >> 5 & 7, d = op >> 12 & 15, n = op >> 16 & 15, s = op >> 8 & 15, m = op & 15, M = r[m]; if (m == 15) unpred(op, "pc as an operand"); bool Q = false;
  if (k >= 24) { if (k == 24 && q == 0) { u32 t = 0; for (int i = 0; i < 4; i++) t += (u32)abs((int)(M >> i * 8 & 255) - (int)(r[s] >> i * 8 & 255)); r[n] = t + (d != 15 ? r[d] : 0); return; } undef(c, op); }
  if (k >= 16) {
    u32 S = r[s]; if (n == 15 || s == 15) unpred(op, "pc as an operand");
    if (k == 0x15) { if (q < 2) { i64 t = (i64)(i32)M * (i32)S; if (d != 15) t += (i64)((u64)r[d] << 32); if (q & 1) t += 0x80000000ll; r[n] = (u32)((u64)t >> 32); return; } if (q >= 6) { i64 t = (i64)((u64)r[d] << 32) - (i64)(i32)M * (i32)S; if (q & 1) t += 0x80000000ll; r[n] = (u32)((u64)t >> 32); return; } undef(c, op); }
    if ((k == 0x10 || k == 0x14) && q < 4) { if (q & 1) S = ror(S, 16); i32 a = (i32)(i16)M * (i16)S, b = (i32)(i16)(M >> 16) * (i16)(S >> 16); i64 p = q & 2 ? (i64)a - b : (i64)a + b; if (k == 0x14) { u64 t = ((u64)r[n] << 32 | r[d]) + (u64)p; r[d] = (u32)t; r[n] = (u32)(t >> 32); return; } if (d != 15) { i64 z = (i64)(i32)(u32)p + (i32)r[d]; if ((i32)z != z || (i32)p != p) Q = true; p += (i32)r[d]; } else if ((i32)p != p) Q = true; r[n] = (u32)p; if (Q) SETQ; return; }
    undef(c, op);
  }
  if (d == 15) unpred(op, "pc as a result");
  if (k < 8) { // parallel add and subtract
    u32 N = r[n], g = 0, y = 0; if (!(k & 3)) undef(c, op); bool uns = k & 4, by8 = q >= 4; if (q == 5 || q == 6) undef(c, op); int w = by8 ? 8 : 16, cnt = by8 ? 4 : 2; u32 mk = by8 ? 255 : 65535;
    for (int i = 0; i < cnt; i++) { int a = i * w, b = (q == 1 || q == 2) ? (1 - i) * w : i * w; bool sub = q == 7 || q == 3 || (q == 1 && i == 0) || (q == 2 && i == 1); i32 x = (i32)(N >> a & mk), z = (i32)(M >> b & mk); if (!uns) { x = by8 ? (i8)x : (i16)x; z = by8 ? (i8)z : (i16)z; } i32 t = sub ? x - z : x + z;
      if ((k & 3) == 1) { bool ge = uns ? (sub ? t >= 0 : t > (i32)mk) : t >= 0; if (ge) g |= (by8 ? 1u : 3u) << (by8 ? i : i * 2); } else if ((k & 3) == 2) { i32 lo = uns ? 0 : -(1 << (w - 1)), hi = uns ? (i32)mk : (1 << (w - 1)) - 1; t = t < lo ? lo : t > hi ? hi : t; } else t >>= 1; y |= ((u32)t & mk) << a; }
    if ((k & 3) == 1) c->cpsr = (c->cpsr & ~0xF0000u) | g << 16; r[d] = y; return;
  }
  u32 sh = op >> 7 & 31;
  if (k == 8 && !(q & 1)) { r[d] = q & 2 ? (r[n] & 0xFFFF0000) | ((u32)((i32)M >> (sh ? sh : 31)) & 0xFFFF) : (r[n] & 0xFFFF) | (M << sh & 0xFFFF0000); return; }
  if (k == 8 && q == 5) { u32 y = 0; for (int i = 0; i < 4; i++) y |= (c->cpsr >> (16 + i) & 1 ? r[n] : M) & 255u << i * 8; r[d] = y; return; }
  if ((k & 0x1A) == 0x0A && !(q & 1)) { u32 b = n | (k & 1) << 4; i64 x = q & 2 ? (i64)((i32)M >> (sh ? sh : 31)) : (i64)(i32)(M << sh); if (k & 4) { i64 mx = (1ll << b) - 1; if (x < 0) { x = 0; Q = true; } else if (x > mx) { x = mx; Q = true; } r[d] = (u32)x; } else r[d] = (u32)sat(x, (int)b + 1, &Q); if (Q) SETQ; return; }
  if ((k == 0x0A || k == 0x0E) && q == 1) { u32 b = n, y = 0; for (int i = 0; i < 2; i++) { i32 x = (i16)(M >> i * 16); if (k & 4) { i32 mx = (1 << b) - 1; if (x < 0) { x = 0; Q = true; } else if (x > mx) { x = mx; Q = true; } } else x = sat(x, (int)b + 1, &Q); y |= ((u32)x & 0xFFFF) << i * 16; } r[d] = y; if (Q) SETQ; return; }
  if (q == 3) { u32 x = ror(M, (op >> 10 & 3) * 8), N = n == 15 ? 0 : r[n]; switch (k & 7) { case 2: r[d] = N + (u32)(i32)(i8)x; return; case 3: r[d] = N + (u32)(i32)(i16)x; return; case 6: r[d] = N + (x & 255); return; case 7: r[d] = N + (x & 0xFFFF); return;
      case 0: r[d] = ((N + (u32)(i32)(i8)x) & 0xFFFF) | ((N >> 16) + (u32)(i32)(i8)(x >> 16)) << 16; return; case 4: r[d] = ((N + (x & 255)) & 0xFFFF) | ((N >> 16) + (x >> 16 & 255)) << 16; return; } undef(c, op); }
  if (k == 0x0B && q == 1) { r[d] = __builtin_bswap32(M); return; } if (k == 0x0B && q == 5) { r[d] = (M >> 8 & 0xFF00FF) | (M & 0xFF00FF) << 8; return; } if (k == 0x0F && q == 5) { r[d] = (u32)(i32)(i16)__builtin_bswap16((u16)M); return; }
  undef(c, op);
}
static void uncond(cpu_t *c, u32 op, bool v6) { // condition field 1111
  u32 *r = c->r;
  if ((op & 0xFE000000) == 0xFA000000) stop("blx to Thumb code"); if ((op & 0xFD70F000) == 0xF550F000) return;                            // pld
  if (!v6) undef(c, op);
  if ((op & 0xFFF1FE20) == 0xF1000000) { u32 im = op >> 18 & 3, n = c->cpsr, fl = op >> 6 & 7; if (im == 1 || (!im && !(op >> 17 & 1))) unpred(op, "cps"); if ((c->cpsr & 31) == M_USR) return; if (im == 2) n &= ~(fl << 6); if (im == 3) n |= fl << 6; if (op >> 17 & 1) n = (n & ~31u) | (op & 31); set_mode(c, n); return; }
  if (op == 0xF57FF01F) { c->exclok = false; return; }                    // clrex
  if ((op & 0xFE5FFFE0) == 0xF84D0500) { // srs
    u32 P = op >> 24 & 1, U = op >> 23 & 1, md = op & 31; int cur = bank(c->cpsr), b = bank(md); if (b < 0 || !cur) unpred(op, "srs"); u32 sp = b == cur ? r[13] : c->b13[b], a = U ? (P ? sp + 4 : sp) : (P ? sp - 8 : sp - 4); wr4x(c, a, r[14]); wr4x(c, a + 4, c->spsr[cur]); if (op >> 21 & 1) { sp = U ? sp + 8 : sp - 8; if (b == cur) r[13] = sp; else c->b13[b] = sp; } return; }
  if ((op & 0xFE50FFFF) == 0xF8100A00) { u32 P = op >> 24 & 1, U = op >> 23 & 1, n = op >> 16 & 15, b = r[n], a = U ? (P ? b + 4 : b) : (P ? b - 8 : b - 4), x = rd4x(c, a), y = rd4x(c, a + 4); if ((c->cpsr & 31) == M_USR) unpred(op, "rfe in user mode"); if (op >> 21 & 1) r[n] = U ? b + 8 : b - 8; set_cpsr(c, y); bxto(c, x); return; }
  undef(c, op);
}
static void misc(cpu_t *c, u32 op, bool v6) { // bits 27-23 = 00010, S = 0: mrs, msr, bx, clz, saturating and halfword multiplies
  u32 *r = c->r, o = op >> 21 & 3, k = op >> 4 & 15, d = op >> 12 & 15, n = op >> 16 & 15, s = op >> 8 & 15, m = op & 15, M = r[m]; bool Q = false;
  if (k == 0) { int b = bank(c->cpsr); if (!(o & 1)) { if (o & 2 && !b) unpred(op, "spsr in system mode"); if (d == 15) unpred(op, "mrs pc"); r[d] = o & 2 ? c->spsr[b] : get_cpsr(c); return; }
    u32 mk = 0; for (int i = 0; i < 4; i++) if (n >> i & 1) mk |= 0xFFu << i * 8; if (o & 2) { if (!b) unpred(op, "spsr in system mode"); c->spsr[b] = (c->spsr[b] & ~mk) | (M & mk); } else set_cpsr(c, (get_cpsr(c) & ~mk) | (M & mk)); return; }
  if (k == 1 && o == 1) { bxto(c, m == 15 ? c->pc + 8 : M); return; } if (k == 1 && o == 3) { if (d == 15 || m == 15) unpred(op, "clz"); r[d] = M ? (u32)__builtin_clz(M) : 32; return; }
  if (k == 3 && o == 1) { if (m == 15) unpred(op, "blx pc"); r[14] = c->pc + 4; bxto(c, M); return; } if (k == 7) stop("breakpoint instruction %08X", op);
  if (k == 5) { i64 a = (i32)M, b = (i32)r[n]; if (o & 2) b = sat(b * 2, 32, &Q); r[d] = (u32)sat(o & 1 ? a - b : a + b, 32, &Q); if (Q) SETQ; return; }
  if ((k & 9) == 8) { u32 S = r[s]; i32 x = (i16)(k & 2 ? M >> 16 : M), y = (i16)(k & 4 ? S >> 16 : S);
    if (o == 0 || o == 3) { i32 p = x * y; if (o == 0) { i64 t = (i64)p + (i32)r[d]; if (t != (i32)t) SETQ; r[n] = (u32)t; } else r[n] = (u32)p; return; }
    if (o == 1) { i32 p = (i32)(((i64)(i32)M * y) >> 16); if (!(k & 2)) { i64 t = (i64)p + (i32)r[d]; if (t != (i32)t) SETQ; r[n] = (u32)t; } else r[n] = (u32)p; return; }
    u64 t = ((u64)r[n] << 32 | r[d]) + (u64)(i64)(x * y); r[d] = (u32)t; r[n] = (u32)(t >> 32); return; }
  (void)v6; undef(c, op);
}
static void extra(cpu_t *c, u32 op, bool v6) { // bits 27-25 = 000, bits 7 and 4 set: multiply, swap, exclusive, halfword and doubleword
  u32 *r = c->r, h = op >> 5 & 3, d = op >> 12 & 15, n = op >> 16 & 15, s = op >> 8 & 15, m = op & 15;
  if (!h) {
    u32 k = op >> 20 & 31, S = k & 1, M = r[m], X = r[s];
    if (k < 16) { if (m == 15 || s == 15 || n == 15) unpred(op, "pc in a multiplication"); u64 t;
      switch (k >> 1) { case 0: case 1: if (!v6 && n == m) unpred(op, "mul with rd = rm before ARMv6"); r[n] = M * X + (k & 2 ? r[d] : 0); if (S) nz(c, r[n]); return;
        case 2: if (!v6 || S) undef(c, op); t = (u64)M * X + r[d] + r[n]; r[d] = (u32)t; r[n] = (u32)(t >> 32); return; case 3: undef(c, op);
        default: if (d == n || (!v6 && (d == m || n == m))) unpred(op, "result registers of a long multiplication"); t = k >> 1 & 2 ? (u64)((i64)(i32)M * (i32)X) : (u64)M * X; if (k >> 1 & 1) t += (u64)r[n] << 32 | r[d]; r[d] = (u32)t; r[n] = (u32)(t >> 32); if (S) c->f = (c->f & 3) | (u32)(t >> 63) << 3 | (u32)!t << 2; return; } }
    u32 a = r[n];
    if (k == 16 || k == 20) { if (c->pa[a >> 12] & P_DEVICE) stop("swp on a device register"); if (k == 16) { u32 x = rd4x(c, a); wr4x(c, a, M); r[d] = x; } else { u32 x = rd1(c, a); wr1(c, a, M); r[d] = x; } return; }
    if (!v6 || k < 24) undef(c, op); int sz = (int[]){ 4, 8, 1, 2 }[k >> 1 & 3]; if (a & (u32)(sz - 1)) stop("ldrex/strex at the unaligned address %08X", a); if (!(c->pa[a >> 12] & P_CACHED)) stop("ldrex/strex at %08X: only defined for cached shared memory here", a);
    if (S) { c->excl = a; c->exclok = true; if (sz == 8) { u32 x = rd4x(c, a), y = rd4x(c, a + 4); r[d] = x; r[d + 1] = y; } else r[d] = sz == 4 ? rd4x(c, a) : sz == 2 ? rd2(c, a) : rd1(c, a); return; }
    if (d == n || d == m) unpred(op, "strex result register"); bool ok = c->exclok && c->excl == a; c->exclok = false; if (ok) { if (sz == 8) { wr4x(c, a, r[m]); wr4x(c, a + 4, r[m + 1]); } else if (sz == 4) wr4x(c, a, M); else if (sz == 2) wr2(c, a, M); else wr1(c, a, M); } r[d] = !ok; return;
  }
  bool P = op >> 24 & 1, U = op >> 23 & 1, W = op >> 21 & 1, L = op >> 20 & 1; u32 off = op >> 22 & 1 ? (s << 4 | m) : r[m], b = n == 15 ? c->pc + 8 : r[n], nb = U ? b + off : b - off, a = P ? nb : b; bool wb = !P || W; if (!P && W) unpred(op, "ldrht/strht before ARMv7"); if (wb && n == 15) unpred(op, "write back to pc");
  if (L) { if (wb && n == d) unpred(op, "load with write back into its own base"); u32 x = h == 1 ? rd2(c, a) : h == 2 ? (u32)(i32)(i8)rd1(c, a) : (u32)(i32)(i16)rd2(c, a); if (d == 15) unpred(op, "halfword load to pc"); if (wb) r[n] = nb; r[d] = x; return; }
  if (h == 1) { wr2(c, a, d == 15 ? c->pc + 8 : r[d]); if (wb) r[n] = nb; return; }
  if (d & 1 || d == 14) unpred(op, "ldrd/strd with an odd register"); if (!v6 && a & 7) stop("ldrd/strd at %08X: the ARM946 needs a multiple of 8", a); if (c->pa[a >> 12] & P_DEVICE) stop("ldrd/strd on the device register %08X", a);
  if (h == 2) { if (wb && (n == d || n == d + 1)) unpred(op, "ldrd with write back into its own base"); u32 x = rd4x(c, a), y = rd4x(c, a + 4); if (wb) r[n] = nb; r[d] = x; r[d + 1] = y; } else { wr4x(c, a, r[d]); wr4x(c, a + 4, r[d + 1]); if (wb) r[n] = nb; }
}
static void block(cpu_t *c, u32 op, bool v6) { // ldm, stm
  u32 *r = c->r, n = op >> 16 & 15, l = op & 0xFFFF, k = (u32)__builtin_popcount(l), b = r[n]; bool P = op >> 24 & 1, U = op >> 23 & 1, H = op >> 22 & 1, W = op >> 21 & 1, L = op >> 20 & 1; if (!l) unpred(op, "empty register list"); if (n == 15) unpred(op, "ldm/stm on pc");
  u32 a = U ? (P ? b + 4 : b) : (P ? b - k * 4 : b - k * 4 + 4), e = U ? b + k * 4 : b - k * 4, t[16], w = 0; bool user = H && !(L && l >> 15); if (user && (W || !bank(c->cpsr))) unpred(op, "user registers");
  if (c->pa[a >> 12] & P_DEVICE && k > 1) wrong("ldm/stm of %u words on device registers at %08X", k, a);
  if (L) { if (W && l >> n & 1) unpred(op, "ldm with write back into its own base"); for (int i = 0; i < 16; i++) if (l >> i & 1) { t[i] = rd4x(c, a); a += 4; } if (W) r[n] = e;
    for (int i = 0; i < 15; i++) if (l >> i & 1) { if (user && i == 13) c->b13[0] = t[i]; else if (user && i == 14) c->b14[0] = t[i]; else if (user && i > 7 && bank(c->cpsr) == 1) c->low[0][i - 8] = t[i]; else r[i] = t[i]; }
    if (l >> 15) { if (H) { int q = bank(c->cpsr); if (!q) unpred(op, "exception return in system mode"); set_cpsr(c, c->spsr[q]); } bxto(c, t[15]); } return; }
  if (W && l >> n & 1 && l & ((1u << n) - 1)) unpred(op, "stm with write back, base not the lowest register");
  for (int i = 0; i < 16; i++) if (l >> i & 1) { w = i == 15 ? c->pc + 8 : user && i == 13 ? c->b13[0] : user && i == 14 ? c->b14[0] : user && i > 7 && bank(c->cpsr) == 1 ? c->low[0][i - 8] : r[i]; wr4x(c, a, w); a += 4; } if (W) r[n] = e; (void)v6;
}
INL void step(cpu_t *c, const bool v6) {
  u32 pc = c->pc, op, *r = c->r; u8 *x = c->xp[pc >> 12]; op = x ? *(u32 *)(x + (pc & 0xFFF)) : slow_fetch(c, pc); r[15] = pc + 8; c->jmp = false;
  if (op >> 28 != 14) { if (op >> 28 == 15) { uncond(c, op, v6); goto done; } if (!(condtab[op >> 28] >> c->f & 1)) goto done; }
  switch (op >> 25 & 7) {
  case 0: if ((op & 0x90) == 0x90) { extra(c, op, v6); break; } if ((op & 0x01900000) == 0x01000000) { misc(c, op, v6); break; } goto alu;
  case 1: if ((op & 0x01900000) == 0x01000000) { u32 im = ror(op & 255, op >> 7 & 30), n = op >> 16 & 15, mk = 0; if (!(op >> 21 & 1)) undef(c, op); if (!n && !(op >> 22 & 1)) { if (v6) { if ((op & 255) == 3) c->wfi = true; else if ((op & 255) > 4) undef(c, op); break; } undef(c, op); } for (int i = 0; i < 4; i++) if (n >> i & 1) mk |= 0xFFu << i * 8; if (op >> 22 & 1) { int b = bank(c->cpsr); if (!b) unpred(op, "spsr in system mode"); c->spsr[b] = (c->spsr[b] & ~mk) | (im & mk); } else set_cpsr(c, (get_cpsr(c) & ~mk) | (im & mk)); break; }
  alu: { u32 co, b = shift(c, op, &co), n = op >> 16 & 15, d = op >> 12 & 15, a = r[n], y, k = op >> 21 & 15; if (n == 15 && !(op >> 25 & 1) && op >> 4 & 1) unpred(op, "pc in a shift by register"); bool S = op >> 20 & 1, w = true, ar = false; u32 cc = co, vv = c->f & 1, C = c->f >> 1 & 1;
#define ADD(p, q, ci) do { u32 p_ = (p), q_ = (q); u64 t = (u64)p_ + q_ + (ci); y = (u32)t; cc = (u32)(t >> 32); vv = ((p_ ^ y) & (q_ ^ y)) >> 31; ar = true; } while (0)
      switch (k) { case 0: y = a & b; break; case 1: y = a ^ b; break; case 2: ADD(a, ~b, 1); break; case 3: ADD(b, ~a, 1); break; case 4: ADD(a, b, 0); break; case 5: ADD(a, b, C); break; case 6: ADD(a, ~b, C); break; case 7: ADD(b, ~a, C); break;
        case 8: y = a & b; w = false; break; case 9: y = a ^ b; w = false; break; case 10: ADD(a, ~b, 1); w = false; break; case 11: ADD(a, b, 0); w = false; break; case 12: y = a | b; break; case 13: y = b; break; case 14: y = a & ~b; break; default: y = ~b; } (void)ar;
      if (w && d == 15) { if (S) { int q = bank(c->cpsr); if (!q) unpred(op, "exception return in system mode"); set_cpsr(c, c->spsr[q]); } if (y & 3) stop("jump to the unaligned address %08X", y); jump(c, y); break; }
      if (S) c->f = (y >> 31) << 3 | (u32)!y << 2 | cc << 1 | vv; if (w) r[d] = y; break; }
  case 3: if (op >> 4 & 1) { if (!v6) undef(c, op); media(c, op); break; } // fall through
  case 2: { u32 n = op >> 16 & 15, d = op >> 12 & 15, off = op & 4095, co; if (op >> 25 & 1) { if ((op & 15) == 15) unpred(op, "pc as an index"); off = shift(c, op & ~(1u << 25), &co); } bool P = op >> 24 & 1, U = op >> 23 & 1, B = op >> 22 & 1, W = op >> 21 & 1; u32 b = r[n], nb = U ? b + off : b - off, a = P ? nb : b; if (!P && W) unpred(op, "ldrt/strt: not expected in this program"); bool wb = !P || W; if (wb && n == 15) unpred(op, "write back to pc");
      if (op >> 20 & 1) { if (wb && n == d) unpred(op, "load with write back into its own base"); u32 y = B ? rd1(c, a) : rd4(c, a); if (wb) r[n] = nb; if (d == 15) { if (B) unpred(op, "ldrb pc"); bxto(c, y); } else r[d] = y; }
      else { u32 y = d == 15 ? pc + 8 : r[d]; if (wb && n == d) unpred(op, "store with write back into the stored register"); if (B) wr1(c, a, y); else wr4(c, a, y); if (wb) r[n] = nb; } break; }
  case 4: block(c, op, v6); break;
  case 5: if (op >> 24 & 1) r[14] = pc + 4; jump(c, pc + 8 + (u32)((i32)(op << 8) >> 6)); break;
  case 6: if (!v6 || (op >> 9 & 7) != 5) undef(c, op); vfp(c, op); break;
  case 7: if (op >> 24 & 1) { raise_exc(c, X_SVC); return; } if (v6 && (op >> 9 & 7) == 5) { vfp(c, op); break; }
    if ((op >> 8 & 15) == 15 && op >> 4 & 1) { if ((c->cpsr & 31) == M_USR) undef(c, op); bool L = op >> 20 & 1; u32 t = op >> 12 & 15, y = t == 15 ? 0 : r[t]; if (t == 15 && !L) unpred(op, "mcr from pc"); cp15(c, op, L, &y); if (L) { if (t == 15) c->f = y >> 28; else r[t] = y; } break; } undef(c, op);
  }
done: if (!c->jmp) c->pc = pc + 4;
}

static u64 slice_end; static void take_irq(cpu_t *c);
// Runs until c->count reaches slice_end (device accesses may lower it). mul = instructions per step of 134 MHz: 1 = two clocks per instruction at 268 MHz; slow = steps per instruction.
#ifdef _WIN32
#define TRY(b) _setjmp(b, NULL)                                          // NULL: longjmp just restores the registers, without Windows' unwinding
#else
#define TRY(b) setjmp(b)
#endif
INL void run_cpu(cpu_t *c, u32 mul, u32 slow, const bool v6) {
  if (TRY(c->jb)) c->count++;                               // an instruction was given up for an exception
  while (c->count < slice_end) {
    if (c->wfi) { if (c->irq) c->wfi = false; else { c->count = slice_end; break; } }
    if (c->irq && !(c->cpsr & 0x80)) take_irq(c);
    for (u32 k = 0; k < mul && !c->wfi; k++) { step(c, v6); c->ins++; }
    c->count += slow;
  }
}
