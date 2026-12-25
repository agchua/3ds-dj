// ARMv6K + VFPv2 interpreter (user mode, little endian, ARM and Thumb-1), with a rough ARM11 cycle model.
// Source of the semantics: ARM Architecture Reference Manual (DDI 0100). Cycle model, from the ARM11 MPCore
// and VFP11 manuals, rounded: ALU 1; shift by register 2; load result after 3; MUL 2/4, long 3/5, 16-bit 1/3;
// LDM/STM 1 + 1 per 2 registers (LDRD/STRD need word alignment only, as with the U bit set); branch 1 if predicted (2-bit counter), else 7; indirect 5; VFP issue 1,
// result after 8 (double multiply 2/9), divide and root 15/19 (double 29/33). CACHE AND MEMORY MISSES ARE NOT
// COUNTED, so real loads are higher.
#include "sim.h"
#include <math.h>
#include <xmmintrin.h>
#pragma STDC FENV_ACCESS ON

typedef struct { u8 op, cond, rd, rn, rm, rs, sh, fl, s1, s2, s3, dst, iss, lat, pred, op2; u32 imm, pc; } insn;
static insn *acode, *tcode; static u32 cbase, csize;

enum { // 0..127 = data processing: opcode*8 + S*4 + kind (0 imm, 1 reg, 2 shift by imm, 3 shift by reg)
  O_DEC = 128, O_TDEC, O_PCR, O_END, O_B, O_BL, O_BLXI, O_BX, O_BLXR, O_SVC, O_NOP, O_UND,
  O_LDR, O_STR, O_LDRB, O_STRB, O_LDRH, O_STRH, O_LDRSB, O_LDRSH, O_LDRD, O_STRD, // imm offset, no write back
  O_XFER, O_LDM, O_STM, O_MUL, O_MLA, O_UMULL, O_UMLAL, O_SMULL, O_SMLAL, O_UMAAL, O_SMLAXY, O_SMLAW, O_SMLALXY, O_SMULXY, O_SMULW,
  O_CLZ, O_QADD, O_MRS, O_MSR, O_MSRI, O_LDREX, O_STREX, O_CLREX, O_SWP, O_MRCTLS, O_MCRTLS, O_PAR, O_PKH, O_XT, O_XT16, O_SEL, O_SSAT, O_USAT, O_SSAT16, O_USAT16,
  O_REV, O_REV16, O_REVSH, O_SMAD, O_SMALD, O_SMMLA, O_USAD8,
  O_FLDS, O_FSTS, O_FLDD, O_FSTD, O_FLDM, O_FSTM, O_FOPS, O_FOPD, O_FEXTS, O_FEXTD, O_FMSR, O_FMRS, O_FMXR, O_FMRX, O_FMSTAT, O_FMDRR, O_FMRRD, O_FMSRR, O_FMRRS, O_FMDX, O_FMRDX, O_TBL1,
  O_LAST };
_Static_assert(O_LAST <= 256, "opcode numbers");

void cpu_code(u32 base, u32 size) {
  cbase = base; csize = size; free(acode); free(tcode);
  acode = calloc(size / 4 + 1, sizeof *acode); tcode = calloc(size / 2 + 1, sizeof *tcode);
  for (u32 i = 0; i <= size / 4; i++) acode[i] = (insn){ .op = i < size / 4 ? O_DEC : O_END, .cond = 14, .s1 = SL_NONE, .s2 = SL_NONE, .s3 = SL_NONE, .dst = SL_SINK, .pc = base + i * 4 };
  for (u32 i = 0; i <= size / 2; i++) tcode[i] = (insn){ .op = i < size / 2 ? O_TDEC : O_END, .cond = 14, .s1 = SL_NONE, .s2 = SL_NONE, .s3 = SL_NONE, .dst = SL_SINK, .pc = base + i * 2 };
}
u32 cpu_flags(const cpu *c) { return (c->nres >> 31) << 31 | (u32)(c->zres == 0) << 30 | c->cf << 29 | c->vf << 28 | c->q << 27 | c->ge << 16; }
static void set_flags(cpu *c, u32 v) { c->nres = v; c->zres = !(v >> 30 & 1); c->cf = v >> 29 & 1; c->vf = v >> 28 & 1; }
static inline u32 ror(u32 v, u32 n) { n &= 31; return n ? v >> n | v << (32 - n) : v; }

// ---- decoder ----
#define UND(why) stop("instruction not defined for user mode ARMv6K at %08X: %08X (%s)", i->pc, w, why)
static void lat(insn *i, int iss, int l) { i->iss = (u8)iss; i->lat = (u8)l; }
static void pcread(insn *i) { // operands that read r15 use slot 16, filled by O_PCR
  int hit = 0; if (i->rn == 15) i->rn = SR_PC, hit = 1; if (i->rm == 15) i->rm = SR_PC, hit = 1; if (i->rs == 15) i->rs = SR_PC, hit = 1;
  if (hit) { i->op2 = i->op; i->op = O_PCR; } }
static void src(insn *i, int a, int b, int c, int d) { i->s1 = (u8)(a < 16 ? a : SL_NONE); i->s2 = (u8)(b < 16 ? b : SL_NONE); i->s3 = (u8)(c < 16 ? c : SL_NONE); i->dst = (u8)(d < 16 ? d : SL_SINK); }
enum { F_W = 1, F_P = 2, F_U = 4, F_REG = 8, F_L = 16, F_PCD = 32, F_X = 64, F_T = 128 };

static void vfp_dec(insn *i, u32 w) {
  u32 cp = w >> 8 & 15, dbl = cp == 11, Fd = w >> 12 & 15, Fn = w >> 16 & 15, Fm = w & 15, D = w >> 22 & 1, N = w >> 7 & 1, M = w >> 5 & 1;
  u32 sd = Fd * 2 + D, sn = Fn * 2 + N, sm = Fm * 2 + M; if (dbl) { sd = Fd * 2; sn = Fn * 2; sm = Fm * 2; }
  i->rd = (u8)sd; i->rn = (u8)sn; i->rm = (u8)sm; lat(i, 1, 1);
  if ((w >> 24 & 15) == 14 && !(w & 16)) { // arithmetic
    u32 op = (w >> 23 & 1) << 3 | (w >> 21 & 1) << 2 | (w >> 20 & 1) << 1 | (w >> 6 & 1);
    if (dbl && op != 15 && (D || N)) UND("double register above 15");
    if (op == 15) { u32 e = Fn << 1 | N; i->op = dbl ? O_FEXTD : O_FEXTS; i->fl = (u8)e; i->s1 = (u8)(32 + sm); i->dst = (u8)(32 + sd); lat(i, 1, 8);
      if (e == 15) { if (dbl) i->rd = (u8)(Fd * 2 + D), i->dst = (u8)(32 + i->rd); else i->rd = (u8)(Fd * 2), i->dst = (u8)(32 + Fd * 2); if (!dbl && D) UND("double register above 15"); if (dbl && M) UND("double register above 15"); }
      else if (e == 16 || e == 17) { if (dbl && D) UND("double register above 15"); i->rm = (u8)(Fm * 2 + M), i->s1 = (u8)(32 + i->rm); } else if (e >= 24 && e <= 27) { if (dbl && M) UND("double register above 15"); i->rd = (u8)(Fd * 2 + D), i->dst = (u8)(32 + i->rd); }
      else if (dbl && (M || D)) UND("double register above 15"); else if (e == 3) lat(i, dbl ? 29 : 15, dbl ? 33 : 19); else if (e <= 2) lat(i, 1, 4);
      else if (e >= 8 && e <= 11) { i->s2 = (u8)(32 + sd); i->dst = SL_SINK; } else UND("VFP extension");
      return; }
    if (op > 8) UND("VFP operation"); if (dbl && M) UND("double register above 15");
    i->op = dbl ? O_FOPD : O_FOPS; i->fl = (u8)op; i->s1 = (u8)(32 + sn); i->s2 = (u8)(32 + sm); if (op < 4) i->s3 = (u8)(32 + sd); i->dst = (u8)(32 + sd);
    lat(i, 1, 8); if (dbl && op < 6) lat(i, 2, 9); if (op == 8) lat(i, dbl ? 29 : 15, dbl ? 33 : 19); return; }
  if ((w >> 24 & 15) == 14) { // single register transfer
    u32 o = w >> 21 & 7, L = w >> 20 & 1; i->rd = (u8)Fd; if ((w & 0x6F) != 0 && !(o == 7)) UND("VFP transfer");
    if (!dbl && o == 0) { i->rn = (u8)sn; if (Fd == 15) UND("r15"); if (L) { i->op = O_FMRS; i->s1 = (u8)(32 + sn); i->dst = (u8)Fd; lat(i, 1, 3); } else { i->op = O_FMSR; i->s1 = (u8)Fd; i->dst = (u8)(32 + sn); lat(i, 1, 2); } return; }
    if (dbl && o < 2 && !N) { i->rn = (u8)(Fn * 2 + o); if (Fd == 15) UND("r15"); i->op = L ? O_FMRDX : O_FMDX; if (L) i->s1 = (u8)(32 + Fn * 2), i->dst = (u8)Fd, lat(i, 1, 3); else i->s1 = (u8)Fd, i->dst = (u8)(32 + Fn * 2), lat(i, 1, 2); return; }
    if (!dbl && o == 7) { i->fl = (u8)Fn; if (Fn != 1 && !(L && Fn == 0)) UND("VFP system register that user mode may not use"); if (L && Fd == 15) i->op = O_FMSTAT; else i->op = L ? O_FMRX : O_FMXR; lat(i, 1, 3); if (L && Fd != 15) i->dst = (u8)Fd; else if (!L) i->s1 = (u8)Fd, lat(i, 4, 4); return; }
    UND("VFP transfer"); }
  // load / store, two register transfer
  u32 P = w >> 24 & 1, U = w >> 23 & 1, Wb = w >> 21 & 1, L = w >> 20 & 1, imm = (w & 255) * 4; if (dbl && D && (P || U || Wb)) UND("double register above 15");
  if (!P && !U && !Wb) { if (!D) UND("coprocessor"); i->rd = (u8)Fd; i->rn = (u8)Fn; i->rm = (u8)(Fm * 2 + (dbl ? 0 : M)); if ((w & 0xD0) != 0x10 || (dbl && M) || Fd == 15 || Fn == 15) UND("VFP transfer"); if (!dbl && i->rm == 31) UND("s31 pair");
    i->op = dbl ? L ? O_FMRRD : O_FMDRR : L ? O_FMRRS : O_FMSRR; if (L) i->s1 = (u8)(32 + i->rm), i->dst = (u8)Fd, lat(i, 1, 3); else i->s1 = (u8)Fd, i->s2 = (u8)Fn, i->dst = (u8)(32 + i->rm), lat(i, 1, 2); return; }
  i->rn = (u8)Fn; i->rm = 0;
  if (P && !Wb) { i->imm = U ? imm : 0u - imm; if (Fn == 15) i->imm += (i->pc + 8) & ~3u, i->rn = SR_ZERO; i->op = dbl ? L ? O_FLDD : O_FSTD : L ? O_FLDS : O_FSTS; i->s1 = (u8)(i->rn < 16 ? i->rn : SL_NONE); if (L) i->dst = (u8)(32 + sd), lat(i, 1, 4); else i->s2 = (u8)(32 + sd); return; }
  if (P == U) UND("VFP multiple"); if (Fn == 15) UND("r15 base");
  u32 n = w & 255, regs = dbl ? n & ~1u : n; if (!regs || sd + regs > 32) UND("VFP register list");
  i->op = L ? O_FLDM : O_FSTM; i->imm = regs; i->sh = (u8)n; i->fl = (u8)((U ? F_U : 0) | (Wb ? F_W : 0)); i->s1 = (u8)Fn; lat(i, 1 + (int)(regs + 1) / 2, 1); if (P && !Wb) UND("VFP multiple"); }

static void media(insn *i, u32 w) {
  u32 op = w >> 20 & 0xFF, b = w >> 4 & 15, Rn = w >> 16 & 15, Rd = w >> 12 & 15, Rs = w >> 8 & 15, Rm = w & 15; op &= 0x1F;
  i->rd = (u8)Rd; i->rn = (u8)Rn; i->rm = (u8)Rm; i->rs = (u8)Rs; i->sh = (u8)b; src(i, (int)Rn, (int)Rm, SL_NONE, (int)Rd); lat(i, 1, 1);
  if (op < 8) { if (!(op & 3) || Rs != 15) UND("parallel add"); u32 k = b >> 1; if (k == 5 || k == 6) UND("parallel add"); i->op = O_PAR; i->fl = (u8)op; i->sh = (u8)k; lat(i, 1, 2); return; }
  if (op < 16) {
    if (op == 8 && !(b & 1)) UND("media"); if (op == 8 && (b & 3) == 1) { i->op = O_PKH; i->fl = b >> 2 & 1; i->sh = (u8)(w >> 7 & 31); lat(i, 1, 2); return; }
    if ((op == 10 || op == 11 || op == 14 || op == 15) && (b & 3) == 1) { i->op = op < 12 ? O_SSAT : O_USAT; i->rn = (u8)(w >> 16 & 31); i->sh = (u8)(w >> 7 & 31); i->fl = b >> 2 & 1; src(i, (int)Rm, SL_NONE, SL_NONE, (int)Rd); lat(i, 1, 2); return; }
    if (b == 3 && (op == 10 || op == 14)) { i->op = op == 10 ? O_SSAT16 : O_USAT16; src(i, (int)Rm, SL_NONE, SL_NONE, (int)Rd); lat(i, 1, 2); return; }
    if (b == 3 && op == 11) { i->op = O_REV; src(i, (int)Rm, SL_NONE, SL_NONE, (int)Rd); return; }
    if (b == 11 && op == 11) { i->op = O_REV16; src(i, (int)Rm, SL_NONE, SL_NONE, (int)Rd); return; }
    if (b == 11 && op == 15) { i->op = O_REVSH; src(i, (int)Rm, SL_NONE, SL_NONE, (int)Rd); return; }
    if (b == 11 && op == 8) { i->op = O_SEL; return; }
    if (b == 7 && op != 9 && op != 13) { i->op = O_XT; i->fl = (u8)op; i->sh = (u8)((w >> 10 & 3) * 8); if (Rn == 15) i->rn = SR_ZERO; else lat(i, 1, 2); return; }
    UND("media"); }
  if (op == 16 || op == 20 || op == 21) { i->rd = (u8)Rn; i->rn = (u8)Rd; i->sh = (u8)(b >> 1); i->fl = b & 2 ? 1 : 0; // SMLAD.. : rd is bits 16-19, accumulator bits 12-15
    if (op == 16) { if (b >> 3 || !(b & 1)) UND("dual multiply"); i->op = O_SMAD; i->sh = b >> 2 & 1; if (Rd == 15) i->rn = SR_ZERO; src(i, (int)Rm, (int)Rs, Rd == 15 ? SL_NONE : (int)Rd, (int)Rn); lat(i, 1, 3); return; }
    if (op == 20) { if (b >> 3 || !(b & 1)) UND("dual multiply"); i->op = O_SMALD; i->sh = b >> 2 & 1; src(i, (int)Rm, (int)Rs, (int)Rd, (int)Rn); lat(i, 2, 4); return; }
    if ((b >> 2 != 0 && b >> 2 != 3) || !(b & 1)) UND("most significant multiply"); if (Rd == 15 && b >> 2) UND("SMMLS"); i->op = O_SMMLA; i->sh = b >> 2 & 1; if (Rd == 15) i->rn = SR_ZERO; src(i, (int)Rm, (int)Rs, Rd == 15 ? SL_NONE : (int)Rd, (int)Rn); lat(i, 2, 4); return; }
  if (op == 24 && b == 1) { i->op = O_USAD8; i->rd = (u8)Rn; i->rn = Rd == 15 ? SR_ZERO : (u8)Rd; src(i, (int)Rm, (int)Rs, Rd == 15 ? SL_NONE : (int)Rd, (int)Rn); lat(i, 1, 3); return; }
  UND("media"); }

static void dec(insn *i, u32 w) {
  u32 cond = w >> 28, Rn = w >> 16 & 15, Rd = w >> 12 & 15, Rs = w >> 8 & 15, Rm = w & 15;
  i->cond = (u8)cond; i->rd = (u8)Rd; i->rn = (u8)Rn; i->rm = (u8)Rm; i->rs = (u8)Rs; i->sh = i->fl = 0; i->imm = 0; src(i, SL_NONE, SL_NONE, SL_NONE, SL_NONE); lat(i, 1, 1); i->pred = 1;
  if (cond == 15) { i->cond = 14;
    if ((w & 0xFE000000) == 0xFA000000) { i->op = O_BLXI; i->imm = i->pc + 8 + (u32)((s32)(w << 8) >> 6) + (w >> 23 & 2); return; }
    if ((w & 0xFD70F000) == 0xF550F000) { i->op = O_NOP; return; } // PLD
    if (w == 0xF57FF01F) { i->op = O_CLREX; return; }
    UND("unconditional space"); }
  switch (w >> 25 & 7) {
  case 0:
    if ((w & 0x90) == 0x90) {
      u32 k = w >> 5 & 3, op = w >> 20 & 31;
      if (k == 0) {
        if (op < 16) { static const u8 t[8] = { O_MUL, O_MLA, O_UMAAL, 0, O_UMULL, O_UMLAL, O_SMULL, O_SMLAL }; u32 o = op >> 1, S = op & 1; if (!t[o] || (o == 2 && S)) UND("multiply"); if (Rn == 15 || Rs == 15 || Rm == 15 || (o && Rd == 15)) UND("multiply with r15");
          if (o >= 2 && Rd == Rn) UND("long multiply with equal destinations"); i->op = t[o]; i->fl = (u8)S; i->rd = (u8)Rn; i->rn = (u8)Rd; src(i, (int)Rm, (int)Rs, o == 1 || o == 2 || o == 5 || o == 7 ? (int)Rd : SL_NONE, (int)Rn); lat(i, o < 2 ? 2 : 3, o < 2 ? 4 : 5); if (S) i->iss += 3; return; }
        if (op == 16 || op == 20) { i->op = O_SWP; i->fl = op == 20; src(i, (int)Rn, (int)Rm, SL_NONE, (int)Rd); lat(i, 2, 4); return; }
        if (op >= 24) { u32 sz = op >> 1 & 3; if (Rs != 15 || (op & 1 && Rm != 15)) UND("exclusive"); if (Rn == 15 || Rd == 15) UND("exclusive with r15"); i->fl = (u8)sz; if (op & 1) { i->op = O_LDREX; src(i, (int)Rn, SL_NONE, SL_NONE, (int)Rd); lat(i, 1, 3); if (sz == 1 && Rd & 1) UND("LDREXD odd register"); }
          else { i->op = O_STREX; if (Rd == Rn || Rd == Rm || (sz == 1 && (Rm & 1 || Rd == Rm + 1))) UND("STREX registers"); src(i, (int)Rn, (int)Rm, SL_NONE, (int)Rd); lat(i, 1, 3); } return; }
        UND("multiply space"); }
      u32 P = w >> 24 & 1, U = w >> 23 & 1, I = w >> 22 & 1, Wb = w >> 21 & 1, L = w >> 20 & 1, imm = (w >> 4 & 0xF0) | Rm; if (!P && Wb) UND("user mode halfword");
      static const u8 st[4] = { 0, O_STRH, O_LDRD, O_STRD }, ld[4] = { 0, O_LDRH, O_LDRSB, O_LDRSH }; u32 op1 = L ? ld[k] : st[k], store = op1 == O_STRH || op1 == O_STRD, two = op1 == O_LDRD || op1 == O_STRD;
      if (!I && Rs) UND("halfword offset"); if (Rd == 15 || (two && (Rd & 1 || Rd == 14))) UND("halfword/double register"); if ((!P || Wb) && (Rn == 15 || Rn == Rd || (two && Rn == Rd + 1))) UND("write back");
      src(i, (int)Rn, I ? SL_NONE : (int)Rm, store ? (int)Rd : SL_NONE, store ? SL_NONE : (int)Rd); lat(i, two ? 2 : 1, store ? 1 : 3);
      if (P && !Wb && I) { i->op = (u8)op1; i->imm = U ? imm : 0u - imm; if (Rn == 15) i->rn = SR_ZERO, i->imm += i->pc + 8; return; }
      i->op = O_XFER; i->op2 = (u8)op1; i->fl = (u8)((Wb || !P ? F_W : 0) | (P ? F_P : 0) | (U ? F_U : 0) | (I ? 0 : F_REG)); i->imm = I ? imm : 0; i->rs = 0; i->sh = 0; if (Rn == 15) UND("pc relative with register"); if (!I && Rm == 15) UND("r15 offset"); return; }
    if ((w & 0x01900000) == 0x01000000) { // miscellaneous
      u32 op = w >> 21 & 3, b = w >> 4 & 15;
      if (b == 0) { if (op & 1) { if (op == 3) UND("SPSR"); i->op = O_MSR; i->fl = (u8)Rn; src(i, (int)Rm, SL_NONE, SL_NONE, SL_NONE); } else { if (op == 2) UND("SPSR"); i->op = O_MRS; src(i, SL_NONE, SL_NONE, SL_NONE, (int)Rd); } return; }
      if (b == 1 && op == 1) { i->op = O_BX; src(i, (int)Rm, SL_NONE, SL_NONE, SL_NONE); lat(i, Rm == 14 ? 4 : 5, 1); pcread(i); return; }
      if (b == 1 && op == 3) { if (Rd == 15 || Rm == 15) UND("CLZ r15"); i->op = O_CLZ; src(i, (int)Rm, SL_NONE, SL_NONE, (int)Rd); return; }
      if (b == 3 && op == 1) { if (Rm == 15) UND("BLX r15"); i->op = O_BLXR; src(i, (int)Rm, SL_NONE, SL_NONE, SL_NONE); lat(i, 5, 1); return; }
      if (b == 5) { i->op = O_QADD; i->fl = (u8)op; src(i, (int)Rn, (int)Rm, SL_NONE, (int)Rd); lat(i, 1, 2); return; }
      if (b == 7 && op == 1) stop("BKPT instruction at %08X", i->pc);
      if ((b & 9) == 8) { u32 x = b >> 1 & 1, y = b >> 2 & 1; i->rd = (u8)Rn; i->rn = (u8)Rd; i->sh = (u8)(x | y << 1); static const u8 t[4] = { O_SMLAXY, O_SMLAW, O_SMLALXY, O_SMULXY }; i->op = t[op]; if (op == 1 && x) i->op = O_SMULW; src(i, (int)Rm, (int)Rs, op == 3 || (op == 1 && x) ? SL_NONE : (int)Rd, (int)Rn); lat(i, op == 2 ? 2 : 1, op == 2 ? 4 : 3); return; }
      UND("miscellaneous"); }
    { u32 sh = w >> 5 & 3, S = w >> 20 & 1, op = w >> 21 & 15, k; i->sh = (u8)sh;
      if (w & 16) k = 3, lat(i, 2, 1); else { u32 n = w >> 7 & 31; if (!sh && !n) k = 1; else { k = 2; if (!n && sh != 3) n = 32; if (!n) n = 0; i->imm = n; } }
      i->op = (u8)(op * 8 + S * 4 + k); goto dp; }
  case 1:
    if ((w & 0x01900000) == 0x01000000) { u32 op = w >> 21 & 3; if (op == 1 && Rn == 0) { u32 h = w & 255; if (h > 4) UND("hint"); if (h == 2 || h == 3) { note("WFE/WFI at %08X treated as no operation", i->pc); } i->op = O_NOP; return; } if (op == 1) { i->op = O_MSRI; i->fl = (u8)Rn; i->imm = ror(w & 255, (w >> 8 & 15) * 2); return; } UND("immediate space"); }
    { u32 S = w >> 20 & 1, op = w >> 21 & 15; i->imm = ror(w & 255, (w >> 8 & 15) * 2); i->sh = (w >> 8 & 15) != 0; i->op = (u8)(op * 8 + S * 4); i->rm = 0; i->rs = 0; }
  dp: { u32 op = i->op >> 3, k = i->op & 3; if (op >= 8 && op < 12) { i->rd = SR_ZERO; if (Rd) UND("compare with destination"); } if (op == 13 || op == 15) { i->rn = SR_ZERO; if (Rn) UND("move with first operand"); }
      if (i->rd == 15) { if (i->op & 4) UND("exception return"); i->fl = F_PCD; if (i->iss < 5) i->iss = 5; } if (k != 3) i->rs = 0;
      src(i, i->rn, k ? i->rm : SL_NONE, k == 3 ? i->rs : SL_NONE, i->rd); if (k == 3 && (i->rn == 15 || i->rm == 15 || i->rs == 15 || i->rd == 15)) UND("shift by register with r15"); pcread(i); return; }
  case 3: if (w & 16) { if (Rd == 15 && !((w >> 20 & 31) >= 16)) UND("media r15"); media(i, w); return; } // fall through
  case 2: { u32 I = w >> 25 & 1, P = w >> 24 & 1, U = w >> 23 & 1, B = w >> 22 & 1, Wb = w >> 21 & 1, L = w >> 20 & 1, imm = w & 0xFFF; if (!P && Wb) UND("user mode load/store");
      u32 op1 = L ? B ? O_LDRB : O_LDR : B ? O_STRB : O_STR; if (B && Rd == 15) UND("byte with r15"); if ((!P || Wb) && (Rn == 15 || Rn == Rd)) UND("write back");
      src(i, (int)Rn, I ? (int)Rm : SL_NONE, L ? SL_NONE : (int)Rd, L ? (int)Rd : SL_NONE); lat(i, 1, L ? 3 : 1); if (L && Rd == 15) i->iss = 7;
      if (!L && Rd == 15) UND("store of r15");
      if (P && !Wb && !I) { i->op = (u8)op1; i->imm = U ? imm : 0u - imm; if (Rn == 15) i->rn = SR_ZERO, i->imm += i->pc + 8; return; }
      i->op = O_XFER; i->op2 = (u8)op1; i->fl = (u8)((Wb || !P ? F_W : 0) | (P ? F_P : 0) | (U ? F_U : 0) | (I ? F_REG : 0)); i->imm = imm; i->rs = 0;
      if (I) { if (Rm == 15) UND("r15 offset"); u32 n = w >> 7 & 31, sh = w >> 5 & 3; if (!n && (sh == 1 || sh == 2)) n = 32; i->sh = (u8)sh; i->imm = n; if (n && !(sh == 0 && n <= 2)) i->iss++; }
      if (Rn == 15) i->rn = SR_PC, i->fl |= F_X; return; }
  case 4: { if (w >> 22 & 1) UND("user bank LDM/STM"); u32 L = w >> 20 & 1, list = w & 0xFFFF; if (!list || Rn == 15) UND("LDM/STM"); if (!L && list >> 15) UND("STM of r15"); if (L && w >> 21 & 1 && list >> Rn & 1) UND("LDM write back into the list");
      i->op = L ? O_LDM : O_STM; i->imm = list; i->fl = (u8)((w >> 21 & 1 ? F_W : 0) | (w >> 24 & 1 ? F_P : 0) | (w >> 23 & 1 ? F_U : 0)); if (!L && w >> 21 & 1 && list >> Rn & 1 && list & ((1u << Rn) - 1)) UND("STM write back base not first"); src(i, (int)Rn, SL_NONE, SL_NONE, SL_NONE); int n = __builtin_popcount(list); lat(i, 1 + (n + 1) / 2 + (L && list >> 15 ? 5 : 0), 1); return; }
  case 5: i->imm = i->pc + 8 + (u32)((s32)(w << 8) >> 6); i->op = w >> 24 & 1 ? O_BL : O_B; i->pred = i->imm <= i->pc ? 2 : 1; return;
  case 6: if ((Rs & 14) == 10) { vfp_dec(i, w); return; } UND("coprocessor");
  default: if (w >> 24 & 1) { i->op = O_SVC; i->imm = w & 0xFFFFFF; return; }
    if ((Rs & 14) == 10) { vfp_dec(i, w); return; }
    if (Rs == 15 && w & 16 && !(w >> 21 & 7)) { u32 L = w >> 20 & 1, o2 = w >> 5 & 7; if (Rn == 13 && Rm == 0 && (o2 == 3 || o2 == 2)) { if (!L && o2 == 3) UND("TPIDRURO is read only"); i->op = L ? O_MRCTLS : O_MCRTLS; i->fl = (u8)o2; if (L) i->dst = (u8)Rd; else i->s1 = (u8)Rd; lat(i, 1, 2); return; }
      if (!L && Rn == 7 && ((Rm == 10 && (o2 == 4 || o2 == 5)) || (Rm == 5 && o2 == 4))) { i->op = O_NOP; lat(i, 8, 8); return; } }
    UND("coprocessor"); } }

static void dp(insn *i, int op, int S, int k, int rd, int rn, int rm, u32 imm) { i->op = (u8)(op * 8 + S * 4 + k); i->rd = (u8)rd; i->rn = (u8)rn; i->rm = (u8)rm; i->rs = 0; i->imm = imm; i->sh = 0; src(i, rn, k ? rm : SL_NONE, SL_NONE, rd); }
static void mem(insn *i, int op, int rd, int rn, u32 imm) { i->op = (u8)op; i->rd = (u8)rd; i->rn = (u8)rn; i->imm = imm; int st = op == O_STR || op == O_STRB || op == O_STRH; src(i, rn, SL_NONE, st ? rd : SL_NONE, st ? SL_NONE : rd); lat(i, 1, st ? 1 : 3); }
static void tdec(insn *i, u32 w) {
  int a = w & 7, b = w >> 3 & 7, c = w >> 6 & 7, d = w >> 8 & 7; u32 i5 = w >> 6 & 31, i8 = w & 255; i->cond = 14; i->sh = i->fl = 0; i->imm = 0; src(i, SL_NONE, SL_NONE, SL_NONE, SL_NONE); lat(i, 1, 1); i->pred = 1;
  switch (w >> 12) {
  case 0: case 1: if ((w >> 11 & 3) == 3) { int k = w >> 10 & 1, sub = w >> 9 & 1; dp(i, sub ? 2 : 4, 1, k ? 0 : 1, a, b, k ? 0 : c, k ? (u32)c : 0); return; }
    { u32 sh = w >> 11 & 3; if (!sh && !i5) dp(i, 13, 1, 1, a, SR_ZERO, b, 0); else { dp(i, 13, 1, 2, a, SR_ZERO, b, i5 ? i5 : 32); i->sh = (u8)sh; } return; }
  case 2: case 3: { int o = w >> 11 & 3; dp(i, o == 0 ? 13 : o == 1 ? 10 : o == 2 ? 4 : 2, 1, 0, o == 1 ? SR_ZERO : d, o == 0 ? SR_ZERO : d, 0, i8); return; }
  case 4: if (!(w >> 10 & 3)) { static const u8 m[16] = { 0, 1, 13, 13, 13, 5, 6, 13, 8, 3, 10, 11, 12, 13, 14, 15 }; int o = w >> 6 & 15;
      if (o == 13) { i->op = O_MUL; i->fl = 1; i->rd = (u8)a; i->rm = (u8)b; i->rs = (u8)a; i->rn = 0; src(i, a, b, SL_NONE, a); lat(i, 5, 4); return; }
      if (o == 2 || o == 3 || o == 4 || o == 7) { dp(i, 13, 1, 3, a, SR_ZERO, a, 0); i->rs = (u8)b; i->sh = o == 7 ? 3 : (u8)(o - 2); i->s3 = (u8)b; lat(i, 2, 1); return; }
      if (o == 9) { dp(i, 3, 1, 0, a, b, 0, 0); return; } // NEG = RSB #0
      int cmp = o == 8 || o == 10 || o == 11; dp(i, m[o], 1, 1, cmp ? SR_ZERO : a, o == 15 ? SR_ZERO : a, b, 0); return; }
    if ((w >> 10 & 3) == 1) { int o = w >> 8 & 3, hd = a | (w >> 4 & 8), hm = w >> 3 & 15; if (o == 3) { if (w & 7) UND("BX"); i->op = w & 0x80 ? O_BLXR : O_BX; i->rm = (u8)hm; src(i, hm, SL_NONE, SL_NONE, SL_NONE); lat(i, hm == 14 ? 4 : 5, 1); if (hm == 15 && w & 0x80) UND("BLX r15"); pcread(i); return; }
      dp(i, o == 0 ? 4 : o == 1 ? 10 : 13, o == 1, 1, o == 1 ? SR_ZERO : hd, o == 2 ? SR_ZERO : hd, hm, 0); if (o != 1 && hd == 15) i->fl = F_PCD, i->iss = 5; pcread(i); return; }
    mem(i, O_LDR, d, SR_ZERO, ((i->pc + 4) & ~3u) + i8 * 4); return;
  case 5: { static const u8 t[8] = { O_STR, O_STRH, O_STRB, O_LDRSB, O_LDR, O_LDRH, O_LDRB, O_LDRSH }; mem(i, t[w >> 9 & 7], a, b, 0); i->op2 = i->op; i->op = O_XFER; i->rm = (u8)c; i->rs = 0; i->s2 = (u8)c; i->fl = F_P | F_U | F_REG; return; }
  case 6: mem(i, w >> 11 & 1 ? O_LDR : O_STR, a, b, i5 * 4); return;
  case 7: mem(i, w >> 11 & 1 ? O_LDRB : O_STRB, a, b, i5); return;
  case 8: mem(i, w >> 11 & 1 ? O_LDRH : O_STRH, a, b, i5 * 2); return;
  case 9: mem(i, w >> 11 & 1 ? O_LDR : O_STR, d, 13, i8 * 4); return;
  case 10: if (w >> 11 & 1) dp(i, 4, 0, 0, d, 13, 0, i8 * 4); else dp(i, 13, 0, 0, d, SR_ZERO, 0, ((i->pc + 4) & ~3u) + i8 * 4); return;
  case 11: { int o = w >> 8 & 15; if (o == 0) { dp(i, w & 0x80 ? 2 : 4, 0, 0, 13, 13, 0, (w & 0x7F) * 4); return; }
      if (o == 2) { i->op = O_XT; i->rd = (u8)a; i->rn = SR_ZERO; i->rm = (u8)b; static const u8 t[4] = { 11, 10, 15, 14 }; i->fl = t[w >> 6 & 3]; src(i, b, SL_NONE, SL_NONE, a); return; }
      if (o == 10) { int k = w >> 6 & 3; if (k == 2) UND("thumb REV"); i->op = k == 0 ? O_REV : k == 1 ? O_REV16 : O_REVSH; i->rd = (u8)a; i->rm = (u8)b; src(i, b, SL_NONE, SL_NONE, a); return; }
      if ((o & 6) == 4) { u32 L = w >> 11 & 1, list = i8 | (w >> 8 & 1 ? L ? 0x8000u : 0x4000u : 0); if (!list) UND("empty list"); i->op = L ? O_LDM : O_STM; i->rn = 13; i->imm = list; i->fl = F_W | (L ? F_U : F_P); src(i, 13, SL_NONE, SL_NONE, SL_NONE); int n = __builtin_popcount(list); lat(i, 1 + (n + 1) / 2 + (list >> 15 ? 5 : 0), 1); return; }
      if (o == 14) stop("BKPT instruction at %08X", i->pc); UND("thumb miscellaneous"); }
  case 12: { u32 L = w >> 11 & 1; if (!i8) UND("empty list"); i->op = L ? O_LDM : O_STM; i->rn = (u8)d; i->imm = i8; i->fl = F_U | (L && i8 >> d & 1 ? 0 : F_W); if (!L && i8 >> d & 1 && i8 & ((1u << d) - 1)) UND("STM base not first"); src(i, d, SL_NONE, SL_NONE, SL_NONE); int n = __builtin_popcount(i8); lat(i, 1 + (n + 1) / 2, 1); return; }
  case 13: { u32 cd = w >> 8 & 15; if (cd == 15) { i->op = O_SVC; i->imm = i8; return; } if (cd == 14) UND("thumb undefined"); i->cond = (u8)cd; i->op = O_B; i->imm = i->pc + 4 + (u32)((s32)(s8)i8 * 2); i->pred = i->imm <= i->pc ? 2 : 1; return; }
  case 14: if (w >> 11 & 1) UND("BLX suffix without prefix"); i->op = O_B; i->imm = i->pc + 4 + (u32)((s32)(w << 21) >> 20); i->pred = 2; return;
  default: { if (w >> 11 & 1) UND("BL suffix without prefix"); u16 w2; u8 *p = rpt[(i->pc + 2) >> 12]; if (!p) UND("BL"); memcpy(&w2, p + ((i->pc + 2) & 0xFFF), 2); u32 k = w2 >> 11; if (k != 31 && k != 29) UND("BL prefix without suffix");
      u32 t = i->pc + 4 + (u32)((s32)(w << 21) >> 9) + (w2 & 0x7FFu) * 2; i->op = O_TBL1; i->fl = k == 29; i->imm = k == 29 ? t & ~3u : t; return; } } }

// ---- memory access ----
#define LINEAR(a) ((a) - linear_base < FCRAM_MAX)
#define FAULT(what, a) do { c->r[15] = i->pc; stop("data abort: %s of %08X at pc %08X", what, a, i->pc); } while (0)
#define ALIGNED(a, n, what) do { if ((a) & ((n) - 1)) { c->r[15] = i->pc; stop("alignment fault: %s at address %08X, pc %08X", what, a, i->pc); } } while (0)
static __attribute__((noinline)) u32 slow_rd(cpu *c, insn *i, u32 a, int n) { u32 v = 0; c->now += 2; for (int k = 0; k < n; k++) { u8 *p = rpt[(a + (u32)k) >> 12]; if (!p) FAULT("read", a + (u32)k); v |= (u32)p[(a + (u32)k) & 0xFFF] << 8 * k; } return v; }
static __attribute__((noinline)) void slow_wr(cpu *c, insn *i, u32 a, u32 v, int n) { c->now += 2; for (int k = 0; k < n; k++) { u32 b = a + (u32)k; u8 *p = wpt[b >> 12]; if (!p) FAULT(rpt[b >> 12] ? "write to read-only memory" : "write", b); p[b & 0xFFF] = (u8)(v >> 8 * k); if (LINEAR(b)) dirty[(b - linear_base) >> 5] = 1; } }
static inline u32 ld(cpu *c, insn *i, u32 a, int n) { u8 *p = rpt[a >> 12]; if (__builtin_expect(!p || (a & (u32)(n - 1)), 0)) return slow_rd(c, i, a, n); if (n == 4) { u32 v; memcpy(&v, p + (a & 0xFFF), 4); return v; } if (n == 2) { u16 v; memcpy(&v, p + (a & 0xFFF), 2); return v; } return p[a & 0xFFF]; }
static inline void st(cpu *c, insn *i, u32 a, u32 v, int n) { u8 *p = wpt[a >> 12]; if (__builtin_expect(!p || (a & (u32)(n - 1)), 0)) { slow_wr(c, i, a, v, n); return; } p += a & 0xFFF; if (n == 4) memcpy(p, &v, 4); else if (n == 2) memcpy(p, &v, 2); else *p = (u8)v; if (LINEAR(a)) dirty[(a - linear_base) >> 5] = 1; }

// ---- helpers for the wide instructions ----
static u32 parallel(cpu *c, u32 kind, u32 k, u32 a, u32 b) { // kind 1 S, 2 Q, 3 SH, 5 U, 6 UQ, 7 UH; k 0 add16 1 asx 2 sax 3 sub16 4 add8 7 sub8
  int uns = kind >= 5, mode = (int)(kind & 3); u32 r = 0, ge = 0; int n = k >= 4 ? 4 : 2, bits = 32 / n;
  for (int j = 0; j < n; j++) { int sub, bj = j; if (k == 1) { bj = 1 - j; sub = j == 0; } else if (k == 2) { bj = 1 - j; sub = j == 1; } else sub = k == 3 || k == 7;
    s32 x, y; if (n == 2) { x = uns ? (s32)(a >> 16 * j & 0xFFFF) : (s16)(a >> 16 * j); y = uns ? (s32)(b >> 16 * bj & 0xFFFF) : (s16)(b >> 16 * bj); } else { x = uns ? (s32)(a >> 8 * j & 255) : (s8)(a >> 8 * j); y = uns ? (s32)(b >> 8 * bj & 255) : (s8)(b >> 8 * bj); }
    s32 v = sub ? x - y : x + y; int g = uns ? sub ? v >= 0 : v >= 1 << bits : v >= 0; if (g) ge |= (n == 2 ? 3u : 1u) << (n == 2 ? 2 * j : j);
    if (mode == 2) { s32 lo = uns ? 0 : -(1 << (bits - 1)), hi = uns ? (1 << bits) - 1 : (1 << (bits - 1)) - 1; v = v < lo ? lo : v > hi ? hi : v; } else if (mode == 3) v >>= 1;
    r |= ((u32)v & ((1u << bits) - 1)) << bits * j; }
  if (mode == 1) c->ge = ge; return r; }
static inline float f32(u32 v) { float f; memcpy(&f, &v, 4); return f; }
static inline u32 u32f(float f) { u32 v; memcpy(&v, &f, 4); return (v & 0x7FFFFFFF) > 0x7F800000 ? 0x7FC00000 : v; }
static inline double getd(cpu *c, int n) { double d; memcpy(&d, &c->s[n], 8); return d; }
static inline void putd(cpu *c, int n, double d) { u64 v; memcpy(&v, &d, 8); if ((v & 0x7FFFFFFFFFFFFFFFull) > 0x7FF0000000000000ull) v = 0x7FF8000000000000ull; memcpy(&c->s[n], &v, 8); }
static __attribute__((noinline)) void fpscr_host(u32 f) { static const u32 rm[4] = { _MM_ROUND_NEAREST, _MM_ROUND_UP, _MM_ROUND_DOWN, _MM_ROUND_TOWARD_ZERO }; _mm_setcsr(0x1F80 | rm[f >> 22 & 3] | (f >> 24 & 1 ? 0x8040 : 0)); }
static void fpscr_set(cpu *c, insn *i, u32 v) { if (v & 0x00370000) stop("FPSCR %08X: vector length/stride is not simulated (pc %08X)", v, i->pc); if (v & 0x9F00) stop("FPSCR %08X: enabling VFP exceptions would trap (pc %08X)", v, i->pc); c->fpscr = v & 0xF3C0009F; fpscr_host(v); }
static s32 toint(double d, int uns, int trunc_) { if (d != d) return 0; if (d > 4e18) d = 4e18; if (d < -4e18) d = -4e18; d = trunc_ ? trunc(d) : (double)_mm_cvtsd_si64(_mm_set_sd(d)); if (uns) return d <= 0 ? 0 : d >= 4294967295.0 ? -1 : (s32)(u32)d; return d <= -2147483648.0 ? INT32_MIN : d >= 2147483647.0 ? INT32_MAX : (s32)d; }
static inline void fcmp_(cpu *c, double a, double b) { u32 f = a != a || b != b ? 3 : a == b ? 6 : a < b ? 8 : 2; c->fpscr = (c->fpscr & 0x0FFFFFFF) | f << 28; }

// ---- main loop ----
static inline int cond_ok(const cpu *c, int cd) {
  int n = c->nres >> 31, z = c->zres == 0, cf = (int)c->cf, v = (int)c->vf, r;
  switch (cd >> 1) { case 0: r = z; break; case 1: r = cf; break; case 2: r = n; break; case 3: r = v; break; case 4: r = cf && !z; break; case 5: r = n == v; break; case 6: r = !z && n == v; break; default: return 1; }
  return r ^ (cd & 1); }
static insn *fetch(cpu *c, u32 pc, u32 from) { u32 o = pc - cbase; if (o >= csize) { c->r[15] = from; stop("jump to %08X outside the program code, from %08X (lr %08X)", pc, from, c->r[14]); } if (!c->thumb && pc & 3) { c->r[15] = from; stop("ARM jump to unaligned address %08X from %08X", pc, from); } return c->thumb ? tcode + o / 2 : acode + o / 4; }
#define SHIFT_IMM(v) ({ u32 x = c->r[i->rm], n = i->imm, o; switch (i->sh) { case 0: o = x << n; co = x >> (32 - n) & 1; break; case 1: if (n == 32) o = 0, co = x >> 31; else o = x >> n, co = x >> (n - 1) & 1; break; \
  case 2: if (n == 32) o = (u32)((s32)x >> 31), co = x >> 31; else o = (u32)((s32)x >> n), co = x >> (n - 1) & 1; break; default: if (n) o = ror(x, n), co = o >> 31; else o = c->cf << 31 | x >> 1, co = x & 1; } o; })
#define SHIFT_REG(v) ({ u32 x = c->r[i->rm], n = c->r[i->rs] & 255, o; if (!n) o = x, co = c->cf; else switch (i->sh) { case 0: o = n < 32 ? x << n : 0; co = n <= 32 ? n == 32 ? x & 1 : x >> (32 - n) & 1 : 0; break; case 1: o = n < 32 ? x >> n : 0; co = n <= 32 ? x >> (n - 1) & 1 : 0; break; \
  case 2: if (n >= 32) o = (u32)((s32)x >> 31), co = x >> 31; else o = (u32)((s32)x >> n), co = x >> (n - 1) & 1; break; default: o = ror(x, n); co = o >> 31; } o; })
#define OP_IMM ({ co = i->sh ? i->imm >> 31 : c->cf; i->imm; })
#define OP_REG ({ co = c->cf; c->r[i->rm]; })
#define ADDC(x, y, k) ({ u32 X = (x), Y = (y), K = (k); u64 t = (u64)X + Y + K; res = (u32)t; if (S) { c->cf = (u32)(t >> 32); c->vf = ((X ^ res) & (Y ^ res)) >> 31; } })
#define DPOUT(logic, wr) if (S) { c->nres = c->zres = res; if (logic) c->cf = co; } if (wr) { c->r[i->rd] = res; if (__builtin_expect(i->fl & F_PCD, 0)) { u32 t = res; if (!c->thumb) t &= ~3u; else t &= ~1u; ip = fetch(c, t, i->pc); } } break;
#define DP1(n, sbit, k, O2) case (n) * 8 + (sbit) * 4 + (k): { enum { S = sbit }; u32 co = 0, res, b = O2, a = c->r[i->rn]; (void)co; (void)a; \
  switch (n) { case 0: case 8: res = a & b; break; case 1: case 9: res = a ^ b; break; case 2: case 10: ADDC(a, ~b, 1); break; case 3: ADDC(b, ~a, 1); break; case 4: case 11: ADDC(a, b, 0); break; case 5: ADDC(a, b, c->cf); break; case 6: ADDC(a, ~b, c->cf); break; case 7: ADDC(b, ~a, c->cf); break; \
  case 12: res = a | b; break; case 13: res = b; break; case 14: res = a & ~b; break; default: res = ~b; } DPOUT((n) < 2 || (n) == 8 || (n) == 9 || (n) >= 12, (n) < 8 || (n) >= 12) }
#define DPK(n, s) DP1(n, s, 0, OP_IMM) DP1(n, s, 1, OP_REG) DP1(n, s, 2, SHIFT_IMM(0)) DP1(n, s, 3, SHIFT_REG(0))
#define DP(n) DPK(n, 0) DPK(n, 1)
#define JUMP(t) do { c->thumb = (t) & 1; ip = fetch(c, (t) & ~1u, i->pc); } while (0)
#define NZ(v) (c->nres = c->zres = (v))
#define H(v, top) ((s32)(s16)((top) ? (v) >> 16 : (v)))

int cpu_run(cpu *c, u64 until, u32 *svc) {
  insn *ip = fetch(c, c->r[15], c->r[15]), *i; int ret = RUN_TIME; fpscr_host(c->fpscr); c->r[SR_ZERO] = 0;
  while (c->now < until) {
    i = ip++; c->instr++;
    if (i->cond != 14 && !cond_ok(c, i->cond)) { if (i->op == O_B) { if (i->pred >= 2) c->now += 7, i->pred--; else { i->pred = 0; c->now++; } } else c->now++; continue; }
    { u64 t = c->now, a = c->ready[i->s1], b = c->ready[i->s2], d = c->ready[i->s3]; if (a > t) t = a; if (b > t) t = b; if (d > t) t = d; c->ready[i->dst] = t + i->lat; c->now = t + i->iss; }
    int op = i->op;
  again:
    switch (op) {
    DP(0) DP(1) DP(2) DP(3) DP(4) DP(5) DP(6) DP(7) DPK(8, 1) DPK(9, 1) DPK(10, 1) DPK(11, 1) DP(12) DP(13) DP(14) DP(15)
    case O_DEC: { u32 w = rd32(i->pc); dec(i, w); ip = i; c->instr--; break; }
    case O_TDEC: { u16 w; memcpy(&w, rpt[i->pc >> 12] + (i->pc & 0xFFF), 2); tdec(i, w); ip = i; c->instr--; break; }
    case O_PCR: c->r[SR_PC] = i->pc + (c->thumb ? 4 : 8); op = i->op2; goto again;
    case O_END: c->r[15] = i->pc; stop("execution ran off the end of the program code at %08X", i->pc);
    case O_NOP: break;
    case O_B: if (i->cond != 14) { if (i->pred < 2) c->now += 6, i->pred++; else i->pred = 3; } ip = fetch(c, i->imm, i->pc); break;
    case O_BL: c->r[14] = i->pc + 4; ip = fetch(c, i->imm, i->pc); break;
    case O_BLXI: c->r[14] = i->pc + 4; c->thumb = 1; ip = fetch(c, i->imm, i->pc); break;
    case O_TBL1: c->r[14] = (i->pc + 4) | 1; if (i->fl) c->thumb = 0; ip = fetch(c, i->imm, i->pc); break;
    case O_BX: JUMP(c->r[i->rm]); break;
    case O_BLXR: { u32 t = c->r[i->rm]; c->r[14] = c->thumb ? (i->pc + 2) | 1 : i->pc + 4; JUMP(t); break; }
    case O_SVC: *svc = i->imm; ret = RUN_SVC; goto out;
    case O_LDR: { u32 v = ld(c, i, c->r[i->rn] + i->imm, 4); if (i->rd == 15) JUMP(v); else c->r[i->rd] = v; break; }
    case O_STR: st(c, i, c->r[i->rn] + i->imm, c->r[i->rd], 4); break;
    case O_LDRB: c->r[i->rd] = ld(c, i, c->r[i->rn] + i->imm, 1); break;
    case O_STRB: st(c, i, c->r[i->rn] + i->imm, c->r[i->rd], 1); break;
    case O_LDRH: c->r[i->rd] = ld(c, i, c->r[i->rn] + i->imm, 2); break;
    case O_STRH: st(c, i, c->r[i->rn] + i->imm, c->r[i->rd], 2); break;
    case O_LDRSB: c->r[i->rd] = (u32)(s32)(s8)ld(c, i, c->r[i->rn] + i->imm, 1); break;
    case O_LDRSH: c->r[i->rd] = (u32)(s32)(s16)ld(c, i, c->r[i->rn] + i->imm, 2); break;
    case O_LDRD: { u32 a = c->r[i->rn] + i->imm; ALIGNED(a, 4, "LDRD"); u32 v = ld(c, i, a, 4); c->r[i->rd + 1] = ld(c, i, a + 4, 4); c->r[i->rd] = v; c->ready[i->rd + 1] = c->now + 2; break; }
    case O_STRD: { u32 a = c->r[i->rn] + i->imm; ALIGNED(a, 4, "STRD"); st(c, i, a, c->r[i->rd], 4); st(c, i, a + 4, c->r[i->rd + 1], 4); break; }
    case O_XFER: { u32 co, off = i->imm, base; if (i->fl & F_X) c->r[SR_PC] = i->pc + 8; base = c->r[i->rn]; if (i->fl & F_REG) off = i->imm || i->sh ? SHIFT_IMM(0) : c->r[i->rm]; (void)co; u32 nb = i->fl & F_U ? base + off : base - off, a = i->fl & F_P ? nb : base, v;
      switch (i->op2) {
      case O_LDR: v = ld(c, i, a, 4); if (i->fl & F_W) c->r[i->rn] = nb; if (i->rd == 15) JUMP(v); else c->r[i->rd] = v; goto xdone;
      case O_STR: st(c, i, a, c->r[i->rd], 4); break; case O_STRB: st(c, i, a, c->r[i->rd], 1); break; case O_STRH: st(c, i, a, c->r[i->rd], 2); break;
      case O_LDRB: v = ld(c, i, a, 1); c->r[i->rd] = v; break; case O_LDRH: v = ld(c, i, a, 2); c->r[i->rd] = v; break;
      case O_LDRSB: v = (u32)(s32)(s8)ld(c, i, a, 1); c->r[i->rd] = v; break; case O_LDRSH: v = (u32)(s32)(s16)ld(c, i, a, 2); c->r[i->rd] = v; break;
      case O_LDRD: ALIGNED(a, 4, "LDRD"); v = ld(c, i, a, 4); c->r[i->rd + 1] = ld(c, i, a + 4, 4); c->r[i->rd] = v; break;
      default: ALIGNED(a, 4, "STRD"); st(c, i, a, c->r[i->rd], 4); st(c, i, a + 4, c->r[i->rd + 1], 4); }
      if (i->fl & F_W) c->r[i->rn] = nb;
    xdone: break; }
    case O_LDM: case O_STM: { u32 b = c->r[i->rn], n = (u32)__builtin_popcount(i->imm) * 4, a = i->fl & F_U ? b : b - n, nb = i->fl & F_U ? b + n : a; if (!(i->fl & F_U) == !(i->fl & F_P)) a += 4; ALIGNED(a, 4, "LDM/STM"); u32 l = i->imm;
      if (op == O_STM) { for (; l; l &= l - 1, a += 4) st(c, i, a, c->r[__builtin_ctz(l)], 4); if (i->fl & F_W) c->r[i->rn] = nb; }
      else { u32 pc = 0; if (i->fl & F_W) c->r[i->rn] = nb; for (; l; l &= l - 1, a += 4) { int k = __builtin_ctz(l); u32 v = ld(c, i, a, 4); if (k == 15) pc = v; else c->r[k] = v, c->ready[k] = c->now + 1; } if (i->imm >> 15) JUMP(pc); } break; }
    case O_MUL: { u32 v = c->r[i->rm] * c->r[i->rs]; c->r[i->rd] = v; if (i->fl) NZ(v); break; }
    case O_MLA: { u32 v = c->r[i->rm] * c->r[i->rs] + c->r[i->rn]; c->r[i->rd] = v; if (i->fl) NZ(v); break; }
    case O_UMULL: case O_UMLAL: case O_SMULL: case O_SMLAL: { u64 v = op == O_UMULL || op == O_UMLAL ? (u64)c->r[i->rm] * c->r[i->rs] : (u64)((s64)(s32)c->r[i->rm] * (s32)c->r[i->rs]); if (op == O_UMLAL || op == O_SMLAL) v += (u64)c->r[i->rd] << 32 | c->r[i->rn]; c->r[i->rn] = (u32)v; c->r[i->rd] = (u32)(v >> 32); c->ready[i->rn] = c->ready[i->rd]; if (i->fl) { c->nres = (u32)(v >> 32); c->zres = v != 0; } break; }
    case O_UMAAL: { u64 v = (u64)c->r[i->rm] * c->r[i->rs] + c->r[i->rn] + c->r[i->rd]; c->r[i->rn] = (u32)v; c->r[i->rd] = (u32)(v >> 32); c->ready[i->rn] = c->ready[i->rd]; break; }
    case O_SMLAXY: { s32 p = H(c->r[i->rm], i->sh & 1) * H(c->r[i->rs], i->sh & 2), v; if (__builtin_add_overflow(p, (s32)c->r[i->rn], &v)) c->q = 1; c->r[i->rd] = (u32)v; break; }
    case O_SMULXY: c->r[i->rd] = (u32)(H(c->r[i->rm], i->sh & 1) * H(c->r[i->rs], i->sh & 2)); break;
    case O_SMLAW: { s32 p = (s32)((s64)(s32)c->r[i->rm] * H(c->r[i->rs], i->sh & 2) >> 16), v; if (__builtin_add_overflow(p, (s32)c->r[i->rn], &v)) c->q = 1; c->r[i->rd] = (u32)v; break; }
    case O_SMULW: c->r[i->rd] = (u32)((s64)(s32)c->r[i->rm] * H(c->r[i->rs], i->sh & 2) >> 16); break;
    case O_SMLALXY: { s64 v = (s64)((u64)c->r[i->rd] << 32 | c->r[i->rn]) + H(c->r[i->rm], i->sh & 1) * H(c->r[i->rs], i->sh & 2); c->r[i->rn] = (u32)v; c->r[i->rd] = (u32)((u64)v >> 32); break; }
    case O_CLZ: { u32 v = c->r[i->rm]; c->r[i->rd] = v ? (u32)__builtin_clz(v) : 32; break; }
    case O_QADD: { s64 a = (s32)c->r[i->rm], b = (s32)c->r[i->rn]; if (i->fl & 2) { b *= 2; if (b != (s32)b) c->q = 1, b = b < 0 ? INT32_MIN : INT32_MAX; } s64 v = i->fl & 1 ? a - b : a + b; if (v != (s32)v) c->q = 1, v = v < 0 ? INT32_MIN : INT32_MAX; c->r[i->rd] = (u32)v; break; }
    case O_MRS: c->r[i->rd] = cpu_flags(c) | 0x10; break;
    case O_MSR: case O_MSRI: { u32 v = op == O_MSR ? c->r[i->rm] : i->imm; if (i->fl & 8) set_flags(c, v), c->q = v >> 27 & 1; if (i->fl & 4) c->ge = v >> 16 & 15; break; }
    case O_LDREX: { u32 a = c->r[i->rn]; int n = i->fl == 0 ? 4 : i->fl == 1 ? 8 : i->fl == 2 ? 1 : 2; ALIGNED(a, (u32)n, "LDREX"); if (n == 8) { u32 v = ld(c, i, a, 4); c->r[i->rd + 1] = ld(c, i, a + 4, 4); c->r[i->rd] = v; } else c->r[i->rd] = ld(c, i, a, n); c->ex_on = 1; c->ex_addr = a; c->ex_size = (u32)n; break; }
    case O_STREX: { u32 a = c->r[i->rn]; int n = i->fl == 0 ? 4 : i->fl == 1 ? 8 : i->fl == 2 ? 1 : 2; ALIGNED(a, (u32)n, "STREX"); if (c->ex_on && (c->ex_addr != a || c->ex_size != (u32)n)) stop("STREX to %08X does not match LDREX of %08X, pc %08X", a, c->ex_addr, i->pc); u32 ok = c->ex_on; c->ex_on = 0;
      if (ok) { if (n == 8) st(c, i, a, c->r[i->rm], 4), st(c, i, a + 4, c->r[i->rm + 1], 4); else st(c, i, a, c->r[i->rm], n); cores_break_exclusive(c, a, (u32)n); } c->r[i->rd] = !ok; break; }
    case O_CLREX: c->ex_on = 0; break;
    case O_SWP: { u32 a = c->r[i->rn], v; if (!i->fl) ALIGNED(a, 4, "SWP"); v = ld(c, i, a, i->fl ? 1 : 4); st(c, i, a, c->r[i->rm], i->fl ? 1 : 4); c->r[i->rd] = v; break; }
    case O_MRCTLS: c->r[i->rd] = i->fl == 3 ? c->tls : 0; break;
    case O_MCRTLS: break;
    case O_PAR: c->r[i->rd] = parallel(c, i->fl, i->sh, c->r[i->rn], c->r[i->rm]); break;
    case O_PKH: { u32 a = c->r[i->rn], b = c->r[i->rm]; if (i->fl) c->r[i->rd] = (a & 0xFFFF0000) | ((u32)((s32)b >> (i->sh ? i->sh : 31)) & 0xFFFF); else c->r[i->rd] = (a & 0xFFFF) | (b << i->sh & 0xFFFF0000); break; }
    case O_XT: { u32 v = ror(c->r[i->rm], i->sh), a = c->r[i->rn]; switch (i->fl) { case 8: v = (((u32)(s32)(s8)v + a) & 0xFFFF) | ((u32)(s32)(s8)(v >> 16) + (a >> 16)) << 16; break; case 12: v = (((v & 255) + a) & 0xFFFF) | ((v >> 16 & 255) + (a >> 16)) << 16; break; case 10: v = a + (u32)(s32)(s8)v; break; case 11: v = a + (u32)(s32)(s16)v; break; case 14: v = a + (v & 255); break; default: v = a + (v & 0xFFFF); } c->r[i->rd] = v; break; }
    case O_SEL: { u32 v = 0; for (int k = 0; k < 4; k++) v |= (c->ge >> k & 1 ? c->r[i->rn] : c->r[i->rm]) & 255u << 8 * k; c->r[i->rd] = v; break; }
    case O_SSAT: case O_USAT: { s32 v = (s32)c->r[i->rm]; v = i->fl ? v >> (i->sh ? i->sh : 31) : (s32)((u32)v << i->sh); s64 lo = op == O_SSAT ? -(1ll << i->rn) : 0, hi = op == O_SSAT ? (1ll << i->rn) - 1 : (1ll << i->rn) - 1; if (v < lo) v = (s32)lo, c->q = 1; else if (v > hi) v = (s32)hi, c->q = 1; c->r[i->rd] = (u32)v; break; }
    case O_SSAT16: case O_USAT16: { u32 r = 0; for (int k = 0; k < 2; k++) { s32 v = (s16)(c->r[i->rm] >> 16 * k), lo = op == O_SSAT16 ? -(1 << i->rn) : 0, hi = (1 << i->rn) - 1; if (v < lo) v = lo, c->q = 1; else if (v > hi) v = hi, c->q = 1; r |= ((u32)v & 0xFFFF) << 16 * k; } c->r[i->rd] = r; break; }
    case O_REV: c->r[i->rd] = __builtin_bswap32(c->r[i->rm]); break;
    case O_REV16: { u32 v = c->r[i->rm]; c->r[i->rd] = (v >> 8 & 0x00FF00FF) | (v << 8 & 0xFF00FF00); break; }
    case O_REVSH: { u32 v = c->r[i->rm]; c->r[i->rd] = (u32)(s32)(s16)((v >> 8 & 255) | v << 8); break; }
    case O_SMAD: case O_SMALD: { u32 m = c->r[i->rm], s = c->r[i->rs]; if (i->fl) s = ror(s, 16); s64 p1 = H(m, 0) * H(s, 0), p2 = H(m, 1) * H(s, 1), v = i->sh ? p1 - p2 : p1 + p2;
      if (op == O_SMAD) { if (v != (s32)v) c->q = 1; s64 t = (s64)(s32)v + (s32)c->r[i->rn]; if (t != (s32)t) c->q = 1; c->r[i->rd] = (u32)t; } else { v += (s64)((u64)c->r[i->rd] << 32 | c->r[i->rn]); c->r[i->rn] = (u32)v; c->r[i->rd] = (u32)((u64)v >> 32); } break; }
    case O_SMMLA: { s64 p = (s64)(s32)c->r[i->rm] * (s32)c->r[i->rs]; u64 a = (u64)c->r[i->rn] << 32, v = i->sh ? a - (u64)p : a + (u64)p; if (i->fl) v += 0x80000000u; c->r[i->rd] = (u32)(v >> 32); break; }
    case O_USAD8: { u32 a = c->r[i->rm], b = c->r[i->rs], v = c->r[i->rn]; for (int k = 0; k < 4; k++) v += (u32)abs((int)(a >> 8 * k & 255) - (int)(b >> 8 * k & 255)); c->r[i->rd] = v; break; }
    // ---- VFP ----
#define VA(n, what) u32 a = c->r[i->rn] + i->imm; ALIGNED(a, n, what)
    case O_FLDS: { VA(4, "FLDS"); c->s[i->rd] = ld(c, i, a, 4); c->vfp++; break; }
    case O_FSTS: { VA(4, "FSTS"); st(c, i, a, c->s[i->rd], 4); c->vfp++; break; }
    case O_FLDD: { VA(4, "FLDD"); c->s[i->rd] = ld(c, i, a, 4); c->s[i->rd + 1] = ld(c, i, a + 4, 4); c->vfp++; break; }
    case O_FSTD: { VA(4, "FSTD"); st(c, i, a, c->s[i->rd], 4); st(c, i, a + 4, c->s[i->rd + 1], 4); c->vfp++; break; }
    case O_FLDM: case O_FSTM: { u32 b = c->r[i->rn], n = i->sh * 4u, a = i->fl & F_U ? b : b - n; ALIGNED(a, 4, "FLDM/FSTM"); for (u32 k = 0; k < i->imm; k++) if (op == O_FLDM) c->s[i->rd + k] = ld(c, i, a + k * 4, 4), c->ready[32 + i->rd + k] = c->now + 3; else st(c, i, a + k * 4, c->s[i->rd + k], 4); if (i->fl & F_W) c->r[i->rn] = i->fl & F_U ? b + n : a; c->vfp++; break; }
    case O_FOPS: { float n = f32(c->s[i->rn]), m = f32(c->s[i->rm]), d = f32(c->s[i->rd]), v; switch (i->fl) { case 0: v = n * m; v = d + v; break; case 1: v = n * m; v = d + -v; break; case 2: v = n * m; v = -d + v; break; case 3: v = n * m; v = -d + -v; break; case 4: v = n * m; break; case 5: v = -(n * m); break; case 6: v = n + m; break; case 7: v = n - m; break; default: v = n / m; } c->s[i->rd] = u32f(v); c->vfp++; break; }
    case O_FOPD: { double n = getd(c, i->rn), m = getd(c, i->rm), d = getd(c, i->rd), v; switch (i->fl) { case 0: v = n * m; v = d + v; break; case 1: v = n * m; v = d + -v; break; case 2: v = n * m; v = -d + v; break; case 3: v = n * m; v = -d + -v; break; case 4: v = n * m; break; case 5: v = -(n * m); break; case 6: v = n + m; break; case 7: v = n - m; break; default: v = n / m; } putd(c, i->rd, v); c->vfp++; break; }
    case O_FEXTS: { u32 m = c->s[i->rm]; c->vfp++; switch (i->fl) { case 0: c->s[i->rd] = m; break; case 1: c->s[i->rd] = m & 0x7FFFFFFF; break; case 2: c->s[i->rd] = m ^ 0x80000000; break; case 3: c->s[i->rd] = u32f(sqrtf(f32(m))); break; case 8: case 9: fcmp_(c, (double)f32(c->s[i->rd]), (double)f32(m)); break; case 10: case 11: fcmp_(c, (double)f32(c->s[i->rd]), 0); break; case 15: putd(c, i->rd, (double)f32(m)); break;
      case 16: c->s[i->rd] = u32f((float)m); break; case 17: c->s[i->rd] = u32f((float)(s32)m); break; default: c->s[i->rd] = (u32)toint((double)f32(m), !(i->fl & 2), i->fl & 1); } break; }
    case O_FEXTD: { c->vfp++; switch (i->fl) { case 0: c->s[i->rd] = c->s[i->rm]; c->s[i->rd + 1] = c->s[i->rm + 1]; break; case 1: c->s[i->rd] = c->s[i->rm]; c->s[i->rd + 1] = c->s[i->rm + 1] & 0x7FFFFFFF; break; case 2: c->s[i->rd] = c->s[i->rm]; c->s[i->rd + 1] = c->s[i->rm + 1] ^ 0x80000000; break; case 3: putd(c, i->rd, sqrt(getd(c, i->rm))); break; case 8: case 9: fcmp_(c, getd(c, i->rd), getd(c, i->rm)); break; case 10: case 11: fcmp_(c, getd(c, i->rd), 0); break;
      case 15: c->s[i->rd] = u32f((float)getd(c, i->rm)); break; case 16: putd(c, i->rd, (double)c->s[i->rm]); break; case 17: putd(c, i->rd, (double)(s32)c->s[i->rm]); break; default: c->s[i->rd] = (u32)toint(getd(c, i->rm), !(i->fl & 2), i->fl & 1); } break; }
    case O_FMSR: c->s[i->rn] = c->r[i->rd]; break; case O_FMRS: c->r[i->rd] = c->s[i->rn]; break;
    case O_FMDX: c->s[i->rn] = c->r[i->rd]; break; case O_FMRDX: c->r[i->rd] = c->s[i->rn]; break;
    case O_FMXR: fpscr_set(c, i, c->r[i->rd]); break; case O_FMRX: c->r[i->rd] = i->fl ? c->fpscr : 0x410120B4; break;
    case O_FMSTAT: set_flags(c, c->fpscr); break;
    case O_FMDRR: case O_FMSRR: c->s[i->rm] = c->r[i->rd]; c->s[i->rm + 1] = c->r[i->rn]; break;
    case O_FMRRD: case O_FMRRS: c->r[i->rd] = c->s[i->rm]; c->r[i->rn] = c->s[i->rm + 1]; c->ready[i->rn] = c->now + 2; break;
    default: c->r[15] = i->pc; stop("simulator: operation %d not implemented at %08X", op, i->pc); }
  }
out:
  c->r[15] = ip->pc; _mm_setcsr(0x1F80); return ret; }
