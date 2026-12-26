// The console and the cable: core/midi.c -> output filter, coupling capacitor, bias, noise -> samples of the C3's ADC.
#include "../../../core/dj.h"
#include "sim.h"
#include <math.h>
#include <string.h>
#define TAPS 32
sim_t sim;
static i16 lr[BLK * 2]; static int pos; static float hist[TAPS]; static int hp; static double in_t, out_t, h1, x1, h2, x2, beat; static u32 rnd = 1;
void sim_reset(void) { memset(hist, 0, sizeof hist); pos = 0; hp = 0; in_t = out_t = h1 = x1 = h2 = x2 = beat = 0; rnd = 1; sim.samples = 0;
  sim = (sim_t){ .peak = .4, .lp = 14000, .noise = 8, .rate = 83333, .bpm = 120, .cable = 1 }; midi_init(); }
static void console_sample(void) {
  if (!pos) { double bpf = sim.bpm / 60 / SR; midi_run(beat, bpf, BLK, sim.run); if (sim.run) beat += bpf * BLK; memset(lr, 0, sizeof lr); if (sim.cable) midi_render(lr, BLK); if (sim.block) sim.block(); }
  hist[hp++ % TAPS] = (float)lr[2 * pos + 1] / 32768.f; pos = (pos + 1) % BLK; in_t += 1;
}
unsigned short sim_adc(void) {
  while (out_t >= in_t) console_sample();
  double a = 2 * sim.lp / SR, v = 0; static double kern_lp; static float kern[256][TAPS]; // band-limited output of the console, cut at lp
  if (kern_lp != sim.lp) { kern_lp = sim.lp; for (int p = 0; p < 256; p++) for (int i = 0; i < TAPS; i++) { double x = TAPS / 2 - 1 - i + (p + .5) / 256, w = .5 + .5 * cos(M_PI * x / (TAPS / 2 + 1)); kern[p][i] = (float)(w * sin(M_PI * a * x) / (M_PI * x)); } }
  const float *k = kern[(int)((out_t - (in_t - 1)) * 256) & 255]; for (int i = 0; i < TAPS; i++) v += (double)(hist[(hp + i) % TAPS] * k[i]);
  out_t += (double)SR / sim.rate * (1 + sim.ppm * 1e-6); sim.samples++;
  v *= sim.peak * (sim.invert ? -1 : 1);
  h1 = (1 - 2 * M_PI * 20 / sim.rate) * (h1 + v - x1); x1 = v;       // the console's own output capacitor
  h2 = (1 - 2 * M_PI * 265 / sim.rate) * (h2 + h1 - x2); x2 = h1;    // 100 nF into 1k + (10k || 10k)
  double u_hum; float g = 0; for (int i = 0; i < 6; i++) g += mx_randf(&rnd);
  if (sim.hum > 0) { double w = 2 * M_PI * 60 * (double)sim.samples / sim.rate; u_hum = sim.hum * (sin(w) + .3 * sin(3 * w) + .1 * sin(25 * w)); } else u_hum = 0;
  double u = (1.65 + u_hum + h2 * 5 / 6 + .004 * sin(2 * M_PI * 60 * (double)sim.samples / sim.rate)) / 2.9 * 4096 + sim.noise * g * .7071;
  return (unsigned short)(u < 0 ? 0 : u > 4095 ? 4095 : u);
}
void sim_note(int part, int note, float vel) { midi_note(part, note, vel, 0); }
void sim_ext(int ch, int kind, int d1, int d2) { midi_ext(ch, kind, d1, d2); }
void sim_route(int part, int ch) { midi_route(part, ch); }
