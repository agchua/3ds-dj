// ADC samples at any rate -> edges for the decoder. decode.c has its own front end for 250000 samples per second;
// the ESP32-C3 only reaches 83333, so this one tells brx_edge() the time of each edge instead.
#pragma once
#include "decode.h"
#ifdef __cplusplus
extern "C" {
#endif
typedef struct {
  int32_t mid, env, prev; bool high;   // running mean and mean deviation (both << 8), last sample minus mean, output level
  uint64_t t, cross; uint32_t step;    // time of the current sample, last crossing of the mean, time per sample: 1/65536 of a brx_edge unit
} front_t;
void front_init(front_t *f, uint32_t rate);
void front_rate(front_t *f, uint32_t rate);  // true samples per second, may change at any time
void front_run(front_t *f, brx_t *d, const uint16_t *s, int n);  // 12-bit samples
static inline int front_level(const front_t *f) { return f->env >> 8; } // mean deviation in ADC steps
#ifdef __cplusplus
}
#endif
