// Punch-in effects: held with a finger, or recorded into a pattern (seq.c). They work on what the instruments played in the last two seconds:
// the ring keeps it, every effect is a way of reading the ring. Position in the ring: 16.16 fixed point, wraps by itself.
#include "dj.h"
#define RN 65536u                    // frames, 2 s
#define XF 128                       // frames of crossfade when the reading position jumps or the effect changes
typedef struct { u32 pos; i32 inc; i32 left; } head_t;                              // left: frames until this head jumps
typedef struct { u8 fx, n; u32 s, L; f32 dry; head_t h[2]; u32 life; } cfg_t;        // s: where the loop starts, L: its length; life: frames of a grain (n = 2 heads, half a life apart)
static f32 *ring; static u32 w; static cfg_t cur, old; static int xf; static struct { int fx, at; } want; static bool due, edged; static u32 edge_s; // edged: a step has begun at edge_s and the stutter has to take it up
static f32 ob[4][BLK];

void punch_init(void) { if (!ring) ring = arena_alloc(RN * 4 * sizeof *ring, 32); if (ring) memset(ring, 0, RN * 4 * sizeof *ring); w = 0; memset(&cur, 0, sizeof cur); xf = 0; due = edged = false; }
void punch_set(int fx, int offset) { want.fx = fx; want.at = mx_iclamp(offset, 0, BLK - 1); due = true; }

static void grains(cfg_t *c, u32 now, f32 rate, u32 span, f32 dry) { // two heads that run faster or slower than the music and start over when they are span frames off
  c->n = 2; c->dry = dry; c->life = (u32)((f32)span / (rate > 1 ? rate - 1 : 1 - rate)) & ~1u; u32 far = rate > 1 ? span : 0;
  for (int i = 0; i < 2; i++) { u32 done = i ? c->life / 2 : 0; c->h[i].inc = (i32)(rate * 65536); c->h[i].left = (i32)(c->life - done); c->h[i].pos = ((now - far) << 16) + done * (u32)(c->h[i].inc - 65536); }
}
static cfg_t begin(int fx, u32 now, u32 age, u32 beat_age, f32 step) { // age: frames since the last step began
  cfg_t c = { .fx = (u8)fx, .n = 1, .s = now - age }; c.h[0].inc = 65536; c.h[0].pos = now << 16; c.h[0].left = 1 << 30; f32 beat = step * 4;
  switch (fx) {
    case PU_LOOP16: c.L = (u32)step; break; case PU_LOOP12: c.L = (u32)(beat / 3); break; case PU_LOOP32: c.L = (u32)(step / 2); break; case PU_LOOP64: case PU_STUT4: c.L = (u32)(step / 4); break; case PU_STUT3: c.L = (u32)(step / 3); break;
    case PU_UNISON: grains(&c, now, 1.007f, 900, 0.75f); return c;
    case PU_UNILOW: grains(&c, now, 0.5f, 1800, 0.75f); return c;
    case PU_OCTUP: grains(&c, now, 2, 1800, 0); return c;
    case PU_OCTDOWN: grains(&c, now, 0.5f, 1800, 0); return c;
    case PU_REVERSE: c.L = (u32)(beat > 30000 ? beat / 2 : beat); c.h[0].inc = -65536; c.h[0].left = (i32)(beat_age < c.L ? c.L - beat_age : c.L); return c;
    case PU_SCRATCH: case PU_SCRFAST: c.L = (u32)(fx == PU_SCRATCH ? (beat > 30000 ? beat / 2 : beat) : beat / 2); c.h[0].left = (i32)c.L; return c;
    default: c.fx = 0; return c;
  }
  if (c.L < 2 * XF) c.L = 2 * XF;
  u32 in = age % c.L; c.h[0].pos = (c.s + in) << 16; c.h[0].left = (i32)(c.L - in); return c;
}
static void jump(cfg_t *c, u32 now) { // the head has run through, perhaps a little further because a crossfade had to end first
  bool here = c->fx == PU_REVERSE || c->fx == PU_SCRATCH || c->fx == PU_SCRFAST; u32 over = (u32)-c->h[0].left; if (over >= c->L) over = 0;
  c->h[0].left = (i32)(c->L - over); c->h[0].pos = (here ? now : c->s + over) << 16;
}
static void read(const cfg_t *c, int hd, u32 n, f32 (*o)[BLK], int at, f32 g, f32 dg) { // adds n frames
  u32 p = c->h[hd].pos; const i32 inc = c->h[hd].inc;
  if (inc == 65536 && !(p & 0xFFFF)) { for (u32 i = 0; i < n; i++, p += 65536, g += dg) { const f32 *x = ring + (p >> 16) * 4; o[0][at + i] += x[0] * g; o[1][at + i] += x[1] * g; o[2][at + i] += x[2] * g; o[3][at + i] += x[3] * g; } return; }
  for (u32 i = 0; i < n; i++, p += (u32)inc, g += dg) { const f32 *x = ring + (p >> 16) * 4, *y = ring + (((p >> 16) + 1) & (RN - 1)) * 4; f32 b = (f32)(p & 0xFFFF) * (1 / 65536.0f) * g, a = g - b; for (int k = 0; k < 4; k++) o[k][at + i] += x[k] * a + y[k] * b; }
}
// Reads n frames of configuration c, whose first frame is `now` in the ring. g, dg: crossfade gain.
static void run(cfg_t *c, u32 now, int n, f32 (*o)[BLK], int at, f32 g, f32 dg) {
  if (!c->fx) { c->h[0].pos = now << 16; c->h[0].inc = 65536; read(c, 0, (u32)n, o, at, g, dg); return; } // no effect: what is played right now
  if (c->n == 2) {
    if (c->dry > 0) { cfg_t d = { 0 }; d.h[0].pos = now << 16; d.h[0].inc = 65536; read(&d, 0, (u32)n, o, at, g * c->dry, dg * c->dry); }
    f32 half = (f32)(c->life / 2), wet = c->dry > 0 ? 0.6f : 1;
    for (int i = 0; i < 2; i++) for (int k = 0; k < n;) { head_t *h = &c->h[i]; i32 mid = (i32)(c->life / 2); int m = n - k; if (h->left > mid) { if (m > h->left - mid) m = h->left - mid; } else if (m > h->left) m = h->left;
        f32 t = h->left > mid ? (f32)((i32)c->life - h->left) / half : (f32)h->left / half, dt = (h->left > mid ? 1 : -1) / half, g0 = g + dg * (f32)k; // triangle: both heads together are always 1
        read(c, i, (u32)m, o, at + k, g0 * t * wet, (dg * t + g0 * dt) * wet); h->pos += (u32)m * (u32)h->inc; h->left -= m; k += m;
        if (h->left <= 0) { h->left = (i32)c->life; h->pos = (now + (u32)k - (h->inc > 65536 ? (u32)((f32)c->life * ((f32)h->inc * (1 / 65536.0f) - 1)) : 0)) << 16; } }
    return;
  }
  bool scr = c->fx == PU_SCRATCH || c->fx == PU_SCRFAST;
  for (int k = 0; k < n;) { int m = n - k; if (scr) { if (m > 32) m = 32; f32 ph = 1 - (f32)c->h[0].left / (f32)c->L; c->h[0].inc = (i32)(-131072.0f * mx_sin(ph * 6.2831853f)); } // back and forth once per beat, ends where it began
    read(c, 0, (u32)m, o, at + k, g + dg * (f32)k, dg); c->h[0].pos += (u32)m * (u32)c->h[0].inc; c->h[0].left -= m; k += m; }
}
static void swap(cfg_t next) { old = cur; cur = next; xf = XF; }
void punch_run(f32 *sl, f32 *sr, f32 *pl, f32 *pr, double beat, double bpf) {
  if (!ring) return;
  { f32 *q = ring + (w & (RN - 1)) * 4; for (int i = 0; i < BLK; i++, q += 4) { q[0] = sl[i]; q[1] = sr[i]; q[2] = pl[i]; q[3] = pr[i]; } }
  if (due && want.fx == cur.fx) due = false;
  if (!cur.fx && !due && !xf) { w += BLK; return; }
  memset(ob, 0, sizeof ob); f32 step = bpf > 1e-7 ? mx_clamp((f32)(0.25 / bpf), 800, 24000) : 4096;
  double sb = beat * 4, bb = beat; f32 fs = (f32)(sb - (double)(i32)sb), fb = (f32)(bb - (double)(i32)bb); if (fs < 0) fs += 1; if (fb < 0) fb += 1; // how far into the step and the beat
  int edge = bpf > 1e-7 ? (int)((1 - fs) * step + 0.5f) : BLK;                       // frame at which the next step begins
  for (int k = 0; k < BLK;) {
    u32 now = w + (u32)k; int n = BLK - k;
    if (due) { if (want.at <= k) { if (!xf) { u32 age = k >= edge ? (u32)(k - edge) : (u32)(fs * step) + (u32)k; due = false; swap(begin(want.fx, now, age, (u32)(fb * step * 4) + (u32)k, step)); edged = false; } } else n = want.at - k; }
    bool stut = cur.fx == PU_STUT4 || cur.fx == PU_STUT3; if (k == edge) edged = true, edge_s = now;
    if (edged && !xf) { edged = false; if (stut && cur.s != edge_s) { cfg_t c = cur; c.s = edge_s; c.h[0].pos = now << 16; c.h[0].left = (i32)(c.L - (now - edge_s)); swap(c); } }
    if (k < edge && n > edge - k) n = edge - k;
    if (cur.n == 1 && cur.fx) { int left = cur.h[0].left, to = k < edge ? edge - k : edge + (int)step - k; // frames to the next step: no jump just before it
      if (left <= 0 && !xf) { if (stut && to < 2 * XF) cur.h[0].left = left = to + XF; else { cfg_t c = cur; jump(&c, now); swap(c); left = cur.h[0].left; } } if (left > 0 && n > left) n = left; }
    if (xf) { if (n > xf) n = xf; f32 g = (f32)(XF - xf) * (1.0f / XF); run(&old, now, n, ob, k, 1 - g, -1.0f / XF); run(&cur, now, n, ob, k, g, 1.0f / XF); xf -= n; }
    else run(&cur, now, n, ob, k, 1, 0);
    k += n;
  }
  w += BLK; memcpy(sl, ob[0], sizeof ob[0]); memcpy(sr, ob[1], sizeof ob[1]); memcpy(pl, ob[2], sizeof ob[2]); memcpy(pr, ob[3], sizeof ob[3]);
}
