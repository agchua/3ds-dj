// Start-up order for every platform. The platform calls arena_init(memory, bytes) first (about 60 MB on an Old 3DS), then app_init().
#include "dj.h"
#define MB (1u << 20)
void app_init(void);
void app_init(void) {
  static const char *const dirs[] = { "sdmc:/3ds", "sdmc:/3ds/dj3", "sdmc:/3ds/dj3/music", "sdmc:/3ds/dj3/samples", "sdmc:/3ds/dj3/rec" };
  for (u32 i = 0; i < sizeof dirs / sizeof *dirs; i++) hal_mkdir(dirs[i]);
  viz_init();                                                // small and needs its memory in any case, so before the decks
  u32 left = arena_left(), rest = 7 * MB, deck = 16 * MB;    // rest: effects, synth, sampler, decoder, recorder
  if (left < 2 * deck + rest) { if (rest > left / 3) rest = left / 3; deck = (left - rest) / 2; if (deck > 16 * MB) deck = 16 * MB; }
  loader_init(deck & ~4095u); eng_init();
  smp_load_dir("sdmc:/3ds/dj3/samples"); ui_init();
}
