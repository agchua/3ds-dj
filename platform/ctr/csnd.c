// Sound: csnd:SND, two looping PCM16 channels (left and right) that play two ring buffers. The audio thread writes ahead of the playing position.
#include "rt.h"
#define SHARED 0x10004000u
#define SIZE 0x21D4u
#define RATE_WORD (2048u << 16)          // timer: 67027964 / 2048 = 32728.498 Hz, and one sample = 8192 system ticks
void (*volatile snd_source)(i16 *, int); volatile snd_info snd;
static u32 cs, block, mutex; static i16 *ring[2]; static volatile bool quit, want_pause, paused, probe; static i16 *quiet; static volatile int clk; static bool chx_on; static u64 clk0; static bool inited, acquired; static u32 slot; static thread_t th; static u8 stack[65536] __attribute__((aligned(8)));
static u32 phys(const void *p) { u32 a = P(p); return a >= 0x30000000u ? a - 0x10000000u : a + 0x0C000000u; } // linear memory only (0x30000000 or 0x14000000 -> 0x20000000)
static u32 *cmd(u32 k, u32 id, u32 next) { volatile u8 *c = (volatile u8 *)(SHARED + k * 32); *(volatile u16 *)c = (u16)next; *(volatile u16 *)(c + 2) = (u16)id; *(volatile u32 *)(c + 4) = 0; for (int i = 8; i < 32; i += 4) *(volatile u32 *)(c + i) = 0; return (u32 *)(SHARED + k * 32 + 8); }
static i32 run(u32 k) { // k = first command of the chain; waits until the module has done it
  dsb(); i32 r = CALL(cs, 0x00030040, NULL, k * 32); if (r < 0) return r; volatile u8 *done = (volatile u8 *)(SHARED + k * 32 + 4);
  for (int i = 0; i < 500; i++) { if (*done) return 0; svc_sleep(200000); } return R_TIMEOUT; }
static u32 next2(void) { u32 k = slot; slot = (slot + 2) & 0xFE; return k; }                      // slots are used in turn, 256 in all
static i32 play(bool on) { u32 k = next2(); i32 r;
  if (!on) { u32 *p = cmd(k, 0, (k + 1) * 32); p[0] = (u32)snd.chl; p[1] = 0; p = cmd(k + 1, 0, 0xFFFF); p[0] = (u32)snd.chr; p[1] = 0; return run(k); }
  for (u32 i = 0; i < 2; i++) { u32 *p = cmd(k + i, 0x0E, i ? 0xFFFF : (k + 1) * 32), ch = (u32)(i ? snd.chr : snd.chl); p[0] = ch | 1u << 10 | 1u << 12 | 1u << 14 | RATE_WORD; p[1] = p[2] = i ? 0x80000000u : 0x8000u; p[3] = p[4] = phys(ring[i]); p[5] = SND_RING * 2; }
  r = run(k); return r; }
static void flush(const void *p, u32 n) { CALL(cs, 0x00090082, NULL, P(p), n, 0, CUR_PROCESS); }
static i32 info(void) { u32 k = next2(); cmd(k, 0x300, 0xFFFF); return run(k); }                 // the module writes the state of all our channels
static volatile u32 *state(int ch) { return (volatile u32 *)(SHARED + 0x2008 + (u32)__builtin_popcount(snd.mask & ((1u << ch) - 1)) * 12); }
static i32 take(void) { u32 rep[16]; i32 r = CALL0(cs, 0x00050000, rep); if (r < 0) return r; acquired = true; snd.mask = rep[2]; int a = -1, b = -1, c = -1; for (int i = 8; i < 40; i++) if (rep[2] >> (i & 31) & 1) { if (a < 0) a = i & 31; else if (b < 0) b = i & 31; else { c = i & 31; break; } } snd.chx = c; // from 8 up; 0-7 belong to the DSP
  if (b < 0) return -3; snd.chl = a; snd.chr = b; return 0; }
// The module fades a stopped channel out for about 16 ms and reads our ring all that time: only then may the channels and the memory go
static void hush(void) { if (chx_on) { u32 k = next2(), *p = cmd(k, 0, 0xFFFF); p[0] = (u32)snd.chx; p[1] = 0; run(k); chx_on = false; } }
// Self-test of the clock: a third channel plays silence once at the slowest timer; the system ticks until it reports its end must be samples * timer * 4
#define QUIET 4096u
#define CLK_TICKS ((u64)QUIET * 0xFFFF * 4)      // 4.005 s
void snd_clock(void) { if (!clk) clk = 1; }
static bool clock_step(void) { // true = the end is near, look more often
  if (clk == 1) { if (snd.chx < 0) { clk = 3; return false; } u32 k = next2(), *p = cmd(k, 0x0E, 0xFFFF); p[0] = (u32)snd.chx | 2u << 10 | 1u << 12 | 1u << 14 | 0xFFFFu << 16; p[1] = p[2] = 0; p[3] = phys(quiet); p[4] = 0; p[5] = QUIET * 2;
    if (run(k) < 0) { clk = 3; return false; } clk0 = svc_tick(); chx_on = true; clk = 2; return false; }
  if (clk != 2 || info() < 0) return false; u64 t = svc_tick() - clk0;
  if (!(*state(snd.chx) & 0xFF)) { snd.clock = (u32)(t * 81920 / CLK_TICKS); chx_on = false; clk = 3; } else if (t > 2 * CLK_TICKS) { snd.clock = 0xFFFFFFFFu; hush(); clk = 3; }
  return clk == 2 && t > CLK_TICKS - CLK_TICKS / 64 && t < CLK_TICKS + CLK_TICKS / 64; }
static void drop(void) { if (acquired) { hush(); if (clk == 2) clk = 1; play(false); svc_sleep(MS(25)); CALL0(cs, 0x00060000, NULL); acquired = false; } }
void snd_probe(void) { probe = true; }
static void audio(void *arg) { (void)arg;
  static i16 lr[BLK * 2]; u64 t0 = 0; u32 w = 0; int row = 0; bool on = false; snd.lead = 4;                    // lead: blocks between playing and writing (31 ms); grows when we are late
  while (!quit) {
    if (want_pause) { if (on) { drop(); on = false; } paused = true; svc_sleep(MS(10)); continue; }
    paused = false;
    if (!on) { if (!acquired && (snd.err = take()) < 0) { svc_sleep(MS(200)); continue; } memset(ring[0], 0, SND_LINEAR); flush(ring[0], SND_LINEAR); if ((snd.err = play(true)) < 0) { drop(); svc_sleep(MS(200)); continue; } t0 = svc_tick(); w = BLK * 2; on = true; }
    u32 pos = (u32)((svc_tick() - t0) >> 13);                                                    // samples played since the start
    if ((i32)(w - pos) < BLK) { snd.late++; if (snd.lead < 10) snd.lead++; w = (pos + 2 * BLK) & ~(BLK - 1u); }
    int todo = (int)(((i32)(pos + snd.lead * BLK - w) + BLK - 1) / BLK);
    if (todo > 0) {
      void (*src)(i16 *, int) = snd_source; if (src) src(lr, BLK); else memset(lr, 0, sizeof lr);
      u32 a = w & (SND_RING - 1); i16 *l = ring[0] + a, *r = ring[1] + a; for (int i = 0; i < BLK; i++) { l[i] = lr[i * 2]; r[i] = lr[i * 2 + 1]; } flush(l, BLK * 2); flush(r, BLK * 2);
      a = (w + SND_RING / 2) & (SND_RING - 1); memset(ring[0] + a, 0, BLK * 2); memset(ring[1] + a, 0, BLK * 2); flush(ring[0] + a, BLK * 2); flush(ring[1] + a, BLK * 2); // played long ago: silence, so that a stall is a gap and not a stutter
      w += BLK; snd.blocks++; if (++row < 8) continue; row = 0; svc_sleep(MS(2)); continue; } // row: never keep the core without a pause, or buttons and pictures would stop when the engine is overloaded
    row = 0;
    if (probe) { if (info() >= 0) { u32 now = (u32)((svc_tick() - t0) >> 13); for (int i = 0; i < 3; i++) snd.info[i] = state(snd.chl)[i]; // third word: play address (3dbrew) or always 0 (libctru)
      u32 at = snd.info[2] - phys(ring[0]); if (at < SND_RING * 2) { i32 d = (i32)((at / 2 - now) << 19) >> 19; if (!snd.nplace++) snd.place0 = d; snd.place = d; } } probe = false; continue; }
    svc_sleep(clock_step() ? 300000 : 2000000); }
  if (on) drop(); }
i32 snd_init(void *linear, bool n3ds) {
  u32 rep[16]; ring[0] = linear; ring[1] = ring[0] + SND_RING; quiet = ring[1] + SND_RING; i32 r = srv_get(&cs, "csnd:SND"); if (r < 0) return r;
  r = CALL(cs, 0x00010140, rep, SIZE, 0x2000, 0x2008, 0x2188, 0x2198); if (r < 0) return r; mutex = rep[3]; block = rep[4]; inited = true;
  r = svc_map_block(block, SHARED, 3, DONT_CARE); if (r < 0) return r; memset((void *)SHARED, 0, SIZE);
  if ((r = take()) < 0) return r;
  r = -1; if (n3ds) r = thread_start(&th, audio, stack, sizeof stack, 0x18, 2);                    // New 3DS: a core of its own
  if (r < 0) r = thread_start(&th, audio, stack, sizeof stack, 0x18, -2);
  snd.core = th.core; return r; }
void snd_pause(bool on) { want_pause = on; if (on && th.handle) for (int i = 0; i < 100 && !paused; i++) svc_sleep(MS(5)); }
void snd_exit(void) { quit = true; if (th.handle) { svc_wait(th.handle, 0, MS(1000)); svc_close(th.handle); th.handle = 0; } drop(); if (inited) { svc_unmap_block(block, SHARED); svc_close(block); CALL0(cs, 0x00020000, NULL); svc_close(mutex); inited = false; } if (cs) svc_close(cs); cs = 0; }
