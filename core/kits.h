// Built-in pad kits: every sound is calculated from a table row, there are no samples. Pads count from bottom left, 1-4 = bottom row.
#pragma once
#include "dj.h"
#define NKIT 13
extern const char *const kit_name[NKIT + 1];          // at most 10 characters, upper case, NULL at the end
u32 kit_frames(int kit, int pad);                      // length in frames, even, mono, SR 32728; 0 = pad empty
void kit_render(int kit, int pad, i16 *out, u32 n);    // fills exactly n = kit_frames() samples; the same result every time; no state of its own, any thread (after arena_init)
int kit_choke(int kit, int pad);                       // choke group: 0 none, 3 for hi-hats that cut each other
