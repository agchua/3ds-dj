// Memory map, interrupts, time, three threads and mutexes. Compiled with -mgeneral-regs-only: nothing here (it runs inside interrupts) may touch VFP registers; build.py checks the object file too.
#define NO_FLOAT
#include "hw.h"
extern u32 vectors[], exc_stack_top[], idle_stack[], idle_stack_end[]; void ctx_switch(u32 **save, u32 *load); void thr_entry(void); void idle_loop(void); void irq_dispatch(void);
static u32 l1[4096] __attribute__((section(".tables,\"aw\",%nobits@"), aligned(16384))), l2v[256] __attribute__((section(".tables,\"aw\",%nobits@"), aligned(1024)));

// ---- MMU (3.3): identity map; everything not listed faults, page 0 included
#define IO_ 0x00000416u     // shared device, no execute
#define RAMX 0x0001140Eu    // cached, shared, executable
#define RAM_ 0x0001141Eu    // cached, shared, no execute
#define UNC 0x00011412u     // normal, not cached, no execute
static void map(u32 first, u32 last, u32 at) { for (u32 i = first; i <= last; i++) l1[i] = i << 20 | at; }
void mmu_setup(void) {      // called before .bss is cleared; the tables are already zero
  map(0x101, 0x104, IO_); map(0x17E, 0x17E, IO_); map(0x180, 0x185, RAM_); map(0x1FF, 0x1FF, RAMX);
  map(0x200, 0x27D, RAM_); map(0x210, 0x21F, RAMX); map(0x27F, 0x27F, UNC);       // 0x27E belongs to the ARM9: not mapped
  l2v[0xF0] = ((u32)vectors & 0xFFFFF000u) | 0x45Eu; l1[0xFFF] = (u32)l2v | 1u;     // 0xFFFF0000: small page, cached, executable
  __asm__ volatile("mcr p15,0,%0,c13,c0,0\n\tmcr p15,0,%0,c13,c0,1" :: "r"(0));
  __asm__ volatile("mcr p15,0,%0,c2,c0,0" :: "r"((u32)l1 | 0x12u));
  __asm__ volatile("mcr p15,0,%0,c2,c0,2" :: "r"(0));
  __asm__ volatile("mcr p15,0,%0,c3,c0,0" :: "r"(1));
  R32(0x17E00000) = 0x1FFE; R32(0x17E0000C) = 0xFFFF; R32(0x17E00000) = 0x1FFF;     // SCU off, forget all tags, on
  u32 v; __asm__ volatile("mcr p15,0,%0,c8,c7,0" :: "r"(0)); dsb();
  __asm__ volatile("mrc p15,0,%0,c1,c0,1" : "=r"(v)); v |= 0x2F; __asm__ volatile("mcr p15,0,%0,c1,c0,1" :: "r"(v));
  __asm__ volatile("mrc p15,0,%0,c1,c0,0" : "=r"(v)); v |= 0x00C03805u; __asm__ volatile("mcr p15,0,%0,c1,c0,0" :: "r"(v));
  __asm__ volatile("mcr p15,0,%0,c7,c7,0" :: "r"(0)); dsb(); __asm__ volatile("mcr p15,0,%0,c7,c5,4" :: "r"(0) : "memory");
}
void cache_clean_all(void) { __asm__ volatile("mcr p15,0,%0,c7,c10,0" :: "r"(0) : "memory"); dsb(); }

// ---- threads
enum { DEAD, READY, SLEEP, BLOCK };
static struct { u32 *sp; u32 state, until; u32 *lo; } thr[T_COUNT];
static volatile int cur = T_MAIN; volatile u32 sys_ticks, sys_switches; u32 clk_mul = 1;
int thr_self(void) { return cur; }
volatile bool thr_ahead_first;
static void resched(void) { // interrupts masked
  int n = T_IDLE;
  for (int i = 0; i < T_IDLE; i++) {
    if (thr[i].state == SLEEP && (i32)(sys_ticks - thr[i].until) >= 0) thr[i].state = READY;
    if (thr[i].state == READY) { n = i; break; }
  }
  if (n == T_LOADER && thr_ahead_first && (thr[T_AHEAD].state == READY || (thr[T_AHEAD].state == SLEEP && (i32)(sys_ticks - thr[T_AHEAD].until) >= 0))) { n = T_AHEAD; thr[n].state = READY; }
  if (n != cur) { int o = cur; cur = n; sys_switches++; ctx_switch(&thr[o].sp, thr[n].sp); }
}
bool sys_crashed;            // set by the exception screen: no thread may run any more, waiting means counting
static void wait_state(u32 st, u32 until) { if (sys_crashed) { udelay(st == SLEEP ? (until - sys_ticks) * 978 : 1000); return; } u32 c = irq_off(); thr[cur].until = until; thr[cur].state = st; resched(); irq_back(c); }
void thr_yield_tick(void) { wait_state(SLEEP, sys_ticks + 1); }
void thr_wait_block(void) { wait_state(BLOCK, 0); }
void msleep(u32 ms) { wait_state(SLEEP, sys_ticks + ms * 1023 / 1000 + 2); } // a tick is 0.978 ms; never too short
void thr_start(int id, void (*fn)(void), void *stack, u32 bytes) {
  u32 *lo = stack, *p = lo + bytes / 4; for (u32 *q = lo; q < p; q++) *q = 0xA5A5A5A5u;
  *--p = (u32)thr_entry; for (int i = 0; i < 7; i++) *--p = 0;   // lr, r11..r5
  *--p = (u32)fn; *--p = 0x03000000u; for (int i = 0; i < 32; i++) *--p = 0; // r4, fpscr, d0..d15
  u32 c = irq_off(); thr[id].sp = p; thr[id].lo = lo; thr[id].state = READY; irq_back(c);
}
u32 thr_stack_left(int id) { u32 n = 0; u32 *p = thr[id].lo; if (!p) return 0; while (p[n] == 0xA5A5A5A5u && n < 65536) n++; return n * 4; }
bool mtx_lock(mtx *m, u32 ms) {
  u32 t0 = sys_ticks; if (sys_crashed) { m->held = 1; return true; }
  for (;;) { u32 c = irq_off(); if (!m->held) { m->held = 1; irq_back(c); return true; } irq_back(c); if (ms && sys_ticks - t0 > ms + 1) return false; thr_yield_tick(); }
}
void mtx_unlock(mtx *m) { dmb(); m->held = 0; }

// ---- time (4.3): one timer, 0.978 ms per tick, 8 ticks = 256 sound frames exactly
u64 ticks64(void) {
  u32 c = irq_off(), t = sys_ticks, n = R32(0x17E00604); if (R32(0x17E0060C) & 1) { n = R32(0x17E00604); t++; }
  irq_back(c); return ((u64)t << 17) + (TICK - 1 - n);
}
void udelay(u32 us) { // counts the timer down by itself, so it also works with interrupts off
  u64 want = (u64)us * 134056u / 1000 + 1, got = 0; u32 l = R32(0x17E00604);
  while (got < want) { u32 n = R32(0x17E00604); got += (l - n) & (TICK - 1); l = n; }
}
void clk_set(u32 mul) { clk_mul = mul; R32(0x17E00608) = (mul - 1) << 8 | 7; }

// ---- interrupts (4.1)
static void byte_in(u32 reg, u32 id, u32 v) { u32 a = reg + (id & ~3u), s = (id & 3) * 8; R32(a) = (R32(a) & ~(0xFFu << s)) | v << s; } // whole words only
void irq_on(int id) { u32 c = irq_off(), n = (u32)id; byte_in(0x17E01400, n, 0x80); if (n >= 32) byte_in(0x17E01800, n, 1); R32(0x17E01100 + n / 32 * 4) = 1u << (n & 31); irq_back(c); }
#define MIC 0x10162000u
i16 mic_buf[MIC_N]; volatile u32 mic_w, mic_over;
void mic_irq(void) { // section 12: empty the FIFO (16 words of two samples); after an overrun start it again
  u32 w = mic_w, s = 0;
  for (int k = 0; k < 32; k++) { s = R16(MIC); if (s & 0x100) break; u32 v = R32(MIC + 4); mic_buf[w & (MIC_N - 1)] = (i16)v; mic_buf[(w + 1) & (MIC_N - 1)] = (i16)(v >> 16); w += 2; }
  mic_w = w; if (s & 0x800) { mic_over++; R16(MIC) = 0; R16(MIC) = 0x1000; R16(MIC) = 0xE002; }
}
void irq_dispatch(void) {
  for (;;) {
    u32 a = R32(0x17E0010C), id = a & 0x3FF; if (id == 0x3FF) break;
    if (id == 0x1D) { R32(0x17E0060C) = 1; sys_ticks++; if (!(sys_ticks & 7) && thr[T_AUDIO].state == BLOCK) thr[T_AUDIO].state = READY; }
    else if (id == 0x5A) mic_irq();
    R32(0x17E00110) = a;
  }
  resched();
}
void sys_init(void) {
  R32(0x17E01000) = 0;
  for (u32 i = 0; i < 4; i++) { R32(0x17E01180 + i * 4) = 0xFFFFFFFFu; R32(0x17E01280 + i * 4) = 0xFFFFFFFFu; }
  for (u32 i = 0; i < 128; i += 4) { R32(0x17E01400 + i) = 0xF0F0F0F0u; if (i >= 32) R32(0x17E01800 + i) = 0; }
  R32(0x17E01C00) = 0xAAAAAAAAu; R32(0x17E01C04) = 0x28000000u;                       // private ones: timer and watchdog on edge
  for (u32 i = 2; i < 8; i++) R32(0x17E01C00 + i * 4) = 0xFFFFFFFFu;                  // shared ones: edge, one target. We only ever enable 0x5A
  R32(0x17E01000) = 1; R32(0x17E00104) = 0xF0; R32(0x17E00108) = 3; R32(0x17E00100) = 1; R8(0x10140104) = 0xF;
  R32(0x17E00608) = 0; R32(0x17E0060C) = 1; R32(0x17E00628) = 0; R32(0x17E00634) = 0x12345678u; R32(0x17E00634) = 0x87654321u; R32(0x17E0062C) = 1;
  R32(0x17E00600) = TICK - 1; clk_set(1);
  thr[T_MAIN].state = READY; thr_start(T_IDLE, idle_loop, idle_stack, 1024); irq_on(0x1D);
  __asm__ volatile("cpsie ai");
}
