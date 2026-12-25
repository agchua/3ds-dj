// Simulated console for the .3dsx build (tests/sim_app). See main.c for the usage.
// Service and kernel behaviour was written from public documentation (3dbrew, libctru, notes on
// Azahar's behaviour, Luma3DS), NOT from platform/ctr. Anything unusual stops the run with a message.
#pragma once
#include <setjmp.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
typedef uint8_t u8; typedef uint16_t u16; typedef uint32_t u32; typedef uint64_t u64;
typedef int8_t s8; typedef int16_t s16; typedef int32_t s32; typedef int64_t s64;

// ---- memory ----
enum { R_ = 1, W_ = 2, X_ = 4 };
#define FCRAM_MAX 0x10000000u
#define PAGES (1u << 20)
extern u8 *fcram;                 // physical 0x20000000
extern u8 *rpt[PAGES], *wpt[PAGES]; // host address of a page if readable / writable
extern u8 dirty[FCRAM_MAX >> 5];  // cache line of the linear area written by the CPU and not flushed
extern u8 fresh[FCRAM_MAX >> 5];  // line flushed since the sound hardware last read it
extern u32 linear_base;           // virtual address of physical 0x20000000
extern u32 code_base, code_size;  // the only executable range

// ---- CPU ----
enum { SR_PC = 16, SR_ZERO = 17, NREG = 18, SL_NONE = 64, SL_SINK = 65, NSLOT = 66 };
typedef struct cpu {
  u32 r[NREG];                    // 16 = value of pc for operands, 17 = always zero
  u32 nres, zres, cf, vf, q, ge;  // N = sign of nres, Z = (zres == 0)
  u32 s[32], fpscr, tls;
  u32 thumb;                      // state; r[15] is the address of the next instruction
  u32 ex_addr, ex_size, ex_on;    // exclusive monitor
  u64 now, instr, ready[NSLOT];   // core cycle, executed instructions, time each register is available
  u64 vfp;                        // executed VFP instructions
} cpu;
enum { RUN_TIME, RUN_SVC };
int  cpu_run(cpu *c, u64 until, u32 *svc); // runs until core cycle `until` or a supervisor call
void cpu_code(u32 base, u32 size);
u32  cpu_flags(const cpu *c);
void cpu_disasm(char *out, u32 pc, int thumb);
void cores_break_exclusive(cpu *self, u32 addr, u32 size); // kernel.c

_Noreturn void stop(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
void note(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

static inline u32 rd32(u32 a) { u8 *p = rpt[a >> 12]; if (!p) stop("simulator read of unmapped address %08X", a); u32 v; memcpy(&v, p + (a & 0xFFF), 4); return v; }
static inline void wr32(u32 a, u32 v) { u8 *p = rpt[a >> 12]; if (!p) stop("simulator write of unmapped address %08X", a); memcpy(p + (a & 0xFFF), &v, 4); }
