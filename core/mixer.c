// Mixer: channel strips (trim, 3 band isolator, sweep filter), faders, crossfader, cue bus, limiter, output modes. Audio thread only.
// Levels: +-1 = full scale. P_VOL and P_CUEVOL: gain = v*v, 1 = 0 dB. P_CUEMIX: 0 = cue only, 1 = master only.
// Latency: 2 frames in every strip, LA (64) frames in mix_end; master, headphones and sync pulses are delayed alike.
#include "dj.h"
#define NS (CH_MASTER + 1)              // strips; CH_MASTER has one too (EQ and filter on the master bus, if the engine calls it)
#define LA 64                           // limiter look-ahead = length of its gain segments
#define NSEG (BLK / LA)
#define FSEG 32                         // the sweep filter recalculates its settings this often
#define FADE 160                        // fader ramp, 4.9 ms
#define PULSE 164                       // sync pulse, 5.0 ms
#define CEIL (32700.f / 32768.f)        // limiter threshold
typedef i32 __attribute__((may_alias)) i32a;

// One step of a trapezoidal state variable filter: v1 = band pass, v2 = low pass, high = x - k*v1 - v2
#define SVF(x, z1, z2, a1, a2, a3, v1, v2) \
  f32 v1##d = (x) - z2, v1 = a1 * z1 + a2 * v1##d, v2 = z2 + a2 * z1 + a3 * v1##d; z1 = v1 + v1 - z1; z2 = v2 + v2 - z2

typedef struct { f32 a1, a2, a3, k2; } xover_t;                 // k2 = 2*sqrt(2)
typedef struct { f32 z[2][4], lp[2], ap[2]; } split_t;
typedef struct { f32 g, k, m0, m1, m2; } sweep_t;               // out = m0*in + m1*band + m2*low
typedef struct {
  split_t a, b; f32 low1[2], c[2][2], f[2][2];                  // all filter memory, cleared together
  f32 band[3];                                                  // trim * EQ gains now
  f32 trim, eq[3], knob, s1, s2, k, kwas;                       // targets, filter knob and its smoothing
  sweep_t w;
} strip_t;
#define STATE_BYTES offsetof(strip_t, band)
typedef struct { f32 b[2][LA + BLK], req[NSEG + 1], g, pk[2]; int hold; } lim_t;

static strip_t S[NS];
static xover_t X[2];
static lim_t lim, hp;
static f32 M[2][BLK], cue[BLK], lo[2][BLK + 1], mid[2][BLK];
static f32 vol[NS], fnow[NS], cue_on[NS], cnow[NS], level[NCH];
static f32 xfade, xcurve, cuemix, cuevol, vnow, hcue, hmas, gmin, peak_l, peak_r;
static int mode, pulse_left; static u8 pulse_tail[LA], pulse_was;
static i16 mas[BLK * 2], hpo[BLK * 2], pul[BLK];

static f32 fbits(i32 i) { union { i32 i; f32 f; } u = { .i = i }; return u.f; }
static i32 peak_bits(const f32 *p, int n, int step) {           // largest magnitude, compared as integers: fast, and shows NaN and infinity
  const i32a *q = (const i32a *)p; i32 m = 0;
  for (int i = 0; i < n; i += step) { i32 a = q[i] & 0x7FFFFFFF; if (a > m) m = a; }
  return m;
}
static i32 settle(void *p, int n) {                              // filter memory after a block: largest magnitude as above, and everything under 1e-15 becomes 0,
  i32a *q = p; i32 m = 0;                                       // so that one silent side does not fade through subnormal numbers (a trap for every sample when the VFP does not flush them)
  for (int i = 0; i < n; i++) { i32 a = q[i] & 0x7FFFFFFF; if (a < 0x26901D7D) q[i] = 0; else if (a > m) m = a; }
  return m;
}
#define NOT_FINITE(bits) ((bits) >= 0x7F800000)
static f32 tan_hz(f32 hz) { f32 t = hz * (.5f / SR); return mx_sin(t) / mx_cos(t); }
static f32 taper(f32 v, f32 top_db) { return v <= .5f ? 4 * v * v : mx_db((v - .5f) * 2 * top_db); }

// ------------------------------------------------------------------ strip
// 4th order Linkwitz-Riley split of both channels. low + rest = second order all pass, so the magnitude is flat.
// The second stage works on the previous sample of the first: same delay for both outputs, and no long dependency chain for the VFP.
static void split(split_t *s, const xover_t *x, f32 *l, f32 *r, f32 *lowl, f32 *lowr) { // l, r: input, then the rest above the crossover
  f32 a1 = x->a1, a2 = x->a2, a3 = x->a3, k2 = x->k2;
  f32 p0 = s->z[0][0], p1 = s->z[0][1], p2 = s->z[0][2], p3 = s->z[0][3], q0 = s->z[1][0], q1 = s->z[1][1], q2 = s->z[1][2], q3 = s->z[1][3];
  f32 lpl = s->lp[0], lpr = s->lp[1], apl = s->ap[0], apr = s->ap[1];
  for (int i = 0; i < BLK; i++) {
    f32 xl = l[i], xr = r[i];
    SVF(lpl, p2, p3, a1, a2, a3, lb, ll); SVF(lpr, q2, q3, a1, a2, a3, rb, rl);
    lowl[i] = ll; lowr[i] = rl; l[i] = apl - ll; r[i] = apr - rl;
    SVF(xl, p0, p1, a1, a2, a3, lb1, ll1); SVF(xr, q0, q1, a1, a2, a3, rb1, rl1);
    lpl = ll1; lpr = rl1; apl = xl - k2 * lb1; apr = xr - k2 * rb1;
  }
  *s = (split_t){ { { p0, p1, p2, p3 }, { q0, q1, q2, q3 } }, { lpl, lpr }, { apl, apr } };
}
static void bands(strip_t *s, const f32 to[3], f32 *l, f32 *r) { // low through the all pass of the upper crossover, then the weighted sum
  const xover_t *x = &X[1]; f32 a1 = x->a1, a2 = x->a2, a3 = x->a3, k2 = x->k2;
  f32 p0 = s->c[0][0], p1 = s->c[0][1], q0 = s->c[1][0], q1 = s->c[1][1];
  f32 g0 = s->band[0], g1 = s->band[1], g2 = s->band[2], d0 = (to[0] - g0) * (1.f / BLK), d1 = (to[1] - g1) * (1.f / BLK), d2 = (to[2] - g2) * (1.f / BLK);
  for (int i = 0; i < BLK; i++) {
    f32 xl = lo[0][i], xr = lo[1][i];
    SVF(xl, p0, p1, a1, a2, a3, lb, ll); SVF(xr, q0, q1, a1, a2, a3, rb, rl); (void)ll; (void)rl;
    l[i] = g0 * (xl - k2 * lb) + g1 * mid[0][i] + g2 * l[i];
    r[i] = g0 * (xr - k2 * rb) + g1 * mid[1][i] + g2 * r[i];
    g0 += d0; g1 += d1; g2 += d2;
  }
  s->c[0][0] = p0; s->c[0][1] = p1; s->c[1][0] = q0; s->c[1][1] = q1;
  for (int j = 0; j < 3; j++) s->band[j] = to[j];               // exact: a killed band is really zero
}
static sweep_t sweep_at(f32 knob, f32 k) {                      // knob -> filter. Dry in the middle, blends in, then sweeps
  f32 d = knob - .5f, a = d < 0 ? -d : d, w = mx_clamp((a - .015f) * 20, 0, 1), t = mx_clamp((a - .015f) * (1 / .485f), 0, 1);
  sweep_t o; f32 e = mx_clamp(t * 5, 0, 1);
  o.k = 1.4142f + (k - 1.4142f) * e;                            // no resonance bump at the inaudible ends
  o.g = tan_hz(d < 0 ? 15000 * mx_exp2(-7.6f * t) : 20 * mx_exp2(8.6f * t)); // low pass 15 kHz .. 77 Hz, high pass 20 Hz .. 7.8 kHz
  if (d < 0) { o.m0 = 1 - w; o.m1 = 0; o.m2 = w; } else { o.m0 = 1; o.m1 = -o.k * w; o.m2 = -w; }
  return o;
}
static inline __attribute__((always_inline)) void sweep_run(strip_t *s, const sweep_t *to, f32 *l, f32 *r, bool moving) {
  sweep_t w = s->w, d = { 0 }; const f32 n = 1.f / FSEG;
  f32 p0 = s->f[0][0], p1 = s->f[0][1], q0 = s->f[1][0], q1 = s->f[1][1], a1 = 1 / (1 + w.g * (w.g + w.k)), a2 = w.g * a1, a3 = w.g * a2;
  if (moving) d = (sweep_t){ (to->g - w.g) * n, (to->k - w.k) * n, (to->m0 - w.m0) * n, (to->m1 - w.m1) * n, (to->m2 - w.m2) * n };
  for (int i = 0; i < FSEG; i++) {
    if (moving) {                                               // one Newton step for a1 = 1/(1+g(g+k)); it can only come out too small = more damping, so always stable
      w.g += d.g; w.k += d.k; w.m0 += d.m0; w.m1 += d.m1; w.m2 += d.m2;
      a1 = a1 * (2 - a1 * (1 + w.g * (w.g + w.k))); a2 = w.g * a1; a3 = w.g * a2;
    }
    f32 xl = l[i], xr = r[i];
    SVF(xl, p0, p1, a1, a2, a3, lb, ll); SVF(xr, q0, q1, a1, a2, a3, rb, rl);
    l[i] = w.m0 * xl + w.m1 * lb + w.m2 * ll; r[i] = w.m0 * xr + w.m1 * rb + w.m2 * rl;
  }
  s->f[0][0] = p0; s->f[0][1] = p1; s->f[1][0] = q0; s->f[1][1] = q1;
  if (moving) s->w = *to;
}
static void sweep(strip_t *s, f32 *l, f32 *r) {
  for (int i = 0; i < BLK; i += FSEG) {
    f32 e = s->knob - s->s2, e1 = s->knob - s->s1; bool moving = e > 1e-4f || e < -1e-4f || e1 > 1e-4f || e1 < -1e-4f || s->k != s->kwas;
    if (moving) {
      s->s1 += e1 * .3f; s->s2 += (s->s1 - s->s2) * .3f;        // two poles of about 3 ms
      sweep_t to = sweep_at(s->s2, s->k); s->kwas = s->k; sweep_run(s, &to, l + i, r + i, true);
    } else if (s->w.m0 == 1 && s->w.m2 == 0) s->f[0][0] = s->f[0][1] = s->f[1][0] = s->f[1][1] = 0; // dry: nothing to do; the filter blends in from zero later
    else sweep_run(s, &s->w, l + i, r + i, false);
  }
}
void mix_strip(int ch, f32 *l, f32 *r) {
  if (ch < 0 || ch >= NS) return;
  strip_t *s = &S[ch]; f32 to[3] = { s->trim * s->eq[0], s->trim * s->eq[1], s->trim * s->eq[2] };
  const i32a *il = (const i32a *)l, *ir = (const i32a *)r; int i = 0;
  while (i < BLK && !((il[i] | ir[i]) & 0x7FFFFFFF)) i++;
  if (i == BLK && peak_bits((f32 *)s, STATE_BYTES / 4, 1) < 0x358637BD /* 1e-6 */) { // silence in, tail finished: free
    memset(s, 0, STATE_BYTES); memcpy(s->band, to, sizeof to); s->s1 = s->s2 = s->knob; s->kwas = s->k; s->w = sweep_at(s->knob, s->k); return;
  }
  split(&s->a, &X[0], l, r, lo[0] + 1, lo[1] + 1);              // the low band waits one frame for the second split
  for (int c = 0; c < 2; c++) { lo[c][0] = s->low1[c]; s->low1[c] = lo[c][BLK]; }
  split(&s->b, &X[1], l, r, mid[0], mid[1]);
  bands(s, to, l, r);
  sweep(s, l, r);
  if (NOT_FINITE(settle(s, STATE_BYTES / 4))) { memset(s, 0, STATE_BYTES); memset(l, 0, BLK * 4); memset(r, 0, BLK * 4); } // recover from a bad input
}

// ------------------------------------------------------------------ parameters and faders
void mix_param(int ch, int p, f32 v) {
  if (!(v > 0)) v = 0; else if (v > 1) v = 1;
  if (ch == CH_MASTER) switch (p) {
    case P_XFADE: xfade = v; return; case P_XCURVE: xcurve = v; return;
    case P_CUEMIX: cuemix = v; return; case P_CUEVOL: cuevol = v * v; return;
  }
  if (ch < 0 || ch >= NS) return;
  strip_t *s = &S[ch];
  switch (p) {
    case P_GAIN: s->trim = taper(v, 12); break;
    case P_LOW: case P_MID: case P_HIGH: s->eq[p - P_LOW] = taper(v, 6); break;
    case P_FILTER: s->knob = v; break;
    case P_RESO: s->k = 1.3f - 1.1f * v; break;                 // sweep filter resonance; start value 0.6
    case P_VOL: vol[ch] = v * v; break;
    case P_CUE: cue_on[ch] = v >= .5f; break;
  }
}
static f32 xf_gain(f32 x) {                                     // x = distance from the own side. Curve 0: constant power over the full travel; 1: open until the last 4 %
  f32 w = 1 - .96f * xcurve, u = (x - (1 - w)) / (w - .01f * xcurve);
  return u <= 0 ? 1 : u >= 1 ? 0 : mx_cos(u * .25f);
}
f32 mix_fader(int ch) {
  if (ch < 0 || ch >= NS) return 1;
  return ch == CH_A ? vol[ch] * xf_gain(xfade) : ch == CH_B ? vol[ch] * xf_gain(1 - xfade) : vol[ch];
}
void mix_init(void) {
  static const f32 hz[2] = { 220, 3800 };                       // far enough apart that a killed mid is below -40 dB
  for (int i = 0; i < 2; i++) { f32 g = tan_hz(hz[i]), k = 1.41421356f, a = 1 / (1 + g * (g + k)); X[i] = (xover_t){ a, g * a, g * g * a, 2 * k }; }
  memset(S, 0, sizeof S); memset(&lim, 0, sizeof lim); memset(&hp, 0, sizeof hp); memset(level, 0, sizeof level); memset(cnow, 0, sizeof cnow); memset(cue_on, 0, sizeof cue_on);
  for (int i = 0; i < NS; i++) {
    strip_t *s = &S[i]; s->trim = s->eq[0] = s->eq[1] = s->eq[2] = s->band[0] = s->band[1] = s->band[2] = vol[i] = 1;
    s->knob = s->s1 = s->s2 = .5f; s->k = s->kwas = 1.3f - 1.1f * .6f; s->w = sweep_at(.5f, s->k);
  }
  xfade = .5f; xcurve = 0; cuemix = 0; cuevol = .64f; vnow = 1; hcue = hmas = peak_l = peak_r = 0; gmin = 1; mode = -1; pulse_left = 0; pulse_was = 0; memset(pulse_tail, 0, LA);
  for (int i = 0; i < NS; i++) fnow[i] = mix_fader(i);
  for (int i = 0; i <= NSEG; i++) lim.req[i] = hp.req[i] = 1;
  lim.g = hp.g = 1; mix_begin();
}

// ------------------------------------------------------------------ buses
static void meter(int ch, f32 pk) { f32 d = level[ch] * .97f; level[ch] = pk > d ? pk : d < 1e-6f ? 0 : d; } // linear peak, falls 34 dB a second
void mix_begin(void) { memset(M, 0, sizeof M); memset(cue, 0, sizeof cue); }
void mix_add(int ch, const f32 *l, const f32 *r) {              // CH_MASTER and above: straight in at unity (effect returns)
  if (ch < 0 || ch >= NCH) return;
  i32 a = peak_bits(l, BLK, 2), b = peak_bits(r, BLK, 2); if (b > a) a = b;
  if (NOT_FINITE(a)) return;
  if (ch != CH_MASTER) meter(ch, fbits(a));
  f32 g = 1, to = 1; if (ch < CH_MASTER) { g = fnow[ch]; to = fnow[ch] = mix_fader(ch); }
  if (g != 0 || to != 0) {
    f32 d = (to - g) * (1.f / FADE); int i = 0;
    for (; i < FADE; i++) { M[0][i] += l[i] * g; M[1][i] += r[i] * g; g += d; }
    for (; i < BLK; i++) { M[0][i] += l[i] * to; M[1][i] += r[i] * to; }
  }
  if (ch >= CH_MASTER || (cnow[ch] == 0 && cue_on[ch] == 0)) return;
  g = cnow[ch] * .5f; f32 d = (cue_on[ch] - cnow[ch]) * (.5f / BLK); cnow[ch] = cue_on[ch];
  for (int i = 0; i < BLK; i++) { cue[i] += (l[i] + r[i]) * g; g += d; }
}
void mix_bus(f32 **l, f32 **r) { *l = M[0]; *r = M[1]; }

// ------------------------------------------------------------------ limiter
// The gain is a chain of straight lines, LA frames each. A segment with peak p may use at most CEIL/p, so both ends of its line stay below that:
// each corner is the minimum of the needs on its two sides. The need of the next segment is known LA frames early, hence a 2 ms attack without overshoot.
static void lim_shift(lim_t *m) { for (int c = 0; c < 2; c++) memcpy(m->b[c], m->b[c] + BLK, LA * 4); } // then the caller fills b[c][LA..]
static f32 lim_run(lim_t *m, int nc, i16 *out) {                // interleaved stereo out (mono: left only); returns the smallest gain
  f32 low = 1; m->req[0] = m->req[NSEG]; m->pk[0] = m->pk[1] = 0;
  for (int j = 0; j < NSEG; j++) {
    f32 p = 0;
    for (int c = 0; c < nc; c++) {
      f32 *q = m->b[c] + LA + j * LA; i32 b = peak_bits(q, LA, 1);
      if (NOT_FINITE(b)) { memset(q, 0, LA * 4); b = 0; }
      f32 v = fbits(b); if (v > p) p = v; if (v > m->pk[c]) m->pk[c] = v;
    }
    m->req[j + 1] = p > CEIL ? CEIL / p : 1;
  }
  for (int j = 0; j < NSEG; j++) {
    f32 g = m->g, need = m->req[j] < m->req[j + 1] ? m->req[j] : m->req[j + 1], to = g;
    if (need <= g * 1.03f && need < 1) m->hold = 8;             // hold 16 ms after a peak: bass does not wobble the gain
    else if (m->hold) m->hold--; else to = g > .9999f ? 1 : g + (1 - g) * .02f; // release, 100 ms
    if (need < to) to = need;
    f32 d = (to - g) * (32768.f / LA); m->g = to; if (to < low) low = to;
    g *= 32768.f;
    const f32 *l = m->b[0] + j * LA, *r = m->b[1] + j * LA; i16 *o = out + j * LA * 2;
    for (int i = 0; i < LA; i++, g += d) {                      // offset makes the truncation round to nearest
      o[2 * i] = (i16)mx_iclamp((i32)(l[i] * g + 32768.5f) - 32768, -32768, 32767);
      if (nc == 2) o[2 * i + 1] = (i16)mx_iclamp((i32)(r[i] * g + 32768.5f) - 32768, -32768, 32767);
    }
  }
  return low;
}

// ------------------------------------------------------------------ output
static void pulses(const u8 *flag) {                            // a rising flag starts a 5 ms pulse, so single flags and held flags both work
  for (int i = 0; i < BLK; i++) {
    u8 f = i < LA ? pulse_tail[i] : flag ? flag[i - LA] : 0;
    if (f && !pulse_was) pulse_left = PULSE;
    pulse_was = f; pul[i] = pulse_left > 0 ? 32767 : 0; if (pulse_left > 0) pulse_left--;
  }
  if (flag) memcpy(pulse_tail, flag + BLK - LA, LA); else memset(pulse_tail, 0, LA);
}
static void route(int m, i16 *o) {
  if (m == OUT_MIDI) { for (int i = 0; i < BLK; i++) { o[2 * i] = (i16)((mas[2 * i] + mas[2 * i + 1]) >> 1); o[2 * i + 1] = 0; } return; } // midi_render fills the right side afterwards
  if (m != OUT_SPLIT_CUE && m != OUT_SYNC) { memcpy(o, mas, sizeof mas); return; }
  const i16 *r = m == OUT_SYNC ? pul : hpo; int step = m == OUT_SYNC ? 1 : 2;
  for (int i = 0; i < BLK; i++) { o[2 * i] = (i16)((mas[2 * i] + mas[2 * i + 1]) >> 1); o[2 * i + 1] = r[i * step]; }
}
void mix_end(i16 *lr, int outmode, const u8 *sync_pulse, i16 *master_lr) {
  int was = mode < 0 ? outmode : mode; mode = outmode;
  // headphones: cue and master before the master volume, mono, with their own limiter
  f32 gm = hmas, gc = hcue, tm = cuemix * cuevol * .5f, tc = (1 - cuemix) * cuevol; hmas = tm; hcue = tc;
  if (outmode == OUT_SPLIT_CUE || was == OUT_SPLIT_CUE) {
    if (was != OUT_SPLIT_CUE) { memset(hp.b, 0, sizeof hp.b); hp.req[NSEG] = hp.g = 1; hp.hold = 0; }
    lim_shift(&hp); f32 dm = (tm - gm) * (1.f / BLK), dc = (tc - gc) * (1.f / BLK), *b = hp.b[0] + LA;
    for (int i = 0; i < BLK; i++) { b[i] = cue[i] * gc + (M[0][i] + M[1][i]) * gm; gc += dc; gm += dm; }
    lim_run(&hp, 1, hpo);
  }
  if (outmode == OUT_SYNC || was == OUT_SYNC) { if (was != OUT_SYNC) { pulse_left = 0; pulse_was = 0; memset(pulse_tail, 0, LA); } pulses(sync_pulse); }
  // master
  lim_shift(&lim); f32 g = vnow, d = (vol[CH_MASTER] - g) * (1.f / BLK), *l = lim.b[0] + LA, *r = lim.b[1] + LA; vnow = vol[CH_MASTER];
  for (int i = 0; i < BLK; i++) { l[i] = M[0][i] * g; r[i] = M[1][i] * g; g += d; }
  gmin = lim_run(&lim, 2, mas);
  meter(CH_MASTER, lim.pk[0] > lim.pk[1] ? lim.pk[0] : lim.pk[1]);
  peak_l *= .97f; peak_r *= .97f; if (lim.pk[0] > peak_l) peak_l = lim.pk[0]; if (lim.pk[1] > peak_r) peak_r = lim.pk[1];
  route(outmode, lr);
  if (was != outmode) {                                         // crossfade from the old output mode over one block
    static i16 old[BLK * 2]; route(was, old);
    for (int i = 0; i < BLK * 2; i++) lr[i] = (i16)(old[i] + (((lr[i] - old[i]) * (i >> 1)) >> 8));
  }
  if (master_lr) memcpy(master_lr, mas, sizeof mas);
}
f32 mix_level(int ch) { return ch >= 0 && ch < NCH ? level[ch] : 0; } // linear peak after the strip, before the fader; CH_MASTER: after the master volume
void mix_peaks(f32 *l, f32 *r, f32 *limiter_gain) { *l = peak_l; *r = peak_r; *limiter_gain = gmin; } // peaks BEFORE the limiter: above 1 = it works
