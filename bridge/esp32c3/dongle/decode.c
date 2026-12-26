// Data signal to MIDI: threshold with automatic level, edge timing, biphase decoder, message filter. See core/midi.c for the line code.
#include "decode.h"
#include <string.h>

enum { IDLE, SYNC, DATA };
#define LOCK 64                             // this many good intervals in a row before bytes count (4 ms)
#define LOST (BRX_RATE / 50 * 16)           // no good interval for 20 ms: cable out or player closed
#define MIN_ENV (3 << 8)                    // below about 3 ADC steps (2.4 mV) mean deviation: silence

void brx_init(brx_t *d) { memset(d, 0, sizeof *d); d->period = BRX_T0 << 8; d->mid = 2048 << 8; d->prev = 2048; }

// ------------------------------------------------------------------ output
static void put(brx_t *d, const uint8_t *b, int n) {
  if ((uint16_t)(d->tx_w - d->tx_r) + n > (int)sizeof d->tx) return; // cannot happen on a line four times slower than MIDI
  while (n--) d->tx[d->tx_w++ % sizeof d->tx] = *b++;
}
int brx_get(brx_t *d) {
  if (d->rt_r != d->rt_w) return d->rt[d->rt_r++ % sizeof d->rt];
  if (d->tx_r != d->tx_w) return d->tx[d->tx_r++ % sizeof d->tx];
  return -1;
}

// ------------------------------------------------------------------ bytes to messages: only whole messages reach the synth
static void mark(uint16_t *m, int c, bool on) { *m = (uint16_t)(on ? *m | 1u << c : *m & ~(1u << c)); }
static void message(brx_t *d) {
  uint8_t b[7] = { d->status, d->dat[0], d->dat[1], d->dat[2], d->dat[3], d->dat[4], 0xF7 }; int c = b[0] & 15, k = b[0] >> 4; uint32_t bit = 1u << (b[1] & 31);
  if (k == 9 && b[2]) d->held[c][b[1] >> 5] |= bit; else if (k == 9 || k == 8) d->held[c][b[1] >> 5] &= ~bit;
  else if (k == 14) mark(&d->bent, c, b[1] || b[2] != 64); else if (k == 11 && b[1] == 64) mark(&d->pedal, c, b[2]); else if (k == 11 && b[1] == 1) mark(&d->wheel, c, b[2]);
  put(d, b, b[0] == 0xF0 ? 7 : 1 + d->need); d->messages++; // the F7 of a voice parameter is added here
}
static void rt(brx_t *d, uint8_t b) {
  if (b == 0xF8) d->clocks++; else { d->clocks = 0; d->run = b != 0xFC; }
  if ((uint16_t)(d->rt_w - d->rt_r) < sizeof d->rt) d->rt[d->rt_w++ % sizeof d->rt] = b;
}
static void bar_line(brx_t *d) {            // the next clock is the first of a bar: 96 clocks since the last one, or some got lost on the way
  uint32_t miss = (96 - d->clocks % 96) % 96;
  if (d->run && miss <= 12) { while (miss--) rt(d, 0xF8); d->clocks = 0; }
  else rt(d, 0xFA);                         // the start got lost, or the synth or this bridge came in late
}
static void midi_in(brx_t *d, uint8_t b) {
  d->last = b; d->bytes++;
  if (b == 0xFD) { bar_line(d); return; }   // the two private bytes of core/midi.c
  if (b == 0xF9) { if (d->run) rt(d, 0xFC); return; }
  if (b >= 0xF8) { rt(d, b); return; }
  if (b & 0x80) {
    d->status = b; d->got = 0; int k = b >> 4;
    d->need = k == 15 ? (b == 0xF0 ? 5 /*43 10 pp qq vv: one voice parameter*/ : b == 0xF2 ? 2 : b == 0xF1 || b == 0xF3 ? 1 : 0) : k == 12 || k == 13 ? 1 : 2;
    if (!d->need) d->status = 0;
    return;
  }
  if (!d->status) return;                   // data after an error or an unknown status
  d->dat[d->got++] = b;
  if (d->got == d->need) { message(d); d->got = 0; if (d->status >= 0xF0) d->status = 0; }
}
static void bad(brx_t *d) { if (d->quality >= LOCK) d->errors++; d->status = 0; } // the rest of the message is dropped too
static void lost(brx_t *d) {                // cable out: silence every note the synth still holds, and stop its sequencer
  d->carrier = false; d->quality = 0; d->status = 0; d->st = IDLE;
  for (int c = 0; c < 16; c++) {
    bool any = false;
    for (int n = 0; n < 128; n++) if (d->held[c][n >> 5] >> (n & 31) & 1) { uint8_t b[3] = { (uint8_t)(0x90 | c), (uint8_t)n, 0 }; put(d, b, 3); any = true; }
    if (any) { uint8_t b[3] = { (uint8_t)(0xB0 | c), 123, 0 }; put(d, b, 3); }
    if (d->pedal >> c & 1) { uint8_t b[3] = { (uint8_t)(0xB0 | c), 64, 0 }; put(d, b, 3); }
    if (d->wheel >> c & 1) { uint8_t b[3] = { (uint8_t)(0xB0 | c), 1, 0 }; put(d, b, 3); }
    if (d->bent >> c & 1) { uint8_t b[3] = { (uint8_t)(0xE0 | c), 0, 64 }; put(d, b, 3); }
    memset(d->held[c], 0, sizeof d->held[c]);
  }
  d->bent = d->pedal = d->wheel = 0;
  rt(d, 0xFC);
}
void brx_time(brx_t *d, uint32_t t) { if (d->carrier && (int32_t)(t - d->t_valid) > (int32_t)LOST) lost(d); }

// ------------------------------------------------------------------ edges to bytes
void brx_edge(brx_t *d, uint32_t t) {
  brx_time(d, t);
  uint32_t dt = t - d->t_edge, T = d->period >> 8; d->t_edge = t;
  int k = dt < T + T / 2 ? 1 : dt < 2 * T + T / 2 ? 2 : dt < 3 * T + T / 2 ? 3 : 4;
  int32_t e = (int32_t)dt - k * (int32_t)T;
  if (k == 4 || e < -(int32_t)T * 7 / 16) { // not our signal
    bad(d); d->st = IDLE;
    d->quality = d->quality > 32 ? d->quality - 32 : 0; return;
  }
  if (d->quality < 128) d->quality++;
  if (d->quality >= LOCK) { d->t_valid = t; d->carrier = true; }
  if (e < (int32_t)T / 4 && e > -(int32_t)T / 4) { // follow the console's clock, at most 3 % away from nominal
    d->period += (uint32_t)(e * (k == 1 ? 2 : 1)); uint32_t lo = BRX_T0 * 248, hi = BRX_T0 * 264;
    if (d->period < lo) d->period = lo;
    if (d->period > hi) d->period = hi;
  }
  if (k == 3) { if (d->st != IDLE) bad(d); d->st = SYNC; return; }
  switch (d->st) {
  case IDLE: if (k != 1) bad(d); break;   // between bytes there are only short intervals; anything else may have been a byte
  case SYNC: if (k == 1) { d->st = DATA; d->nbit = d->half = 0; d->sh = 0; } else { bad(d); d->st = IDLE; } break;
  case DATA:
    if (k == 1 && !d->half) { d->half = 1; break; }
    if (k == 2 && d->half) { bad(d); d->st = IDLE; break; }
    d->half = 0; d->sh |= (uint16_t)((k == 1) << d->nbit);
    if (++d->nbit == 9) {
      d->st = IDLE; uint32_t v = d->sh; v ^= v >> 8; v ^= v >> 4; v ^= v >> 2; v ^= v >> 1;
      if (v & 1) bad(d); else if (d->quality >= LOCK) midi_in(d, (uint8_t)d->sh);
    }
  }
}

// ------------------------------------------------------------------ ADC samples to edges
void brx_adc(brx_t *d, const uint16_t *s, int n) {
  int32_t mid = d->mid, env = d->env, prev = d->prev; bool high = d->high; uint32_t c = d->n;
  for (int i = 0; i < n; i++, c++) {
    int32_t x = s[i], m = mid >> 8, y = x - m;
    mid += (y * 256 - (mid & 255)) >> 9;    // about 2 ms: longer than a byte, shorter than mains hum
    env += ((y < 0 ? -y : y) * 256 - env) >> 9;
    int32_t h = env >> 10;                  // hysteresis: a quarter of the mean deviation
    if (high ? y < -h : y > h) {
      high = !high;
      if (env > MIN_ENV) {                  // when did it cross the middle? straight line between two samples
        int32_t dy = x - prev, f = dy ? (y * 16) / dy : 0; if (f < 0) f = 0; if (f > 24) f = 24;
        brx_edge(d, c * 16 - (uint32_t)f);
      }
    }
    prev = x;
  }
  d->mid = mid; d->env = env; d->prev = prev; d->high = high; d->n = c;
  brx_time(d, c * 16);
}
