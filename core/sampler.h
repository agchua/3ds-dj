// Extras of the sampler that are not in dj.h.
#pragma once
#include "dj.h"
bool smp_background(void);   // loader thread, call from eng_background: trims and normalises mic takes, finds transients, saves pads. false = idle
// C_PAD_MODE with b >= 16 sets a pad property from f instead of the mode:
enum { SMP_PITCH = 16 /*semitones -24..24*/, SMP_LEVEL /*gain 0..2*/, SMP_PAN /*-1..1*/, SMP_CHOKE /*group 0 none, 1..15; loop mode sets 1, slices 2*/, SMP_FILTER /*0..1: below 0.5 low pass, above high pass*/, SMP_RESO /*0..1*/, SMP_START, SMP_END /*0..1 of the recording or slice*/ };
// A hit with its own settings (a locked step, or a pad played as a scale). lock: semitones + 64, start (1 + 0..200) << 8, filter (1 + 0..200) << 16; 0 in a field = the pad's own value.
void smp_hit(int pad, f32 vel, int offset, u32 lock);
#define SMP_NPSET 9
void smp_get_set(int pad, u8 *b); void smp_put_set(int pad, const u8 *b); // settings of a pad for the song file, SMP_NPSET bytes; put: audio thread or while it cannot run
#define SMP_SEQ 0x10000      // smp_pad: add to the offset when the hit comes from the sequencer. A sounding loop then starts again instead of stopping. An offset above 0 is taken as a sequencer hit in any case, because live hits have offset 0
#define SMP_TRANSIENT 256    // C_PAD_SLICE: b = count | SMP_TRANSIENT cuts at the strongest hits instead of equal parts
// Pressing a sounding loop pad stops it. Slicing always cuts the whole recording behind the source pad, so it can be repeated with another count.
// Grabs, mic takes and master takes are saved as <dir>/rec/01.wav .. 16.wav and loaded over the pads at the next start. The user's own files are never written.
