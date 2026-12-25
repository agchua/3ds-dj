// Visual plug-ins for the top screen. One file per set: core/viz_<set>.c exports  const viz_t viz_<set>[]  ended by {0}.
#pragma once
#include "dj.h"
#define VMEM (640*1024)              // scratch shared by all visuals, zeroed before init()
typedef struct {
  const eng_view *v; const track_t *trk[NDECK];
  f32 t, dt; u32 frame;              // seconds since this visual started, seconds since the last frame (about 1/30..1/60)
  f32 beat, phase, bar;              // running beat count; 0..1 inside the beat; 0..1 inside a 4 beat bar. Runs at 120 bpm when nothing plays
  bool on_beat, on_bar;              // true for exactly one frame
  f32 kick, bass, mid, high, level;  // kick: jumps to 1 on a bass onset, decays in about 0.3 s. Others 0..1, smoothed, auto levelled
  f32 band[32];                      // log spaced spectrum 0..1, smoothed
  f32 energy;                        // slow loudness 0..1 (several seconds)
  const i16 *wave; int wave_at;      // TAP_N stereo frames; wave_at = rising zero crossing near the start, for a still oscilloscope picture
  bool playing;                      // any deck or sequencer running
  void *mem; u32 rng;
  int eye; f32 depth;                // draw(): 0 left, 1 right; depth 0..1 from the 3D slider
  bool n3ds;                         // faster console
  bool ahead;                        // init(): made in the background for later, nobody waits. So do everything now
} vctx;
typedef struct { const char *name, *set, *credit; void (*init)(vctx *); void (*step)(vctx *); void (*draw)(vctx *, surf_t *); } viz_t;
// init() may run long before the first step(), and long pauses may lie between two steps: other visuals are shown meanwhile. t goes on where it stopped, beat jumps.
// Variables of a set file must start as zero (no initialisers): on the console every visual has its own copy of them.
// step() runs once per frame (move things), draw() once per eye (full repaint of 400x240, no state changes). Any of init/step may be NULL.
static inline int vz_px(const vctx *c, f32 z) { f32 s = z * c->depth * 6.0f; return (int)(c->eye ? -s : s); } // stereo shift in px: z>0 comes out, z<0 goes in; add to x
extern const viz_t *const viz_sets[]; // NULL ended
int viz_total(void); const viz_t *viz_get(int i);
