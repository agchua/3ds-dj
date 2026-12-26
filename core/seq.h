// Extras of the sequencer beyond dj.h. Commands go through eng_cmd() like all others.
#pragma once
#include "dj.h"
typedef struct { u8 trig, pitch, start, filter; } seq_cell;
// trig: bit 0 on, bit 1 accent, bits 2-3 hits-1, bits 4-6 chance index i -> (i+1)/8 (7 = always),
//       bit 7: synth part: joined to the step before (on + new note = slide, on + same note = tie, off = hold the note)
//              pad: on = soft hit, off = hold the pad one step longer
// pitch: 0 none, synth: MIDI note, pads and drums: semitones + 64
// start: 0 own, else 1 + half percent. Synth and drums: velocity. Pads: sample start
// filter: 0 own. Pads and drums: 1 + half percent. Synth: 128 + chord (1 triad 2 seventh 3 major seventh) + 4 * cutoff (1..31, 0 = own)
// A drum's or synth's filter lock moves the filter of its whole part until the next note
#define SEQ_LINK (1 << 25)                 // add to b of C_SEQ_CELL: sets trig bit 7
// b of C_SEQ_CLEAR: 0 = clear the current pattern of the part, or one of these. voice = drum voice or pad 0..127, note for synth parts
#define SEQ_EUCLID(hits, rot, voice) (1 | (hits) << 8 | (voice) << 16 | (rot) << 24)  // replaces that lane
#define SEQ_RANDOM(seed) (2 | (seed) << 8)  // f = density 0..1 (0 = 0.5), seed 0 = a new one every time (1..65535)
#define SEQ_FACTORY(pat) (3 | (pat) << 8)   // reload factory pattern 0..11 into the current pattern (synth parts and drums; does nothing for pads)
#define SEQ_COPY(pat) (4 | (pat) << 8)      // copy pattern pat of the same part into the current one
#define SEQ_KNOBS 5                         // the recorded knobs of all current patterns
#define SEQ_DEL(pat, all) (7 | (pat) << 8 | (all) << 12) // empty pattern pat of this part or of all five, 16 steps long again
#define SEQ_DUP(to, all) (8 | (to) << 8 | (all) << 12)   // copy the chosen pattern of this part or of all five to pattern `to`
#define SEQ_DEL_ALL(all) (9 | (all) << 12)  // all 16; UNDO only knows the current ones
#define SEQ_DOUBLE 6                        // twice as long, the second half is a copy of the first
void seq_knob(int ch, int p, f32 v);        // audio thread: the user moves a control; recorded while the sequencer records
void eng_auto(int ch, int p, f32 v); f32 eng_param(int ch, int p); // engine.c: a recorded knob moves; value now
// b of C_ARP: mode | rate << 8 | octaves << 16. rate 0 = 1/16, then 1/8, 1/8 triplet, 1/16, 1/16 triplet, 1/32, 1/4. octaves 0 = 2, else 1..3
#define SEQ_ARP(mode, rate, oct) ((mode) | (rate) << 8 | (oct) << 16)
extern const char *const seq_scale_name[8];
extern const char *const seq_factory_name[12];
u32 seq_cell_get(int part, int step, int voice);   // UI: trig | pitch<<8 | start<<16 | filter<<24 of the current pattern
#define NCHAIN 128 // entries of the pattern chain
int seq_chain_get(int i, u8 e[6]); /* UI: number of entries; e = patterns of the 5 parts, bars */ int seq_punch_get(int step); /* UI: effect recorded at a step of the current PADS pattern */
int seq_pending(int part);                         // UI: pattern waiting for the bar, or the current one
// seq_save: 0 = saved. seq_load: 0 = loaded; -1 cannot read, -2 damaged or another version; the song in memory then stays as it was.
