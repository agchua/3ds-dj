// Four synth parts: 0 poly analogue, 1 four operator FM, 2 acid bass, 3 drums. Everything per-sample is 32 bit integer (ARM11: 16x32
// multiply-add in one cycle, no float/int transfers); envelopes, pitch and coefficients are float, once per chunk of 16..64 frames.
// Levels: 1.0 = 2^27 (ONE). Oscillator phase: 2^32 = one cycle, read as signed it is the naive sawtooth; every wrap gets a 12 tap band-limited step.
// Knobs: 0.5 = the preset as designed, 0 and 1 = the ends of the range. P_VOL: gain v*v, 1 = 0 dB. P_GAIN: 0.5 = 0 dB, 1 = +12 dB.
// Notes: overlapping notes on the acid part and on mono presets slide; velocity above 0.7 is the acid accent. syn_render overwrites l and r.
#include "dj.h"
#define ONE (1 << 27)
#define CH 64                 // control chunk
#define EV 48
#define NV 6
#define TBL 16384             // noise and metal loops
#define W 6                   // half width of the band-limited step
#define AI static inline __attribute__((always_inline))
#define UNROLL _Pragma("GCC unroll 4")
#ifdef SYN_TEST // the host test counts every fixed point overflow and where it was
static int wraps, wrap_line; static inline i32 shl_(i32 a, int n, int line) { i32 r = (i32)((u32)a << n); if (r >> n != a) wraps++, wrap_line = line; return r; }
#define SHL(a, n) shl_(a, n, __LINE__)
#define LOW(w) ((i16)(w))
#else
#define SHL(a, n) ((i32)((u32)(a) << (n)))
#define LOW(w) (w) // the multiplier reads only the low half
#endif
#if defined(__arm__)
AI i32 mulwb(i32 a, i32 b) { i32 r; __asm__("smulwb %0,%1,%2" : "=r"(r) : "r"(a), "r"(b)); return r; }
AI i32 mulwt(i32 a, i32 b) { i32 r; __asm__("smulwt %0,%1,%2" : "=r"(r) : "r"(a), "r"(b)); return r; }
AI i32 mlawb(i32 c, i32 a, i32 b) { i32 r; __asm__("smlawb %0,%1,%2,%3" : "=r"(r) : "r"(a), "r"(b), "r"(c)); return r; }
AI i32 mmul(i32 a, i32 b) { i32 r; __asm__("smmul %0,%1,%2" : "=r"(r) : "r"(a), "r"(b)); return r; }
AI i32 sat29(i32 a) { i32 r; __asm__("ssat %0,#29,%1" : "=r"(r) : "r"(a)); return r; }
#else
AI i32 mulwb(i32 a, i32 b) {
#ifdef SYN_TEST
  if (b != (i16)b) wraps++, wrap_line = -1; // a gain that does not fit
#endif
  return (i32)(((i64)a * (i16)b) >> 16);
}
AI i32 mulwt(i32 a, i32 b) { return (i32)(((i64)a * (b >> 16)) >> 16); }
AI i32 mlawb(i32 c, i32 a, i32 b) {
#ifdef SYN_TEST
  i64 t = (i64)c + mulwb(a, b); if (t != (i32)t) wraps++, wrap_line = b;
#endif
  return (i32)((u32)c + (u32)mulwb(a, b));
}
AI i32 mmul(i32 a, i32 b) { return (i32)(((i64)a * b) >> 32); }
AI i32 sat29(i32 a) { return a > (1 << 28) - 1 ? (1 << 28) - 1 : a < -(1 << 28) ? -(1 << 28) : a; }
#endif
AI i32 sclip(i32 u) { u = sat29(u); i32 x = SHL(u, 3), c = mmul(mmul(x, x), u); return u - c - (c >> 2) - (c >> 4); } // u - u^3/12, flat at +-2
AI i32 top(f32 x) { return (i32)(mx_clamp(x, 0, 0.9999f) * 2147483648.0f); } // 0..1 to Q31
AI f32 minf(f32 a, f32 b) { return a < b ? a : b; }
AI f32 maxf(f32 a, f32 b) { return a > b ? a : b; }
AI f32 blend(f32 pre, f32 k) { return k < 0.5f ? pre * 2 * k : pre + (1 - pre) * (2 * k - 1); } // knob around a preset value
AI f32 span(f32 k, f32 oct) { return mx_exp2((k - 0.5f) * oct); }

static i32 SIN[512];          // high half: value at the middle of the cell, low half: slope across the cell
static i16 STEP[256][2 * W];  // band-limited minus ideal falling step, 65536 = whole jump
static f32 GT[242];           // g/(1+g) of a one pole over log2(Hz), 4..14 octaves, 24 per octave
static i16 *NOISE, *METAL;
static u32 seed = 1;
static i32 L[BLK], R[BLK], CB[BLK], ML[BLK], MR[BLK], B[CH], M[4][CH], MM[CH], CD[1024]; static u32 cw, clfo; static f32 cd0, cd1; static int cidle, cost_now;

// ------------------------------------------------------------------ parts, knobs, events
typedef struct { i16 note, off; f32 vel; } ev_t;
typedef struct { ev_t ev[EV]; int nev, patch, cn; f32 k[P_COUNT], t[P_COUNT]; bool move; f32 lock /*P_CUTOFF for a while, 0 = none, else 1 + value*/; f32 lfo; i32 rl, rr; f32 vol, level; i16 held[8]; int nheld; f32 co[14]; i32 f[4], h[2]; bool filt; f32 dg, dq; } part_t; // f h: filters over the whole part, filt: in use; dg dq: drive in and out, 0 = not set yet
static part_t P[NPART];
typedef struct { f32 v; u8 st; } env_t;   // st 0 off 1 attack 2 decay/sustain 3 release
AI f32 cof(f32 t, int n, f32 k) { return 1 - mx_exp2(-k * n / (maxf(t, 0.0005f) * SR)); } // share of the way done in n frames
#define CA(t, n) cof(t, n, 2.32f)
#define CR(t, n) cof(t, n, 4.33f)
AI f32 env(env_t *e, f32 a, f32 d, f32 s, f32 r) {
  if (e->st == 1) { e->v += (1.25f - e->v) * a; if (e->v >= 1) { e->v = 1; e->st = 2; } }
  else if (e->st == 2) { e->v += (s - e->v) * d; if (e->v < 1e-6f) e->v = 0; } // no denormal numbers
  else { e->v -= e->v * r; if (e->v < 1e-4f) { e->v = 0; if (e->st == 3) e->st = 0; } }
  return e->v;
}
AI f32 onepole(f32 oct) { f32 x = (mx_clamp(oct, 4, 13.85f) - 4) * 24; int i = (int)x; return GT[i] + (GT[i + 1] - GT[i]) * (x - i); }

// ------------------------------------------------------------------ oscillators
static void step_fix(i32 *b, int n, u32 ph, u32 inc, i32 g) { // add the band-limited residue of every wrap near frames 0..n-1
  f32 rec = 1.0f / (f32)inc; u32 q = 0x80000000u - (ph - W * inc); i32 i = (i32)((f32)q * rec); u64 tot = (u64)(u32)i * inc;
  while (tot < q) { tot += inc; i++; } while (tot >= (u64)q + inc) { tot -= inc; i--; }
  u32 o = (u32)(tot - q); i -= W;
  while (i < n + W) {
    int fr = (int)((f32)o * rec * 256); const i16 *s = STEP[fr > 255 ? 255 : fr]; int a = i - W, k = a < 0 ? -a : 0, e = a + 2 * W > n ? n - a : 2 * W;
    for (i32 *p = b + a + k; k < e; k++, p++) *p += s[k] * g;
    u32 m = (u32)((4294967296.0f - (f32)o) * rec); u64 t = (u64)m * inc + o;
    while (t < 0x100000000ull) { t += inc; m++; } while (t >= 0x100000000ull + inc) { t -= inc; m--; }
    o = (u32)t; i += (i32)m;
  }
}
static void saws(i32 *b, int n, u32 *ph, const u32 *inc, const i32 *g) { // two sawtooths; gain 4096 = +-ONE
  u32 p0 = ph[0], p1 = ph[1], i0 = inc[0], i1 = inc[1]; i32 g0 = g[0], g1 = g[1];
  if (g1) { UNROLL for (int i = 0; i < n; i++) { b[i] = mlawb(mlawb(b[i], (i32)p0, g0), (i32)p1, g1); p0 += i0; p1 += i1; } step_fix(b, n, ph[1], i1, g1); }
  else { UNROLL for (int i = 0; i < n; i++) { b[i] = mlawb(b[i], (i32)p0, g0); p0 += i0; } p1 += i1 * (u32)n; }
  if (g0) step_fix(b, n, ph[0], i0, g0);
  ph[0] = p0; ph[1] = p1;
}
static void para(i32 *b, int n, u32 *ph, u32 inc, i32 g) { // parabola sine (third harmonic -29 dB, no aliasing worth naming)
  u32 p = *ph; UNROLL for (int i = 0; i < n; i++) { i32 x = (i32)p; b[i] = mlawb(b[i], SHL(mmul(x, 0x7FFFFFFF - (x ^ (x >> 31))), 3), g); p += inc; } *ph = p;
}
// One oscillator of the analogue parts. wave: 0 sine, 0.33 twin detuned saws, 0.5 single saw, 0.6 square, 1 thin pulse.
static void osc(i32 *b, int n, u32 *ph, f32 inc, f32 wave, f32 det, f32 lvl) {
  f32 g = lvl * 4096, sw = minf(1, wave * 3), gb = wave < 0.42f ? 0.8f : wave < 0.5f ? (0.5f - wave) * 10 : wave < 0.58f ? (0.5f - wave) * 12.5f : -1;
  u32 in[2] = { (u32)(inc * (1 - det)), (u32)(inc * (1 + det)) }; u32 p0 = ph[0];
  if (gb < 0) { // second saw locked to the first at the pulse width; slews there without a jump
    in[0] = in[1] = (u32)inc; f32 pw = 0.5f - mx_clamp(wave - 0.6f, 0, 0.4f) * 1.1f; i32 lim = (i32)(in[0] >> 3), d = (i32)(ph[0] + (u32)(pw * 4294967296.0f) - ph[1]) / n;
    in[1] += (u32)mx_iclamp(d, -lim, lim);
  }
  if (sw < 0.99f) para(b, n, &p0, in[0], (i32)(g * (1 - sw)));
  i32 gg[2] = { (i32)(g * sw), (i32)(g * sw * gb) }; saws(b, n, ph, in, gg);
}
static u32 osc_lock(u32 ph, f32 wave) { return ph + (u32)((0.5f - mx_clamp(wave - 0.6f, 0, 0.4f) * 1.1f) * 4294967296.0f); }

// ------------------------------------------------------------------ filters and amplifiers
static void ladder(i32 *b, int n, i32 *s, i32 *c, const i32 *to) { // 4 pole zero-delay ladder; c = {G Q31, input Q31, feedback Q28}, ramped to `to`
  i32 G = c[0], N = c[1], K = c[2], dg = (to[0] - G) / n, dn = (to[1] - N) / n, dk = (to[2] - K) / n, a = s[0], e = s[1], f = s[2], h = s[3], v, y;
  for (int i = 0; i < n; i++) {
    G += dg; N += dn; K += dk;
    y = e + SHL(mulwt(a, G), 1); y = f + SHL(mulwt(y, G), 1); y = h + SHL(mulwt(y, G), 1);
    y = sclip(SHL(mulwt(b[i], N) - SHL(mulwt(y, K), 3), 1));
    v = SHL(mulwt(y - a, G), 1); y = v + a; a = y + v;
    v = SHL(mulwt(y - e, G), 1); y = v + e; e = y + v;
    v = SHL(mulwt(y - f, G), 1); y = v + f; f = y + v;
    v = SHL(mulwt(y - h, G), 1); y = v + h; h = y + v;
    b[i] = y;
  }
  s[0] = a; s[1] = e; s[2] = f; s[3] = h; c[0] = to[0]; c[1] = to[1]; c[2] = to[2];
}
static void ladder_set(i32 *to, f32 oct, f32 reso) { f32 G = onepole(oct), k = 4.25f * reso * (2 - reso), G2 = G * G, N = 1 / (1 + k * G2 * G2); to[0] = top(G); to[1] = top(N); to[2] = (i32)(k * N * (1 - G) * 268435456.0f); }
AI void svf(i32 *b, int n, i32 *s, f32 hz, f32 k, int mode) { // 2 pole zero-delay state variable: 0 low, 1 band, 2 high; two bits of headroom inside, metal at high cutoffs needs them
  f32 w = mx_clamp(hz, 20, 13500) * (0.5f / SR), g = mx_sin(w) / mx_cos(w); i32 gi = (i32)(g * 4096), a = (i32)((k + g) * 4096), d = (i32)(32767 / (1 + g * (k + g))), s1 = s[0], s2 = s[1];
  for (int i = 0; i < n; i++) {
    i32 h = SHL(mulwb((b[i] >> 2) - s2 - SHL(mulwb(s1, a), 4), d), 1), v = SHL(mulwb(h, gi), 4), p = v + s1; s1 = p + v; v = SHL(mulwb(p, gi), 4); i32 q = v + s2; s2 = q + v;
    b[i] = SHL(mode == 0 ? q : mode == 1 ? p : h, 2);
  }
  s[0] = s1; s[1] = s2;
}
static void svf_lp(i32 *b, int n, i32 *s, f32 hz, f32 k) { svf(b, n, s, hz, k, 0); }
static void svf_bp(i32 *b, int n, i32 *s, f32 hz, f32 k) { svf(b, n, s, hz, k, 1); }
static void svf_hp(i32 *b, int n, i32 *s, f32 hz, f32 k) { svf(b, n, s, hz, k, 2); }
static void part_lp(part_t *p, bool want, f32 hz, f32 k) { // stereo low pass over a whole part; starts on the signal, not on what was left in it
  if (want) { if (!p->filt) p->f[0] = p->f[2] = 0, p->f[1] = L[0] >> 2, p->f[3] = R[0] >> 2; svf_lp(L, BLK, p->f, hz, k); svf_lp(R, BLK, p->f + 2, hz, k); }
  p->filt = want;
}
static void part_drive(part_t *p, f32 g, f32 q) { // soft clip with gain g before and q after (both below 8), ramped over the block
  if (p->dg <= 0) p->dg = g, p->dq = q;
  i32 a = (i32)(p->dg * 268435456.0f), b = (i32)(p->dq * 268435456.0f), da = ((i32)(g * 268435456.0f) - a) / BLK, db = ((i32)(q * 268435456.0f) - b) / BLK; p->dg = g; p->dq = q;
  for (int i = 0; i < BLK; i++) { a += da; b += db; L[i] = SHL(mulwt(sclip(SHL(mulwt(sat29(L[i]), a), 4)), b), 4); R[i] = SHL(mulwt(sclip(SHL(mulwt(sat29(R[i]), a), 4)), b), 4); }
}
static void vca(const i32 *b, int n, int at, f32 a0, f32 a1, f32 pl, f32 pr, i32 *ll, i32 *lr) { // gain ramp, pan, add to the part; remembers its last output
  i32 a = top(a0), d = (top(a1) - a) / n, l = (i32)(mx_clamp(pl, 0, 0.99f) * 32767), r = (i32)(mx_clamp(pr, 0, 0.99f) * 32767), y = 0, *x = L + at, *z = R + at;
  UNROLL for (int i = 0; i < n; i++) { a += d; y = SHL(mulwt(b[i], a), 1); x[i] = mlawb(x[i], y, l); z[i] = mlawb(z[i], y, r); }
  *ll = mulwb(y, l); *lr = mulwb(y, r);
}

// ------------------------------------------------------------------ part 0: poly analogue
typedef struct { const char *name; f32 cut, res, env, a, d, s, r, fa, fd, fs, wave, det; i8 iv; f32 o2, sub, noise, lfo, hz; u8 dest; f32 glide, drive, penv; u8 mono; f32 cho, gain; } va_t; // times in seconds
enum { D_PITCH, D_CUT, D_PW, D_AMP };
static const va_t VA[] = { // cut res env | amp a d s r | filter a d s | wave det iv o2 sub noise | lfo hz dest | glide drive penv mono chorus gain
  { "Warm Brass",    .40f,.10f,.42f, .03f,.9f,.75f,.25f,  .06f,.7f,.45f, .34f,.22f,  0, 1,.15f,0,   .06f,5.0f,D_PITCH, 0,.20f,0,0, .35f,.85f },
  { "Super Saw",     .78f,.05f,.15f, .004f,1.0f,.9f,.30f, .01f,.5f,.4f,  .36f,.55f,  0, 1,.20f,0,   .03f,5.5f,D_PITCH, 0,.10f,0,0, .5f,.8f },
  { "Soft Strings",  .56f,.05f,.10f, .35f,1.0f,.9f,.90f,  .4f,1.0f,.7f,  .38f,.30f, 12,.6f,.10f,.01f,.12f,.45f,D_CUT, 0,.05f,0,0, 1,.95f },
  { "Glass Pad",     .42f,.35f,.30f, .7f,2.0f,.8f,1.6f,   1.2f,2.0f,.5f, .70f,.25f, 12,.5f,.20f,.02f,.35f,.22f,D_PW, 0,0,0,0, 1,.95f },
  { "Solid Bass",    .26f,.25f,.42f, .002f,.5f,.6f,.08f,  .002f,.22f,.1f,.50f,.10f,-12,.7f,.55f,0,   0,5,D_CUT, .02f,.40f,0,1, 0,1.4f },
  { "Reese Bass",    .34f,.15f,.12f, .005f,1,.95f,.12f,   .01f,.5f,.6f,  .38f,.75f,-12,.9f,.35f,0,   .15f,.35f,D_CUT, .05f,.45f,0,1, .25f,1.2f },
  { "Square Lead",   .60f,.22f,.25f, .004f,.6f,.75f,.12f, .004f,.3f,.4f, .62f,.12f,  0,.6f,0,0,      .14f,5.2f,D_PITCH, .05f,.25f,0,1, .3f,1.7f },
  { "Snap Pluck",    .34f,.30f,.60f, .002f,.32f,0,.25f,   .001f,.16f,0,  .45f,.20f, 12,.5f,.10f,0,   0,5,D_PITCH, 0,.15f,0,0, .35f,1.15f },
  { "Drawbar Organ", .72f,.02f,.05f, .004f,.5f,1,.05f,    .001f,.05f,.2f,.0f,.02f,  19,.55f,.75f,0,  .12f,6.4f,D_AMP, 0,.20f,0,0, .7f,.6f },
  { "House Stab",    .40f,.28f,.50f, .002f,.28f,.0f,.16f, .001f,.20f,0,  .40f,.35f,  7,.8f,.25f,.02f,0,5,D_PITCH, 0,.35f,0,0, .4f,1.15f },
  { "Poly Keys",     .46f,.12f,.35f, .003f,1.1f,.25f,.30f,.002f,.6f,.1f, .66f,.12f,  0,.7f,.20f,0,   .10f,1.2f,D_PW, 0,.12f,0,0, .6f,1.0f },
  { "Pulse Clav",    .52f,.30f,.40f, .002f,.4f,.1f,.10f,  .001f,.18f,0,  .86f,.06f,  0,.4f,0,0,      0,5,D_PW, 0,.25f,0,0, .2f,1.2f },
  { "Dark Drone",    .24f,.45f,.25f, .8f,3,1,2.5f,        2.5f,4,.6f,    .38f,.45f,-12,1,.40f,.03f, .30f,.12f,D_CUT, .3f,.35f,0,0, .7f,.75f },
  { "Riser",         .22f,.35f,.70f, .6f,1,1,.5f,         7.0f,8,1,      .37f,.60f, 12,.8f,0,.35f,   .10f,7,D_CUT, 0,.30f,24,0, .8f,.7f },
  { "Dub Chord",     .36f,.40f,.35f, .002f,.45f,.05f,.5f, .002f,.35f,0,  .42f,.25f, 12,.6f,.20f,.02f,.15f,.3f,D_CUT, 0,.30f,0,0, .8f,1.1f },
};
#define NVA (int)(sizeof VA / sizeof *VA)
typedef struct { u8 on, gate, fresh, note; env_t a, f; f32 pitch, to, vel, amp, pan; u32 ph[4], sp, age; i32 s[4], c[3], ll, lr; } vav_t;
static vav_t va[NV]; static u32 age; static f32 lastva, lastfm, ac_last; // last notes for the glide, last acid gain
static void residue(part_t *p, i32 *l, i32 *r) { p->rl += *l; p->rr += *r; *l = *r = 0; } // what a cut voice leaves behind fades out over a few ms

static void va_chunk(part_t *p, int at, int n) {
  const va_t *q = &VA[p->patch]; const f32 *k = p->k; f32 *c = p->co;
  if (p->move || p->cn != n) {
    f32 ka = span(k[P_ATTACK], 12), kd = span(k[P_DECAY], 8), kr = span(k[P_RELEASE], 8); p->cn = n;
    c[0] = CA(q->a * ka, n); c[1] = CR(q->d * kd, n); c[2] = blend(q->s, k[P_SUSTAIN]); c[3] = CR(q->r * kr, n);
    c[4] = CA(q->fa * ka, n); c[5] = CR(q->fd * kd, n); c[6] = blend(q->fs, k[P_SUSTAIN]);
    c[7] = q->hz * span(k[P_LFORATE], 8) * (1.0f / SR); f32 gl = k[P_GLIDE] < 0.5f ? q->glide * 2 * k[P_GLIDE] : q->glide + (k[P_GLIDE] - 0.5f) * 1.2f; c[8] = gl < 0.002f ? 1 : CR(gl, n);
  }
  p->lfo += c[7] * n; p->lfo -= mx_floor(p->lfo);
  f32 lf = mx_sin(p->lfo) * blend(q->lfo, k[P_LFO]), wave = mx_clamp(blend(q->wave, k[P_WAVE]) + (q->dest == D_PW ? (0.5f + 0.5f * lf) * 0.3f * blend(q->lfo, k[P_LFO]) : 0), 0, 1);
  f32 det = blend(q->det, k[P_DETUNE]); det *= det * 0.022f; static const i8 IV[9] = { -24, -12, -7, -5, 0, 7, 12, 19, 24 };
  f32 r2 = mx_exp2((q->iv + IV[(int)(k[P_RATIO] * 8 + 0.5f)]) * (1 / 12.0f)) * (1 + 0.6f * det), drv = blend(q->drive, k[P_DRIVE]), pre = 0.55f + 2.2f * drv * drv;
  f32 cut = 5 + 9 * blend(q->cut, k[P_CUTOFF]), res = blend(q->res, k[P_RESO]), ea = 7 * blend(q->env, k[P_ENV]), post = q->gain * 0.75f / mx_sqrt(0.6f + pre), sub = blend(q->sub, k[P_MOD]);
  f32 trem = q->dest == D_AMP ? 1 - 0.5f * (blend(q->lfo, k[P_LFO]) + lf) * 0.8f : 1; pre *= 1 + 0.9f * res;
  if (q->dest == D_CUT) cut += lf * 2;
  for (int i = 0; i < NV; i++) {
    vav_t *v = &va[i]; if (!v->on) continue;
    f32 a = env(&v->a, c[0], c[1], c[2], c[3]), f = env(&v->f, c[4], c[5], c[6], c[3]);
    if (!v->a.st || (v->a.st == 2 && a < 1e-4f)) { v->on = 0; v->ll = v->lr = 0; continue; }
    v->pitch += (v->to - v->pitch) * c[8]; f32 pt = v->pitch + q->penv * f + (q->dest == D_PITCH ? lf : 0), inc = minf(mx_note_hz(pt), 12000) * (4294967296.0f / SR);
    if (v->fresh) { v->ph[1] = wave < 0.5f ? v->ph[0] + 0x51234567u : osc_lock(v->ph[0], wave); v->ph[3] = wave < 0.5f ? v->ph[2] + 0x9A3C5711u : osc_lock(v->ph[2], wave); }
    f32 nz = q->noise * 4096 * pre; if (nz >= 1) { i32 g = (i32)nz; u32 s = mx_rand(&seed) & (TBL - CH - 1); for (int j = 0; j < n; j++) B[j] = NOISE[s + j] * g; } else memset(B, 0, n * 4);
    osc(B, n, v->ph, inc, wave, det, 0.42f * pre); if (q->o2 > 0) osc(B, n, v->ph + 2, minf(inc * r2, 12000 * (4294967296.0f / SR)), wave, det * 1.31f, 0.42f * q->o2 * pre);
    if (sub > 0.01f) para(B, n, &v->sp, (u32)(inc * 0.5f), (i32)(sub * 3000 * pre));
    i32 to[3]; ladder_set(to, cut + ea * f * (0.5f + 0.5f * v->vel) + (v->pitch - 60) * (0.45f / 12), res); if (v->fresh) memcpy(v->c, to, sizeof to);
    ladder(B, n, v->s, v->c, to); f32 amp = a * v->vel * trem; vca(B, n, at, v->amp, amp, post * (1 - v->pan), post * (1 + v->pan), &v->ll, &v->lr); v->amp = amp; v->fresh = 0;
  }
}

// ------------------------------------------------------------------ part 1: FM. Operators run from 4 (index 3, with feedback) down to 1.
static const struct { u8 m[4], car; } ALG[12] = { // m[i]: which operators modulate i; car: which are heard
  { { 2, 4, 8, 0 }, 1 }, { { 2, 12, 0, 0 }, 1 }, { { 10, 4, 0, 0 }, 1 }, { { 6, 0, 8, 0 }, 1 }, { { 2, 0, 8, 0 }, 5 }, { { 8, 8, 8, 0 }, 7 },
  { { 0, 0, 8, 0 }, 7 }, { { 0, 0, 0, 0 }, 15 }, { { 0, 4, 8, 0 }, 3 }, { { 6, 8, 8, 0 }, 1 }, { { 0, 8, 8, 0 }, 7 }, { { 14, 0, 0, 0 }, 1 } };
typedef struct { f32 ratio, lv, a, d, s, r; } op_t; // lv: loudness of a carrier, or modulation depth (1 = 2 cycles)
typedef struct { const char *name; u8 alg; f32 fb; op_t o[4]; f32 vm /*velocity to brightness*/, lfo, hz; u8 dest; f32 cho, gain; } fm_t;
static const fm_t FM[] = {
  { "E-Piano",      4,.10f, { {1,.9f,.002f,2.2f,0,.3f}, {14,.05f,.001f,.25f,0,.2f}, {1,.8f,.002f,2.6f,0,.3f}, {1,.13f,.001f,1.4f,.05f,.3f} }, .8f, .15f,4.5f,D_AMP, .5f,1 },
  { "Tubular Bell", 4,0,    { {1,.8f,.001f,4.5f,0,2.2f}, {3.5f,.20f,.001f,3.6f,0,2}, {1.003f,.7f,.001f,3.8f,0,2}, {3.51f,.15f,.001f,2.5f,0,1.5f} }, .5f, 0,3,D_AMP, .5f,.9f },
  { "Solid FM Bass",0,.35f, { {1,1,.001f,.7f,.35f,.08f}, {1,.17f,.001f,.25f,.1f,.08f}, {2,.09f,.001f,.12f,0,.08f}, {1,.10f,.001f,.3f,.2f,.08f} }, .6f, 0,5,D_PITCH, 0,1.15f },
  { "Slap Bass",    1,.45f, { {1,1,.001f,.55f,.15f,.07f}, {1,.16f,.001f,.3f,.05f,.07f}, {5,.10f,.001f,.05f,0,.05f}, {.5f,.16f,.001f,.2f,.1f,.07f} }, .9f, 0,5,D_PITCH, .1f,1.15f },
  { "FM Brass",     9,.30f, { {1,1,.04f,.8f,.8f,.18f}, {1,.12f,.07f,.6f,.6f,.18f}, {1.002f,.10f,.09f,.6f,.5f,.18f}, {1,.07f,.03f,.5f,.4f,.2f} }, .5f, .05f,5,D_PITCH, .35f,.9f },
  { "Glass Pad",    8,.15f, { {1,.8f,.6f,2,.8f,1.6f}, {2,.45f,.9f,2,.7f,1.6f}, {3,.06f,1.4f,3,.6f,1.6f}, {7,.03f,.5f,2,.3f,1} }, .3f, .10f,.3f,D_CUT, 1,1 },
  { "Marimba",      2,0,    { {1,1,.001f,.35f,0,.25f}, {4,.10f,.001f,.06f,0,.1f}, {2.5f,.03f,.001f,.04f,0,.1f}, {10,.03f,.001f,.03f,0,.1f} }, .9f, 0,5,D_AMP, .3f,1.25f },
  { "Percussive Organ",7,0, { {.5f,.55f,.003f,1,1,.06f}, {1,.6f,.003f,1,1,.06f}, {2,.4f,.003f,1,.9f,.06f}, {3,.55f,.001f,.22f,0,.1f} }, .2f, .10f,6.5f,D_AMP, .6f,.8f },
  { "Log Drum",     0,.2f,  { {1,1,.001f,.45f,.0f,.15f}, {1,.20f,.001f,.09f,.04f,.1f}, {.5f,.05f,.001f,.2f,0,.1f}, {3,.03f,.001f,.05f,0,.1f} }, .8f, 0,5,D_PITCH, .1f,1.3f },
  { "Metal Stab",   3,.55f, { {1,1,.001f,.35f,.0f,.2f}, {2.76f,.12f,.001f,.3f,0,.2f}, {1.41f,.14f,.001f,.4f,0,.2f}, {5.4f,.10f,.001f,.15f,0,.2f} }, .6f, 0,5,D_PITCH, .5f,1.15f },
  { "Solid Lead",   2,.50f, { {1,1,.004f,.6f,.85f,.12f}, {1,.13f,.01f,.5f,.6f,.12f}, {2,.07f,.004f,.4f,.4f,.12f}, {1,.09f,.004f,.8f,.6f,.12f} }, .4f, .12f,5.3f,D_PITCH, .3f,.8f },
  { "FM Strings",   5,.30f, { {1,.6f,.3f,1.5f,.9f,.7f}, {2.004f,.4f,.35f,1.5f,.9f,.7f}, {.998f,.6f,.4f,1.5f,.9f,.7f}, {1.001f,.10f,.5f,1.5f,.8f,.7f} }, .3f, .08f,5.1f,D_PITCH, 1,.9f },
  { "Koto Pluck",  11,.05f, { {1,1,.001f,.9f,0,.4f}, {3,.09f,.001f,.25f,0,.3f}, {1.01f,.10f,.001f,.6f,0,.3f}, {8,.05f,.001f,.05f,0,.1f} }, .8f, 0,5,D_PITCH, .35f,1.15f },
  { "Crystal Bells",10,.0f, { {1,.6f,.001f,1.8f,0,1.2f}, {4,.4f,.001f,1.4f,0,1}, {7.02f,.18f,.001f,.8f,0,.8f}, {5.4f,.10f,.001f,.9f,0,.8f} }, .6f, .2f,.8f,D_AMP, .8f,1.1f },
  { "Riser FM",     0,.60f, { {1,.9f,1.0f,2,1,.5f}, {1.5f,.30f,7,8,1,.5f}, {3.01f,.20f,8,8,1,.5f}, {.25f,.20f,6,8,1,.5f} }, 0, .3f,6,D_CUT, .8f,.8f },
};
#define NFM (int)(sizeof FM / sizeof *FM)
typedef struct { u8 on, gate, note, patch; env_t e[4]; u32 ph[4], age; i32 a[4], f0, f1, ll, lr; f32 pitch, to, vel, pan; } fmv_t;
static fmv_t fv[NV];
AI i32 sine(u32 p) { i32 w = SIN[p >> 23]; return mlawb(w, (i32)((p << 9) ^ 0x80000000u), LOW(w)); } // Q31, linear between 512 points
static void op_run(i32 *o, const i32 *m, int n, u32 *ph, u32 inc, i32 a, i32 d, bool add) { // output Q30; modulation input times 8
  u32 p = *ph;
  if (add) { if (m) UNROLL for (int i = 0; i < n; i++) { p += inc; a += d; o[i] += mulwt(sine(p + ((u32)m[i] << 3)), a) >> 1; } else UNROLL for (int i = 0; i < n; i++) { p += inc; a += d; o[i] += mulwt(sine(p), a) >> 1; } }
  else { if (m) UNROLL for (int i = 0; i < n; i++) { p += inc; a += d; o[i] = mulwt(sine(p + ((u32)m[i] << 3)), a); } else UNROLL for (int i = 0; i < n; i++) { p += inc; a += d; o[i] = mulwt(sine(p), a); } }
  *ph = p;
}
static void fm_chunk(part_t *p, int at, int n) {
  const f32 *k = p->k; const fm_t *q = &FM[p->patch]; f32 *c = p->co; static const f32 MUL[9] = { .25f, .5f, .707f, .75f, 1, 1.5f, 2, 3, 4 }; static f32 ec[4][3];
  if (p->move || p->cn != n) {
    f32 ka = span(k[P_ATTACK], 12), kd = span(k[P_DECAY], 8), kr = span(k[P_RELEASE], 8), ke = span(k[P_ENV], 6); p->cn = n;
    for (int i = 0; i < 4; i++) { const op_t *o = &q->o[i]; f32 z = ALG[q->alg].car >> i & 1 ? 1 : ke; ec[i][0] = CA(o->a * ka, n); ec[i][1] = CR(o->d * kd * z, n); ec[i][2] = CR(o->r * kr, n); }
    c[7] = q->hz * span(k[P_LFORATE], 8) * (1.0f / SR); c[8] = k[P_GLIDE] <= 0.501f ? 1 : CR((k[P_GLIDE] - 0.5f) * 1.2f, n);
  }
  p->lfo += c[7] * n; p->lfo -= mx_floor(p->lfo);
  f32 dep = blend(q->lfo, k[P_LFO]), lf = mx_sin(p->lfo) * dep, trem = q->dest == D_AMP ? 1 - 0.4f * (dep + lf) : 1, bright = span(k[P_MOD], 6) * (q->dest == D_CUT ? 1 + 0.7f * lf : 1);
  f32 rm = MUL[(int)(k[P_RATIO] * 8 + 0.5f)], fb = blend(q->fb, k[P_WAVE]), det = (k[P_DETUNE] - 0.5f) * 0.02f, car = ALG[q->alg].car;
  for (int v = 0; v < NV; v++) {
    fmv_t *x = &fv[v]; if (!x->on) continue;
    x->pitch += (x->to - x->pitch) * c[8]; f32 hz = mx_note_hz(x->pitch + (q->dest == D_PITCH ? lf : 0)), oh[4], heard = 0; memset(B, 0, n * 4); int cm = (int)car;
    for (int i = 0; i < 4; i++) { bool h = cm >> i & 1; oh[i] = minf(hz * q->o[i].ratio * (h ? 1 : rm) * (i & 1 ? 1 + det : 1 - det), 15000); }
    for (int i = 3; i >= 0; i--) {
      const op_t *o = &q->o[i]; bool h = cm >> i & 1; f32 e = env(&x->e[i], ec[i][0], ec[i][1], blend(o->s, h ? k[P_SUSTAIN] : 0.5f), ec[i][2]), a = o->lv * e;
      if (h) { heard += e; a *= trem * x->vel; if (oh[i] > 14000) a = 0; }
      else { // keep the outermost strong sideband of the lowest target below Nyquist
        a *= bright * (1 - q->vm + q->vm * x->vel); f32 ft = 0; for (int j = 0; j < i; j++) if (ALG[q->alg].m[j] >> i & 1) ft = maxf(ft, oh[j]);
        a = minf(a, maxf(0, (0.47f * SR - ft) / oh[i] - 1) * 0.0796f);
      }
      i32 a1 = top(a), d = (a1 - x->a[i]) / n; u32 inc = (u32)(oh[i] * (4294967296.0f / SR)); int m = ALG[q->alg].m[i]; const i32 *in = NULL;
      for (int j = i + 1; j < 4; j++) if (m >> j & 1) { if (!in) in = M[j]; else { const i32 *y = in, *z = M[j]; for (int s = 0; s < n; s++) MM[s] = y[s] + z[s]; in = MM; } }
      if (i == 3 && fb > 0.001f) {
        i32 g = (i32)(mx_clamp(fb * minf(1, (0.47f * SR / oh[3] - 1) * 0.12f), 0, 1) * 9000), f0 = x->f0, f1 = x->f1, am = x->a[3]; u32 ph = x->ph[3];
        for (int s = 0; s < n; s++) { ph += inc; am += d; i32 y = sine(ph + (u32)SHL(mulwb((f0 >> 1) + (f1 >> 1), g), 1)); f1 = f0; f0 = y; y = mulwt(y, am); if (h) B[s] += y >> 1; else M[3][s] = y; }
        x->f0 = f0; x->f1 = f1; x->ph[3] = ph;
      } else op_run(h ? B : M[i], in, n, &x->ph[i], inc, x->a[i], d, h);
      x->a[i] = a1;
    }
    f32 g = 0.042f * q->gain * 32767; i32 gl = (i32)(g * (1 - x->pan)), gr = (i32)(g * (1 + x->pan)), *l = L + at, *r = R + at; // B is Q29
    UNROLL for (int s = 0; s < n; s++) { l[s] = mlawb(l[s], B[s], gl); r[s] = mlawb(r[s], B[s], gr); }
    x->ll = mulwb(B[n - 1], gl); x->lr = mulwb(B[n - 1], gr);
    if (heard < 3e-4f && x->e[0].st != 1) { x->on = 0; residue(p, &x->ll, &x->lr); }
  }
}

// ------------------------------------------------------------------ part 2: acid bass
typedef struct { const char *name; f32 cut, res, env, dec, wave, acc, sub, drive, slide, sus, rel, lfo, hz, gain; } ac_t;
static const ac_t AC[] = {
  { "Classic Saw",    .30f,.72f,.55f, .35f,.50f,.60f,0,   .15f,.06f,.55f,.02f, 0,3,   1 },
  { "Classic Square", .30f,.74f,.52f, .35f,.60f,.60f,0,   .15f,.06f,.55f,.02f, 0,3,   1 },
  { "Squelch",        .22f,.93f,.72f, .22f,.50f,.80f,0,   .25f,.06f,.50f,.02f, 0,3,   1 },
  { "Long Wow",       .18f,.86f,.70f,1.40f,.50f,.60f,0,   .20f,.08f,.80f,.03f, 0,3,   1 },
  { "Rubber",         .24f,.55f,.42f, .16f,.60f,.50f,.4f, .10f,.05f,.40f,.03f, 0,3,   1 },
  { "Dirty Acid",     .34f,.85f,.60f, .30f,.50f,.70f,0,   .85f,.06f,.70f,.02f, 0,3,   .8f },
  { "Hollow",         .32f,.60f,.35f, .50f,.80f,.50f,.2f, .10f,.07f,.70f,.04f, .2f,.4f,1 },
  { "Sub Acid",       .20f,.45f,.40f, .25f,.60f,.50f,.9f, .20f,.05f,.70f,.04f, 0,3,   .9f },
  { "Tiny Blip",      .36f,.88f,.45f, .06f,.60f,.80f,0,   .10f,.03f,.12f,.02f, 0,3,   1.1f },
  { "Screamer",       .46f,.97f,.60f, .45f,.50f,.90f,0,   .55f,.06f,.70f,.02f, 0,3,   .8f },
  { "Slow Burner",    .16f,.80f,.50f,2.50f,.52f,.40f,.3f, .35f,.12f,.90f,.10f, .25f,.18f,1 },
  { "Twin Saw",       .30f,.66f,.50f, .40f,.36f,.60f,.3f, .30f,.06f,.70f,.03f, 0,3,   .9f },
  { "Wobble",         .28f,.70f,.10f, .50f,.50f,.40f,.5f, .45f,.08f,.95f,.05f, .8f,4.0f,.9f },
  { "Deep Pulse",     .14f,.35f,.30f, .20f,.90f,.50f,.7f, .15f,.05f,.60f,.05f, 0,3,   1.1f },
};
#define NAC (int)(sizeof AC / sizeof *AC)
static struct { u8 on, gate, fresh; f32 pitch, to, vel, acc, amp, cap, fe, ga, lv; u32 ph[2], sp; i32 s[4], hp, lp, ll, lr; } ac;
static void diode(i32 *b, int n, i32 *s, f32 hz, f32 k) { // four coupled diode sections (each drags the next), zero-delay, clipped feedback node
  f32 w = mx_clamp(hz, 25, 11000) * (0.5f / SR), g = mx_sin(w) / mx_cos(w), h = g * 0.5f, b4 = 1 / (1 + 2 * h), a4 = h * b4, d3 = 1 / (1 + 2 * h - h * a4), a3 = h * d3, d2 = 1 / (1 + 2 * h - h * a3), a2 = h * d2, d1 = 1 / (1 + g - g * a2), a1 = g * d1;
  f32 pr = a1 * a2 * a3 * a4, nn = 1 / (1 + k * pr);
#define Q(x) ((i32)((x) * 32767))
  i32 B4 = Q(b4), A4 = Q(a4), D3 = Q(d3), A3 = Q(a3), D2 = Q(d2), A2 = Q(a2), D1 = Q(d1), A1 = Q(minf(a1, 1)), NN = Q(nn), KN = (i32)(k * nn * 4096), s1 = s[0], s2 = s[1], s3 = s[2], s4 = s[3];
#define X(c, x) SHL(mulwb(x, c), 1)
  for (int i = 0; i < n; i++) {
    i32 t4 = X(B4, s4), t3 = X(D3, s3) + X(A3, t4), t2 = X(D2, s2) + X(A2, t3), t1 = X(D1, s1) + X(A1, t2), T = X(A4, X(A3, X(A2, t1) + t2) + t3) + t4;
    i32 u = sclip(X(NN, b[i]) - (i32)(((i64)T * KN) >> 12)), y1 = X(A1, u) + t1, y2 = X(A2, y1) + t2, y3 = X(A3, y2) + t3, y4 = X(A4, y3) + t4;
    s1 = 2 * y1 - s1; s2 = 2 * y2 - s2; s3 = 2 * y3 - s3; s4 = 2 * y4 - s4; b[i] = y4;
  }
  s[0] = s1; s[1] = s2; s[2] = s3; s[3] = s4;
}
static void ac_chunk(part_t *p, int at, int n) {
  if (!ac.on) return;
  const ac_t *q = &AC[p->patch]; const f32 *k = p->k; f32 *c = p->co;
  if (p->move || p->cn != n) {
    p->cn = n; f32 d = q->dec * span(k[P_DECAY], 7); c[0] = CA(0.003f * span(k[P_ATTACK], 12), n); c[1] = CR(d, n); c[2] = CR(minf(d, 0.18f), n); c[3] = CR(maxf(d * 1.5f, 0.5f), n);
    c[4] = CR(q->rel * span(k[P_RELEASE], 10), n); c[5] = CR(q->slide * span(k[P_GLIDE], 6), n); c[6] = CR(0.35f, n); c[7] = q->hz * span(k[P_LFORATE], 8) * (1.0f / SR);
  }
  p->lfo += c[7] * n; p->lfo -= mx_floor(p->lfo);
  f32 acc = ac.acc * blend(q->acc, k[P_MOD]), lf = mx_sin(p->lfo) * blend(q->lfo, k[P_LFO]), res = blend(q->res, k[P_RESO]), drv = blend(q->drive, k[P_DRIVE]), wave = blend(q->wave, k[P_WAVE]);
  ac.fe -= ac.fe * (c[1] + (c[2] - c[1]) * minf(1, acc * 1.5f)); ac.cap += (ac.gate && acc > 0 ? ac.fe * acc - ac.cap : -ac.cap) * c[6] * 3; if (ac.fe < 1e-6f) ac.fe = 0; if (ac.cap < 1e-6f) ac.cap = 0; // accents pile up in the capacitor
  if (ac.gate) { f32 s = blend(q->sus, k[P_SUSTAIN]); if (ac.ga < 0.99f && ac.amp >= 0) ac.ga += (1.25f - ac.ga) * c[0]; else { ac.amp = -1; ac.ga += (s - ac.ga) * c[3]; } if (ac.ga > 1) ac.ga = 1; } else ac.ga -= ac.ga * c[4];
  if (!ac.gate && ac.ga < 1e-4f) { ac.on = 0; residue(p, &ac.ll, &ac.lr); return; }
  ac.pitch += (ac.to - ac.pitch) * c[5]; f32 inc = mx_note_hz(ac.pitch) * (4294967296.0f / SR), det = blend(0.35f, k[P_DETUNE]); if (ac.fresh) ac.ph[1] = osc_lock(ac.ph[0], wave);
  f32 oct = 6.3f + 7 * blend(q->cut, k[P_CUTOFF]) + 5.2f * blend(q->env, k[P_ENV]) * ac.fe + 1.8f * ac.cap + 2.2f * lf + (ac.pitch - 36) * (0.25f / 12); oct = minf(oct, 13.4f - 1.2f * drv); // a wide open filter into full drive would alias
  f32 kk = 16.9f * mx_sqrt(res) * (1 - 0.03f * maxf(0, oct - 11));
  memset(B, 0, n * 4); osc(B, n, ac.ph, inc, wave, det * det * 0.02f, 0.22f + 0.4f * drv); diode(B, n, ac.s, mx_exp2(oct), kk);
  { i32 om = (i32)(minf((1.6f + 0.80f * kk) / (1 + 1.5f * drv), 15) * 2048); for (int i = 0; i < n; i++) B[i] = SHL(mulwb(B[i], om), 5); } // four sections swallow the bass as resonance rises; give it back
  f32 sub = blend(q->sub, k[P_RATIO]); if (sub > 0.01f) para(B, n, &ac.sp, (u32)(inc * 0.5f), (i32)(sub * 1700));
  if (drv > 0.02f) { i32 g = (i32)((1 + 7 * drv * drv) * 4095); i32 o = (i32)(32767 / (1 + 1.6f * drv)); for (int i = 0; i < n; i++) B[i] = SHL(mulwb(sclip(SHL(mulwb(sat29(B[i]), g), 4)), o), 1); }
  i32 hp = ac.hp, hc = (i32)(6.2832f * 38 / SR * 65536); for (int i = 0; i < n; i++) { i32 x = B[i] - hp; hp = mlawb(hp, x, hc); B[i] = x; } ac.hp = hp; // the coupling capacitor
  f32 lv = ac.vel * (1 + 0.6f * acc) * 0.55f; if (ac.fresh) ac_last = 0, ac.lv = lv; ac.lv += (lv - ac.lv) * minf(1, n * (1 / 130.0f)); f32 lev = ac.ga * ac.lv, g = 0.8f * q->gain; // accent and velocity change over 4 ms
  vca(B, n, at, ac_last, lev, g, g, &ac.ll, &ac.lr); ac_last = lev; ac.fresh = 0;
}

// ------------------------------------------------------------------ part 3: drums
enum { V_KICK, V_SNARE, V_RIM, V_CLAP, V_CH, V_OH, V_LT, V_MT, V_HT, V_CRASH, V_RIDE, V_BELL, V_CLAVE, V_SHAKER, V_CONGA, V_ZAP };
enum { LP = 0, BP = 1, HP = 2, METAL_ = 4, SQUARE = 8, BURST = 16, FMOD = 32, SOFT = 64 };
typedef struct { f32 f, sw, st, td, tl, r2, l2, nf, nq, nd, nl, drv; u8 fl; i8 pan; } dr_t; // tone Hz, sweep octaves, sweep s, decay s, level | 2nd tone ratio, level (or FM depth) | noise Hz, damping, decay, level | drive | flags pan
static const dr_t DR[3][16] = {
{ // 0: deep analogue box
  { 47,1.9f,.030f,1.10f,1.0f, 0,0,        1800,1.2f,.012f,.12f, .15f,LP,0 },   { 178,.35f,.02f,.20f,.55f, 1.85f,.35f,  1900,1.0f,.22f,.50f, .1f,HP,0 },
  { 455,0,.01f,.045f,.55f, 3.67f,.55f,    3000,.8f,.012f,.25f, .5f,BP,18 },     { 0,0,1,.1f,0, 0,0,                    1050,.55f,.30f,1.3f, .2f,BP|BURST,-8 },
  { 0,0,1,.1f,0, 0,0,                     7600,.8f,.055f,1.0f, 0,HP|METAL_,26 },{ 0,0,1,.1f,0, 0,0,                   7200,.8f,.42f,1.0f, 0,HP|METAL_,26 },
  { 82,.45f,.06f,.55f,.85f, 0,0,          900,1.0f,.06f,.12f, .1f,LP,-40 },    { 118,.45f,.05f,.46f,.80f, 0,0,        1100,1,.05f,.12f, .1f,LP,0 },
  { 165,.45f,.05f,.38f,.75f, 0,0,         1300,1,.05f,.12f, .1f,LP,40 },       { 0,0,1,.1f,0, 0,0,                    4200,.9f,1.9f,.55f, 0,HP|METAL_,-34 },
  { 3100,0,1,.8f,.05f, 1.47f,.04f,        8600,.7f,1.1f,.65f, 0,HP|METAL_,34 }, { 540,0,1,.33f,.42f, 1.48f,.40f,      2600,.9f,.02f,.12f, .3f,BP|SQUARE,-22 },
  { 2480,0,1,.07f,.60f, 0,0,              5000,1,.003f,.1f, .2f,BP,-28 },      { 0,0,1,.1f,0, 0,0,                    6200,.8f,.085f,1.0f, 0,HP|SOFT,-30 },
  { 215,.10f,.02f,.26f,.80f, 2.3f,.06f,   1800,1,.012f,.15f, .1f,BP,24 },      { 90,5.2f,.055f,.30f,.60f, 0,0,        3000,1,.01f,.1f, .3f,LP,10 } },
{ // 1: punchy analogue/digital hybrid
  { 52,2.6f,.022f,.42f,1.05f, 0,0,        3500,1,.010f,.30f, .55f,LP,0 },      { 205,.75f,.018f,.16f,.62f, 1.6f,.35f, 1500,.9f,.19f,.72f, .35f,HP,0 },
  { 520,.1f,.004f,.030f,.70f, 2.13f,.50f, 2600,.6f,.014f,.35f, .8f,BP,18 },     { 0,0,1,.1f,0, 0,0,                    1350,.70f,.22f,1.35f, .4f,BP|BURST,-8 },
  { 0,0,1,.1f,0, 0,0,                     8800,.9f,.045f,1.1f, 0,HP|METAL_,26 },{ 0,0,1,.1f,0, 0,0,                   8000,.9f,.34f,1.05f, 0,HP|METAL_,26 },
  { 92,.80f,.05f,.40f,.9f, 0,0,           2200,1,.03f,.20f, .35f,LP,-40 },     { 135,.80f,.045f,.34f,.85f, 0,0,       2500,1,.03f,.20f, .35f,LP,0 },
  { 190,.80f,.04f,.28f,.8f, 0,0,          2800,1,.03f,.20f, .35f,LP,40 },      { 0,0,1,.1f,0, 0,0,                    3600,1.0f,1.5f,.60f, .1f,HP|METAL_,-34 },
  { 3600,0,1,.7f,.07f, 1.34f,.05f,        7800,.8f,.85f,.70f, 0,HP|METAL_,34 }, { 587,0,1,.22f,.45f, 1.44f,.40f,      3000,.9f,.015f,.2f, .5f,BP|SQUARE,-22 },
  { 2050,0,1,.045f,.65f, 1.5f,.12f,       5000,1,.003f,.1f, .3f,BP,-28 },      { 0,0,1,.1f,0, 0,0,                    7400,.7f,.060f,1.1f, 0,HP|SOFT,-30 },
  { 260,.25f,.015f,.18f,.85f, 1.52f,.12f, 2200,1,.015f,.22f, .3f,BP,24 },      { 140,4.6f,.035f,.20f,.65f, 0,0,       5000,1,.02f,.2f, .5f,LP,10 } },
{ // 2: digital, FM
  { 50,3.4f,.016f,.36f,1.0f, 1.41f,.10f,  5000,1,.006f,.30f, .75f,LP|FMOD,0 }, { 230,.9f,.012f,.13f,.60f, 2.71f,.30f, 2400,.6f,.15f,.70f, .5f,HP|FMOD,0 },
  { 830,.2f,.004f,.030f,.70f, 1.83f,.25f, 4200,.5f,.010f,.35f, .4f,BP|FMOD,18 }, { 0,0,1,.1f,0, 0,0,                   1800,.45f,.16f,1.30f, .5f,BP|BURST,-8 },
  { 5200,0,1,.035f,.16f, 1.43f,.45f,      9200,.6f,.035f,.50f, 0,HP|FMOD,26 },  { 5200,0,1,.22f,.14f, 1.43f,.45f,     8600,.6f,.26f,.45f, 0,HP|FMOD,26 },
  { 100,1.4f,.03f,.30f,.9f, 1.5f,.12f,    3000,1,.01f,.2f, .4f,LP|FMOD,-40 },  { 150,1.4f,.03f,.26f,.85f, 1.5f,.12f,  3000,1,.01f,.2f, .4f,LP|FMOD,0 },
  { 220,1.4f,.03f,.22f,.8f, 1.5f,.12f,    3000,1,.01f,.2f, .4f,LP|FMOD,40 },   { 2900,0,1,1.1f,.12f, 1.71f,.5f,       5200,.8f,1.2f,.50f, .1f,HP|FMOD|METAL_,-34 },
  { 4100,0,1,.6f,.14f, 1.39f,.25f,        9000,.7f,.6f,.25f, 0,HP|FMOD|METAL_,34 }, { 810,0,1,.26f,.60f, 1.504f,.16f, 4000,1,.01f,.1f, .2f,BP|FMOD,-22 },
  { 1700,.3f,.003f,.05f,.65f, 2.0f,.10f,  5000,1,.003f,.1f, .2f,BP|FMOD,-28 }, { 0,0,1,.1f,0, 0,0,                    8800,.5f,.045f,.9f, 0,HP|SOFT,-30 },
  { 330,.4f,.012f,.16f,.8f, 1.41f,.14f,   3000,1,.008f,.2f, .2f,BP|FMOD,24 },  { 70,6.2f,.045f,.26f,.60f, .5f,.20f,   6000,1,.02f,.2f, .5f,LP|FMOD,10 } } };
typedef struct { const char *name; u8 kick, snare, hat, rest; f32 tune, dec, hatd, cut, drive, crush, noise, sweep, gain; } kit_t;
static const kit_t KIT[] = { // styles | tune semitones, decay, hat decay, bus cutoff, drive, crush, noise, sweep, gain
  { "Deep",        0,0,0,0,  0,1.0f,1.0f, 1,.05f,0,   1,1,1 },          { "Techno",      1,1,1,1,  0,1,1,        1,.25f,0,   1,1,1 },
  { "Electro",     0,2,0,2,  2,.8f,.9f,   1,.20f,0,   1,1.2f,1 },       { "Hip Hop",     0,1,1,0, -3,.75f,.9f,  .86f,.40f,.12f,1.1f,.9f,1 },
  { "Lo-Fi",       1,0,1,0, -4,.7f,.8f,  .66f,.45f,.45f,1.1f,.8f,1.1f }, { "Industrial",  2,2,2,2, -2,1.1f,1.2f, 1,.90f,.25f,1.3f,1.2f,.8f },
  { "Jungle",      1,1,1,1,  4,.6f,.8f,   .9f,.45f,.18f,1.2f,.9f,1 },   { "Minimal",     1,2,2,0,  1,.45f,.6f,   1,.10f,0,   .7f,.8f,1.1f },
  { "House",       1,1,1,0,  0,.9f,1.1f,  1,.15f,0,   1,.9f,1 },        { "Trap",        0,1,1,2,  0,1.7f,.6f,   1,.40f,0,   1.1f,1.1f,.9f },
  { "Glitch",      2,2,2,2,  7,.4f,.5f,   1,.30f,.35f,1,1.3f,1.1f },    { "Dub",         0,0,0,0, -3,1.5f,1.5f, .6f,.20f,.05f,1.1f,.8f,1.1f },
  { "Garage",      1,1,0,0,  3,.65f,.8f,  1,.20f,0,   1,.9f,1 },
};
#define NKIT (int)(sizeof KIT / sizeof *KIT)
typedef struct { u8 on, choke; const dr_t *d; f32 f, t, ta, na, sw, td, nd, vel, n0, a0, ck, gain, noise; i32 inc; u32 p1, p2, np; i32 s[2], s2[2], ll, lr; } drv_t;
static drv_t dv[16]; static f32 crush_ph; static i32 crl, crr;
static void dtone(i32 *b, const i32 *m, int n, u32 *ph, i32 inc, i32 di, i32 a, i32 d) { // sine with a moving pitch, optional phase modulation
  u32 p = *ph;
  if (m) { for (int i = 0; i < n; i++) { p += (u32)inc; inc += di; a += d; b[i] += mulwt(sine(p + ((u32)m[i] << 3)), a) >> 3; } }
  else UNROLL for (int i = 0; i < n; i++) { p += (u32)inc; inc += di; a += d; b[i] += mulwt(sine(p), a) >> 3; }
  *ph = p;
}
static void dr_note(part_t *p, int v, f32 vel, int semi) {
  const kit_t *q = &KIT[p->patch]; const f32 *k = p->k; drv_t *x = &dv[v]; int st = v == V_KICK ? q->kick : v == V_SNARE || v == V_CLAP || v == V_RIM ? q->snare : v == V_CH || v == V_OH || v == V_CRASH || v == V_RIDE || v == V_SHAKER ? q->hat : q->rest; const dr_t *d = &DR[st][v];
  residue(p, &x->ll, &x->lr); bool hat = v == V_CH || v == V_OH || v == V_CRASH || v == V_RIDE; f32 dec = q->dec * span(k[P_DECAY], 5) * (hat ? q->hatd * span(k[P_RELEASE], 4) : 1);
  *x = (drv_t){ .on = 1, .d = d, .vel = vel * vel * 0.85f + vel * 0.15f, .np = mx_rand(&seed) & (TBL - 1), .ck = 1, .gain = q->gain * (v == V_KICK ? 0.62f : 0.42f), .noise = q->noise }; // a kit change leaves sounding voices alone
  x->f = d->f * mx_exp2((q->tune * (v == V_KICK ? 0.4f : 1) + (k[P_RATIO] - 0.5f) * 24 + (f32)semi + mx_randf(&seed) * 0.03f) * (1 / 12.0f)); x->sw = d->sw * q->sweep * 2 * k[P_ENV]; x->td = d->td * dec; x->nd = d->nd * dec;
  x->inc = (i32)(minf(x->f * mx_exp2(x->sw), 15000) * (4294967296.0f / SR)); if (v == V_CH && dv[V_OH].on) dv[V_OH].choke = 1; if (d->fl & SQUARE) x->p2 = 0x80000000u;
}
static void dr_chunk(part_t *p, int at, int n) {
  const f32 *k = p->k; f32 wide = blend(0.5f, k[P_DETUNE]), mod = span(k[P_MOD], 4), click = span(k[P_ATTACK], -4), swt = span(k[P_GLIDE], 4), ts = 2 * minf(k[P_SUSTAIN], 0.75f);
  for (int v = 0; v < 16; v++) {
    drv_t *x = &dv[v]; if (!x->on) continue;
    const dr_t *d = x->d; x->t += n * (1.0f / SR); memset(B, 0, n * 4); if (x->choke) x->ck *= 1 - n * (x->choke > 1 ? 0.004f : 0.01f); f32 nz = mod * x->noise; // hat choke 3 ms, all notes off 8 ms
    f32 hz = x->f * mx_exp2(x->sw * mx_exp2(-1.4427f * x->t / (d->st * swt))), ta = mx_exp2(-7.2f * x->t / x->td), na = mx_exp2(-7.2f * x->t / x->nd);
    if (d->fl & BURST) { f32 b = x->t; na = b < 0.033f ? mx_exp2(-300 * (b - 0.011f * (int)(b * (1 / 0.011f)))) : 0.8f * mx_exp2(-7.2f * (b - 0.033f) / x->nd); }
    if (d->fl & SOFT) na *= minf(1, x->t * 70);
    f32 atk = k[P_ATTACK], shape = atk > 0.51f ? minf(1, x->t / ((atk - 0.5f) * 0.12f)) : 1 + (0.5f - atk) * 1.5f * mx_exp2(-180 * x->t); ta *= shape; na *= shape; // knob: snap below the middle, soft start above
    if (x->t < 0.003f && atk <= 0.51f && !(d->fl & (BURST | SOFT)) && !x->a0) x->a0 = 1, x->ta = d->tl * ts, x->na = d->nl * nz; // starts at full level: sines start at zero
    f32 t1 = d->tl * ta * ts * x->ck, n1 = d->nl * na * nz * (d->nd < 0.03f ? click : 1) * x->ck;
    if (t1 > 2e-4f || x->ta > 2e-4f) {
      i32 a = top(x->ta * 0.8f), da = (top(t1 * 0.8f) - a) / n, inc = (i32)(minf(hz, 15000) * (4294967296.0f / SR)), di = (inc - x->inc) / n;
      if (d->fl & SQUARE) { for (int o = 0; o < 2; o++) { f32 r = o ? d->r2 : 1; u32 ic = (u32)(hz * r * (4294967296.0f / SR)), in[2] = { ic, ic }; i32 g = (i32)((o ? d->l2 / d->tl : 1) * t1 * 3000), gg[2] = { g, -g }; u32 pp[2] = { o ? x->p1 : x->p2, (o ? x->p1 : x->p2) + 0x80000000u }; saws(B, n, pp, in, gg); if (o) x->p1 = pp[0]; else x->p2 = pp[0]; } svf_bp(B, n, x->s2, 1100, 1.1f); }
      else if (d->fl & FMOD) { i32 m1 = top(d->l2 * mx_sqrt(ta) * minf(1, maxf(0, (0.47f * SR / maxf(hz, 20) - 1) / d->r2 - 1) * 0.08f / d->l2)); op_run(MM, NULL, n, &x->p2, (u32)(minf(hz * d->r2, 15000) * (4294967296.0f / SR)), m1, 0, false); dtone(B, MM, n, &x->p1, x->inc, di, a, da); }
      else { dtone(B, NULL, n, &x->p1, x->inc, di, a, da); if (d->l2 > 0) { f32 r = d->r2, l = 0.8f * d->l2 / d->tl; i32 b = top(x->ta * l), db = (top(t1 * l) - b) / n; dtone(B, NULL, n, &x->p2, (i32)(x->inc * r), (i32)(di * r), b, db); } }
      x->inc = inc;
    }
    if (n1 > 2e-4f || x->na > 2e-4f) {
      i32 *z = M[0]; const i16 *t = d->fl & METAL_ ? METAL : NOISE; u32 w = x->np;
      if (d->fl & METAL_) for (int i = 0; i < n; i++) z[i] = SHL(t[(w + i) & (TBL - 1)] + (NOISE[(w + i + 77) & (TBL - 1)] >> 3), 12); else for (int i = 0; i < n; i++) z[i] = SHL(t[(w + i) & (TBL - 1)], 12);
      x->np = w + n; f32 f = d->nf * mx_exp2((k[P_RATIO] - 0.5f) * 1.0f); if ((d->fl & 3) == LP) svf_lp(z, n, x->s, f, d->nq); else if ((d->fl & 3) == BP) svf_bp(z, n, x->s, f, d->nq); else svf_hp(z, n, x->s, f, d->nq);
      i32 a = top(x->na * 0.5f), da = (top(n1 * 0.5f) - a) / n; for (int i = 0; i < n; i++) { a += da; B[i] += SHL(mulwt(z[i], a), 2); }
    }
    f32 g = x->vel * x->gain; if (d->drv > 0.05f) { i32 dg = (i32)((1 + 3 * d->drv) * 4095); g /= 1 + 0.9f * d->drv; for (int i = 0; i < n; i++) B[i] = sclip(SHL(mulwb(B[i], dg), 4)); }
    f32 pan = d->pan * 0.012f * wide; vca(B, n, at, 0.9999f, 0.9999f, g * (1 - pan), g * (1 + pan), &x->ll, &x->lr);
    x->ta = t1; x->na = n1; if (t1 + n1 < 3e-4f && x->t > 0.04f) { x->on = 0; residue(p, &x->ll, &x->lr); }
  }
}
static void dr_bus(part_t *p) {
  const kit_t *q = &KIT[p->patch]; const f32 *k = p->k; f32 cr = blend(q->crush, k[P_WAVE]), dr = blend(q->drive, k[P_DRIVE]), cu = 5 + 9 * blend(q->cut, k[P_CUTOFF]);
  p->lfo += BLK * 1.5f / SR * span(k[P_LFORATE], 8); p->lfo -= mx_floor(p->lfo); f32 lf = maxf(0, k[P_LFO] - 0.5f) * 6; if (lf > 0) cu = minf(cu, 13) - lf * (0.5f + 0.5f * mx_sin(p->lfo));
  part_drive(p, 1 + 5 * dr * dr, 1 / (1 + 1.8f * dr * dr));
  if (cr <= 0.02f) crush_ph = 1; else { f32 st = mx_exp2(-3.2f * cr), ph = crush_ph; i32 m = ~((1 << (int)(13 + 8 * cr)) - 1); for (int i = 0; i < BLK; i++) { ph += st; if (ph >= 1) { ph -= 1; crl = (L[i] + (~m >> 1)) & m; crr = (R[i] + (~m >> 1)) & m; } L[i] = crl; R[i] = crr; } crush_ph = ph; } // the grit is wanted here
  part_lp(p, cu < 13.6f || k[P_RESO] > 0.55f, mx_exp2(minf(cu, 13.6f)), 1.6f - 2.8f * maxf(0, k[P_RESO] - 0.5f));
}

// ------------------------------------------------------------------ notes
static bool is_mono(int part) { return part == 2 || (part == 0 && VA[P[0].patch].mono); }
static void mono_note(part_t *p, int part, int note, f32 vel) { // last note wins, overlapping notes slide without a new attack
  int n = 0; for (int i = 0; i < p->nheld; i++) if (p->held[i] != note) p->held[n++] = p->held[i]; bool was = n > 0; p->nheld = n;
  vav_t *v = &va[0];
  if (vel > 0) {
    if (n == 8) { memmove(p->held, p->held + 1, 7 * sizeof *p->held); n = 7; } p->held[n] = (i16)note; p->nheld = n + 1;
    if (part == 2) {
      ac.to = note; f32 a = mx_clamp((vel - 0.7f) * 5, 0, 1); ac.acc = a; if (was && ac.on && ac.gate) return;
      ac.pitch = note; ac.vel = 0.45f + 0.55f * vel; ac.fe = 1; ac.amp = 0; if (!ac.on) { ac.ga = 0; ac.fresh = 1; memset(ac.s, 0, sizeof ac.s); ac.hp = 0; } ac.on = ac.gate = 1;
    } else {
      v->to = note; v->note = (u8)note; if (was && v->on && v->gate) return;
      if (!v->on) { memset(v->s, 0, sizeof v->s); v->amp = 0; v->fresh = 1; v->pitch = note; v->a.v = v->f.v = 0; } v->vel = 0.35f + 0.65f * vel; v->a.st = v->f.st = 1; v->on = v->gate = 1; v->pan = 0; v->age = ++age;
    }
  } else if (n) { if (part == 2) ac.to = p->held[n - 1]; else { v->to = p->held[n - 1]; v->note = (u8)p->held[n - 1]; } }
  else if (part == 2) ac.gate = 0; else if (v->gate) { v->gate = 0; v->a.st = v->f.st = 3; }
}
#define PICK(arr, level) ({ int b_ = 0; f32 s_ = 1e9f; for (int i = 0; i < NV; i++) { u32 a_ = age - arr[i].age; f32 o_ = a_ < 9999 ? (f32)a_ : 9999, c_ = !arr[i].on ? -1e6f - o_ : arr[i].note == note ? -1e5f : (arr[i].gate ? 20000 : 0) + (level) * 10 - o_; if (c_ < s_) s_ = c_, b_ = i; } b_; }) // free, same note, released, held; the oldest first
static void note_ev(int part, int note, f32 vel) {
  part_t *p = &P[part]; static const f32 PAN[NV] = { -.18f, .18f, -.34f, .34f, -.5f, .5f };
  if (note < 0) { // all notes off
    p->nheld = 0; ac.gate = part == 2 ? 0 : ac.gate; if (part == 0) for (int i = 0; i < NV; i++) if (va[i].on) va[i].gate = 0, va[i].a.st = va[i].f.st = 3;
    if (part == 1) for (int i = 0; i < NV; i++) if (fv[i].on) { fv[i].gate = 0; for (int j = 0; j < 4; j++) fv[i].e[j].st = 3; }
    if (part == 3) for (int i = 0; i < 16; i++) dv[i].choke = 2;
    return;
  }
  if (part == 3) { if (vel > 0) dr_note(p, note & 15, minf(vel, 1), note >> 8 ? (note >> 8) - 64 : 0); return; }
  note = mx_iclamp(note, 0, 127); if (vel > 1) vel = 1; if (is_mono(part)) { mono_note(p, part, note, vel); return; }
  if (part == 0) {
    if (vel <= 0) { for (int i = 0; i < NV; i++) if (va[i].on && va[i].gate && va[i].note == note) va[i].gate = 0, va[i].a.st = va[i].f.st = 3; return; }
    int i = PICK(va, va[i].a.v); vav_t *v = &va[i]; v->to = note; // a stolen voice keeps its phases, filter and level: nothing jumps
    if (!v->on) { memset(v->s, 0, sizeof v->s); v->amp = 0; v->fresh = 1; v->a.v = v->f.v = 0; v->pitch = note; } if (lastva >= 0) v->pitch = lastva; if (p->co[8] >= 1) v->pitch = note; lastva = note;
    v->note = (u8)note; v->vel = 0.35f + 0.65f * vel; v->a.st = v->f.st = 1; v->on = v->gate = 1; v->pan = PAN[i]; v->age = ++age;
  } else {
    if (vel <= 0) { for (int i = 0; i < NV; i++) if (fv[i].on && fv[i].gate && fv[i].note == note) { fv[i].gate = 0; for (int j = 0; j < 4; j++) fv[i].e[j].st = 3; } return; }
    int i = PICK(fv, fv[i].e[0].v); fmv_t *v = &fv[i]; if (!v->on) { memset(v->ph, 0, sizeof v->ph); memset(v->a, 0, sizeof v->a); v->f0 = v->f1 = 0; for (int j = 0; j < 4; j++) v->e[j].v = 0; }
    v->to = note; v->pitch = lastfm >= 0 && P[1].co[8] < 1 ? lastfm : note; lastfm = note; for (int j = 0; j < 4; j++) v->e[j].st = 1;
    v->note = (u8)note; v->vel = 0.3f + 0.7f * vel; v->on = v->gate = 1; v->pan = PAN[i] * 0.8f; v->age = ++age;
  }
}

// ------------------------------------------------------------------ interface
const char *const synth_patch_name[NPART][16] = {
  { "Warm Brass", "Super Saw", "Soft Strings", "Glass Pad", "Solid Bass", "Reese Bass", "Square Lead", "Snap Pluck", "Drawbar Organ", "House Stab", "Poly Keys", "Pulse Clav", "Dark Drone", "Riser", "Dub Chord" },
  { "E-Piano", "Tubular Bell", "Solid FM Bass", "Slap Bass", "FM Brass", "Glass Pad", "Marimba", "Percussive Organ", "Log Drum", "Metal Stab", "Solid Lead", "FM Strings", "Koto Pluck", "Crystal Bells", "Riser FM" },
  { "Classic Saw", "Classic Square", "Squelch", "Long Wow", "Rubber", "Dirty Acid", "Hollow", "Sub Acid", "Tiny Blip", "Screamer", "Slow Burner", "Twin Saw", "Wobble", "Deep Pulse" },
  { "Deep", "Techno", "Electro", "Hip Hop", "Lo-Fi", "Industrial", "Jungle", "Minimal", "House", "Trap", "Glitch", "Dub", "Garage" } };
_Static_assert(NVA < 16 && NFM < 16 && NAC < 16 && NKIT < 16, "a NULL must end each list");

void syn_init(void) {
  for (int i = 0; i < 512; i++) { f32 a = mx_sin(i / 512.0f), b = mx_sin((i + 1) / 512.0f), m = mx_sin((i + 0.5f) / 512.0f); SIN[i] = SHL((i32)((m * 2 + a + b) * 0.25f * 32700), 16) | ((i32)((b - a) * 32700) & 0xFFFF); }
  static f32 c[256 * 2 * W + 1]; f32 sum = 0, was = 0; // running integral of a windowed sinc, cut off at 0.43 SR
  for (int i = 0; i <= 512 * W; i++) { f32 x = i / 256.0f - W, u = x / W, w = 0.42f + 0.5f * mx_cos(u * 0.5f) + 0.08f * mx_cos(u), a = 0.86f * x, h = (a > -1e-4f && a < 1e-4f ? 1 : mx_sin(a * 0.5f) / (3.14159265f * a)) * w; if (i) sum += (h + was) * 0.5f; was = h; c[i] = sum; }
  for (int f = 0; f < 256; f++) for (int m = 0; m < 2 * W; m++) { int i = m * 256 + f; f32 s = (c[i] + c[i + 1]) * 0.5f / sum; STEP[f][m] = (i16)mx_clamp((m >= W ? 1 - s : -s) * 65536, -32767, 32767); }
  for (int i = 0; i < 242; i++) { f32 w = minf(mx_exp2(4 + i / 24.0f) * (0.5f / SR), 0.24f), g = mx_sin(w) / mx_cos(w); GT[i] = g / (1 + g); }
  if (!NOISE) NOISE = arena_alloc(TBL * 2, 32);
  if (!METAL) METAL = arena_alloc(TBL * 2, 32);
  if (!NOISE || !METAL) return;
  seed = 0x5EED1234u; for (int i = 0; i < TBL; i++) NOISE[i] = (i16)(mx_rand(&seed) >> 16);
  static const u16 HZ[6] = { 411, 607, 731, 1045, 1559, 1993 }; static f32 mt[TBL]; f32 pk = 0; memset(mt, 0, sizeof mt); // six squares, band-limited, whole cycles per loop
  for (int o = 0; o < 6; o++) for (int h = 1; h * HZ[o] < 15000; h += 2) { int cyc = HZ[o] * h / 2; f32 a = minf(1, h * HZ[o] * (1 / 4500.0f)) / mx_sqrt(h); u32 ph = mx_rand(&seed), inc = (u32)cyc * (0x80000000u / (TBL / 2)); for (int i = 0; i < TBL; i++) { mt[i] += a * (f32)(SIN[ph >> 23] >> 16); ph += inc; } }
  for (int i = 0; i < TBL; i++) pk = maxf(pk, mt[i] < 0 ? -mt[i] : mt[i]);
  for (int i = 0; i < TBL; i++) METAL[i] = (i16)(mt[i] * 32000 / pk);
  memset(P, 0, sizeof P); memset(va, 0, sizeof va); memset(fv, 0, sizeof fv); memset(&ac, 0, sizeof ac); memset(dv, 0, sizeof dv); memset(CD, 0, sizeof CD); cd0 = cd1 = 300 * 65536.0f; cidle = 1024; cw = clfo = age = 0; lastva = lastfm = -1; ac_last = crush_ph = 0; crl = crr = 0;
  for (int i = 0; i < NV; i++) { va[i].ph[0] = mx_rand(&seed); va[i].ph[2] = mx_rand(&seed); }
  for (int p = 0; p < NPART; p++) { for (int i = 0; i < P_COUNT; i++) P[p].k[i] = P[p].t[i] = 0.5f; P[p].t[P_VOL] = P[p].k[P_VOL] = 1; P[p].vol = 1; P[p].move = true; }
}
static void add_ev(int part, int note, f32 vel, int offset); // note -1: all off
void syn_note(int part, int note, f32 vel, int offset) {
  if (part < 0 || part >= NPART) return;
  add_ev(part, part == 3 ? note & 0x7F0F /*drum | (semitones + 64) << 8*/ : mx_iclamp(note, 0, 127), vel > 0 ? minf(vel, 1) : 0, offset);
}
static void add_ev(int part, int note, f32 vel, int offset) {
  part_t *p = &P[part]; offset = mx_iclamp(offset, 0, BLK - 1); if (part == 3 && vel <= 0 && note >= 0) return; // drums end by themselves
  if (p->nev == EV) { // full: a note off matters more than a note on
    if (vel > 0) return;
    int j = EV - 1; while (j >= 0 && p->ev[j].vel <= 0) j--; if (j < 0) p->nev = 0, note = -1; else { p->nev--; for (; j < p->nev; j++) p->ev[j] = p->ev[j + 1]; }
  }
  int i = p->nev++; for (; i > 0 && p->ev[i - 1].off > offset; i--) p->ev[i] = p->ev[i - 1]; p->ev[i] = (ev_t){ (i16)note, (i16)offset, vel };
}
void syn_alloff(int part) { if (part >= 0 && part < NPART) { P[part].nev = 0; add_ev(part, -1, 0, 0); } }
void syn_patch(int part, int n) {
  static const int CNT[NPART] = { NVA, NFM, NAC, NKIT }; if (part < 0 || part >= NPART) return;
  part_t *p = &P[part]; p->patch = mx_iclamp(n, 0, CNT[part] - 1); p->move = true; p->nheld = 0;
  if (part == 0) for (int i = 0; i < NV; i++) { if (va[i].on) residue(p, &va[i].ll, &va[i].lr); va[i].on = 0; }
  if (part == 1) for (int i = 0; i < NV; i++) { if (fv[i].on) residue(p, &fv[i].ll, &fv[i].lr); fv[i].on = 0; }
  if (part == 2) { if (ac.on) residue(p, &ac.ll, &ac.lr); ac.on = 0; }
}
void syn_param(int part, int k, f32 v) { if (part >= 0 && part < NPART && k >= 0 && k < P_COUNT && v == v) { P[part].t[k] = mx_clamp(v, 0, 1); P[part].move = true; } }
void syn_lock(int part, f32 v) { if (part < 0 || part >= NPART) return; f32 l = v >= 0 ? 1 + minf(v, 1) : 0; if (P[part].lock != l) { P[part].lock = l; P[part].move = true; } }
#ifdef SYN_TEST
int syn_cost(void) { return cost_now; }
static bool sounding(int part);
int syn_true(void) { int c = 60 + (ac.on ? 175 : 0) + (sounding(0) ? 40 : 0) + (sounding(1) ? 60 : 0) + (sounding(3) ? 55 : 0); for (int i = 0; i < NV; i++) c += va[i].on * 105 + fv[i].on * 85; for (int i = 0; i < 16; i++) if (dv[i].on) c += 40 + (dv[i].na > 2e-4f ? 42 : 0); return c; } // from the voices that sound now
int syn_wraps(int *line) { int n = wraps; *line = wrap_line; wraps = 0; return n; }
#endif
int syn_voices(void) { int n = ac.on; for (int i = 0; i < NV; i++) n += va[i].on + fv[i].on; for (int i = 0; i < 16; i++) n += dv[i].on; return n; }
f32 syn_level(int part) { return part >= 0 && part < NPART ? P[part].level : 0; }

static bool sounding(int part) { if (P[part].rl | P[part].rr) return true; if (part == 2) return ac.on; if (part == 3) { for (int i = 0; i < 16; i++) if (dv[i].on) return true; return false; } for (int i = 0; i < NV; i++) if (part ? fv[i].on : va[i].on) return true; return false; }
static void knobs(part_t *p, int n) { // move towards the targets, about 8 ms
  if (!p->move) return;
  bool m = false; f32 c = minf(1, n * (1 / 200.0f)); for (int i = 0; i < P_COUNT; i++) { f32 t = i == P_CUTOFF && p->lock > 0 ? p->lock - 1 : p->t[i], d = t - p->k[i]; if (d > 0.0005f || d < -0.0005f) { p->k[i] += d * c; m = true; } else p->k[i] = t; } p->cn = 0; p->move = m;
}
static void span_run(int part, int at, int end) {
  static void (*const F[NPART])(part_t *, int, int) = { va_chunk, fm_chunk, ac_chunk, dr_chunk }; static const u8 SZ[NPART] = { CH, CH, 16, 32 }; part_t *p = &P[part];
  while (at < end) { int n = end - at < SZ[part] ? end - at : SZ[part]; knobs(p, n);
    if (p->rl | p->rr) { i32 a = p->rl, b = p->rr; for (int i = at; i < at + n; i++) { a -= (a >> 6) + (a > 0); b -= (b >> 6) + (b > 0); L[i] += a; R[i] += b; } p->rl = a; p->rr = b; }
    F[part](p, at, n); at += n;
  }
}
// Cost governor. Estimated cycles per frame on the ARM11, from the instruction counts of the compiled loops; quiet voices go first when the sum passes the budget.
#ifndef BUDGET
#define BUDGET 1000
#endif
static const u8 COST_PART[NPART] = { 40, 60, 25, 55 }; // mixing, metering, chorus feed, DC filter, bus drive: per part that sounds
enum { COST_BASE = 60, COST_FILT = 30, COST_VA = 105, COST_FM = 85, COST_AC = 150, COST_DR = 40, COST_NZ = 42 };
static int dr_cost(const drv_t *x) { return COST_DR + (x->na > 2e-4f || x->t == 0 ? COST_NZ : 0); }
static int load(const int *nw, u32 dn) { // cycles per frame in this block; nw: new notes per part, dn: drums struck
  int on[2] = { 0 }, c = COST_BASE; for (int i = 0; i < NV; i++) on[0] += va[i].on, on[1] += fv[i].on;
  c += (ac.on || nw[2] ? COST_AC : 0) + (is_mono(0) ? on[0] || nw[0] : mx_iclamp(on[0] + nw[0], 0, NV)) * COST_VA + mx_iclamp(on[1] + nw[1], 0, NV) * COST_FM;
  for (int i = 0; i < 16; i++) c += dn >> i & 1 ? COST_DR + COST_NZ : dv[i].on ? dr_cost(&dv[i]) : 0;
  for (int p = 0; p < NPART; p++) if (nw[p] || sounding(p)) c += COST_PART[p] + (P[p].filt ? COST_FILT : 0);
  return c;
}
static void govern(void) {
  static const int PR[NPART] = { COST_VA, COST_FM, 0, COST_DR + COST_NZ }; int nw[NPART] = { 0 }, c; u32 dn = 0;
  for (int p = 0; p < NPART; p++) for (int e = 0; e < P[p].nev; e++) if (P[p].ev[e].vel > 0) { nw[p]++; if (p == 3) dn |= 1u << (P[p].ev[e].note & 15); }
  while ((c = load(nw, dn)) > BUDGET) {
    f32 best = 1e9f, z; int kind = -1, at = 0;
    for (int i = 0; i < NV; i++) {
      if (va[i].on && !(is_mono(0) && nw[0])) { z = va[i].a.st == 1 ? 1 : va[i].amp * (va[i].gate ? 1 : 0.3f); if (z < best) best = z, kind = 0, at = i; }
      if (fv[i].on) { z = 0; for (int j = 0; j < 4; j++) if (ALG[FM[P[1].patch].alg].car >> j & 1) z = maxf(z, fv[i].e[j].st == 1 ? 1 : fv[i].e[j].v * fv[i].vel); if (!fv[i].gate) z *= 0.3f; if (z < best) best = z, kind = 1, at = i; }
    }
    for (int i = 0; i < 16; i++) if (dv[i].on && !(dn >> i & 1)) { z = maxf(dv[i].ta, dv[i].na) * dv[i].vel; if (dv[i].t < 0.05f) z += 1; if (z < best) best = z, kind = 3, at = i; }
    if (kind == 0) { va[at].on = 0; residue(&P[0], &va[at].ll, &va[at].lr); } else if (kind == 1) { fv[at].on = 0; residue(&P[1], &fv[at].ll, &fv[at].lr); } else if (kind == 3) { dv[at].on = 0; residue(&P[3], &dv[at].ll, &dv[at].lr); }
    else { // only new notes are left: refuse some now, that is cleaner than cutting them 8 ms later
      int q = -1; for (int p = 0; p < NPART; p++) if (nw[p] * PR[p] > (q < 0 ? 0 : nw[q] * PR[q])) q = p; if (q < 0) break;
      part_t *p = &P[q]; int j = p->nev - 1; while (p->ev[j].vel <= 0) j--; int gone = p->ev[j].note; nw[q]--; p->nev--; for (int i = j; i < p->nev; i++) p->ev[i] = p->ev[i + 1];
      if (q == 3) { dn &= ~(1u << (gone & 15)); for (int i = 0; i < p->nev; i++) if (p->ev[i].vel > 0) dn |= 1u << (p->ev[i].note & 15); }
    }
  }
  cost_now = c;
}
static void chorus(void) { // two taps of one delay line, moving against each other
  clfo += (u32)(0.55f * BLK / SR * 4294967296.0f); f32 s = mx_sin(clfo * (1 / 4294967296.0f)) * 85; f32 t0 = (290 + s) * 65536, t1 = (330 - s) * 65536; u32 d0 = (u32)cd0, d1 = (u32)cd1; i32 i0 = (i32)(t0 - cd0) / BLK, i1 = (i32)(t1 - cd1) / BLK; u32 w = cw;
  for (int i = 0; i < BLK; i++) {
    CD[w & 1023] = CB[i]; d0 += (u32)i0; d1 += (u32)i1; u32 a = (w << 16) - d0, b = (w << 16) - d1; w++;
    i32 x = CD[a >> 16 & 1023], y = CD[b >> 16 & 1023]; x += SHL(mulwb(CD[((a >> 16) + 1) & 1023] - x, (a & 0xFFFF) >> 1), 1); y += SHL(mulwb(CD[((b >> 16) + 1) & 1023] - y, (b & 0xFFFF) >> 1), 1); ML[i] += x; MR[i] += y;
  }
  cd0 = (f32)d0; cd1 = (f32)d1; cw = w;
}
void syn_render(f32 *l, f32 *r) {
  memset(ML, 0, sizeof ML); memset(MR, 0, sizeof MR); memset(CB, 0, sizeof CB); if (!NOISE || !METAL) { memset(l, 0, BLK * 4); memset(r, 0, BLK * 4); return; }
  govern();
  for (int part = 0; part < NPART; part++) {
    part_t *p = &P[part]; f32 v1 = p->t[P_VOL] * p->t[P_VOL] * (p->t[P_GAIN] <= 0.5f ? p->t[P_GAIN] * 2 : mx_exp2((p->t[P_GAIN] - 0.5f) * 4)); v1 = p->vol + (v1 - p->vol) * 0.6f;
    if (!p->nev && !sounding(part)) { knobs(p, BLK); p->vol = v1; p->level *= 0.8f; if (p->level < 1e-5f) p->level = 0; memset(p->h, 0, sizeof p->h); p->filt = false; p->dg = 0; if (part == 3) crush_ph = 1; continue; }
    memset(L, 0, sizeof L); memset(R, 0, sizeof R); int at = 0;
    for (int e = 0; e < p->nev; e++) { if (p->ev[e].off > at) { span_run(part, at, p->ev[e].off); at = p->ev[e].off; } note_ev(part, p->ev[e].note, p->ev[e].vel); }
    p->nev = 0; span_run(part, at, BLK);
    if (part == 1) { i32 a = p->h[0], b = p->h[1]; for (int i = 0; i < BLK; i++) { L[i] -= a; a = mlawb(a, L[i], 160); R[i] -= b; b = mlawb(b, R[i], 160); } p->h[0] = a; p->h[1] = b; } // FM makes DC; 13 Hz high pass
    if (part == 1) {
      f32 cu = 5 + 9 * minf(1, 2 * p->k[P_CUTOFF]), d = maxf(0, p->k[P_DRIVE] - 0.5f) * 2, g = 0.25f + 6.75f * d; part_lp(p, cu < 13.6f || p->k[P_RESO] > 0.51f, mx_exp2(minf(cu, 13.6f)), 1.4f - 2.5f * maxf(0, p->k[P_RESO] - 0.5f));
      if (p->dg <= 0) p->dg = 0.25f, p->dq = 4;
      if (d > 0 || p->dg > 0.25f) part_drive(p, g, (1 + 6 * d) / ((1 + 2 * d) * g)); // at the neutral end so far below the bend that switching it out is not heard
    }
    if (part == 3) dr_bus(p);
    i32 g = (i32)(p->vol * 268435456.0f), dg = ((i32)(v1 * 268435456.0f) - g) / BLK, pk = 0; p->vol = v1; // Q28, so 4 = +12 dB fits when read as Q12 in the top half
    f32 cs = part == 0 ? VA[p->patch].cho : part == 1 ? FM[p->patch].cho : 0; i32 cg = (i32)(cs * 20000);
    for (int i = 0; i < BLK; i++) { g += dg; i32 x = SHL(mulwt(L[i], g), 4), y = SHL(mulwt(R[i], g), 4); ML[i] += x; MR[i] += y; x = x < 0 ? -x : x; if (x > pk) pk = x; if (cg) CB[i] = mlawb(CB[i], (x = L[i] + R[i]), cg); }
    f32 lv = pk * (1.0f / ONE); p->level = lv > p->level ? lv : p->level * 0.85f + lv * 0.15f; if (cg) cidle = 0;
  }
  if (cidle < 1024) { chorus(); cidle += BLK; }
  UNROLL for (int i = 0; i < BLK; i++) { l[i] = (f32)ML[i] * (1.0f / ONE); r[i] = (f32)MR[i] * (1.0f / ONE); }
}
