// Microphone (mic:u): signed PCM16 at 16756991 / 512 = 32728.498 Hz, the same rate as our engine, into a looping buffer shared with the service.
#include "rt.h"
static u8 *buf; static u32 size, mic, block, rd, total; static bool on; i32 mic_err;
void mic_memory(void *p, u32 bytes) { buf = p; size = bytes; }
static u32 span(void) { return (size - 4) & ~1u; }
static u32 newest(void) { u32 o = *(volatile u32 *)(buf + size - 4); return o < span() ? o & ~1u : 0; }
int hal_mic_start(void) {
  if (on) return 0; if (!buf) return mic_err = -1; i32 r;
  if (!mic) { if ((r = srv_get(&mic, "mic:u")) < 0) { mic = 0; return mic_err = r; }
    memset(buf, 0, size); if ((r = svc_create_block(&block, P(buf), size, 3, 3)) < 0 || (r = CALL(mic, 0x00010042, NULL, size, 0, block)) < 0) { if (block) svc_close(block); block = 0; svc_close(mic); mic = 0; return mic_err = r; } }
  CALL(mic, 0x00080040, NULL, 43); r = CALL(mic, 0x000A0040, NULL, 1); if (r >= 0) r = CALL(mic, 0x00030140, NULL, 3, 0, 0, span(), 1); // gain 43 = the value of a freshly started console
  if (r < 0) return mic_err = r; rd = newest(); on = true; mic_err = 0; return 0; }
void hal_mic_stop(void) { if (!on) return; on = false; CALL0(mic, 0x00050000, NULL); CALL(mic, 0x000A0040, NULL, 0); }
int hal_mic_read(i16 *out, int max) { if (!on) return 0; u32 w = newest(), n = w >= rd ? w - rd : span() - rd + w; n /= 2; if (n > (u32)max) n = (u32)max; hal_dmb();
  for (u32 i = 0; i < n; i++) { out[i] = *(volatile i16 *)(buf + rd); rd += 2; if (rd >= span()) rd = 0; } total += n; return (int)n; }
u32 mic_total(void) { return total; }
void mic_exit(void) { hal_mic_stop(); if (mic) { CALL0(mic, 0x00020000, NULL); svc_close(block); svc_close(mic); mic = 0; } }
