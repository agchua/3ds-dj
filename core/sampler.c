// Sampler: 16 pads that point into one pool of i16 samples. The audio thread owns pads, voices and the buffer table.
// Slow work (trim, normalise, transients, SD card) is handed to the loader thread through job and save, one at a time.
#include "sampler.h"
#define POOL (3u << 20)              // samples = 6 MB
#define RESERVE (3u << 18)           // kept free for recordings while files are loaded, 1.5 MB
#define NBUF 48
#define LIVE 12                      // voices that may sound; the other slots only finish their fade out
#define NVOICE 20
#define ATT 32                       // 1 ms in, so that drums keep their attack
#define REL 164                      // 5 ms out
#define TAPMIN 328                   // a gate sounds for 10 ms at least, also when press and release arrive in the same block
#define SPARE (640u << 10)           // bytes left in the arena for the lists of the user interface, which are allocated later
#define MINLEN 64
#define MAXFILE (20u * SR)
enum { ONESHOT, GATE, LOOP, REVERSE };
typedef struct { u32 off, len; u8 refs; } buf_t;                                   // in samples; free when refs == 0
typedef struct { i8 buf; u8 ch, mode, choke; u32 start, len; f32 pitch, level, pan, flt, res, t0, t1; } pad_t; // start, len in frames
typedef struct {
  i8 buf; u8 pad, ch, loop, rel; const i16 *x; int stride;                         // x = first frame in playing direction
  u32 pos, frac, len, inc, incf, left, age; f32 rate;                              // left = output frames until the data ends
  u8 keyed, high; f32 lp, lk, fx, fg, fq, fw, z[4];                                  // keyed: played as a scale. lp: added semitones, lk: locked filter or -1; fx: filter position, gliding; high: high pass; fg fq fw z: filter, share of it
  int wait, stop, ramp, tail; f32 env, denv, vel, gl, gr, dl, dr;                        // wait/stop = frames until start/release, stop -1 = none
} voice;
typedef struct { u8 state, pad; i8 buf; u32 n, max; } rec_t;                       // state 0 idle, 1 recording, 2 waiting for the job slot
static i16 *pool; static u32 pool_n, age;
static buf_t bufs[NBUF]; static pad_t pads[NPAD]; static voice vs[NVOICE];
static rec_t rec[2];                                                               // 0 microphone (mono), 1 master (stereo)
static struct { volatile u8 state; u8 slice, pad, n; i8 buf; f32 pitch; u32 len, cut[NPAD]; } job; // state 1 loader works, 2 result ready
static struct { volatile u8 state; u8 pad, ch; i8 buf; int fd; u32 off, bytes, done; } save;
static struct { int op, a, b; f32 f; int left; } again; static int tries = 8; static bool fading; // a take that waits a few blocks until the pad's old sound has faded and its memory is free
#define NGRAB 3
static struct { bool on; int pad, buf, got; } gr[NGRAB];                              // samples of a deck being copied
static int want_slice = -1, want_n; static u32 dirty; static char dir_rec[200];

// ---------------------------------------------------------------- pool
static f32 lim(f32 f, f32 lo, f32 hi) { return f >= lo ? (f <= hi ? f : hi) : lo; } // NaN gives lo
static u32 umin(u32 a, u32 b) { return a < b ? a : b; }
static int buf_alloc(u32 want, u32 least) {                                        // smallest gap that fits, else the largest one if >= least
  int slot = -1; u32 best = 0, at = 0;
  for (int i = NBUF; i--;) if (!bufs[i].refs) slot = i;
  if (slot < 0 || !want) return -1;
  for (int i = -1; i < NBUF; i++) {
    if (i >= 0 && !bufs[i].refs) continue;
    u32 a = i < 0 ? 0 : bufs[i].off + bufs[i].len, e = pool_n;
    for (int j = 0; j < NBUF; j++) if (bufs[j].refs && bufs[j].off >= a && bufs[j].off < e) e = bufs[j].off;
    u32 g = e - a;
    if (best >= want ? g >= want && g < best : g > best) best = g, at = a;
  }
  if (best < want && best < least) return -1;
  bufs[slot] = (buf_t){ at, umin(want, best) & ~1u, 1 };
  if (bufs[slot].len) return slot;
  bufs[slot].refs = 0; return -1;
}
static void unref(int b) { if (b >= 0) bufs[b].refs--; }
static u32 pool_free(void) { u32 n = pool_n; for (int i = 0; i < NBUF; i++) if (bufs[i].refs) n -= bufs[i].len; return n; }

// ---------------------------------------------------------------- pads and voices, audio thread
static bool live(const voice *v) { return v->buf >= 0 && !v->rel && v->stop < 0; }
static void stop_voice(voice *v, int at) { if (v->buf >= 0 && !v->rel && (v->stop < 0 || at < v->stop)) v->stop = at; }
static void stop_pad(int pad, int at) { for (int i = 0; i < NVOICE; i++) if (vs[i].pad == pad) stop_voice(&vs[i], at); }
static void pad_set(int pad, int buf, u32 start, u32 len, int ch) {                // takes its own reference; buf -1 clears
  pad_t *p = &pads[pad]; int old = p->buf;
  stop_pad(pad, 0); dirty &= ~(1u << pad);
  if (len < MINLEN) buf = -1;
  if (buf >= 0) bufs[buf].refs++;
  p->buf = buf; p->start = start; p->len = len; p->ch = ch; p->t0 = 0; p->t1 = 1; unref(old);
}
static void set_rate(voice *v, f32 semis) {
  f32 r = semis == 0 ? 1 : mx_exp2(semis * (1 / 12.0f));
  v->rate = r; v->inc = (u32)r; v->incf = (u32)((r - v->inc) * 4294967040.0f);
  i32 left = v->pos < v->len ? (i32)((f32)(v->len - v->pos) / r) - 2 : 0; v->left = left > 1 ? left : 1;
}
static void pad_hit(int pad, f32 vel, int at, bool toggle, u32 lock) {
  pad_t *p = &pads[pad]; int semi = lock & 127, ls = lock >> 8 & 255, lf = lock >> 16 & 255; if (semi) toggle = false; voice *v = NULL, *old = NULL; int n = 0;
  if (p->buf < 0) return;
  if (p->mode == LOOP && toggle) for (int i = 0; i < NVOICE; i++) if (live(&vs[i]) && vs[i].loop && vs[i].pad == pad) { stop_pad(pad, at); return; }
  stop_pad(pad, at);
  if (p->choke) for (int i = 0; i < NPAD; i++) if (pads[i].choke == p->choke) stop_pad(i, at);
  for (int i = 0; i < NVOICE; i++) {
    if (vs[i].buf < 0) v = &vs[i];
    else if (live(&vs[i])) { n++; if (!old || (i32)(vs[i].age - old->age) < 0) old = &vs[i]; }
  }
  if (!v) return;                                                                  // every slot is still fading (5 ms): no hit rather than a click
  if (n >= LIVE) stop_voice(old, at);
  bool rev = p->mode == REVERSE; f32 t0 = ls ? (f32)(ls - 1) * 0.005f : p->t0;
  u32 s = (u32)(t0 * (f32)p->len), e = p->t1 >= 1 ? p->len : (u32)(p->t1 * (f32)p->len); if (s + MINLEN > p->len) s = p->len - MINLEN; if (e > p->len) e = p->len; if (e < s + MINLEN) e = s + MINLEN; // a start behind the end plays a grain
  *v = (voice){ .buf = p->buf, .pad = pad, .ch = p->ch, .loop = p->mode == LOOP, .stride = rev ? -p->ch : p->ch, .len = e - s, .age = age++, .keyed = semi != 0, .lp = semi ? semi - 64 : 0, .lk = lf ? (f32)(lf - 1) * 0.005f : -1, .fx = -1, .wait = at, .stop = -1, .ramp = ATT, .denv = 1.0f / ATT, .vel = vel, .gl = -1 };
  v->x = pool + bufs[p->buf].off + (p->start + (rev ? e - 1 : s)) * p->ch;
  bufs[p->buf].refs++; set_rate(v, p->pitch + v->lp); v->tail = (int)umin(REL, v->left / 2);
}
void smp_pad(int pad, f32 vel, int offset) { smp_hit(pad, vel, offset, 0); }
void smp_hit(int pad, f32 vel, int offset, u32 lock) {
  if ((u32)pad >= NPAD) return;
  bool seq = offset > 0; offset = mx_iclamp(offset >= SMP_SEQ ? offset - SMP_SEQ : offset, 0, BLK - 1); // live hits always come with offset 0
  if (vel > 0) pad_hit(pad, vel > 1 ? 1 : vel, offset, !seq, lock);
  else for (int i = 0; i < NVOICE; i++) if (vs[i].pad == pad && live(&vs[i]) && (pads[pad].mode == GATE || (vs[i].keyed && vs[i].loop))) stop_voice(&vs[i], vs[i].env < 1 && vs[i].wait + TAPMIN > offset ? vs[i].wait + TAPMIN : offset);
}
static void release(voice *v) { v->rel = 1; v->ramp = v->loop ? REL : (int)umin(REL, v->left); v->denv = -v->env / v->ramp; }

// n frames with linear gain ramps a and b. Keeps the four common cases in tight loops.
static void play(voice *v, f32 *l, f32 *r, int n, f32 a, f32 b, f32 da, f32 db) {
  const int st = v->stride, c1 = v->ch - 1; const u32 inc = v->inc, incf = v->incf;
  const bool unity = inc == 1 && !incf && !v->frac;
  while (n > 0) {
    int m = 0; u32 pos = v->pos, frac = v->frac; const i16 *x = v->x + (i32)pos * st;
    f32 a0 = a, b0 = b;
    if (pos >= v->len) {
      if (!v->loop) return;
      v->pos -= v->len;                                                            // wrap: hide the step under a 1 ms decay, the loop keeps its exact length
      const i16 *e = v->x + (i32)(v->len - 1) * st, *s = v->x;
      v->dl += mx_iclamp(2 * e[0] - e[-st], -32768, 32767) - s[0]; v->dr += mx_iclamp(2 * e[c1] - e[c1 - st], -32768, 32767) - s[c1];
      continue;
    }
    if (unity) {
      m = (int)umin(n, v->len - pos); v->pos += m;
      if (c1) for (int i = 0; i < m; i++, x += st) { l[i] += x[0] * a; r[i] += x[1] * b; a += da; b += db; }
      else for (int i = 0; i < m; i++, x += st) { f32 s = x[0]; l[i] += s * a; r[i] += s * b; a += da; b += db; }
    } else if (pos == v->len - 1) {                                                // past the last frame: straight on (loop, the wrap corrects it) or to silence
      f32 t = (frac >> 8) * (1 / 16777216.0f); const i16 *y = x - st; int k = v->loop;
      l[0] += (x[0] + (k ? x[0] - y[0] : -x[0]) * t) * a; r[0] += (x[c1] + (k ? x[c1] - y[c1] : -x[c1]) * t) * b; a += da; b += db; m = 1;
      v->frac = frac + incf; v->pos += inc + (v->frac < frac);
    } else {
      const u32 last = v->len - 1;
      for (; m < n && pos < last; m++) {
        f32 t = (frac >> 8) * (1 / 16777216.0f); x = v->x + (i32)pos * st;
        f32 s = x[0]; s += (x[st] - s) * t; l[m] += s * a;
        if (c1) { s = x[1]; s += (x[st + 1] - s) * t; }
        r[m] += s * b; a += da; b += db;
        u32 f = frac + incf; pos += inc + (f < frac); frac = f;
      }
      v->pos = pos; v->frac = frac;
    }
    if (v->dl != 0 || v->dr != 0) {
      f32 x0 = v->dl, x1 = v->dr;
      for (int i = 0; i < m; i++) { l[i] += x0 * a0; r[i] += x1 * b0; a0 += da; b0 += db; x0 *= 0.97f; x1 *= 0.97f; }
      if (x0 * x0 + x1 * x1 < 0.01f) x0 = x1 = 0;
      v->dl = x0; v->dr = x1;
    }
    l += m; r += m; n -= m;
  }
}
static f32 rest[2];                                                                 // what a filter still held when its voice ended: fades out instead of a click
static void filter_run(voice *v, f32 *l, f32 *r, const f32 *x, const f32 *y, int n, f32 wet) { // state variable filter, two passes per frame are not needed below SR / 6
  f32 pos = v->fx, a = v->high ? 2 * pos - 1 : 1 - 2 * pos, reso = pads[v->pad].res;  // a: how far from the middle
  f32 oct = v->high ? 4.5f + 8.0f * a : 13.2f - 8.0f * a, hz = mx_exp2(oct), g = 3.14159f * mx_clamp(hz, 20, 9500) / SR; g = g * (1 + g * g * 0.35f);       // tan, near enough
  f32 k = 1.3f - 1.15f * reso, q = 1 / (1 + g * (g + k)), dg = v->fg > 0 ? (g - v->fg) / (f32)n : 0, dq = v->fg > 0 ? (q - v->fq) / (f32)n : 0, G = v->fg > 0 ? v->fg : g, Q = v->fg > 0 ? v->fq : q; v->fg = g; v->fq = q;
  const bool hp = v->high; f32 out[2] = { 0, 0 }, dw = (wet - v->fw) / (f32)n;
  for (int c = 0; c < 2; c++) { const f32 *in = c ? y : x; f32 *o = c ? r : l; f32 s1 = v->z[c * 2], s2 = v->z[c * 2 + 1], gg = G, qq = Q, w = 0, ww = v->fw;
    for (int i = 0; i < n; i++) { f32 u = in[i], h = (u - (k + gg) * s1 - s2) * qq, b = h * gg + s1, lo = b * gg + s2; s1 = b + h * gg; s2 = lo + b * gg; w = u + ((hp ? h : lo) - u) * ww; o[i] += w; gg += dg; qq += dq; ww += dw; }
    v->z[c * 2] = mx_clamp(s1, -8, 8); v->z[c * 2 + 1] = mx_clamp(s2, -8, 8); out[c] = w; }
  v->fw = wet; if (v->buf < 0) { rest[0] += out[0]; rest[1] += out[1]; }
}
static void voice_play(voice *v, f32 *l, f32 *r);
static void voice_run(voice *v, f32 *l, f32 *r) {
  f32 want = v->lk >= 0 ? v->lk : pads[v->pad].flt; bool first = v->fx < 0; if (first) v->fx = want; f32 now = v->fx + mx_clamp(want - v->fx, -0.08f, 0.08f);
  if ((v->fx < 0.5f && now > 0.5f) || (v->fx > 0.5f && now < 0.5f)) now = 0.5f;     // through the middle in two steps: out with one filter, in with the other
  v->fx = now; bool hp = now == 0.5f ? v->high : now > 0.5f; if (hp != v->high) { v->high = hp; v->fg = v->fw = 0; memset(v->z, 0, sizeof v->z); }
  f32 wet = mx_clamp((hp ? 2 * now - 1 : 1 - 2 * now) * 12, 0, 1); if (first) v->fw = wet; // the first steps away from the middle fade the filter in
  if (wet == 0 && v->fw == 0) { v->fg = 0; memset(v->z, 0, sizeof v->z); voice_play(v, l, r); return; }
  static f32 x[BLK], y[BLK]; memset(x, 0, sizeof x); memset(y, 0, sizeof y); voice_play(v, x, y); filter_run(v, l, r, x, y, BLK, wet);
}
static void voice_play(voice *v, f32 *l, f32 *r) {
  const pad_t *p = &pads[v->pad]; f32 g = v->vel * p->level * (1 / 32768.0f);
  f32 tl = p->pan > 0 ? g * (1 - p->pan) : g, tr = p->pan < 0 ? g * (1 + p->pan) : g;
  if (v->gl < 0) v->gl = tl, v->gr = tr;
  f32 dl = (tl - v->gl) * (1.0f / BLK), dr = (tr - v->gr) * (1.0f / BLK);           // level and pan glide over the block
  for (int k = 0; k < BLK;) {
    int n = BLK - k;
    if (!v->stop) { v->stop = -1; if (v->wait) goto end; release(v); }
    if (v->stop > 0) n = mx_iclamp(v->stop, 1, n);
    if (v->wait) n = mx_iclamp(v->wait, 1, n), v->wait -= n;
    else {
      if (!v->rel && !v->loop && (int)v->left <= v->tail) release(v);                       // natural end, always faded
      if (v->ramp) n = mx_iclamp(v->ramp, 1, n);
      if (!v->rel && !v->loop) n = (int)umin(n, v->left - v->tail);
      f32 e = v->env + v->denv * n, a = v->env * (v->gl + dl * k), b = v->env * (v->gr + dr * k), q = 1.0f / n;
      play(v, l + k, r + k, n, a, b, (e * (v->gl + dl * (k + n)) - a) * q, (e * (v->gr + dr * (k + n)) - b) * q);
      v->env = e; if (!v->loop) v->left -= umin(n, v->left);
      if (v->ramp && !(v->ramp -= n)) { if (v->rel) goto end; v->env = 1; v->denv = 0; }
    }
    if (v->stop > 0) v->stop -= n;
    k += n;
  }
  v->gl = tl; v->gr = tr; return;
end: unref(v->buf); v->buf = -1;
}

// ---------------------------------------------------------------- commands, audio thread
static void slice(int buf, int ch, const u32 *cut, int n, u32 len, f32 pitch) {     // cut[0..n-1] start frames, ascending
  for (int i = 0; i < n; i++) {
    pad_set(i, buf, cut[i], (i + 1 < n ? cut[i + 1] : len) - cut[i], ch);
    pads[i].mode = ONESHOT; pads[i].choke = 2; pads[i].pitch = pitch;
  }
}
static int room(int pad, u32 want, u32 least) {                                     // when the pool is full the pad gives up its old sound, but only if that helps
  int b = buf_alloc(want, least), old = pads[pad].buf; fading = false;
  if (b >= 0 || old < 0) return b;
  if (bufs[old].refs > 1) { stop_pad(pad, 0); fading = true; return -1; }            // still sounding: try again after the fade
  bufs[old].refs = 0; b = buf_alloc(want, least);
  if (b < 0) bufs[old].refs = 1; else { pads[pad].buf = -1; dirty &= ~(1u << pad); }
  return b;
}
static void retry(int op, int a, int b, f32 f) { if (fading && tries) { again.op = op; again.a = a; again.b = b; again.f = f; again.left = tries; } }
static void start_job(int is_slice, int pad, int buf, u32 len, int n) {
  job.slice = is_slice; job.pad = pad; job.buf = buf; job.len = len; job.n = n; hal_dmb(); job.state = 1;
}
static void rec_stop(int i) {
  rec_t *q = &rec[i]; int ch = i + 1;
  if (again.op == (i ? C_RESAMPLE : C_MIC_REC)) again.left = 0;
  if (q->state != 1) return;
  if (i == 0 && q->n >= MINLEN) { q->state = 2; return; }                          // a mic take goes through the loader thread first
  bufs[q->buf].len = q->n * ch; q->state = 0;
  if (q->n >= MINLEN) { pad_set(q->pad, q->buf, 0, q->n, ch); dirty |= 1u << q->pad; }
  unref(q->buf);
}
static void rec_start(int i, int pad) {
  rec_t *q = &rec[i]; if (q->state) return;
  int b = room(pad, (i ? 64u : 20u) * SR, SR / 2);                 // samples: 32 s stereo, 20 s mono
  if (b < 0) { retry(i ? C_RESAMPLE : C_MIC_REC, pad, 1, 0); return; }
  *q = (rec_t){ 1, pad, b, 0, bufs[b].len >> i };
}
static void rec_put(int i, const i16 *x, int n) {
  rec_t *q = &rec[i]; if (q->state != 1 || n <= 0) return;
  u32 k = umin(n, q->max - q->n); memcpy(pool + bufs[q->buf].off + (q->n << i), x, (k << i) * 2); q->n += k;
  if (q->n >= q->max) rec_stop(i);
}
void smp_mic(const i16 *mono, int n) { rec_put(0, mono, n); }
void smp_master(const i16 *lr, int n) { rec_put(1, lr, n); }
static void rec_drop(int pad) {
  for (int i = 0; i < NGRAB; i++) if (gr[i].on && gr[i].pad == pad) gr[i].pad = -1;  // the copy goes on, but nobody wants it any more
  if (again.a == pad) again.left = 0;
  if (job.state && !job.slice && job.pad == pad) job.pad = 255;                      // a take still being worked on is thrown away
  for (int i = 0; i < 2; i++) if (rec[i].state && rec[i].pad == pad) { unref(rec[i].buf); rec[i].state = 0; }
}
static void grabbed(void) {                                                         // the deck copies over several blocks; got < 0 = still at it
  for (int i = 0; i < NGRAB; i++) {
    if (!gr[i].on || gr[i].got < 0) continue;
    int got = mx_iclamp(gr[i].got, 0, (int)bufs[gr[i].buf].len), a = gr[i].pad; gr[i].on = false;
    if (got >= MINLEN && a >= 0) { bufs[gr[i].buf].len = got; gr[i].pad = -1; rec_drop(a); pad_set(a, gr[i].buf, 0, got, 1); dirty |= 1u << a; }
    unref(gr[i].buf);
  }
}
void smp_cmd(int op, int a, int b, f32 f) {
  if (op == C_PANIC || op == C_ALLOFF) { for (int i = 0; i < NVOICE; i++) stop_voice(&vs[i], 0); if (op == C_PANIC) rec_stop(0), rec_stop(1), again.left = 0; return; }
  if ((u32)a >= NPAD) return;
  pad_t *p = &pads[a];
  switch (op) {
  case C_PAD: smp_pad(a, f, 0); break;
  case C_PAD_MODE:
    if ((u32)b <= REVERSE) {
      if (b != LOOP) for (int i = 0; i < NVOICE; i++) if (vs[i].pad == a && vs[i].loop) stop_voice(&vs[i], 0);
      if (b == LOOP) p->choke = 1; else if (p->choke == 1) p->choke = 0;
      p->mode = b;
    } else if (f != f) break;
    else if (b == SMP_PITCH) {
      p->pitch = lim(f, -24, 24);
      for (int i = 0; i < NVOICE; i++) if (vs[i].pad == a && vs[i].buf >= 0 && !vs[i].rel) set_rate(&vs[i], p->pitch + vs[i].lp);
    } else if (b == SMP_LEVEL) p->level = lim(f, 0, 2);
    else if (b == SMP_PAN) p->pan = lim(f, -1, 1);
    else if (b == SMP_CHOKE) p->choke = (u8)lim(f, 0, 15);
    else if (b == SMP_FILTER) p->flt = lim(f, 0, 1);
    else if (b == SMP_RESO) p->res = lim(f, 0, 1);
    else if (b == SMP_START) p->t0 = lim(f, 0, p->t1 - 0.005f);                      // from the next hit on
    else if (b == SMP_END) p->t1 = lim(f, p->t0 + 0.005f, 1);
    break;
  case C_PAD_SLICE: {
    int n = mx_iclamp(b & 255, 0, NPAD);
    if (b < 0 || !n || p->buf < 0) break;
    if (b & SMP_TRANSIENT) { want_slice = a; want_n = n; break; }
    u32 cut[NPAD], len = bufs[p->buf].len / p->ch;
    if (len < (u32)n * MINLEN) n = (int)(len / MINLEN);                             // too short for so many: a pad below MINLEN would be empty
    for (int i = 0; i < n; i++) cut[i] = (u32)((u64)len * i / n);
    int buf = p->buf; bufs[buf].refs++; slice(buf, p->ch, cut, n, len, p->pitch); unref(buf);
  } break;
  case C_PAD_GRAB: {
    f = lim(f, 0, 64); if ((u32)b >= NDECK || f == 0) break;
    int g = 0; while (g < NGRAB && gr[g].on) g++;
    if (g == NGRAB) break;
    int buf = room(a, 30u * SR, SR / 4); if (buf < 0) { retry(op, a, b, f); break; }
    for (int i = 0; i < NGRAB; i++) if (gr[i].on && gr[i].pad == a) gr[i].pad = -1; // a newer grab for the same pad
    gr[g].on = true; gr[g].pad = a; gr[g].buf = buf; deck_grab(b, f, pool + bufs[buf].off, (int)bufs[buf].len, &gr[g].got); grabbed();
  } break;
  case C_PAD_CLEAR: rec_drop(a); pad_set(a, -1, 0, 0, 1); dirty |= 1u << a; break;
  case C_MIC_REC: case C_RESAMPLE: if (b) rec_start(op == C_RESAMPLE, a); else rec_stop(op == C_RESAMPLE); break;
  }
}
static void exchange(void) {                                                       // hand work to the loader thread and collect results
  grabbed();
  if (again.left) { tries = again.left - 1; again.left = 0; smp_cmd(again.op, again.a, again.b, again.f); tries = 8; }
  if (job.state == 2) {
    hal_dmb(); int b = job.buf;
    if (job.slice) slice(b, job.pad, job.cut, job.n, job.len, job.pitch);
    else if (job.len >= MINLEN && job.pad < NPAD) { bufs[b].len = job.len; pad_set(job.pad, b, 0, job.len, 1); dirty |= 1u << job.pad; }
    unref(b); job.state = 0;
  }
  if (job.state == 0) {
    if (rec[0].state == 2) { rec[0].state = 0; start_job(0, rec[0].pad, rec[0].buf, rec[0].n, 0); }
    else if (want_slice >= 0) {
      pad_t *p = &pads[want_slice]; want_slice = -1;
      if (p->buf >= 0) { job.pitch = p->pitch; bufs[p->buf].refs++; start_job(1, p->ch, p->buf, bufs[p->buf].len / p->ch, want_n); } // for slices job.pad carries the channel count
    }
  }
  if (save.state == 2) { hal_dmb(); unref(save.buf); save.state = 0; }
  if (save.state == 0 && dirty && dir_rec[0]) {
    int i = __builtin_ctz(dirty); pad_t *p = &pads[i]; dirty &= dirty - 1;
    if (p->buf < 0) { save.pad = i; save.ch = 1; save.buf = -1; save.fd = -1; save.off = save.done = save.bytes = 0; hal_dmb(); save.state = 1; return; } // erased: an empty file, or the old take would be back at the next start
    bufs[p->buf].refs++; save.pad = i; save.ch = p->ch; save.buf = p->buf; save.fd = -1; save.done = 0;
    save.off = bufs[p->buf].off + p->start * p->ch; save.bytes = p->len * p->ch * 2; hal_dmb(); save.state = 1;
  }
}
void smp_render(f32 *l, f32 *r) {
  memset(l, 0, BLK * sizeof *l); memset(r, 0, BLK * sizeof *r);
  exchange();
  for (int i = 0; i < NVOICE; i++) if (vs[i].buf >= 0) voice_run(&vs[i], l, r);
  for (int c = 0; c < 2; c++) if (rest[c] != 0) { f32 *o = c ? r : l, w = rest[c]; for (int i = 0; i < BLK; i++) { o[i] += w; w *= 0.985f; } rest[c] = w > 1e-5f || w < -1e-5f ? w : 0; }
}
static u8 b200(f32 v) { return (u8)(lim(v, 0, 1) * 200 + 0.5f); }
void smp_get_set(int i, u8 *b) { const pad_t *p = &pads[i]; b[0] = p->mode; b[1] = (u8)(i32)(p->pitch + 64.5f); b[2] = b200(p->level * 0.5f); b[3] = b200(p->pan * 0.5f + 0.5f); b[4] = p->choke; b[5] = b200(p->flt); b[6] = b200(p->res); b[7] = b200(p->t0); b[8] = b200(p->t1); }
void smp_put_set(int i, const u8 *b) { smp_cmd(C_PAD_MODE, i, b[0] & 3, 0); smp_cmd(C_PAD_MODE, i, SMP_PITCH, (f32)b[1] - 64); smp_cmd(C_PAD_MODE, i, SMP_END, 1); static const u8 K[7] = { SMP_LEVEL, SMP_PAN, SMP_CHOKE, SMP_FILTER, SMP_RESO, SMP_START, SMP_END };
  for (int k = 0; k < 7; k++) { f32 v = (f32)b[2 + k] * 0.005f; smp_cmd(C_PAD_MODE, i, K[k], k == 0 ? v * 2 : k == 1 ? v * 2 - 1 : k == 2 ? (f32)b[4] : v); } }
void smp_view(eng_view *v) {
  v->pad_on = v->pad_full = 0; v->voices = 0; v->mic_rec = rec[0].state == 1; v->armed_pad = rec[0].state ? rec[0].pad : rec[1].state ? rec[1].pad : -1; // the engine adds the synth's voices after this call
  for (int i = 0; i < NPAD; i++) { v->pad_mode[i] = pads[i].mode; smp_get_set(i, v->pad_set[i]); if (pads[i].buf >= 0) v->pad_full |= 1 << i; }
  for (int i = 0; i < NVOICE; i++) if (vs[i].buf >= 0) { v->voices++; if (live(&vs[i])) v->pad_on |= 1 << vs[i].pad; }
}

// ---------------------------------------------------------------- loader thread
static void finish_take(void) {                                                    // remove DC, trim silence, normalise, in place
  i16 *x = pool + bufs[job.buf].off; u32 n = job.len, s = 0, e = n; i64 sum = 0; i32 peak = 0;
  for (u32 i = 0; i < n; i++) sum += x[i];
  i32 dc = (i32)(sum / (i32)n);
  #define MAG(i) ({ i32 q = x[i] - dc; q < 0 ? -q : q; })
  for (u32 i = 0; i < n; i++) { i32 m = MAG(i); if (m > peak) peak = m; }
  if (peak < 64) { job.len = 0; return; }                                          // nothing but silence: the pad keeps its old sound
  i32 thr = peak / 24;                                                             // -28 dB
  while (MAG(s) <= thr) s++;
  while (MAG(e - 1) <= thr) e--;
  s = s > 160 ? s - 160 : 0; e = umin(n, e + SR / 20);
  f32 g = mx_clamp(29000.0f / peak, 0, 30);
  for (u32 i = s; i < e; i++) x[i - s] = (i16)((x[i] - dc) * g);
  job.len = e - s;
}
static void find_transients(void) {                                                // n-1 strongest rises of brightness at least 50 ms apart
  enum { HOP = 128, GAP = SR / 20 };
  const int ch = job.pad, want = job.n - 1; const i16 *x = pool + bufs[job.buf].off;
  #define AT(i) ((x[(i) * ch] + x[(i) * ch + ch - 1]) >> 1)                       // both channels
  struct { u32 at; f32 s; } c[NPAD]; int n = 0; f32 avg = 0, prev = 0; i32 z = 0;
  for (u32 h = 0; h + HOP <= job.len; h += HOP) {
    i32 e = 0; for (int i = 0; i < HOP; i++) { i32 y = AT(h + i), d = y - z; z = y; e += d < 0 ? -d : d; }
    f32 lv = mx_log2(e * (1.0f / HOP) + 16), s = lv - (avg > prev ? avg : prev);    // rise above both the recent mean and the last hop
    avg += (lv - avg) * 0.15f; prev = lv;
    if (s < 0.7f || h < GAP || h + GAP > job.len || !want) continue;
    u32 at = h > HOP ? h - HOP : 0; i32 top = 0;                                    // exact start: first frame over a quarter of the local peak
    for (u32 i = at; i < h + HOP; i++) { i32 y = AT(i); y = y < 0 ? -y : y; if (y > top) top = y; }
    while (at < h + HOP - 1) { i32 y = AT(at); if ((y < 0 ? -y : y) * 4 >= top) break; at++; }
    at -= ATT;
    int k = n;
    if (n && at - c[n - 1].at < GAP) { if (s <= c[n - 1].s) continue; k = n - 1; }
    else if (n == want) { k = 0; for (int i = 1; i < n; i++) if (c[i].s < c[k].s) k = i;
      if (s <= c[k].s) continue;
      for (; k < n - 1; k++) c[k] = c[k + 1]; }
    else n++;
    c[k].at = at; c[k].s = s;
  }
  job.cut[0] = 0; for (int i = 0; i < n; i++) job.cut[i + 1] = c[i].at;
  job.n = n + 1;
}
static char *rec_name(char *d, int pad) { d += sx_copy(d, dir_rec, sizeof dir_rec); *d++ = '/'; *d++ = '0' + (pad + 1) / 10; *d++ = '0' + (pad + 1) % 10; sx_copy(d, ".wav", 5); return d; }
static void put(u8 *p, u32 v, int n) { while (n--) *p++ = (u8)v, v >>= 8; }
static bool wav_head(int fd, u32 bytes, int ch) {
  u8 h[44]; memcpy(h, "RIFF....WAVEfmt ", 16); put(h + 4, 36 + bytes, 4); put(h + 16, 16, 4); put(h + 20, 1, 2); put(h + 22, ch, 2);
  put(h + 24, SR, 4); put(h + 28, SR * 2 * ch, 4); put(h + 32, 2 * ch, 2); put(h + 34, 16, 2); memcpy(h + 36, "data", 4); put(h + 40, bytes, 4);
  return hal_write(fd, 0, h, 44) == 44;
}
static void save_step(void) {                                                      // 32 KB per call; the header gets its real size last
  char name[220]; bool ok = true;
  if (save.fd < 0) { hal_mkdir(dir_rec); rec_name(name, save.pad); save.fd = hal_open(name, 1); ok = save.fd >= 0 && wav_head(save.fd, 0, save.ch); }
  if (ok) { u32 n = umin(32768, save.bytes - save.done); ok = !n || hal_write(save.fd, 44 + save.done, (u8 *)(pool + save.off) + save.done, n) == (i32)n; save.done += n; }
  if (ok && save.done < save.bytes) return;
  if (ok) wav_head(save.fd, save.bytes, save.ch);
  if (save.fd >= 0) hal_close(save.fd);
  hal_dmb(); save.state = 2;
}
bool smp_background(void) {
  if (job.state == 1) { hal_dmb(); if (job.slice) find_transients(); else finish_take(); hal_dmb(); job.state = 2; return true; }
  if (save.state == 1) { hal_dmb(); save_step(); return true; }
  return false;
}

// ---------------------------------------------------------------- WAV reader: PCM 8/16/24/32, float 32, 1..8 channels, 4..192 kHz
static u32 rd(const u8 *p, int n) { u32 v = 0; while (n--) v = v << 8 | p[n]; return v; }
typedef struct { u32 rate, off, frames; int ch, bytes, isf; } wav_t;
static bool wav_open(int fd, wav_t *w) {
  u8 h[40]; u32 size = hal_size(fd), at = 12; *w = (wav_t){0};
  if (hal_read(fd, 0, h, 12) != 12 || memcmp(h, "RIFF", 4) || memcmp(h + 8, "WAVE", 4)) return false;
  while (at < size && size - at >= 8 && hal_read(fd, at, h, 8) == 8) {
    u32 n = rd(h + 4, 4); bool data = !memcmp(h, "data", 4), fmt = !memcmp(h, "fmt ", 4); at += 8;
    if (n > size - at) { if (!data) return false; n = size - at; }                 // unfinished recordings have a wrong size
    if (fmt && n >= 16) {
      memset(h, 0, sizeof h); int k = (int)umin(n, 40); if (hal_read(fd, at, h, k) != k) return false;
      u32 tag = rd(h, 2); if (tag == 0xFFFE) tag = rd(h + 24, 2);
      w->ch = rd(h + 2, 2); w->rate = rd(h + 4, 4); w->bytes = rd(h + 14, 2) / 8; w->isf = tag == 3;
      if ((tag != 1 && tag != 3) || w->ch < 1 || w->ch > 8 || w->rate < 4000 || w->rate > 192000 || w->bytes < 1 || w->bytes > 4 || (w->isf && w->bytes != 4)) return false;
    }
    if (data) { if (!w->ch) return false; w->off = at; w->frames = n / (w->ch * w->bytes); return w->frames > 0; }
    if (size - at <= n) break;
    at += n + (n & 1);
  }
  return false;
}
#define TAPS 64
#define PH 32
#define WIN 2048
static f32 fir[PH + 1][TAPS], win[2][WIN + TAPS]; static u8 iob[32768];
static f32 one(const u8 *p, const wav_t *w) {
  if (w->isf) { union { u32 u; f32 f; } q = { rd(p, 4) }; return q.f == q.f ? lim(q.f, -4, 4) : 0; }
  return w->bytes == 1 ? (p[0] - 128) * (1 / 128.0f) : (f32)(i32)(rd(p, w->bytes) << (32 - 8 * w->bytes)) * (1 / 2147483648.0f);
}
static i16 to16(f32 x) { x = x * 32768; return (i16)mx_iclamp((i32)(x < 0 ? x - 0.5f : x + 0.5f), -32768, 32767); }
static void fir_make(int T, f32 c) {                                               // Hann windowed sinc, cutoff c of the source's Nyquist rate
  for (int p = 0; p <= PH; p++) {
    f32 sum = 0;
    for (int k = 0; k < T; k++) {
      f32 x = k - (T / 2 - 1) - p * (1.0f / PH), ax = x < 0 ? -x : x;
      f32 s = ax < 1e-4f ? c : mx_sin(c * x * 0.5f) / (3.14159265f * x);
      sum += fir[p][k] = ax >= T * 0.5f ? 0 : s * (0.5f + 0.5f * mx_cos(x / T));
    }
    for (int k = 0; k < T; k++) fir[p][k] /= sum;
  }
}
static bool wav_load(const char *path, int pad, bool own) {                         // own = a saved recording, may use the reserve
  int fd = hal_open(path, 0); wav_t w; bool ok = false; if (fd < 0) return false;
  u32 spare = pool_free(), keep = own ? 0 : umin(RESERVE, pool_n / 4);
  if (wav_open(fd, &w) && spare > keep) {
    int ch = w.ch > 1 ? 2 : 1, bpf = w.ch * w.bytes, T = mx_iclamp(32 * (int)w.rate / SR, 32, TAPS) & ~1, H = T / 2 - 1;
    u32 full = (u32)((u64)w.frames * SR / w.rate), out = umin(umin(full, own ? 32u * SR : MAXFILE), (spare - keep) / ch);
    int b = out >= MINLEN ? buf_alloc(out * ch, SR / 4) : -1;
    if (b >= 0) {
      i16 *o = pool + bufs[b].off; u32 src = 0, rem = 0; int have = H, at = H;       // win[at] is the source frame just before the output frame
      out = bufs[b].len / ch; memset(win, 0, sizeof win);
      if (w.rate != SR) fir_make(T, w.rate > SR ? 0.9f * SR / w.rate : 1);
      for (u32 j = 0; j < out; j++) {
        if (at + T / 2 >= have) {
          int drop = at - H, left = have - drop;
          for (int c = 0; c < ch; c++) memmove(win[c], win[c] + drop, left * sizeof(f32));
          at = H; have = left; int room_n = (int)umin(WIN + TAPS - left, sizeof iob / bpf), got = 0;
          if (src < w.frames) { i32 g = hal_read(fd, w.off + src * bpf, iob, umin(room_n, w.frames - src) * bpf); got = g > 0 ? g / bpf : 0; if (!got) src = w.frames; }
          for (int i = 0; i < room_n; i++) for (int c = 0; c < ch; c++) win[c][have + i] = i < got ? one(iob + i * bpf + c * w.bytes, &w) : 0;
          src += got; have += room_n;
        }
        if (w.rate == SR) for (int c = 0; c < ch; c++) *o++ = to16(win[c][at]);
        else {
          f32 ph = rem * ((f32)PH / SR); int p = (int)ph; if (p >= PH) p = PH - 1;
          f32 t = ph - p; const f32 *h0 = fir[p], *h1 = fir[p + 1];
          for (int c = 0; c < ch; c++) { const f32 *x = win[c] + at - H; f32 s0 = 0, s1 = 0; for (int k = 0; k < T; k++) s0 += x[k] * h0[k], s1 += x[k] * h1[k]; *o++ = to16(s0 + (s1 - s0) * t); }
        }
        for (rem += w.rate; rem >= SR; rem -= SR) at++;
      }
      pad_set(pad, b, 0, out, ch); unref(b); ok = true;
    }
  }
  hal_close(fd); return ok;
}

// ---------------------------------------------------------------- built-in kit: one small synth voice, sixteen settings
typedef struct {
  f32 len, hz, oct, drop, dt;        // seconds, base pitch, octaves of glide over the length, octaves of fast drop, its time constant
  f32 vr, vd; u8 vsq;                // pitch LFO rate, depth in octaves, square shape
  u8 n; i8 note[4]; f32 det; u8 sine; f32 noise;
  u8 ft; f32 fc, fo, fd, k;          // filter 0 low 1 band 2 high, cutoff, octaves of glide, octaves with the drop, damping
  f32 att, hold, dec, rate; u8 reps; f32 rhold, rdec; // repeats at the start use rhold, rdec
  f32 swell, drive, echo, fb;
} kit_t;
static const kit_t kit[NPAD] = {
  /* 1 air horn, three blasts */ { .len = 1.2f, .hz = 466, .drop = -0.12f, .dt = 0.03f, .n = 3, .note = { 0, 4, 7 }, .det = 0.008f, .noise = 0.04f, .fc = 3800, .k = 0.8f, .att = 0.006f, .hold = 0.6f, .dec = 0.07f, .rate = 7.5f, .reps = 2, .rhold = 0.075f, .rdec = 0.012f, .drive = 2.5f },
  /* 2 siren */      { .len = 2.4f, .hz = 760, .vr = 0.8333f, .vd = 0.55f, .n = 1, .det = 0.004f, .fc = 3000, .k = 0.7f, .att = 0.02f, .hold = 2.2f, .dec = 0.05f, .drive = 1.2f },
  /* 3 dub siren */  { .len = 2.6f, .hz = 620, .oct = -0.5f, .vr = 6, .vd = 0.3f, .vsq = 1, .n = 1, .fc = 2200, .fo = -1, .k = 0.4f, .att = 0.01f, .hold = 0.9f, .dec = 0.05f, .drive = 1.2f, .echo = 0.28f, .fb = 0.55f },
  /* 4 riser */      { .len = 3.75f, .hz = 110, .oct = 3, .n = 2, .note = { 0, 7 }, .det = 0.01f, .noise = 0.6f, .fc = 300, .fo = 5, .k = 0.5f, .att = 0.05f, .hold = 9, .swell = 1.6f, .drive = 1 },
  /* 5 downlifter */ { .len = 2.4f, .hz = 880, .oct = -4, .n = 1, .det = 0.01f, .noise = 0.75f, .fc = 9000, .fo = -6, .k = 0.5f, .att = 0.005f, .hold = 0.2f, .dec = 0.8f, .drive = 1 },
  /* 6 impact */     { .len = 1.8f, .hz = 38, .drop = 2.6f, .dt = 0.05f, .n = 1, .sine = 1, .noise = 0.25f, .fc = 250, .fd = 4, .k = 1, .att = 0.001f, .hold = 0.05f, .dec = 0.4f, .drive = 3, .echo = 0.061f, .fb = 0.4f },
  /* 7 laser */      { .len = 0.8f, .hz = 150, .drop = 5, .dt = 0.07f, .n = 1, .sine = 1, .fc = 9000, .k = 1.4f, .att = 0.001f, .hold = 0.03f, .dec = 0.09f, .drive = 1.5f, .echo = 0.12f, .fb = 0.35f },
  /* 8 minor stab */ { .len = 1.1f, .hz = 220, .n = 4, .note = { 0, 3, 7, 10 }, .det = 0.006f, .dt = 0.07f, .fc = 450, .fd = 3.2f, .k = 0.6f, .att = 0.002f, .hold = 0.04f, .dec = 0.1f, .drive = 1.2f, .echo = 0.176f, .fb = 0.4f },
  /* 9 rave stab */  { .len = 0.8f, .hz = 174.6f, .drop = 0.3f, .dt = 0.02f, .n = 4, .note = { 0, 7, 12, 15 }, .det = 0.014f, .fc = 2500, .fd = 1.5f, .k = 0.5f, .att = 0.002f, .hold = 0.16f, .dec = 0.07f, .drive = 2.5f, .echo = 0.053f, .fb = 0.35f },
  /* 10 orchestra */ { .len = 1.2f, .hz = 130.8f, .n = 4, .note = { 0, 12, 19, 27 }, .det = 0.011f, .dt = 0.12f, .noise = 0.12f, .fc = 900, .fd = 2.6f, .k = 1, .att = 0.003f, .hold = 0.09f, .dec = 0.16f, .drive = 1.6f, .echo = 0.067f, .fb = 0.5f },
  /* 11 scratch */   { .len = 0.5f, .hz = 420, .vr = 6, .vd = 1.7f, .n = 1, .det = 0.02f, .noise = 0.35f, .ft = 1, .fc = 1500, .k = 0.6f, .att = 0.004f, .hold = 0.3f, .dec = 0.03f, .rate = 12, .reps = 3, .rhold = 0.05f, .rdec = 0.01f, .drive = 2 },
  /* 12 snare roll */{ .len = 1.875f, .hz = 190, .oct = 0.6f, .n = 1, .sine = 1, .noise = 0.6f, .fc = 2500, .fo = 2, .k = 1, .att = 0.001f, .hold = 0.005f, .dec = 0.05f, .rate = 17.0667f, .reps = 31, .rhold = 0.005f, .rdec = 0.03f, .swell = 1.2f, .drive = 1.4f },
  /* 13 kick */      { .len = 0.6f, .hz = 47, .drop = 2.4f, .dt = 0.024f, .n = 1, .sine = 1, .noise = 0.02f, .fc = 5000, .k = 1.4f, .att = 0.001f, .hold = 0.05f, .dec = 0.11f, .drive = 1.8f },
  /* 14 clap */      { .len = 0.6f, .noise = 1, .ft = 1, .fc = 1400, .k = 0.7f, .att = 0.001f, .hold = 0.004f, .dec = 0.075f, .rate = 95, .reps = 3, .rhold = 0.001f, .rdec = 0.004f, .drive = 1.6f, .echo = 0.031f, .fb = 0.3f },
  /* 15 open hat */  { .len = 0.55f, .noise = 1, .ft = 2, .fc = 7500, .k = 0.8f, .att = 0.001f, .hold = 0.02f, .dec = 0.1f, .drive = 1 },
  /* 16 reverse crash */ { .len = 1.875f, .noise = 1, .ft = 2, .fc = 3500, .fo = 0.8f, .k = 0.9f, .att = 0.01f, .hold = 9, .swell = 2.6f, .drive = 1 },
};
static f32 saw(f32 p, f32 d) {                                                     // corrected at the edge so that high notes do not alias much
  f32 y = 2 * p - 1;
  if (p < d) { p /= d; y -= p + p - p * p - 1; } else if (p > 1 - d) { p = (p - 1) / d; y -= p * p + p + p + 1; }
  return y;
}
static bool kit_make(int pad) {
  const kit_t *q = &kit[pad]; const u32 n = (u32)(q->len * SR) & ~1u, E = (u32)(q->echo * SR); u32 seed = 77 + pad, next = q->reps ? (u32)(SR / q->rate) : n; int reps = q->reps;
  int b = buf_alloc(n, n); if (b < 0) return false;
  i16 *o = pool + bufs[b].off; f32 ph[8] = {0}, dp[8] = {0}, ratio[8], dz = 1, kz = q->dt > 0 ? mx_exp2(-16 * 1.442695f / (q->dt * SR)) : 0;
  int no = q->n * (q->det > 0 ? 2 : 1); f32 ic1 = 0, ic2 = 0, low = 0, a1 = 0, a2 = 0, a3 = 0, env = 0, amp = 1, kd = 1, mixn = q->noise, mixt = q->n ? (1 - mixn) / q->n : 0; i32 hold = 0, peak = 1; bool up = true;
  for (int i = 0; i < no; i++) ratio[i] = mx_exp2(q->note[i % q->n] * (1 / 12.0f)) * (1 + (i < q->n ? -q->det : q->det)), ph[i] = i * 0.37f - mx_floor(i * 0.37f);
  if (q->sine) ph[0] = 0;
  if (q->det > 0) mixt *= 0.6f;
  #define TRIG() (up = true, hold = (i32)((reps ? q->rhold : q->hold) * SR), kd = mx_exp2(-1.442695f / ((reps ? q->rdec : q->dec) * SR + 1)))
  TRIG();
  for (u32 i = 0; i < n; i++) {
    if (!(i & 15)) {                                                               // control rate
      f32 u = (f32)i / n, lfo = mx_sin(q->vr * i / SR), hz;
      if (q->vsq) lfo = lfo >= 0 ? 1 : -1;
      hz = q->hz * mx_exp2(q->oct * u + q->drop * dz + q->vd * lfo) / SR;
      for (int k = 0; k < no; k++) dp[k] = mx_clamp(hz * ratio[k], 0, 0.45f);
      f32 fc = mx_clamp(q->fc * mx_exp2(q->fo * u + q->fd * dz), 30, 14000) / (2 * SR), g = mx_sin(fc) / mx_cos(fc);
      a1 = 1 / (1 + g * (g + q->k)); a2 = g * a1; a3 = g * a2; dz *= kz;
      amp = q->swell > 0 ? mx_pow(u, q->swell) + 0.002f : 1;
    }
    if (i == next && reps) { reps--; next += (u32)(SR / q->rate); TRIG(); }
    if (up) { env += 1 / (q->att * SR); if (env >= 1) env = 1, up = false; } else if (hold > 0) hold--; else env *= kd;
    f32 t = 0, x;
    for (int k = 0; k < no; k++) { t += q->sine ? mx_sin(ph[k]) : saw(ph[k], dp[k]); ph[k] += dp[k]; if (ph[k] >= 1) ph[k] -= 1; }
    x = t * mixt + (mixn > 0 ? mx_randf(&seed) * mixn : 0);
    f32 v3 = x - ic2, v1 = a1 * ic1 + a2 * v3, v2 = ic2 + a2 * ic1 + a3 * v3; ic1 = 2 * v1 - ic1; ic2 = 2 * v2 - ic2;
    x = q->ft == 0 ? v2 : q->ft == 1 ? v1 : x - q->k * v1 - v2;
    x = mx_tanh(x * q->drive); low += (x - low) * 0.0015f;                         // the drive makes some DC: high pass at 8 Hz
    x = (x - low) * env * amp * 14000;
    if (E && i >= E) x += o[i - E] * q->fb;
    if (n - i < 400) x *= (n - i) * (1 / 400.0f);
    i32 y = mx_iclamp((i32)x, -32768, 32767); o[i] = (i16)y; y = y < 0 ? -y : y; if (y > peak) peak = y;
  }
  f32 g = 27000.0f / peak; for (u32 i = 0; i < n; i++) o[i] = (i16)(o[i] * g);
  pad_set(pad, b, 0, n, 1); unref(b); return true;
}

// ---------------------------------------------------------------- start-up
static struct { char num[NPAD][24], other[NPAD][128]; int n; } found;               // other = the first 16 names in alphabetical order
static void on_file(void *ctx, const char *name, bool is_dir, u32 size) {
  (void)ctx; (void)size; size_t n = strlen(name);
  if (is_dir || name[0] == '.' || n >= 128 || !sx_ends(name, ".wav")) return;
  int v = 0; size_t i = 0; while (name[i] >= '0' && name[i] <= '9' && i < 4) v = v * 10 + name[i++] - '0';
  if (i == n - 4 && v >= 1 && v <= NPAD && !found.num[v - 1][0]) { sx_copy(found.num[v - 1], name, 24); return; }
  int at = found.n; while (at > 0 && sx_cmp_nocase(found.other[at - 1], name) > 0) at--;
  if (at >= NPAD) return;
  if (found.n < NPAD) found.n++;
  memmove(found.other[at + 1 < NPAD ? at + 1 : at], found.other[at], (found.n - 1 - at) * 128); sx_copy(found.other[at], name, 128);
}
static bool load_one(const char *dir, const char *name, int pad, bool own) {
  char p[400]; int n = sx_copy(p, dir, 200); p[n++] = '/'; sx_copy(p + n, name, 128); return wav_load(p, pad, own);
}
int smp_load_dir(const char *dir) {                                                // returns the number of files loaded; 0 = built-in kit
  int count = 0, k = 0, n; if (!pool) return 0;
  n = sx_copy(dir_rec, dir, 190); while (n && dir_rec[n - 1] == '/') dir_rec[--n] = 0;
  memset(&found, 0, sizeof found); hal_list(dir_rec, on_file, NULL);
  for (int i = 0; i < NPAD; i++) if (found.num[i][0]) count += load_one(dir_rec, found.num[i], i, false);
  for (int i = 0; i < NPAD; i++) while (pads[i].buf < 0 && k < found.n) count += load_one(dir_rec, found.other[k++], i, false);
  if (!count) for (int i = 0; i < NPAD; i++) kit_make(i);
  sx_copy(dir_rec + n, "/rec", 5);
  for (int i = 0; i < NPAD; i++) { char p[220]; rec_name(p, i); count += wav_load(p, i, true); }
  dirty = 0; return count;
}
void smp_init(void) {
  if (!pool) { // all that is left up to 6 MB; steps of a half would waste up to half of the memory
    u32 have = arena_left(); have = have > SPARE + 64 ? have - SPARE - 64 : have / 2; pool_n = umin(POOL, have / 2) & ~15u;
    if (pool_n > SR) pool = arena_alloc(pool_n * 2, 32);
  }
  if (!pool) pool_n = 0;
  memset(bufs, 0, sizeof bufs); memset(vs, 0, sizeof vs); memset(rec, 0, sizeof rec); memset(&job, 0, sizeof job); memset(&save, 0, sizeof save); memset(&again, 0, sizeof again); tries = 8; rest[0] = rest[1] = 0;
  dirty = 0; want_slice = -1; age = 0; memset(gr, 0, sizeof gr); dir_rec[0] = 0;
  for (int i = 0; i < NVOICE; i++) vs[i].buf = -1;
  for (int i = 0; i < NPAD; i++) pads[i] = (pad_t){ .buf = -1, .ch = 1, .level = 1, .flt = 0.5f, .res = 0.2f, .t1 = 1 };
}
