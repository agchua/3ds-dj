// Two decks. One reader (rd) makes the sound, one ideal playhead (pos) keeps the time; both are 32.32 fixed point track frames.
// Varispeed: rd = pos. Keylock: rd runs at the pitch rate and is spliced back to pos at phase-aligned places, just before attacks when it can.
// Every jump renders the old voice's fade-out ahead of time into a small tail ring, so any number of jumps may overlap without a click.
#include "dj.h"
#define SUB 32                 // control step, 1 ms
#define FADE 160               // jump crossfade, 4.9 ms
#define KFADE 256              // keylock splice, 7.8 ms
#define TAILN 512
#define VMAX 6.f
#define LOW (-2 * SR)          // scratching may go this far before the start
#define CORW 480               // frames compared by the splice search
#define NON 8
#define SETS 6
#define Q1 4294967296.0

typedef struct {
  track_t *t; trk_cache *c; u32 gen; bool loaded, had; // had: some audio was there at the last look
  i64 pos, rd, a, b, ghost, ga, gb, oa, ob, mute_to; // ghost wraps in ga..gb; oa..ob = the loop to restore after a roll
  int pre;                                   // rd already jumped ahead over the loop seam: rd = pos + pre * (b - a)
  bool playing, on, touched, glide, synced, keylock, quant, slip, rev, censor, preview, stalled, align, muted, dry /*nothing heard since the load*/, was_ld;
  int lead; f32 gbpm; i32 gbeat; int soft; // head start of a track that still loads, frames; the grid seen last, and blocks during which a changed grid is followed without a jump
  bool loop, have_loop, in_set, ghost_on, gwrap, rolling, oloop, ohave, oin, kl;
  f32 loop_beats, obeats, speed, sp, bend, bend_t, corr, v, s1, scr, m, brake, spinup, rate, shift, pitch;
  f32 fg, dfg, gv, gt, last[2], level, peak;
  int set; double cue;
  f32 tail[2][TAILN]; int tp, tn;
  int mul; f32 pofs, eprev; int estable, cool;  // sync: mul 0 = same tempo, 1 = track counts double, -1 = track counts half
  i32 on_at[NON], sc0, sc, last_on, aimed; int on_n, on_c[16]; f32 ref_l, ref_h, on_pow; bool on_ok; // attacks found ahead of the playhead
  double tap[8]; int tap_n; bool tap_play; u32 tap_t;
} deck_t;
static deck_t D[NDECK];
static i16 *K0, *K1;                          // [513][8], [SETS-1][257][16]
static i16 sbuf[2 * 1600], tbuf[2 * (CORW + 8)]; // audio thread only
static u32 now;                               // frames rendered by deck 0
static struct { f32 bpm; double beat; int deck; bool moving; } M = {0, 0, -1, false};

static f32 fabs_(f32 x) { return x < 0 ? -x : x; }
static f32 copy_sign(f32 x, f32 s) { return s < 0 ? -x : x; }
static double dfloor(double x) { double r; if (!(x > -4e15 && x < 4e15)) return 0; r = (double)(i64)x; return r > x ? r - 1 : r; }
static double dround(double x) { return dfloor(x + .5); }
static double dclamp(double x, double a, double b) { return x < a ? a : x > b ? b : x; }
static i64 qd(double x) { return (i64)(dclamp(x, -1e9, 1e9) * Q1); }
static i64 qf(f32 x) { return (i64)(x * (f32)Q1); }
static double fr(i64 q) { return (double)q * (1 / Q1); }
static i32 in(i64 q) { return (i32)(q >> 32); }
static double fpb(const deck_t *d) { f32 b = d->t ? d->t->bpm : 0; return b >= 20 && b <= 500 ? SR * 60. / (double)b : SR * .5; }
static bool grid(const deck_t *d) { f32 b = d->t ? d->t->bpm : 0; return b >= 20 && b <= 500; }
static double beat_at(const deck_t *d, i64 p) { return d->t ? (fr(p) - d->t->beat0) / fpb(d) : 0; }
static double at_beat(const deck_t *d, double b) { return d->t->beat0 + b * fpb(d); }
static double snap(const deck_t *d, i64 p) { return d->quant && grid(d) ? at_beat(d, dround(beat_at(d, p))) : fr(p); }
static u32 track_end(const deck_t *d) {
  const track_t *t = d->t; u32 ready = t->blocks_ready * BLK, e = t->state == TRK_ERROR ? ready : t->frames;
  if (t->state == TRK_LOADING) { if (!e) e = ~0u; else if (e < ready) e = ready; }
  return e > 1000000000u ? 1000000000u : e;
}

// ------------------------------------------------------------------ interpolation: windowed sinc from tables, narrower when reading faster
static const f32 set_max[SETS] = {1.06f, 1.3f, 1.6f, 2.1f, 3.f, 99.f}, set_fc[SETS] = {1, .8f, .64f, .5f, .34f, .22f};
static f32 bessel(f32 y) { f32 s = 1, u = 1; for (int k = 1; k < 18; k++) { u *= y / (f32)(k * k); s += u; } return s; }
static void make_row(i16 *h, int taps, f32 frac, f32 fc, f32 beta) {
  f32 w[16], sum = 0; int half = taps / 2, best = 0, tot = 0;
  for (int j = 0; j < taps; j++) {
    f32 x = (f32)(j - half + 1) - frac, u = x / (f32)half, y = x * fc;
    f32 s = fabs_(y) < 1e-5f ? 1 : mx_sin(y * .5f) / (y * 3.14159265f);
    w[j] = fabs_(u) >= 1 ? 0 : s * bessel(beta * beta * .25f * (1 - u * u)); sum += w[j];
  }
  for (int j = 0; j < taps; j++) { f32 c = w[j] * 16384.f / sum; h[j] = (i16)(c < 0 ? c - .5f : c + .5f); tot += h[j]; if (h[j] > h[best]) best = j; }
  h[best] = (i16)(h[best] + 16384 - tot);
}
static int pick_set(f32 r, int cur) {
  r = fabs_(r); if (r <= set_max[cur] * 1.01f && (cur == 0 || r > set_max[cur - 1] * .99f)) return cur;
  int s = 0; while (r > set_max[s]) s++;
  return s;
}
// n <= SUB frames from p on, step st changing by ds per frame
static void read_voice(deck_t *d, i64 p, i64 st, i64 ds, int n, int set, f32 *l, f32 *r) {
  static i16 src[2 * 440]; const f32 k = 1.f / 536870912.f;
  i64 e = st + ds * n, mn = st < e ? st : e, mx = st < e ? e : st;
  i32 lo = in(p + (mn < 0 ? mn * n : 0)) - 8, cnt = in(p + (mx > 0 ? mx * n : 0)) + 10 - lo;
  trk_fetch(d->t, d->c, lo, cnt, src); p -= (i64)(lo + (set ? 7 : 3)) * (1ll << 32);
  if (set == 0) {
    for (int i = 0; i < n; i++) {
      u32 f = (u32)p; const i16 *h = K0 + 8 * ((f >> 23) + (f >> 22 & 1)), *s = src + 2 * in(p); i32 x, y;
      x = s[0] * h[0]; y = s[1] * h[0]; x += s[2] * h[1]; y += s[3] * h[1]; x += s[4] * h[2]; y += s[5] * h[2]; x += s[6] * h[3]; y += s[7] * h[3];
      x += s[8] * h[4]; y += s[9] * h[4]; x += s[10] * h[5]; y += s[11] * h[5]; x += s[12] * h[6]; y += s[13] * h[6]; x += s[14] * h[7]; y += s[15] * h[7];
      l[i] = (f32)x * k; r[i] = (f32)y * k; p += st; st += ds;
    }
  } else {
    const i16 *tab = K1 + (set - 1) * 257 * 16;
    for (int i = 0; i < n; i++) {
      u32 f = (u32)p; const i16 *h = tab + 16 * ((f >> 24) + (f >> 23 & 1)), *s = src + 2 * in(p); i32 x = 0, y = 0;
      for (int j = 0; j < 16; j += 2) { x += s[2 * j] * h[j]; y += s[2 * j + 1] * h[j]; x += s[2 * j + 2] * h[j + 1]; y += s[2 * j + 3] * h[j + 1]; }
      l[i] = (f32)x * k; r[i] = (f32)y * k; p += st; st += ds;
    }
  }
}

// ------------------------------------------------------------------ jumps
static void fade_out(deck_t *d, int n) {      // the old voice goes on for n frames, fading, in the tail ring
  f32 l[SUB], r[SUB], g = d->fg * d->gv, dg = g / (f32)n; i64 p = d->rd, st = qf(d->rate);
  if (g <= 0 || !d->t) return;
  for (int k = 0; k < n; k += SUB, p += st * SUB) {
    read_voice(d, p, st, 0, SUB, d->set, l, r);
    f32 *tl = d->tail[0] + ((d->tp + k) & (TAILN - 1)), *tr = d->tail[1] + ((d->tp + k) & (TAILN - 1));
    for (int i = 0; i < SUB; i++, g -= dg) { tl[i] += l[i] * g; tr[i] += r[i] * g; }
  }
  if (d->tn < n) d->tn = n;
}
static void jump(deck_t *d, i64 rd, int n) { if (d->on) { fade_out(d, n); d->fg = 0; d->dfg = 1.f / (f32)n; } d->rd = rd; }
static void voice_off(deck_t *d) { if (d->on) fade_out(d, FADE); d->on = false; d->last[0] = d->last[1] = 0; }
static void unpre(deck_t *d) { if (d->pre) { jump(d, d->rd - d->pre * (d->b - d->a), FADE); d->pre = 0; } }
static void go(deck_t *d, double to, bool preroll) { // the playhead jumps; preroll keeps an attack at the target out of the fade
  if (!d->t) return;
  if (preroll && d->on && d->v > 0) to -= (double)(d->v * FADE);
  i64 p = qd(dclamp(to, LOW, track_end(d)));
  jump(d, p, FADE); d->pos = p; d->pre = 0; d->mute_to = INT64_MIN; d->muted = false; d->on_ok = false; d->align = false; d->estable = 0; // pofs, the nudge by hand, stays
  if (d->loop && !d->rolling && (p + ((i64)(FADE * 8) << 32) < d->a || p >= d->b)) d->loop = false;
}
static void halt(deck_t *d) { voice_off(d); d->playing = d->glide = d->preview = d->align = d->muted = false; d->m = d->v = 0; }

// ------------------------------------------------------------------ slip: a ghost playhead goes on while loops, scratches and reverse happen
static bool slipping(const deck_t *d) { return d->rolling || d->censor || (d->slip && (d->loop || d->touched || d->glide || d->rev)); }
static void ghost_begin(deck_t *d) { if (!d->ghost_on) { d->ghost_on = true; d->ghost = d->pos; d->gwrap = d->loop && !d->slip; d->ga = d->a; d->gb = d->b; } }
static void ghost_check(deck_t *d) {
  if (slipping(d)) { ghost_begin(d); return; }
  if (d->ghost_on) { d->ghost_on = false; go(d, fr(d->ghost), false); }
}
static void put(deck_t *d, double to, bool preroll) { go(d, to, preroll); if (d->ghost_on) { d->ghost = d->pos; d->ghost_on = slipping(d); if (d->pos >= d->gb) d->gwrap = false; } }

// ------------------------------------------------------------------ loops
static double loop_min(const deck_t *d) { double m = fpb(d) / 32; return m < 128 ? 128 : m; }
static void set_loop(deck_t *d, double a, double len, f32 beats) {
  unpre(d); double lo = loop_min(d), hi = fpb(d) * 64 + 1;
  d->a = qd(dclamp(a, LOW, 1e9 - 4e6)); d->b = d->a + qd(dclamp(len, lo * .9999, hi)); d->loop = d->have_loop = true; d->in_set = false; d->loop_beats = beats; d->on_ok = false;
}
static void loop_beats(deck_t *d, f32 f) {
  double u = f < 1 ? (double)f : 1, a = fr(d->pos);
  if (d->loop && d->loop_beats > 0) a = fr(d->a);
  else if (d->quant && grid(d)) a = at_beat(d, dfloor(beat_at(d, d->pos) / u + 1e-6) * u);
  set_loop(d, a, (double)f * fpb(d), f);
}
static void loop_seam(deck_t *d, f32 v) {     // before rendering: cross the seam early, so that the loop's first attack is untouched
  i64 len = d->b - d->a; f32 av = fabs_(v); int want = 0;
  if (!d->loop) { unpre(d); return; }
  if (av < 1e-4f) return;
  int n = (int)mx_clamp((f32)fr(len) / av, 0, 4096) / SUB * SUB - SUB; n = mx_iclamp(n, SUB, FADE);
  i64 reach = qf(av * (f32)(n + SUB)), left = v > 0 ? d->b - d->pos : d->pos - d->a;
  if (d->pos >= d->a && d->pos < d->b && left <= reach) want = v > 0 ? -1 : 1;
  if (want && d->pre != want) {
    double o = d->kl ? fr(left) * (1 - (double)(d->pitch / av)) * want * -1 : 0;
    jump(d, d->pos + want * len + qd(o), n); d->pre = want;
  } else if (d->pre && !want && left > 2 * reach) { jump(d, d->pos, FADE); d->pre = 0; }
}
static void loop_wrap(deck_t *d, i64 before) {
  i64 len = d->b - d->a; int k = 0;
  if (!d->loop) return;
  if (d->pos >= d->b) k = -1 - (int)(fr(d->pos - d->b) / fr(len));
  else if (d->pos < d->a && before >= d->a) k = 1 + (int)(fr(d->a - 1 - d->pos) / fr(len));
  if (!k) return;
  d->pos += k * len; d->on_ok = false;
  if (d->pre != k) jump(d, d->rd + (k - d->pre) * len, FADE);
  d->pre = 0;
}

// ------------------------------------------------------------------ keylock
static int mono(const i16 *s) { return (s[0] + s[1]) >> 1; }
// Where, between lo and hi frames from rd, does the track look most like what the voice is about to play?
static double search(deck_t *d, int lo, int hi, bool back) {
  static f32 tm[CORW / 8], rg[210]; int W = CORW, base = in(d->rd) - (back ? W : 0), best = 0; f32 bs = -1e30f, e = 0;
  if (hi - lo > 1000) hi = lo + 1000;
  if (hi < lo) hi = lo;
  int lags = (hi - lo) / 8 + 1, nr = lags + W / 8 - 1;
  trk_fetch(d->t, d->c, base, W, tbuf); trk_fetch(d->t, d->c, base + lo, nr * 8, sbuf);
  for (int i = 0; i < W / 8; i++) { int s = 0; for (int j = 0; j < 16; j++) s += tbuf[16 * i + j]; tm[i] = (f32)s; }
  for (int i = 0; i < nr; i++) { int s = 0; for (int j = 0; j < 16; j++) s += sbuf[16 * i + j]; rg[i] = (f32)s; }
  for (int i = 0; i < W / 8; i++) e += rg[i] * rg[i];
  f32 mid = (f32)(lags - 1) * .5f, pen = .1f / (mid + 1);
  for (int g = 0; g < lags; g++) {
    f32 c = 0; for (int i = 0; i < W / 8; i += 2) c += tm[i] * rg[g + i] + tm[i + 1] * rg[g + i + 1];
    f32 q = c * fabs_(c) / (e + 1e6f); q -= fabs_(q) * pen * fabs_((f32)g - mid);
    if (q > bs) { bs = q; best = g; }
    if (g + 1 < lags) e += rg[g + W / 8] * rg[g + W / 8] - rg[g] * rg[g];
    if (e < 0) e = 0;
  }
  int c0 = lo + best * 8 - 8, mi = 0; f32 s[17];
  trk_fetch(d->t, d->c, base + c0, W + 17, sbuf);
  for (int g = 0; g < 17; g++) {
    f32 z = 0; for (int i = 0; i < W; i += 2) { f32 x = (f32)(mono(tbuf + 2 * i) - mono(sbuf + 2 * (i + g))); z += x * x; }
    s[g] = z; if (z < s[mi]) mi = g;
  }
  double r = c0 + mi;
  if (mi > 0 && mi < 16) { f32 q = s[mi - 1] - 2 * s[mi] + s[mi + 1]; if (q > 1) r += (double)(.5f * (s[mi - 1] - s[mi + 1]) / q); }
  return r;
}
static void scan(deck_t *d, i32 upto) {       // find attacks, 64 frames at a time: a jump in level, or in treble alone, above a decaying peak
  i32 p = in(d->pos); int *c = d->on_c;
  bool first = !d->on_ok || p < d->sc0 || p > d->sc;
  if (first) { d->sc = d->sc0 = p - 1024; d->on_n = 0; d->on_ok = true; d->last_on = d->aimed = -1000000; d->on_pow = 0; }
  for (int g = 0; g < 24 && d->sc < upto; g++, d->sc += 64) {
    int mx = 0, lf = 0, hf = 0; i16 *s = sbuf; trk_fetch(d->t, d->c, d->sc - 1, 65, s);
    for (int j = 0, k = 1; j < 8; j++) {
      int a = 0, b = 0; for (int i = 0; i < 8; i++, k++) { int m = mono(s + 2 * k), h = m - mono(s + 2 * k - 2); a += m < 0 ? -m : m; b += h < 0 ? -h : h; }
      c[j] = c[j + 8]; c[j + 8] = a + 2 * b; lf += a; hf += b; if (c[j + 8] > mx) mx = c[j + 8];
    }
    if (first) { d->ref_l = (f32)lf; d->ref_h = (f32)hf; first = false; }
    f32 e = (f32)(lf + 2 * hf);
    if (((f32)lf > 1.9f * d->ref_l + 20000.f || (f32)hf > 2 * d->ref_h + 8000.f) && (d->sc - d->last_on > 1600 || (d->sc - d->last_on > 256 && e > 2 * d->on_pow))) {
      f32 bg = (d->ref_l + 2 * d->ref_h) * (1.5f / 8); int j = 0; while (j < 15 && (c[j] * 6 < mx || (f32)c[j] < bg)) j++;
      if (d->on_n == NON) { for (int i = 1; i < NON; i++) d->on_at[i - 1] = d->on_at[i]; d->on_n--; }
      d->last_on = d->on_at[d->on_n++] = d->sc - 64 + 8 * j; d->on_pow = e;
    }
    d->ref_l *= .9f; d->ref_h *= .9f; if ((f32)lf > d->ref_l) d->ref_l = (f32)lf;
    if ((f32)hf > d->ref_h) d->ref_h = (f32)hf;
  }
}
static void keylock(deck_t *d, f32 v) {       // decide on a splice before this step
  f32 av = fabs_(v), p = d->pitch, r = av - p; bool back = v < 0;
  f32 ahead = (f32)fr(d->rd - d->pos); if (back) ahead = -ahead;
  i32 ip = in(d->pos), ir = in(d->rd), prev = INT32_MIN / 2, next = INT32_MAX;
  if (!back && !(d->loop && d->b - d->a < (i64)4096 << 32)) {
    i32 u = ip + (i32)(av * 900), w = ir + (i32)(p * 600); scan(d, u > w ? u : w);
    for (int i = 0; i < d->on_n; i++) { i32 T = d->on_at[i]; if (T <= ir) prev = T; else if (T > ip) { next = T; break; } }
    if (next != INT32_MAX) {
      double dist = next - fr(d->pos), tau = dist / (double)av;
      if (d->aimed != next && (tau <= 600 || ir + (i32)(p * (FADE + SUB)) >= next)) { // arrive at the attack exactly on time
        double o = dist * (1 - (double)(p / av)), diff = o - (double)ahead;
        d->aimed = next;
        if (diff > 40 || diff < -40) { int n = mx_iclamp((int)tau / SUB * SUB, SUB, FADE), k = (int)diff; jump(d, d->rd + qd(search(d, k - 32, k + 32, false)), n); return; }
      }
      if (d->aimed == next) return;
    }
  }
  f32 half = fabs_(r) * 700, lim = half + 400; bool late = r > 0 ? ahead < -lim : ahead > lim, far = fabs_(ahead) > 2 * lim + 400;
  if ((!late && !far) || (d->fg < 1 && !far)) return;
  int mid = (int)((r > 0 ? half : -half) - ahead), lo = mid - 330, hi = mid + 330;
  if (!far && !back) {
    if (r < 0 && ir + lo < prev + 64) lo = prev + 64 - ir;
    if (r > 0 && next != INT32_MAX && ir + hi > next - (i32)(p * KFADE)) hi = next - (i32)(p * KFADE) - ir;
    if (hi - lo < 64 || (r < 0 && hi > -64) || (r > 0 && lo < 64)) { if (hi - lo < 64) return; }
  }
  if (back) { int x = lo; lo = -hi; hi = -x; }
  jump(d, d->rd + qd(search(d, lo, hi, back)), KFADE);
}

// ------------------------------------------------------------------ sync
static double wrap1(double x, double q) { return x - q * dround(x / q); }
static bool clock_ok(const deck_t *d) { return grid(d) && M.bpm >= 20 && M.bpm <= 500 && M.deck != (int)(d - D); }
static void choose_mul(deck_t *d) {           // half or double tempo, whichever is nearest; keeps its choice near the border
  f32 r = M.bpm / d->t->bpm;
  d->mul = r > (d->mul == 1 ? 1.40f : 1.43f) ? 1 : r < (d->mul == -1 ? .714f : .70f) ? -1 : 0;
}
static f32 matched(const deck_t *d) { return mx_clamp(M.bpm / (d->t->bpm * (d->mul > 0 ? 2.f : d->mul < 0 ? .5f : 1.f)), .25f, 4.f); }
static double period(const deck_t *d, double q) { double k = d->mul > 0 ? 2 : 1; return (q * k > 1 ? 1 : q * k) / k * fpb(d); }
static double phase_err(const deck_t *d, double q) { // track frames the deck is ahead of the master
  double k = d->mul > 0 ? 2 : 1, F = fpb(d);
  return wrap1(beat_at(d, d->pos) * k - M.beat * (d->mul < 0 ? 2 : 1), period(d, q) * k / F) * F / k;
}
static void block_sync(deck_t *d) {
  bool ok = clock_ok(d), ld = d->t->state == TRK_LOADING; f32 want = 0;
  if (d->t->bpm != d->gbpm || d->t->beat0 != d->gbeat) { if (d->gbpm > 0 && (ld || d->was_ld)) d->soft = 5 * SR / BLK; d->gbpm = d->t->bpm; d->gbeat = d->t->beat0; } // the loader knows the beat better now: slide there
  d->was_ld = ld; if (d->soft) d->soft--;
  if (d->cool) d->cool--;
  if (ok) choose_mul(d);
  if (ok && d->synced) d->speed = matched(d);
  if (d->align) {
    d->align = false;
    if (ok && d->rev == d->censor && ((d->synced && M.moving) || (d->quant && M.deck >= 0 && D[M.deck].playing && D[M.deck].m > .5f))) {
      double e = phase_err(d, 1), f = fpb(d) / (d->mul > 0 ? 2 : 1); i64 at = d->pos;
      if (e < -.25 * f) e += f;               // a little late: start inside the beat; more: wait for the next one
      bool lp = d->loop; if (d->synced) d->sp = d->speed;
      go(d, fr(d->pos) - e, false); if (e > 0) { d->mute_to = at; d->muted = true; }
      d->corr = 0; d->pofs = 0; d->loop = lp; if (d->ghost_on) d->ghost += d->pos - at;
    }
  }
  if (ok && d->synced && d->playing && d->m >= 1 && !d->touched && !d->glide && !d->stalled && !d->rev && !d->censor) {
    double q = 1, n = (double)d->loop_beats; bool hold = !M.moving;
    if (d->loop) { if (n <= 0) hold = true; else if (n < 1) q = n; else if (n != dfloor(n)) hold = true; }
    if (!hold) {
      f32 e = (f32)phase_err(d, q);
      if (d->bend_t != 0 || fabs_(d->bend) > 1e-4f) { d->pofs = e; d->estable = 0; }      // a nudge by hand is kept
      else {
        f32 x = (f32)wrap1((double)(e - d->pofs), period(d, q));
        d->estable = fabs_((f32)wrap1((double)(e - d->eprev), period(d, q))) < 100 ? d->estable + 1 : 0;
        if (d->estable > 5 && fabs_(x) > (d->soft ? .12f : .02f) * SR && d->quant && !d->cool && !d->ghost_on) {
          double to = fr(d->pos) - (double)x;
          if (d->loop) { double l = fr(d->b - d->a); if (to < fr(d->a)) to += l; else if (to >= fr(d->b)) to -= l; }
          go(d, to, false); d->cool = 64; x = 0;
        }
        if (d->estable > 1) want = mx_clamp(-x / (.8f * SR), -.03f, .03f);
      }
      d->eprev = e;
    }
  }
  d->corr += (want - d->corr) * .08f; if (fabs_(d->corr) < 1e-8f) d->corr = 0;
}

// ------------------------------------------------------------------ one control step
static f32 auto_gain(const track_t *t) { return mx_clamp((t->gain > 0 ? t->gain : 1) * (t->even > 0 ? t->even : 1), .1f, 4); }
static void step(deck_t *d, f32 *L, f32 *R) {
  track_t *t = d->t; f32 l[SUB], r[SUB]; bool was = d->on;
  // speeds
  d->sp += (d->speed - d->sp) * .12f; if (fabs_(d->speed - d->sp) < 1e-5f) d->sp = d->speed;
  d->bend += (d->bend_t - d->bend) * .06f; if (fabs_(d->bend_t - d->bend) < 1e-5f) d->bend = d->bend_t;
  if (d->playing) d->m = d->spinup > 0 ? d->m + SUB / (d->spinup * SR) : 1; else d->m = d->brake > 0 ? d->m - SUB / (d->brake * SR) : 0;
  d->m = mx_clamp(d->m, 0, 1);
  f32 fwd = mx_clamp((d->sp * (1 + d->corr) + d->bend) * d->m, 0, VMAX), fre = d->rev != d->censor ? -fwd : fwd, v0 = d->v, v = fre;
  if (d->touched) { d->s1 += (d->scr - d->s1) * .12f; v = v0 + (d->s1 - v0) * .12f; if (fabs_(v) < 1e-6f) v = 0; }
  else if (d->glide) { v = v0 + (fre - v0) * .035f; if (fabs_(fre - v) < .002f) { d->glide = false; v = fre; ghost_check(d); } }
  // may it move, may it sound
  bool move = d->m > 0 || d->touched || d->glide; i64 end = (i64)track_end(d) << 32;
  bool loading = t->state == TRK_LOADING;
  if (move && loading) {                      // wait at the loaded edge. The length may still be an underestimate, so the end counts only once the track is ready
    i64 edge = (i64)t->blocks_ready * BLK << 32, need = d->pos + (v > 0 ? qf(v * (SUB + FADE)) : 0) + ((i64)1700 << 32); bool was_st = d->stalled;
    // Stopping again and again is worse than starting a little later: 1 s in hand before the first sound, and after every stop twice as much as before, up to 8 s
    if (d->dry || was_st) need += v > 0 ? qf(v * (f32)d->lead) : 0;
    if (d->loop && d->pos < d->b && need > d->b + ((i64)1700 << 32)) need = d->b + ((i64)1700 << 32);
    d->stalled = v >= 0 ? need > edge : d->pos + ((i64)300 << 32) > edge; // backwards: only from beyond the edge
    if (!d->stalled) d->dry = false; else if (!was_st && !d->dry) d->lead = mx_iclamp(d->lead * 2, SR, 8 * SR);
  } else d->stalled = false;
  if (d->stalled) move = false;
  if (move && !d->touched && !d->loop && !d->ghost_on) {
    if (!loading && v > 0 && fre >= 0 && d->pos + qf(v * (FADE + SUB)) >= end) { halt(d); d->pos = d->rd = end; move = false; }
    else if (v < 0 && fre <= 0 && d->pos <= qf(-v * (FADE + SUB))) { halt(d); d->pos = d->rd = 0; move = false; }
  }
  if (d->muted && (d->touched || v < 0 || d->pos + qf(fabs_(v) * 64) >= d->mute_to)) d->muted = false;
  if (v0 == 0 && !d->touched && !d->glide) v0 = v; // an instant start loses no time
  bool on = move && !d->muted;
  if (was && !on) voice_off(d);
  i64 before = d->pos;
  if (!move) { d->v = d->rate = 0; goto tail; }
  f32 g1 = mx_clamp(fabs_(v) * 16, 0, 1), av = fabs_(v);
  f32 gt = auto_gain(t); if (!was) d->gt = gt; else d->gt = mx_clamp(gt, d->gt * .99966f, d->gt * 1.00034f); g1 *= d->gt; // the loader may learn more while the track is heard: 3 dB a second. A start has the right level at once
  bool kl = d->keylock && !d->touched && !d->glide && d->m >= 1 && av > .3f && av < 2.6f;
  if (on && !was) { d->on = true; d->fg = 0; d->dfg = 1.f / 64; d->rd = d->pos; d->pre = 0; d->rate = kl ? copy_sign(d->pitch, v) : v; v0 = v; d->gv = g1; d->kl = kl; }
  if (on && was && !d->touched && !d->glide && v0 * v < 0 && fabs_(v0) > .05f) { jump(d, d->pos, FADE); d->pre = 0; d->rate = kl ? copy_sign(d->pitch, v) : v; v0 = v; d->gv = g1; d->kl = kl; }
  if (d->kl && !kl) { jump(d, d->pos + d->pre * (d->b - d->a), FADE); d->rate = v0; }
  d->kl = kl;
  if (on) { loop_seam(d, v); if (kl && !d->pre) keylock(d, v); }
  // sound and movement
  i64 s0 = qf(v0), ds = (qf(v) - s0) / SUB, adv = s0 * SUB + ds * (SUB * (SUB - 1) / 2);
  if (on) {
    f32 rate = kl ? copy_sign(d->pitch, v) : v; i64 r0 = kl ? qf(d->rate) : s0, dr = kl ? (qf(rate) - r0) / SUB : ds;
    int set = pick_set(fabs_(rate) > fabs_(d->rate) ? rate : d->rate, d->set); f32 g = d->fg * d->gv;
    read_voice(d, d->rd, r0, dr, SUB, set, l, r);
    if (set != d->set) { // blend into the new filter
      f32 l2[SUB], r2[SUB]; read_voice(d, d->rd, r0, dr, SUB, d->set, l2, r2);
      if (d->fg > 0) for (int i = 0; i < SUB; i++) { f32 w = (f32)(SUB - i) * (1.f / SUB); l[i] += (l2[i] - l[i]) * w; r[i] += (r2[i] - r[i]) * w; }
      d->set = set;
    }
    d->fg = mx_clamp(d->fg + d->dfg * SUB, 0, 1); d->gv = g1; f32 dg = (d->fg * g1 - g) * (1.f / SUB);
    for (int i = 0; i < SUB; i++) { L[i] = l[i] * g; R[i] = r[i] * g; g += dg; }
    d->last[0] = L[SUB - 1]; d->last[1] = R[SUB - 1];
    d->rd += kl ? r0 * SUB + dr * (SUB * (SUB - 1) / 2) : adv; d->rate = rate;
  }
  d->pos += adv; d->v = v; if (!on) d->rd = d->pos;
  if (d->pos < qd(LOW)) { d->pos = d->rd = qd(LOW); d->pre = 0; }
  if (!d->loop && d->pos > end + ((i64)2048 << 32)) { d->pos = d->rd = end + ((i64)2048 << 32); d->pre = 0; }
  if (d->ghost_on) { d->ghost += qf(fwd) * SUB; if (d->gwrap) while (d->ghost >= d->gb) d->ghost -= d->gb - d->ga; if (d->ghost > end) d->ghost = end; }
tail:
  if (!on || !move) for (int i = 0; i < SUB; i++) L[i] = R[i] = 0;
  if (d->tn > 0) {
    f32 *a = d->tail[0] + d->tp, *b = d->tail[1] + d->tp;
    for (int i = 0; i < SUB; i++) { L[i] += a[i]; R[i] += b[i]; a[i] = b[i] = 0; }
    d->tn -= SUB;
  }
  d->tp = (d->tp + SUB) & (TAILN - 1);
  if (move) loop_wrap(d, before);             // after the tail has moved on: this jump belongs to the next step
}

static void unload(deck_t *d) {               // the old audio is gone already: fade from the last value heard
  if (d->on) { for (int i = 0; i < FADE; i++) { f32 w = 1 - (f32)i * (1.f / FADE); int k = (d->tp + i) & (TAILN - 1); d->tail[0][k] += d->last[0] * w; d->tail[1][k] += d->last[1] * w; } if (d->tn < FADE) d->tn = FADE; }
  d->on = false; halt(d);
  d->pos = d->rd = 0; d->cue = 0; d->pre = 0; d->loop = d->have_loop = d->in_set = d->ghost_on = d->rolling = d->censor = d->rev = d->touched = d->stalled = d->on_ok = false;
  d->a = d->b = 0; d->loop_beats = 0; d->mul = 0; d->pofs = d->corr = 0; d->estable = d->tap_n = 0; d->gt = 1; d->mute_to = INT64_MIN; d->dry = true; d->lead = SR; d->soft = 0; d->gbpm = 0;
}
static bool sync_track(int i) {
  deck_t *d = &D[i]; track_t *t = loader_track(i); bool have = t && (t->state == TRK_READY || t->state == TRK_LOADING || (t->state == TRK_ERROR && t->blocks_ready));
  bool some = have && t->blocks_ready;        // the loader empties a track a moment before it raises the generation
  if (d->loaded && (!have || t->generation != d->gen || (d->had && !some))) unload(d);
  d->had = some;
  if (have && (!d->loaded || t->generation != d->gen)) { d->t = t; d->gen = t->generation; d->gt = auto_gain(t); }
  if (!have) d->t = NULL;
  return d->loaded = have;
}

static struct { int d, n, k; i16 *out; int *got; u32 gen; i64 p, st; } G[4]; static int gn; // grabs for the sampler, first come, first served
// ------------------------------------------------------------------ interface
void deck_init(void) {
  K0 = arena_alloc(513 * 8 * sizeof(i16), 32); K1 = arena_alloc((SETS - 1) * 257 * 16 * sizeof(i16), 32);
  for (int i = 0; i <= 512; i++) make_row(K0 + 8 * i, 8, (f32)i / 512, 1, 6.2f);
  for (int s = 1; s < SETS; s++) for (int i = 0; i <= 256; i++) make_row(K1 + ((s - 1) * 257 + i) * 16, 16, (f32)i / 256, set_fc[s], 7.f);
  for (int i = 0; i < NDECK; i++) {
    deck_t *d = &D[i]; memset(d, 0, sizeof *d); d->speed = d->sp = d->pitch = d->gt = 1; d->quant = true; d->mute_to = INT64_MIN; d->dry = true; d->lead = SR;
    d->c = arena_alloc(sizeof(trk_cache), 32); memset(d->c, 0xFF, sizeof(u32) * 65);
  }
  gn = 0; M.bpm = 0; M.beat = 0; M.deck = -1; M.moving = false; now = 0;
}
void deck_param_speed(int i, f32 s) {
  if (i < 0 || i >= NDECK || !(s == s)) return;
  deck_t *d = &D[i]; if (d->synced && d->loaded && clock_ok(d)) return; // the master sets the tempo
  d->speed = mx_clamp(s, .1f, 4);
}
void deck_sync_clock(f32 bpm, double beat, int deck) {
  if (!(bpm == bpm)) bpm = 0;
  if (!(beat > -1e12 && beat < 1e12)) beat = 0;
  M.moving = beat != M.beat; M.bpm = bpm; M.beat = beat; M.deck = deck >= 0 && deck < NDECK ? deck : -1;
}
static void tap(deck_t *d) {
  bool pl = d->playing && !d->stalled; u32 dt = now - d->tap_t; double x = pl ? fr(d->pos) : (double)now;
  if (d->tap_n && dt < SR / 6) return;
  if (d->tap_n && (dt > 2 * SR || pl != d->tap_play)) d->tap_n = 0;
  if (d->tap_n == 8) { for (int i = 1; i < 8; i++) d->tap[i - 1] = d->tap[i]; d->tap_n = 7; }
  d->tap[d->tap_n++] = x; d->tap_t = now; d->tap_play = pl; int n = d->tap_n;
  if (n < 4) return;
  double mx = 0, sxy = 0, sxx = 0, mi = (n - 1) * .5;
  for (int i = 0; i < n; i++) mx += d->tap[i];
  mx /= n;
  for (int i = 0; i < n; i++) { sxy += (i - mi) * (d->tap[i] - mx); sxx += (i - mi) * (i - mi); }
  double f = sxy / sxx; if (!(f > SR * .24 && f < SR * 1.5)) return;
  double b = SR * 60. / f, w = dround(b); if (b - w < .004 * b && w - b < .004 * b) b = w; // people tap, machines keep whole tempos
  d->t->bpm = (f32)b; f = SR * 60. / b;
  if (pl) d->t->beat0 = (i32)dclamp(dround(mx - mi * f + f * dround((d->t->beat0 - mx + mi * f) / f)), -1e9, 1e9);
}
void deck_cmd(int i, int op, int b, f32 f) {
  if (i < 0 || i >= NDECK) return;
  deck_t *d = &D[i];
  if (!(f == f)) f = 0;
  f = mx_clamp(f, -1e9f, 1e9f);
  switch (op) {                               // settings, also without a track
  case C_SYNC: { bool s = b == 2 ? !d->synced : b != 0; if (s != d->synced) { d->pofs = 0; d->estable = 0; d->cool = 0; } d->synced = s; return; }
  case C_KEYLOCK: d->keylock = b != 0; d->pitch = d->keylock ? mx_exp2(d->shift / 12) : 1; return;
  case C_KEYSHIFT: d->shift = mx_clamp(f, -12, 12); d->pitch = d->keylock ? mx_exp2(d->shift / 12) : 1; return;
  case C_QUANT: d->quant = b != 0; return;
  case C_BRAKE: d->brake = mx_clamp(f, 0, 20); return;
  case C_SPINUP: d->spinup = mx_clamp(f, 0, 20); return;
  case C_BEND: d->bend_t = mx_clamp(f, -1, 1); return;
  case C_SCRATCH: d->scr = mx_clamp(f, -VMAX, VMAX); return;
  case C_SLIP: d->slip = b != 0; if (!d->slip && d->ghost_on && !slipping(d)) d->ghost_on = false; if (d->slip && d->loaded) ghost_check(d); return;
  }
  if (!sync_track(i)) return;
  double here = fr(d->pos), F = fpb(d);
  switch (op) {
  case C_PLAY: {
    bool want = b == 2 ? !d->playing || d->preview : b != 0; bool pv = d->preview; d->preview = false;
    if (want && !d->playing) {
      if (d->t->state != TRK_LOADING && d->rev == d->censor && d->pos + ((i64)400 << 32) >= (i64)track_end(d) << 32) put(d, d->cue, false);
      d->playing = true; if (d->m <= 0) { d->align = d->quant || d->synced; d->pofs = 0; }
    } else if (!want && (d->playing || pv)) {
      d->playing = false; d->align = false;
      if (d->muted) { if (d->ghost_on) d->ghost += d->mute_to - d->pos; d->pos = d->rd = d->mute_to; d->muted = false; d->m = d->v = 0; } // nothing was heard yet
    }
    break; }
  case C_CUE:
    d->pofs = 0;
    if (b) {
      if (d->preview) break;
      if (d->playing || d->m > 0) { halt(d); put(d, d->cue, false); }
      else if (here - d->cue < 1 && d->cue - here < 1) { d->playing = d->preview = true; d->m = 1; }
      else { d->cue = dclamp(snap(d, d->pos), 0, track_end(d)); put(d, d->cue, false); }
    } else if (d->preview) { halt(d); put(d, d->cue, false); }
    break;
  case C_SEEK: d->pofs = 0; put(d, (double)f, false); break;
  case C_SEEK_REL: put(d, here + (double)f * F, false); break;
  case C_HOTCUE:
    if (b < 0 || b > 7) break;
    if (d->t->cue[b] == NO_CUE) d->t->cue[b] = (u32)dclamp(dround(snap(d, d->pos)), 0, track_end(d));
    else {
      double c = d->t->cue[b] > 1000000000u ? 0 : (double)d->t->cue[b]; bool q = d->quant && grid(d) && d->playing;
      if (q) { double n = c + wrap1(beat_at(d, d->pos) - beat_at(d, qd(c)), 1) * F; put(d, n, false); } else { d->pofs = 0; put(d, c, true); }
    }
    break;
  case C_HOTCUE_CLEAR: if (b >= 0 && b < 8) d->t->cue[b] = NO_CUE; break;
  case C_LOOP_IN:
    if (d->rolling) break;
    { double s = snap(d, d->pos); if (d->loop && s < fr(d->b) - loop_min(d)) set_loop(d, s, fr(d->b) - s, 0); else { unpre(d); d->loop = d->have_loop = false; d->a = d->b = qd(s); d->in_set = true; } }
    break;
  case C_LOOP_OUT:
    if (d->rolling) break;
    if (d->loop) { unpre(d); d->loop = false; ghost_check(d); }
    else if (d->in_set) {
      double len = here - fr(d->a); f32 n = 0; if (len <= 0) break;
      if (d->quant && grid(d)) { n = (f32)dround(len / F); if (n < 1) for (n = 1; n > 1.f / 32 && (double)n * F > len * 1.4; n *= .5f); if (n > 64) n = 64; len = (double)n * F; }
      set_loop(d, fr(d->a), len, n); ghost_check(d);
    } else if (d->have_loop) {
      double a = fr(d->a), len = fr(d->b - d->a); f32 n = d->loop_beats; bool q = d->quant && grid(d) && d->playing;
      if (q) { double ph = wrap1(beat_at(d, d->pos) - beat_at(d, d->a), 1) * F; if (ph < 0) ph += F; a += ph - len * dfloor(ph / len); } // keeps the beat
      put(d, a, !q); d->loop = true; d->loop_beats = n; ghost_check(d);
    }
    break;
  case C_LOOP_BEATS:
    if (d->rolling) break;
    if (f <= 0) { unpre(d); d->loop = false; ghost_check(d); }
    else { loop_beats(d, mx_clamp(f, 1.f / 32, 64)); ghost_check(d); }
    break;
  case C_LOOP_SCALE: {
    double len = fr(d->b - d->a) * (double)f; if (!d->have_loop || f <= 0 || len < loop_min(d) * .999 || len > F * 64.001) break;
    bool l = d->loop; set_loop(d, fr(d->a), len, d->loop_beats * f); d->loop = l; break; }
  case C_LOOP_MOVE: {
    if (!d->have_loop || d->rolling) break;
    double mv = (double)mx_clamp(f, -4096, 4096) * F, a = fr(d->a) + mv, len = fr(d->b - d->a); bool l = d->loop, in_ = l && d->pos >= d->a && d->pos < d->b; f32 n = d->loop_beats;
    if (a < 0 || a + len > track_end(d)) break;
    if (in_) go(d, here + mv, false);
    set_loop(d, a, len, n); d->loop = l; break; }
  case C_ROLL:
    if (f > 0) {
      f = mx_clamp(f, 1.f / 32, 64);
      if (!d->rolling) { ghost_begin(d); d->oloop = d->loop; d->ohave = d->have_loop; d->oin = d->in_set; d->oa = d->a; d->ob = d->b; d->obeats = d->loop_beats; unpre(d); d->loop = false; d->rolling = true; }
      loop_beats(d, f);
    } else if (d->rolling) {
      unpre(d); d->rolling = false; d->loop = d->oloop; d->have_loop = d->ohave; d->in_set = d->oin; d->a = d->oa; d->b = d->ob; d->loop_beats = d->obeats;
      if (d->loop && d->ghost >= d->b) d->loop = false;
      d->ghost_on = false; go(d, fr(d->ghost), false); ghost_check(d);
    }
    break;
  case C_REVERSE: d->rev = b != 0; ghost_check(d); break;
  case C_CENSOR: d->censor = b != 0; ghost_check(d); break;
  case C_TOUCH:
    if (b && !d->touched) { d->touched = true; d->glide = false; d->scr = 0; d->s1 = d->v; ghost_check(d); }
    else if (!b && d->touched) { d->touched = false; d->glide = true; if (!d->ghost_on) d->pofs = 0; d->estable = 0; }
    break;
  case C_GRID_SHIFT: d->t->beat0 = (i32)dclamp(d->t->beat0 + (double)f, -1e9, 1e9); break;
  case C_GRID_BPM:
    if (f >= 20 && f <= 500) { double n = dround(beat_at(d, d->pos)), at = at_beat(d, n); if (!grid(d)) { n = 0; at = d->t->beat0; } d->t->bpm = f; d->t->beat0 = (i32)dclamp(dround(at - n * SR * 60. / (double)f), -1e9, 1e9); }
    break;
  case C_TAP: tap(d); break;
  }
}
// Grabs are copied in pieces of GRAB frames per audio block: 8 beats are about 130000 frames, far more than one block may take on the console.
#define GRAB 2048
static void grab_run(void) {
  int left = GRAB;
  while (gn && left > 0) {
    __typeof__(*G) *g = G; deck_t *d = &D[g->d];
    if (!d->t || d->t->generation != g->gen) g->n = g->k;     // another track: what is there has to do
    while (g->k < g->n && left > 0) {
      int m = g->n - g->k < 128 ? g->n - g->k : 128; i32 lo = in(g->p); trk_fetch(d->t, d->c, lo, in(g->p + g->st * m) + 2 - lo, sbuf); left -= m;
      for (int j = 0; j < m; j++, g->p += g->st) { const i16 *q = sbuf + 2 * (in(g->p) - lo); int a = mono(q), b = mono(q + 2); g->out[g->k + j] = (i16)(a + (((b - a) * (i32)((u32)g->p >> 17)) >> 15)); }
      g->k += m;
    }
    if (g->k < g->n) return;
    *g->got = g->n; gn--; for (int i = 0; i < gn; i++) G[i] = G[i + 1];
  }
}
void deck_grab(int i, f32 beats, i16 *out, int max, int *got) { // at the tempo heard now; linear interpolation
  *got = 0; if (i < 0 || i >= NDECK || gn >= 4 || !sync_track(i) || !(beats > 0) || max <= 0) return;
  deck_t *d = &D[i]; f32 s = mx_clamp(d->sp, .25f, 4); double len = (double)mx_clamp(beats, 0, 64) * fpb(d) / (double)s;
  int n = len > max ? max : (int)len; i64 st = qf(s); if (n <= 0) return;
  *got = -1; G[gn].d = i; G[gn].n = n; G[gn].k = 0; G[gn].out = out; G[gn].got = got; G[gn].gen = d->gen; G[gn].st = st; G[gn].p = d->pos - st * n; gn++;
}
void deck_render(int i, f32 *l, f32 *r) {
  deck_t *d = &D[i]; f32 pk = 0, sum = 0;
  if (i == 0) { now += BLK; grab_run(); }
  if (sync_track(i)) { block_sync(d); for (int k = 0; k < BLK; k += SUB) step(d, l + k, r + k); }
  else for (int k = 0; k < BLK; k++) {        // no track: only what is left of the last one
    l[k] = r[k] = 0;
    if (d->tn > 0) { l[k] = d->tail[0][d->tp]; r[k] = d->tail[1][d->tp]; d->tail[0][d->tp] = d->tail[1][d->tp] = 0; d->tp = (d->tp + 1) & (TAILN - 1); d->tn--; }
  }
  for (int k = 0; k < BLK; k += 4) { f32 a = fabs_(l[k]), b = fabs_(r[k]); if (b > a) a = b; sum += a; if (a > pk) pk = a; }
  d->level += (sum * (4.f / BLK) - d->level) * .15f; d->peak = pk > d->peak ? pk : d->peak * .96f;
  if (d->level < 1e-9f) d->level = 0;
  if (d->peak < 1e-9f) d->peak = 0;
}
void deck_get(int i, deck_view *v) {
  deck_t *d = &D[i]; track_t *t = d->t; memset(v, 0, sizeof *v);
  v->pos = fr(d->pos); v->speed = d->stalled ? 0 : d->v; v->playing = d->playing; v->synced = d->synced; v->keylock = d->keylock; v->slip = d->slip; v->looping = d->loop;
  v->reverse = d->rev != d->censor; v->touched = d->touched; v->quant = d->quant; v->is_master = M.deck == i; v->loaded = d->loaded;
  v->loop_a = fr(d->a); v->loop_b = fr(d->b); v->loop_beats = d->loop_beats; v->level = d->level; v->peak = d->peak; v->cue_main = (u32)d->cue;
  if (d->loaded && t) { v->bpm = t->bpm * d->speed; v->beat = (f32)beat_at(d, d->pos); }
  v->at_cue = d->loaded && !d->playing && d->m <= 0 && v->pos - d->cue < 1 && d->cue - v->pos < 1;
  for (int k = 0; k < 8; k++) v->hot[k] = d->loaded && t ? t->cue[k] : NO_CUE;
}
