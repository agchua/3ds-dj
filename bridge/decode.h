// Receiver for the data signal of core/midi.c. Plain C, no SDK: the PC test runs the same file.
#pragma once
#include <stdint.h>
#include <stdbool.h>
#define BRX_RATE 250000u                    // ADC samples per second
#define BRX_HALF_US (2e6f / 32728)          // half cell of the line code: 2 samples of the console, 61.1 us
#define BRX_T0 ((uint32_t)(BRX_HALF_US * BRX_RATE * 16 / 1e6f + .5f)) // the same in 1/16 ADC sample, 244

typedef struct {
  // front end: ADC samples to edges
  int32_t mid, env, prev; bool high; uint32_t n;   // running mean and mean deviation (both << 8), last sample, output, sample count
  // edges to bytes
  uint32_t t_edge, t_valid, period; int quality; uint8_t st, nbit, half; uint16_t sh;
  // bytes to MIDI messages
  uint8_t status, need, got, dat[5]; uint32_t held[16][4]; uint16_t bent, pedal, wheel; bool carrier; // bent ...: channels that are not at rest
  bool run; uint32_t clocks;                       // the synth's sequencer runs; clocks since its start or the last bar line
  // output: clock and start/stop overtake everything else
  uint8_t rt[16], tx[1024]; uint16_t rt_r, rt_w, tx_r, tx_w;
  // counters
  uint32_t bytes, errors, messages; uint8_t last;
} brx_t;

void brx_init(brx_t *d);
void brx_adc(brx_t *d, const uint16_t *s, int n);  // 12-bit samples at BRX_RATE
void brx_edge(brx_t *d, uint32_t t);               // or: edges from any other source, time in 1/16 ADC sample (4 us / 16)
void brx_time(brx_t *d, uint32_t t);               // call now and then with the current time when using brx_edge: notices a lost signal
int  brx_get(brx_t *d);                            // next MIDI byte to send, -1 = none
