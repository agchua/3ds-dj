// Two effect units. Every type has its own state in every unit, so an old type can ring out (or fade out) under the new one.
// WET  echo, reverb: up to 0.5 the effect comes on top, above that the dry sound goes away. flanger, phaser: 1 = deepest notches.
//      crush, gate, roll, ring: crossfade from dry to effect. noise: level on top of the untouched dry sound.
//            A                                                   B                                          BEATS
// echo       feedback, 1 = endless                               tone: dark < 0.5 < thin, inside the loop   delay time
// reverb     decay 0.25 .. 16 s                                  tone: dark .. bright and thin              -
// flanger    sweep depth                                         feedback, 0.5 none, below inverted         sweep period / 4 (1 = one bar)
// phaser     sweep depth                                         feedback, same                             sweep period / 4
// crush      16 .. 2 bits                                        rate 32.7 kHz .. 0.7 kHz                   -
// gate       pattern: 10 gates, then 6 slice reorderings         gate length, 1 = tied                      4 steps (at least 1/16 beat each)
// roll       0.5 plain, below: fades out, above: chopped shorter tone: dark < 0.5 < thin                    loop length, 1/32 .. 4
// noise      top of the sweep 400 Hz .. 14 kHz                   resonance                                  sweep time / 4 (1 = one bar), then holds
// ring mod   carrier 20 Hz .. 3.9 kHz                            wobble up to +-2 octaves                   wobble period
#include "dj.h"
#define RING 53000            // stereo frames per tape, 1.6 s. The three tapes are shared by both units.
#define NRING 3
#define XF 160                // crossfade inside a roll or slice, 4.9 ms
#define FLN 512
#define DN 1e-18f             // keeps decaying filters away from denormal numbers
#define TAPE 16384.0f         // tapes hold +-2
#define SUB 32                // control step of the modulated effects
#define NL 8
#define HOT inline __attribute__((always_inline))
#ifdef __arm__
#define UNROLL(n) _Pragma(#n)
#define X2 UNROLL(GCC unroll 2) // several rounds at once: a result takes 8 cycles, other work fits in between
#define X4 UNROLL(GCC unroll 4)
#else
#define X2
#define X4
#endif
__attribute__((weak)) const char *const fx_name[FX_COUNT] = { "ECHO", "REVERB", "FLANGER", "PHASER", "CRUSH", "GATE", "ROLL", "NOISE", "RING MOD" };

typedef struct { bool act, kill; f32 g, wet, a, b, send; } inst;               // g = gain of the wet signal now
typedef struct { i64 q, len, inc; f32 beats; } loop_t;                         // q: 32.32 frames, -len..0 = distance to the capture point
typedef struct {
  int type; bool on, was_on; f32 p[3], beats, dry;
  double b, last, dl; bool started;                                            // b = own beat, glides onto the given one
  inst in[FX_COUNT];
  struct { i16 *t; int w, valid, quiet; f32 d, lpl, lpr, hpl, hpr, fb; } ec;
  struct { f32 *line[NL], *ap[6]; int w[NL], aw[6], quiet; f32 lp[NL], g[NL], hl, hr, ph, out, zl, zr, in[2][2]; } rv;
  struct { f32 *t; int w; f32 dl, dr, lfl, lfr, fb, gi; } fl;
  struct { f32 s[2][6], y[2], c[2], lfl, lfr, fb, gi; } ph;
  struct { f32 cnt, hl, hr; } cr;
  struct { i16 *t; int w, valid; bool mono, rolling; } hi;                     // the last seconds of input, for roll and slicer
  struct { int step, want, d0, d1, x; bool open; f32 g; } ga;
  struct { int w, rec; bool gap; f32 keep; double at, spb, el; loop_t lp; f32 gate, fade, lpl, lpr, hpl, hpr; } ro;
  struct { f32 t, f, s[2][2]; } no;
  struct { f32 ph, f; } rm;
} unit;
typedef struct { const f32 *l, *r; f32 *wl, *wr; f32 spb, db; double b; bool jump; } ctx; // db = beats per frame in this block
static unit U[2];
static i16 *ring[NRING]; static bool ring_used[NRING], ready;
static u32 seed;
static const u16 rv_len[NL] = { 401, 467, 547, 631, 719, 809, 907, 1009 }, ap_len[6] = { 29, 83, 199, 37, 97, 181 };

// ------------------------------------------------------------------ small tools
static HOT f32 fabs1(f32 x) { return x < 0 ? -x : x; }
static HOT f32 clip2(f32 x) { f32 a = fabs1(x); if (a <= 1) return x; f32 d = a - 1; a = d >= 2 ? 2 : 1 + d - d * d * 0.25f; return x < 0 ? -a : a; } // straight to 1, bends to 2
static HOT i16 tape(f32 x) { i32 v = (i32)(x * TAPE); return v > 32767 ? 32767 : v < -32768 ? -32768 : v; } // rounds towards zero: tails end
static HOT i16 tape2(f32 x) { i32 v = (i32)(x * TAPE); if ((u32)(v + 16384) > 32768u) { i32 a = (v < 0 ? -v : v) - 16384; a = a >= 32768 ? 32767 : 16384 + a - (a * a >> 16); if (a > 32767) a = 32767; v = v < 0 ? -a : a; } return v; } // = tape(clip2(x))
static HOT f32 herm(f32 a, f32 b, f32 c, f32 d, f32 f) { f32 m = (c - a) * 0.5f, v = b - c, w = m + v, e = w + v + (d - b) * 0.5f; return ((e * f - (w + e)) * f + m) * f + b; }
static HOT f32 sine(f32 p) { f32 t = p - 0.5f, y = t * (16 * fabs1(t) - 8); return y * (0.775f + 0.225f * fabs1(y)); } // p in 0..1
static f32 pole(f32 hz) { f32 x = hz * (6.2831853f / SR); return x < 0.02f ? x - 0.5f * x * x : 1 - mx_exp2(x * -1.442695f); } // one-pole coefficient, exact for very low ones, too
static f32 tan_w(f32 hz) { f32 x = hz * (0.5f / SR); return mx_sin(x) / mx_cos(x); }
static double floord(double x) { i32 i = (i32)x; return i > x ? i - 1 : i; }
static i64 fix(double x) { double f = floord(x); return (i64)(i32)f * 4294967296LL + (u32)((x - f) * 4294967295.0); }
static f32 cycle(double b, f32 beats) { double x = b / (double)beats; return (f32)(x - floord(x)); }
static void tone(f32 b, f32 low, f32 top, f32 *lp, f32 *hp) { // one knob: low pass below the middle, high pass above
  f32 x = 2 * b - 1;
  *lp = pole(x < 0 ? top * mx_exp2(x * 5.3f) : top); *hp = pole(x > 0 ? low + 25 * (mx_exp2(x * 6.9f) - 1) : low);
}
static i16 *ring_get(void) {
  for (int i = 0; i < NRING; i++) if (!ring_used[i]) { ring_used[i] = true; return ring[i]; }
  unit *v = NULL; // all taken: the quietest left-over echo tail has to go, its tape is free in the next block
  for (int i = 0; i < 2; i++) { unit *u = &U[i]; if (u->type != FX_ECHO && u->ec.t) { if (u->in[FX_ECHO].kill) return NULL; if (!v || u->in[FX_ECHO].g * u->ec.fb < v->in[FX_ECHO].g * v->ec.fb) v = u; } }
  if (v) v->in[FX_ECHO].kill = true;
  return NULL;
}
static void ring_put(i16 **t) { for (int i = 0; i < NRING; i++) if (ring[i] == *t) ring_used[i] = false; *t = NULL; }

// ------------------------------------------------------------------ the effects: input c->l, c->r, wet signal to c->wl, c->wr. false = nothing left to hear
static void echo_steady(unit *u, const ctx *c, f32 s, f32 ds, f32 f, f32 df, f32 kl, f32 kh, int *loud) { // the usual case: whole delay time, no change
  f32 ll = u->ec.lpl, lr = u->ec.lpr, hl = u->ec.hpl, hr = u->ec.hpr; i16 *t = u->ec.t; int w = u->ec.w, r = w - (int)u->ec.d, lo = 0; if (r < 0) r += RING;
  for (int o = 0; o < BLK;) { // runs that stay below the delay time and the end of the tape
    int n = BLK - o; if (n > 128) n = 128; if (n > RING - w) n = RING - w; if (n > RING - r) n = RING - r;
    f32 *wl = c->wl + o, *wr = c->wr + o; const f32 *xl = c->l + o, *xr = c->r + o; const i16 *q = t + 2 * r; i16 *p = t + 2 * w; static f32 a[128], b[128];
    X4 for (int i = 0; i < n; i++) { a[i] = q[2 * i] * (1 / TAPE) + DN; b[i] = q[2 * i + 1] * (1 / TAPE) + DN; }
    for (int i = 0; i < n; i++) { ll += kl * (a[i] - ll); lr += kl * (b[i] - lr); hl += kh * (ll - hl); hr += kh * (lr - hr); wl[i] = ll - hl; wr[i] = lr - hr; }
    X4 for (int i = 0; i < n; i++) { s += ds; f += df; a[i] = xl[i] * s + wl[i] * f; b[i] = xr[i] * s + wr[i] * f; }
    X2 for (int i = 0; i < n; i++) { int g = tape2(a[i]), h = tape2(b[i]); p[2 * i] = g; p[2 * i + 1] = h; lo |= ((g + 2) | (h + 2)) & ~3; }
    o += n; if ((w += n) == RING) w = 0; if ((r += n) == RING) r = 0;
  }
  u->ec.lpl = ll; u->ec.lpr = lr; u->ec.hpl = hl; u->ec.hpr = hr; u->ec.w = w; *loud = lo;
}
static bool fx_echo(unit *u, inst *in, const ctx *c, bool on) {
  if (!u->ec.t) return on;
  f32 bt = u->beats; while (bt * c->spb > RING - 8) bt *= 0.5f;
  bool cur = u->type == FX_ECHO; int w = u->ec.w, val = u->ec.valid, loud = 0;
  f32 T = cur || u->ec.d == 0 ? (f32)(int)(bt * c->spb + 0.5f) : (f32)(int)(u->ec.d + 0.5f), d = u->ec.d; // a tail keeps its time
  if (!val) { d = T; u->ec.lpl = u->ec.lpr = u->ec.hpl = u->ec.hpr = 0; }
  f32 fb = in->a * (1.4f - 0.4f * in->a), top = on ? 1 : cur ? 0.85f : 0.7f; if (fb > top) fb = top; // after switching off even an endless echo ends
  f32 f = u->ec.fb, df = (fb - f) * (1.0f / BLK), kl, kh; tone(in->b, 25, 12000, &kl, &kh);
  f32 s = in->send, ds = ((on ? 1 : 0) - s) * (1.0f / BLK), ll = u->ec.lpl, lr = u->ec.lpr, hl = u->ec.hpl, hr = u->ec.hpr; i16 *t = u->ec.t;
  if (d == T && T >= 128 && T + 2 < val) { u->ec.d = d; echo_steady(u, c, s, ds, f, df, kl, kh, &loud); u->ec.valid = mx_iclamp(val + BLK, 0, RING); goto done; }
  for (int i = 0; i < BLK; i++) {
    f32 e = T - d, yl = 0, yr = 0;
    if (e != 0) { if (fabs1(e) < 0.01f) d = T; else d += mx_clamp(e * (1.0f / 1500), -0.9f, 0.5f); } // the tape changes speed, at most an octave
    int k = (int)d; f32 fr = d - k;
    if (k + 2 < val) {
      int p = w - k; if (p < 0) p += RING;
      if (fr == 0) { yl = t[2 * p]; yr = t[2 * p + 1]; }
      else {
        int a = p + 1 == RING ? 0 : p + 1, x = p ? p - 1 : RING - 1, y = x ? x - 1 : RING - 1;
        yl = herm(t[2 * a], t[2 * p], t[2 * x], t[2 * y], fr); yr = herm(t[2 * a + 1], t[2 * p + 1], t[2 * x + 1], t[2 * y + 1], fr);
      }
      yl *= 1 / TAPE; yr *= 1 / TAPE;
    }
    ll += kl * (yl - ll) + DN; lr += kl * (yr - lr) + DN; hl += kh * (ll - hl) + DN; hr += kh * (lr - hr) + DN;
    c->wl[i] = yl = ll - hl; c->wr[i] = yr = lr - hr;
    s += ds; f += df;
    int a = tape2(c->l[i] * s + yl * f), b = tape2(c->r[i] * s + yr * f); t[2 * w] = a; t[2 * w + 1] = b;
    loud |= (a + 2) & ~3; loud |= (b + 2) & ~3;
    if (++w == RING) w = 0;
    if (val < RING) val++;
  }
  u->ec.d = d; u->ec.w = w; u->ec.valid = val; u->ec.lpl = ll; u->ec.lpr = lr; u->ec.hpl = hl; u->ec.hpr = hr;
done:
  in->send = on ? 1 : 0; u->ec.fb = fb;
  u->ec.quiet = loud ? 0 : u->ec.quiet + BLK;
  if (on || u->ec.quiet < d + 2 * BLK) return true;
  u->ec.valid = 0; return false;
}

// Runs at half the sample rate: a room has little above 7 kHz, and it costs half. 3 all-passes per side, then 8 delay lines mixed by a Hadamard matrix.
#define HN 64                 // half-rate frames per pass
static bool fx_reverb(unit *u, inst *in, const ctx *c, bool on) {
  f32 T = 0.25f * mx_exp2(in->a * 6), x = 2 * in->b - 1, kd = pole(2 * (x < 0 ? 5500 * mx_exp2(x * 2.6f) : 5500 * mx_exp2(x))), kh = pole(2 * (x > 0 ? 60 * mx_exp2(x * 3.9f) : 60));
  f32 g[NL], per = -2 * 9.9657843f / (T * SR), out, s = in->send, ds = ((on ? 1 : 0) - s) * (1.0f / BLK), pk = 0;
  for (int j = 0; j < NL; j++) g[j] = 0.35355339f * mx_exp2(per * rv_len[j]);
  out = 1.5f * mx_sqrt(1 - mx_exp2(per * 1372));                          // long rooms build up more: hold the level
  if (u->rv.out == 0) { u->rv.out = out; for (int j = 0; j < NL; j++) u->rv.g[j] = g[j]; }
  f32 om = u->rv.out, dom = (out - om) * (2.0f / BLK);
  static f32 t[NL][HN], v[2][HN];
  for (int o = 0; o < BLK / 2; o += HN) {
    for (int ch = 0; ch < 2; ch++) {
      const f32 *p = (ch ? c->r : c->l) + 2 * o; f32 a = u->rv.in[ch][0], b = u->rv.in[ch][1], e = s;
      X2 for (int i = 0; i < HN; i++) { f32 y = p[2 * i] * e, z = p[2 * i + 1] * (e + ds); e += 2 * ds; v[ch][i] = (a + 3 * (b + y) + z) * 0.125f + DN; a = y; b = z; }
      u->rv.in[ch][0] = a; u->rv.in[ch][1] = b;
    }
    s += ds * (2 * HN);
    for (int j = 0; j < 3; j++) {
      f32 *b = u->rv.ap[j], *d = u->rv.ap[j + 3]; int k = u->rv.aw[j], m = u->rv.aw[j + 3], K = ap_len[j], M = ap_len[j + 3];
      X2 for (int i = 0; i < HN; i++) { f32 p = b[k], q = d[m], y = v[0][i] + 0.6f * p, z = v[1][i] + 0.6f * q; b[k] = y; d[m] = z; v[0][i] = p - 0.6f * y; v[1][i] = q - 0.6f * z; if (++k == K) k = 0; if (++m == M) m = 0; }
      u->rv.aw[j] = k; u->rv.aw[j + 3] = m;
    }
    f32 ph = u->rv.ph; u->rv.ph += 1.4f * HN / SR; if (u->rv.ph >= 1) u->rv.ph -= 1;
    for (int j = 0; j < NL; j += 2) { // two lines at a time: the processor fills the waiting time of one with the other
      const f32 *b = u->rv.line[j], *d = u->rv.line[j + 1]; int L = rv_len[j], M = rv_len[j + 1], r = u->rv.w[j], m = u->rv.w[j + 1];
      f32 lp = u->rv.lp[j], lq = u->rv.lp[j + 1], dj = (g[j] - u->rv.g[j]) * (2.0f / BLK), dk = (g[j + 1] - u->rv.g[j + 1]) * (2.0f / BLK), gj = u->rv.g[j] + dj * o, gk = u->rv.g[j + 1] + dk * o;
      if (j == 0 || j == 6) { // two of the lines drift slowly, against ringing
        f32 q = ph + (j ? 0.25f : 0), a = 5 + 4 * mx_sin(q), da = (5 + 4 * mx_sin(q + 1.4f * HN / SR) - a) * (1.0f / HN);
        for (int i = 0; i < HN; i++, a += da) {
          int k = (int)a, y = r + k; f32 f = a - k; if (y >= L) y -= L; int z = y + 1 == L ? 0 : y + 1; f32 w = b[y] + (b[z] - b[y]) * f;
          lp += kd * (w - lp); lq += kd * (d[m] - lq); t[j][i] = lp * gj; t[j + 1][i] = lq * gk; gj += dj; gk += dk; if (++r == L) r = 0; if (++m == M) m = 0;
        }
      } else X2 for (int i = 0; i < HN; i++) { lp += kd * (b[r] - lp); lq += kd * (d[m] - lq); t[j][i] = lp * gj; t[j + 1][i] = lq * gk; gj += dj; gk += dk; if (++r == L) r = 0; if (++m == M) m = 0; }
      u->rv.lp[j] = lp; u->rv.lp[j + 1] = lq;
    }
    f32 hl = u->rv.hl, hr = u->rv.hr, zl = u->rv.zl, zr = u->rv.zr, *wl = c->wl + 2 * o, *wr = c->wr + 2 * o;
    X2 for (int i = 0; i < HN; i++) {
      f32 a0 = t[0][i], a1 = t[1][i], a2 = t[2][i], a3 = t[3][i], a4 = t[4][i], a5 = t[5][i], a6 = t[6][i], a7 = t[7][i], b0, b1, b2, b3, b4, b5, b6, b7, p = v[0][i], q = v[1][i];
      b0 = a0 + a1; b1 = a0 - a1; b2 = a2 + a3; b3 = a2 - a3; b4 = a4 + a5; b5 = a4 - a5; b6 = a6 + a7; b7 = a6 - a7;
      a0 = b0 + b2; a2 = b0 - b2; a1 = b1 + b3; a3 = b1 - b3; a4 = b4 + b6; a6 = b4 - b6; a5 = b5 + b7; a7 = b5 - b7;
      t[0][i] = a0 + a4 + p; t[4][i] = a0 - a4 + p; t[1][i] = a1 + a5 + q; t[5][i] = a1 - a5 + q;
      t[2][i] = a2 + a6 - p; t[6][i] = a2 - a6 + p; t[3][i] = a3 + a7 - q; t[7][i] = a3 - a7 + q;
      f32 yl = a0 + a2 * 0.7f - a5, yr = a1 + a3 * 0.7f - a4; // taps after the mixing: every line is in both sides, differently
      hl += kh * (yl - hl) + DN; hr += kh * (yr - hr) + DN; om += dom; yl = (yl - hl) * om; yr = (yr - hr) * om;
      wl[2 * i] = (zl + yl) * 0.5f; wr[2 * i] = (zr + yr) * 0.5f; wl[2 * i + 1] = zl = yl; wr[2 * i + 1] = zr = yr;
      yl = fabs1(yl) + fabs1(yr); if (yl > pk) pk = yl;
    }
    u->rv.hl = hl; u->rv.hr = hr; u->rv.zl = zl; u->rv.zr = zr;
    for (int j = 0; j < NL; j++) { f32 *b = u->rv.line[j]; int L = rv_len[j], w = u->rv.w[j], n = L - w; if (n > HN) n = HN; memcpy(b + w, t[j], n * 4u); memcpy(b, t[j] + n, (HN - n) * 4u); w += HN; u->rv.w[j] = w >= L ? w - L : w; }
  }
  u->rv.out = out; for (int j = 0; j < NL; j++) u->rv.g[j] = g[j];
  in->send = on ? 1 : 0; u->rv.quiet = pk > 1e-5f ? 0 : u->rv.quiet + BLK;
  return on || u->rv.quiet < 4096;
}

static bool fx_flanger(unit *u, inst *in, const ctx *c, bool on) {
  f32 fb = u->fl.fb, gi = u->fl.gi, fe = (in->b - 0.5f) * 1.8f, ge = mx_sqrt(1 - fe * fe), df = (fe - fb) * (1.0f / BLK), dg = (ge - gi) * (1.0f / BLK), *t = u->fl.t; int w = u->fl.w;
  for (int o = 0; o < BLK; o += SUB) {
    f32 p = cycle(c->b + (double)c->db * (o + SUB), u->beats * 4);
    u->fl.lfl += 0.12f * (0.5f + in->a * -0.5f * mx_cos(p) - u->fl.lfl); u->fl.lfr += 0.12f * (0.5f + in->a * -0.5f * mx_cos(p + 0.2f) - u->fl.lfr);
    f32 dl = u->fl.dl, dr = u->fl.dr, sl = (10 * mx_exp2(4.7f * u->fl.lfl) - dl) * (1.0f / SUB), sr = (10 * mx_exp2(4.7f * u->fl.lfr) - dr) * (1.0f / SUB); // 0.3 .. 8 ms
    for (int i = o; i < o + SUB; i++) {
      dl += sl; dr += sr; fb += df; gi += dg; int k = (int)dl, m = (int)dr; f32 f = dl - k, g = dr - m;
      f32 a = t[((w - k) & (FLN - 1)) * 2], b = t[((w - k - 1) & (FLN - 1)) * 2], x = t[((w - m) & (FLN - 1)) * 2 + 1], y = t[((w - m - 1) & (FLN - 1)) * 2 + 1];
      a += (b - a) * f; x += (y - x) * g; c->wl[i] = a; c->wr[i] = x;
      t[2 * w] = clip2(c->l[i] * gi + a * fb) + DN; t[2 * w + 1] = clip2(c->r[i] * gi + x * fb) + DN; w = (w + 1) & (FLN - 1);
    }
    u->fl.dl = dl; u->fl.dr = dr;
  }
  u->fl.w = w; u->fl.fb = fe; u->fl.gi = ge; return on;
}

static bool fx_phaser(unit *u, inst *in, const ctx *c, bool on) { // six all-passes; both sides in one loop, so that one waits while the other works
  f32 fb = u->ph.fb, gi = u->ph.gi, fe = (in->b - 0.5f) * 1.7f, ge = mx_sqrt(1 - fe * fe), df = (fe - fb) * (1.0f / BLK), dg = (ge - gi) * (1.0f / BLK);
  f32 *s = u->ph.s[0], *z = u->ph.s[1], v = u->ph.y[0], w = u->ph.y[1], k = u->ph.c[0], m = u->ph.c[1];
  for (int o = 0; o < BLK; o += SUB) {
    f32 p = cycle(c->b + (double)c->db * (o + SUB), u->beats * 4), t, dk, dm;
    u->ph.lfl += 0.12f * (0.5f + in->a * -0.5f * mx_cos(p) - u->ph.lfl); u->ph.lfr += 0.12f * (0.5f + in->a * -0.5f * mx_cos(p + 0.2f) - u->ph.lfr);
    t = tan_w(220 * mx_exp2(4.4f * u->ph.lfl)); dk = ((t - 1) / (t + 1) - k) * (1.0f / SUB); // 220 .. 4600 Hz
    t = tan_w(220 * mx_exp2(4.4f * u->ph.lfr)); dm = ((t - 1) / (t + 1) - m) * (1.0f / SUB);
    for (int i = o; i < o + SUB; i++) {
      k += dk; m += dm; fb += df; gi += dg; v = clip2(c->l[i] * gi + v * fb) + DN; w = clip2(c->r[i] * gi + w * fb) + DN;
#define AP(j) { f32 a = s[j], b = z[j], q = v - k * a, e = w - m * b; v = k * q + a; w = m * e + b; s[j] = q; z[j] = e; }
      AP(0) AP(1) AP(2) AP(3) AP(4) AP(5)
      c->wl[i] = v; c->wr[i] = w;
    }
  }
  u->ph.y[0] = v; u->ph.y[1] = w; u->ph.c[0] = k; u->ph.c[1] = m; u->ph.fb = fe; u->ph.gi = ge; return on;
}

static bool fx_crush(unit *u, inst *in, const ctx *c, bool on) {
  f32 bits = 1 + 14 * (1 - in->a) * (1 - 0.35f * in->a), L = mx_exp2(bits), R = 1 / L, inc = mx_exp2(-5.5f * in->b), n = u->cr.cnt, hl = u->cr.hl, hr = u->cr.hr; // L steps up and L down
  for (int i = 0; i < BLK; i++) {
    n += inc;
    if (n >= 1) { n -= 1; hl = ((i32)(mx_clamp(c->l[i], -4, 4) * L + 262144.5f) - 262144) * R; hr = ((i32)(mx_clamp(c->r[i], -4, 4) * L + 262144.5f) - 262144) * R; }
    c->wl[i] = hl; c->wr[i] = hr;
  }
  u->cr.cnt = n; u->cr.hl = hl; u->cr.hr = hr; return on;
}

static void hist_write(unit *u, const f32 *l, const f32 *r) {
  i16 *t = u->hi.t; int w = u->hi.w, cap = u->hi.mono ? RING * 2 : RING;
  for (int i = 0; i < BLK; i++) { if (u->hi.mono) t[w] = tape((l[i] + r[i]) * 0.5f); else { t[2 * w] = tape(l[i]); t[2 * w + 1] = tape(r[i]); } if (++w == cap) w = 0; }
  u->hi.w = w; u->hi.valid = mx_iclamp(u->hi.valid + BLK, 0, cap);
}

#define NGATE 10
static const u16 gate_pat[NGATE] = { 0xFFFF, 0x5555, 0xDDDD, 0xCCCC, 0x4949, 0x7777, 0x1449, 0x1111, 0x6D6D, 0xF511 }; // bit 0 = first step
static const u8 slice_pat[6][16] = { // which earlier step is played: never a later one
  { 0, 0, 2, 2, 4, 4, 6, 6, 8, 8, 10, 10, 12, 12, 14, 14 }, { 0, 1, 2, 3, 0, 1, 2, 3, 0, 1, 2, 3, 0, 1, 2, 3 }, { 0, 1, 0, 1, 4, 5, 4, 5, 8, 9, 8, 9, 12, 13, 12, 13 },
  { 0, 1, 2, 3, 4, 5, 6, 7, 0, 1, 2, 3, 4, 5, 6, 7 }, { 0, 1, 0, 3, 4, 1, 4, 0, 8, 9, 2, 3, 12, 8, 4, 0 }, { 0, 1, 2, 3, 0, 1, 2, 3, 0, 1, 0, 1, 0, 0, 0, 0 } };
static bool fx_gate(unit *u, inst *in, const ctx *c, bool on) { // u->hi already holds this block
  f32 step = u->beats * 0.25f; if (step < 0.0625f) step = 0.0625f;
  f32 sf = step * c->spb, len = 0.1f + 0.9f * in->b, edge = mx_clamp(sf * 0.05f, 16, 130), inc = c->db / step; if (len > 0.985f) len = 2;
  edge = 1 / edge; double x = c->b / (double)step, fl = floord(x); int st = (int)fl, pat = mx_iclamp((int)(u->p[1] * 16), 0, 15), base = u->hi.w - BLK; f32 ph = (f32)(x - fl), g = u->ga.g;
  const i16 *t = u->hi.mono ? NULL : u->hi.t;
  for (int i = 0; i < BLK; i++, ph += inc) {
    if (ph >= 1) { ph -= 1; st++; } else if (ph < 0) { ph += 1; st--; }
    if (st != u->ga.step) {
      int s = st & 15, d = 0; u->ga.step = st; u->ga.open = pat >= NGATE || (gate_pat[pat] >> s & 1);
      if (pat >= NGATE && t) { int k = s - slice_pat[pat - NGATE][s], room = u->hi.valid - 2 * BLK; while (k > 0 && k * sf > room) k -= 4; if (k > 0) d = (int)(k * sf + 0.5f); }
      u->ga.want = d;
    }
    if (u->ga.want != u->ga.d1 && u->ga.x == 0) { u->ga.d0 = u->ga.d1; u->ga.d1 = u->ga.want; u->ga.x = XF; } // waits for a crossfade that still runs
    f32 l = c->l[i], r = c->r[i];
    if (u->ga.d1 | u->ga.x) {
      f32 v[4]; int d[2] = { u->ga.d1, u->ga.d0 };
      for (int j = 0; j < 2; j++) if (d[j] && t) { int p = base + i - d[j]; if (p < 0) p += RING; v[2 * j] = t[2 * p] * (1 / TAPE); v[2 * j + 1] = t[2 * p + 1] * (1 / TAPE); } else { v[2 * j] = l; v[2 * j + 1] = r; }
      f32 m = u->ga.x * (1.0f / XF); if (u->ga.x) u->ga.x--;
      l = v[0] + (v[2] - v[0]) * m; r = v[1] + (v[3] - v[1]) * m;
    }
    if (u->ga.open && ph < len) { g += edge; if (g > 1) g = 1; } else { g -= edge; if (g < 0) g = 0; }
    f32 a = g * g * (3 - 2 * g); c->wl[i] = l * a; c->wr[i] = r * a;
  }
  u->ga.g = g; return on;
}

static HOT void roll_rd(const unit *u, i64 q, f32 *l, f32 *r) {
  const i16 *t = u->hi.t; int cap = u->hi.mono ? RING * 2 : RING, p = u->ro.w + (i32)(q >> 32); f32 f = (u32)q * (1 / 4294967296.0f);
  if (p < 0) p += cap;
  int a = p ? p - 1 : cap - 1, x = p + 1 >= cap ? 0 : p + 1, y = x + 1 >= cap ? 0 : x + 1;
  if (u->hi.mono) *l = *r = herm(t[a], t[p], t[x], t[y], f) * (1 / TAPE);
  else { *l = herm(t[2 * a], t[2 * p], t[2 * x], t[2 * y], f) * (1 / TAPE); *r = herm(t[2 * a + 1], t[2 * p + 1], t[2 * x + 1], t[2 * y + 1], f) * (1 / TAPE); }
}
static HOT void roll_step(const unit *u, loop_t *o, i64 xf, f32 rx, f32 *l, f32 *r) { // the end of the loop blends into what came before its start
  roll_rd(u, o->q, l, r);
  if (o->q > -xf) { f32 a, b, x = (f32)(i32)((o->q + xf) >> 16) * rx; roll_rd(u, o->q - o->len, &a, &b); *l += (a - *l) * x; *r += (b - *r) * x; }
  o->q += o->inc; if (o->q >= 0) o->q -= o->len; else if (o->q < -o->len) o->q += o->len;
}
static f32 roll_need(f32 beats, double spb) { return (f32)((double)beats * spb) + XF + 8; }
static f32 roll_size(const unit *u, f32 spb) { f32 s = mx_clamp(u->beats, 1 / 32.0f, 4); while (roll_need(s, spb) > RING * 2) s *= 0.5f; return s; }
static bool roll_start(unit *u, const ctx *c) { // called before the block is recorded; true when the loop is in the box
  f32 s = roll_size(u, c->spb), need = roll_need(s, c->spb); bool mono = u->hi.mono ? need > RING * 0.96f : need > RING;
  if (mono != u->hi.mono) { u->hi.mono = mono; u->hi.w = u->hi.valid = 0; }        // loops above 1.6 s fit in mono only
  if (!u->on || u->hi.valid < need) return false;
  int cap = mono ? RING * 2 : RING; u->hi.rolling = true;
  u->ro.w = u->hi.w >= 3 ? u->hi.w - 3 : u->hi.w - 3 + cap; u->ro.spb = c->spb; u->ro.at = c->b - 3 / (double)c->spb; u->ro.el = 0;
  u->ro.rec = 0; u->ro.gap = false; u->ro.keep = roll_need(s < 1 ? 1 : s, c->spb);
  u->ro.lp.beats = 0; u->ro.gate = u->ro.fade = 1; u->ro.lpl = u->ro.lpr = u->ro.hpl = u->ro.hpr = 0; return true;
}
static void roll_listen(unit *u, const f32 *l, const f32 *r) { // records on behind the loop, so that the next press has its history. Stops before it eats the loop or the last beat
  f32 k = roll_need(u->ro.lp.beats, u->ro.spb); if (k < u->ro.keep) k = u->ro.keep;
  if (u->ro.gap || (u->hi.mono ? RING * 2 : RING) - u->ro.rec - BLK < k) { u->ro.gap = true; return; }
  hist_write(u, l, r); u->ro.rec += BLK;
}
static bool fx_roll(unit *u, inst *in, const ctx *c, bool on) {
  if (!u->hi.rolling) return on;
  f32 s = roll_size(u, (f32)u->ro.spb), room = u->hi.valid - u->ro.rec; while (roll_need(s, u->ro.spb) > room && s > 0.01f) s *= 0.5f;
  loop_t old = u->ro.lp, *o = &u->ro.lp; double x = (c->b - u->ro.at) / (double)s, len = (double)s * u->ro.spb, olen = (double)old.beats * u->ro.spb; x -= floord(x);
  bool fade = old.beats != 0 && (old.beats != s || c->jump);                       // other size or the beat jumped: 5 ms from the old loop to the new
  o->beats = s; o->len = fix(len); o->q = fix(x * len) - o->len; if (o->q >= 0) o->q -= o->len; o->inc = fix((double)c->db * u->ro.spb);
  int xn = XF, xo = XF; if (xn > len * 0.25) xn = (int)(len * 0.25); if (fade && xo > olen * 0.25) xo = (int)(olen * 0.25);
  i64 xf = (i64)xn << 32, xfo = (i64)xo << 32; f32 rx = 1 / (65536.0f * xn), rxo = 1 / (65536.0f * xo);
  f32 a = 2 * in->a - 1, kl, kh; tone(in->b, 0.01f, 30000, &kl, &kh); u->ro.el += (double)fabs1(c->db) * BLK;
  f32 ft = a < 0 ? mx_exp2(1.6f * a * (f32)u->ro.el) : 1, dg = (ft - u->ro.fade) * (1.0f / BLK), fg = u->ro.fade, g = u->ro.gate;
  i64 shut = a > 0.02f ? fix(-len * (double)(0.85f * a)) : 1; if (!on) shut = 1;             // chopped: the last part of each repeat is silent
  f32 ll = u->ro.lpl, lr = u->ro.lpr, hl = u->ro.hpl, hr = u->ro.hpr;
  for (int i = 0; i < BLK; i++) {
    f32 l, r; bool open = o->q < shut; roll_step(u, o, xf, rx, &l, &r);
    if (fade && i < XF) { f32 m, n, k = 1 - i * (1.0f / XF); roll_step(u, &old, xfo, rxo, &m, &n); l += (m - l) * k; r += (n - r) * k; }
    if (open) { g += 1.0f / 100; if (g > 1) g = 1; } else { g -= 1.0f / 100; if (g < 0) g = 0; }
    fg += dg; f32 k = g * fg;
    ll += kl * (l - ll) + DN; lr += kl * (r - lr) + DN; hl += kh * (ll - hl) + DN; hr += kh * (lr - hr) + DN;
    c->wl[i] = (ll - hl) * k; c->wr[i] = (lr - hr) * k;
  }
  u->ro.gate = g; u->ro.fade = ft; u->ro.lpl = ll; u->ro.lpr = lr; u->ro.hpl = hl; u->ro.hpr = hr; return on;
}

static bool fx_noise(unit *u, inst *in, const ctx *c, bool on) {
  f32 step = fabs1(c->db) * SUB / (u->beats * 4), k = 1.4f * mx_exp2(-4 * in->b), amp = 0.8f * mx_exp2(1.4f * in->b), top = 1.4f + 5.1f * in->a;
  for (int o = 0; o < BLK; o += SUB) {
    if (on) { u->no.t += step; if (u->no.t > 1) u->no.t = 1; }
    u->no.f += 0.2f * (u->no.t * top - u->no.f);                                    // octaves above 150 Hz
    f32 g = tan_w(150 * mx_exp2(u->no.f)), a1 = 1 / (1 + g * (g + k)), a2 = g * a1, a3 = g * a2, m = k * amp * (0.35f + 0.65f * u->no.t);
    for (int ch = 0; ch < 2; ch++) {
      f32 *y = ch ? c->wr : c->wl, s1 = u->no.s[ch][0], s2 = u->no.s[ch][1];
      for (int i = o; i < o + SUB; i++) {
        seed = seed * 1664525u + 1013904223u; f32 x = (i32)seed * (1 / 2147483648.0f), v3 = x - s2, v1 = a1 * s1 + a2 * v3, v2 = s2 + a2 * s1 + a3 * v3;
        s1 = 2 * v1 - s1; s2 = 2 * v2 - s2; y[i] = v1 * m;
      }
      u->no.s[ch][0] = s1; u->no.s[ch][1] = s2;
    }
  }
  return on;
}

static bool fx_ring(unit *u, inst *in, const ctx *c, bool on) {
  f32 p = u->rm.ph, f = u->rm.f;
  for (int o = 0; o < BLK; o += SUB) {
    f32 t = 20 * mx_exp2(7.6f * in->a + 2 * in->b * mx_sin(cycle(c->b + (double)c->db * (o + SUB), u->beats))) * (1.0f / SR), df = (mx_clamp(t, 0, 0.45f) - f) * (0.3f / SUB);
    for (int i = o; i < o + SUB; i++) { f += df; p += f; if (p >= 1) p -= 1; f32 m = sine(p); c->wl[i] = c->l[i] * m; c->wr[i] = c->r[i] * m; }
  }
  u->rm.ph = p; u->rm.f = f; return on;
}

typedef bool (*fx_fn)(unit *, inst *, const ctx *, bool);
static const fx_fn fn[FX_COUNT] = { fx_echo, fx_reverb, fx_flanger, fx_phaser, fx_crush, fx_gate, fx_roll, fx_noise, fx_ring };

static void fresh(unit *u, int t) { // a type starts from silence and its input fades in; delay lines that ended quietly need no clearing
  if (t == FX_FLANGER) { memset(u->fl.t, 0, FLN * 8); u->fl.fb = u->fl.gi = 0; u->fl.lfl = u->fl.lfr = 0.5f; u->fl.dl = u->fl.dr = 51; }
  if (t == FX_PHASER) { memset(&u->ph, 0, sizeof u->ph); u->ph.lfl = u->ph.lfr = 0.5f; u->ph.c[0] = u->ph.c[1] = -0.8f; }
  if (t == FX_CRUSH) u->cr.cnt = 1;
  if (t == FX_GATE) { u->ga.step = -(1 << 30); u->ga.g = 1; u->ga.open = true; u->ga.want = u->ga.d0 = u->ga.d1 = u->ga.x = 0; }
  if (t == FX_NOISE) memset(&u->no, 0, sizeof u->no);
  if (t == FX_RINGMOD) u->rm.f = 20 * mx_exp2(7.6f * u->p[1]) * (1.0f / SR);
  if (t == FX_ECHO) { u->ec.valid = u->ec.quiet = 0; u->ec.fb = 0; }
  if (t == FX_REVERB) { u->rv.quiet = 0; u->rv.out = 0; }
}

// ------------------------------------------------------------------ interface
void fx_init(void) {
  memset(U, 0, sizeof U); memset(ring_used, 0, sizeof ring_used); seed = 1; ready = true;
  for (int i = 0; i < NRING; i++) if (!(ring[i] = arena_alloc(RING * 4, 32))) ready = false;
  for (int k = 0; k < 2; k++) {
    unit *u = &U[k]; u->type = k ? FX_REVERB : FX_ECHO; u->p[0] = u->p[1] = u->p[2] = 0.5f; u->beats = k ? 1 : 0.5f; u->dry = 1;
    for (int j = 0; j < NL; j++) if (!(u->rv.line[j] = arena_alloc(rv_len[j] * 4u, 32))) ready = false;
    for (int j = 0; j < 6; j++) if (!(u->rv.ap[j] = arena_alloc(ap_len[j] * 4u, 32))) ready = false;
    if (!(u->fl.t = arena_alloc(FLN * 8, 32))) ready = false;
  }
}
void fx_type(int u, int type) { if ((u32)u < 2 && (u32)type < FX_COUNT) U[u].type = type; }
void fx_on(int u, bool on) { if ((u32)u < 2) U[u].on = on; }
void fx_param(int u, int p, f32 v) { if ((u32)u < 2 && p >= P_WET && p <= P_FXB) U[u].p[p - P_WET] = v > 0 ? v < 1 ? v : 1 : 0; }
void fx_beats(int u, f32 b) { if ((u32)u < 2) U[u].beats = b > 1 / 32.0f ? b < 32 ? b : 32 : 1 / 32.0f; }

static bool clock_to(unit *u, f32 bpm, double beat, ctx *c) { // the own beat meets the given one at the end of each block, so there are no steps
  double e = (double)bpm * (BLK / (60.0 * SR)), dl = beat - u->last, end; bool jump = false;
  if (!u->started) { u->b = beat; u->started = true; dl = e; }
  u->last = beat;
  if (dl == 0) end = u->b + e;                                                    // stopped clock: go on alone
  else {
    double err = beat - u->b; if (err > 0.02 || err < -0.02) { u->b = beat; jump = true; }
    if (dl > 8 * e || dl < -8 * e) dl = e;                                          // that is a jump, not a speed: nothing may run away
    double off = dl - e, ch = dl - u->dl;                                           // a clock at another speed than bpm says, or backwards: follow it once it is steady
    end = beat + ((off > 0.5 * e || off < -0.5 * e) && ch < 0.5 * e && ch > -0.5 * e ? dl : e);
  }
  u->dl = dl; c->b = u->b; c->db = (f32)((end - u->b) * (1.0 / BLK)); c->jump = jump; u->b = end; return jump;
}

void fx_run(int k, f32 *l, f32 *r, f32 bpm, double beat) {
  if ((u32)k > 1 || !ready) return;
  static f32 il[BLK], ir[BLK], wl[BLK], wr[BLK]; unit *u = &U[k]; f32 sum = 0;
  if (!(bpm > 0)) bpm = 120;
  bpm = mx_clamp(bpm, 20, 400); if (!(beat > -5e7 && beat < 5e7)) beat = 0;
  for (int i = 0; i < BLK; i++) sum += l[i] * l[i] + r[i] * r[i];
  if (!(sum < 1e6f)) { memset(l, 0, BLK * 4); memset(r, 0, BLK * 4); }             // nothing broken may enter the loops
  ctx c = { il, ir, wl, wr, 60.0f * SR / bpm, 0, 0, false }; clock_to(u, bpm, beat, &c);
  int cur = u->type; bool hist = cur == FX_ROLL || cur == FX_GATE, fresh_on = u->on && !u->was_on; u->was_on = u->on;
  // tapes
  if (cur != FX_ECHO && u->ec.t && !u->in[FX_ECHO].act) ring_put(&u->ec.t);
  if (!hist && u->hi.t && !u->in[FX_ROLL].act && !u->in[FX_GATE].act) { ring_put(&u->hi.t); u->hi.rolling = false; }
  if (cur == FX_ECHO && !u->ec.t && (u->ec.t = ring_get())) u->ec.w = u->ec.valid = 0;
  if (hist && !u->hi.t && (u->hi.t = ring_get())) { u->hi.w = u->hi.valid = 0; u->hi.mono = u->hi.rolling = false; }
  if (u->hi.t) {
    if (u->hi.rolling && !u->in[FX_ROLL].act) { u->hi.rolling = false; if (u->ro.gap) u->hi.valid = 0; } // roll over; after a long one listen again
    if (cur == FX_GATE && !u->hi.rolling && u->hi.mono) { u->hi.mono = false; u->hi.w = u->hi.valid = 0; }
    if (cur == FX_ROLL && !u->hi.rolling && !u->in[FX_GATE].act) roll_start(u, &c);
    if ((hist || u->in[FX_GATE].act) && !u->hi.rolling) hist_write(u, l, r); else if (u->hi.rolling) roll_listen(u, l, r);
  }
  bool on = u->on && (cur != FX_ROLL || u->hi.rolling) && (cur != FX_ECHO || u->ec.t);
  // dry part
  f32 w = u->p[0], dt = 1; if (on) dt = cur <= FX_REVERB ? (w < 0.5f ? 1 : 2 - 2 * w) : cur <= FX_PHASER ? 1 - 0.5f * w : cur == FX_NOISE ? 1 : 1 - w;
  f32 d = u->dry, dd = (dt - d) * (1.0f / BLK); u->dry = dt; bool any = on; for (int t = 0; t < FX_COUNT; t++) any |= u->in[t].act;
  if (!any && d == 1 && dt == 1) return;
  memcpy(il, l, sizeof il); memcpy(ir, r, sizeof ir);
  if (d != 1 || dt != 1) for (int i = 0; i < BLK; i++) { d += dd; l[i] *= d; r[i] *= d; }
  // wet parts: the current type and whatever still rings
  for (int t = 0; t < FX_COUNT; t++) {
    inst *in = &u->in[t]; bool me = t == cur, run = me && on, tail = t <= FX_REVERB; f32 gt;
    if (!in->act) { if (!run) continue; in->act = true; in->kill = false; in->g = in->send = 0; in->a = u->p[1]; in->b = u->p[2]; fresh(u, t); }
    if (me) { in->a += 0.2f * (u->p[1] - in->a); in->b += 0.2f * (u->p[2] - in->b); in->wet = tail ? w * (2 - w) : t <= FX_PHASER ? 0.5f * w : t == FX_NOISE ? w * w : w; in->kill = false; }
    if (t == FX_NOISE && me && fresh_on) u->no.t = 0;
    gt = in->kill ? 0 : run || tail ? in->wet : t == FX_NOISE && in->g > 1e-4f ? in->g * 0.8f : 0;
    memset(wl, 0, sizeof wl); memset(wr, 0, sizeof wr);
    bool alive = fn[t](u, in, &c, run); f32 g = in->g, dg = (gt - g) * (1.0f / BLK);
    X4 for (int i = 0; i < BLK; i++) { g += dg; l[i] += wl[i] * g; r[i] += wr[i] * g; }
    in->g = gt; in->act = tail ? alive && !in->kill : alive || gt > 0;
  }
}
