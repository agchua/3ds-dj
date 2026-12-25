#include "front.h"
#include <string.h>
#define MIN_ENV (6 << 8)                    // below 6 ADC steps (about 5 mV) mean deviation: silence

void front_rate(front_t *f, uint32_t rate) { if (rate) f->step = (uint32_t)((((uint64_t)BRX_RATE * 16) << 16) / rate); }
void front_init(front_t *f, uint32_t rate) { memset(f, 0, sizeof *f); f->mid = 2048 << 8; front_rate(f, rate); }

void front_run(front_t *f, brx_t *d, const uint16_t *s, int n) {
  for (int i = 0; i < n; i++, f->t += f->step) {
    int32_t y = s[i] - (f->mid >> 8), p = f->prev, a = y < 0 ? -y : y;
    f->mid += (y * 256 - (f->mid & 255)) >> 8;   // about 3 ms: longer than a byte, shorter than mains hum
    f->env += (a * 256 - f->env) >> 8;
    if ((y ^ p) < 0) f->cross = f->t - (uint64_t)f->step * (uint32_t)a / (uint32_t)(a + (p < 0 ? -p : p)); // straight line between two samples
    f->prev = y;
    int32_t h = f->env >> 10;                    // hysteresis: a quarter of the mean deviation
    if (f->high ? y < -h : y > h) {              // the crossing counts once the signal is clearly on the other side
      f->high = !f->high;
      if (f->env > MIN_ENV) brx_edge(d, (uint32_t)(f->cross >> 16));
    }
  }
  brx_time(d, (uint32_t)(f->t >> 16));
}
