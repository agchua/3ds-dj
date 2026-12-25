// Sampler: 8 banks of 16 pads that point into one pool of i16 samples. The audio thread owns pads, voices and the buffer table.
// Slow work (trim, normalise, transients, SD card) is handed to the loader thread through job and save, one at a time.
#include "sampler.h"
#include "kits.h"
#define POOL (3u << 20)              // samples = 6 MB; twice that where there is plenty of memory
#define RESERVE (3u << 18)           // kept free for recordings while files are loaded, 1.5 MB
#define NBUF 176
#define LIVE 14                      // voices that may sound; the other slots only finish their fade out
#define NVOICE 24
#define ATT 32                       // 1 ms in, so that drums keep their attack
#define REL 164                      // 5 ms out
#define TAPMIN 328                   // a gate sounds for 10 ms at least, also when press and release arrive in the same block
#define SPARE (640u << 10)           // bytes left in the arena for the lists of the user interface, which are allocated later
#define MINLEN 64
#define MAXFILE (60u * SR)
#define WFADE 256                    // warp: crossfade between two places of the recording
#define DRIFT 262                    // warp: 8 ms, how far the reader may be away from the place where it should be
enum { ONESHOT, GATE, LOOP, REVERSE };
typedef struct { u32 off, len; u8 refs; } buf_t;                                   // in samples; free when refs == 0
enum { OWN = 1, KIT }; // where a sound comes from: own ones are saved
typedef struct { i16 buf; u8 ch, mode, choke, beats, warp, from; u32 start, len; f32 pitch, level, pan, flt, res, t0, t1, att, rel; } pad_t; // start, len in frames
typedef struct {
  i16 buf; u8 pad, ch, loop, rel, soft /*released with the own time of the pad*/, warp; const i16 *x; int stride;                         // x = first frame in playing direction
  u32 pos, frac, len, inc, incf, left, age; f32 rate;                              // left = output frames until the data ends
  u8 keyed, high; f32 lp, lk, fx, fg, fq, fw, z[4];                                  // keyed: played as a scale. lp: added semitones, lk: locked filter or -1; fx: filter position, gliding; high: high pass; fg fq fw z: filter, share of it
  int wait, stop, ramp, tail; f32 env, denv, vel, gl, gr, dl, dr;
  u32 tpos, tfrac, tinc, tincf, spos, sfrac; int sn, st; bool seam; u32 scan, hit, past; i32 pk;                 // warp: the place where it should be and its speed; the reader that fades out, frames left of the fade, its length; seam: the loop starts again now; how far it has looked for hits, the next or last one, the one before
  // wait/stop = frames until start/release, stop -1 = none
} voice;
typedef struct { u8 state, pad; i16 buf; u32 n, max; } rec_t;                       // state 0 idle, 1 recording, 2 waiting for the job slot
static i16 *pool; static u32 pool_n, age;
static buf_t bufs[NBUF]; static pad_t pads[NPADS], was[NPADS]; static bool has_was; static u8 bank, bank_kit[NBANK], bank_was[NBANK]; static voice vs[NVOICE];
static rec_t rec[2];                                                               // 0 microphone (mono), 1 master (stereo)
enum { J_TAKE, J_SLICE, J_KIT, J_RECALL };
static struct { volatile u8 state; u8 kind, pad, n, base, kit, beats; i16 buf; f32 pitch; u32 len, from, cut[SMP_MAXCUT]; } job; // state 1 loader works, 2 result ready
static struct { bool on, gaps; u8 bank, kit, i, want[NBANK] /*kit + 1, 128 = gaps only*/; } kq;                              // the kit that is being made
static i16 *rcl; static u32 rcl_n, rcl_w, rcl_have, rcl_all;                                // the last seconds of the master, stereo ring
static struct { u8 on, pad, beats; u32 back, n, at; } rq; static u32 chop[SMP_MAXCUT]; static f32 tempo = 120; static u8 last_pad;
static struct { volatile u8 state; u8 pad, ch; i16 buf; int fd; u32 off, bytes, done; } save;
static struct { int op, a, b; f32 f; int left; } again; static int tries = 8; static bool fading; // a take that waits a few blocks until the pad's old sound has faded and its memory is free
#define NGRAB 3
static struct { bool on; int pad, buf, got; u8 beats; } gr[NGRAB];                              // samples of a deck being copied
static int want_slice = -1, want_n; static u32 dirty[NPADS / 32]; static char dir_rec[200];
static void mark(int p) { dirty[p >> 5] |= 1u << (p & 31); } static void unmark(int p) { dirty[p >> 5] &= ~(1u << (p & 31)); }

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
static void forget(void) { if (has_was) for (int i = 0; i < NPADS; i++) unref(was[i].buf); has_was = false; }
static void remember(void) { forget(); memcpy(was, pads, sizeof was); memcpy(bank_was, bank_kit, sizeof bank_was); for (int i = 0; i < NPADS; i++) if (was[i].buf >= 0) bufs[was[i].buf].refs++; has_was = true; } // for C_PAD_UNDO; the sounds stay in memory until that is needed
static u32 pool_free(void) { u32 n = pool_n; for (int i = 0; i < NBUF; i++) if (bufs[i].refs) n -= bufs[i].len; return n; }

// ---------------------------------------------------------------- pads and voices, audio thread
static bool live(const voice *v) { return v->buf >= 0 && !v->rel && v->stop < 0; }
static bool busy(const voice *v) { return v->buf >= 0 && (v->soft || (!v->rel && v->stop < 0)); }
static void stop_voice(voice *v, int at) { if (v->buf < 0) return; if (v->rel) { if (v->soft && v->ramp > REL) { v->ramp = REL; v->denv = -v->env * (1.0f / REL); } v->soft = 0; return; } v->soft = 0; if (v->stop < 0 || at < v->stop) v->stop = at; }
static void let_go(voice *v, int at) { if (live(v)) { v->stop = at; v->soft = pads[v->pad].rel > 0; } } // the key is up: with the release time of the pad
static void stop_pad(int pad, int at) { for (int i = 0; i < NVOICE; i++) if (vs[i].pad == pad) stop_voice(&vs[i], at); }
static void pad_set(int pad, int buf, u32 start, u32 len, int ch) {                // takes its own reference; buf -1 clears
  pad_t *p = &pads[pad]; int old = p->buf;
  stop_pad(pad, 0); unmark(pad);
  if (len < MINLEN) buf = -1;
  if (buf >= 0) bufs[buf].refs++;
  p->buf = buf; p->start = start; p->len = len; p->ch = ch; p->t0 = 0; p->t1 = 1; p->from = buf >= 0 ? OWN : 0; p->beats = p->warp = 0; unref(old);
}
static f32 beats_of(int code) { return code ? (f32)(1 << code) * 0.125f : 0; }
static u8 code_of(f32 beats) { for (int i = 1; i <= 8; i++) if (beats > beats_of(i) * 0.99f && beats < beats_of(i) * 1.01f) return (u8)i; return 0; }
static void set_rate(voice *v, f32 semis) {
  f32 r = semis == 0 ? 1 : mx_exp2(semis * (1 / 12.0f));
  v->rate = r; v->inc = (u32)r; v->incf = (u32)((r - v->inc) * 4294967040.0f);
  if (v->warp) { const pad_t *p = &pads[v->pad]; f32 bt = beats_of(p->beats); r = bt > 0 ? mx_clamp((f32)p->len * tempo / (bt * 60 * SR), 0.1f, 8) : v->rate; v->tinc = (u32)r; v->tincf = (u32)((r - v->tinc) * 4294967040.0f); }
  u32 at = v->warp ? v->tpos : v->pos; i32 left = at < v->len ? (i32)((f32)(v->len - at) / r) - 2 : 0; v->left = left > 1 ? left : 1;
}
void smp_tempo(f32 bpm) { if (!(bpm >= 20 && bpm <= 400) || bpm == tempo) return; tempo = bpm; for (int i = 0; i < NVOICE; i++) if (vs[i].buf >= 0 && vs[i].warp && !vs[i].rel) set_rate(&vs[i], pads[vs[i].pad].pitch + vs[i].lp); }
static void pad_hit(int pad, f32 vel, int at, bool toggle, u32 lock, u32 from, u32 to) { // from, to: frames, only for C_AUDITION
  pad_t *p = &pads[pad]; int semi = lock & 127, ls = lock >> 8 & 255, lf = lock >> 16 & 255; if (semi) toggle = false; voice *v = NULL, *old = NULL; int n = 0;
  if (p->buf < 0) return;
  last_pad = (u8)pad;
  if (p->mode == LOOP && toggle) for (int i = 0; i < NVOICE; i++) if (live(&vs[i]) && vs[i].loop && vs[i].pad == pad) { stop_pad(pad, at); return; }
  stop_pad(pad, at);
  if (p->choke) for (int i = pad & -NPAD, k = i + NPAD; i < k; i++) if (pads[i].choke == p->choke) stop_pad(i, at); // groups work within a bank
  for (int i = 0; i < NVOICE; i++) {
    if (vs[i].buf < 0) v = &vs[i];
    else if (busy(&vs[i])) { n++; if (!old || (i32)(vs[i].age - old->age) < 0) old = &vs[i]; }
  }
  if (!v) return;                                                                  // every slot is still fading (5 ms): no hit rather than a click
  if (n >= LIVE) stop_voice(old, at);
  bool rev = p->mode == REVERSE; f32 t0 = ls ? (f32)(ls - 1) * 0.005f : p->t0;
  u32 s = (u32)(t0 * (f32)p->len), e = p->t1 >= 1 ? p->len : (u32)(p->t1 * (f32)p->len); if (s + MINLEN > p->len) s = p->len - MINLEN; if (e > p->len) e = p->len; if (e < s + MINLEN) e = s + MINLEN; // a start behind the end plays a grain
  bool cut = to > from; if (cut) { s = umin(from, p->len - MINLEN); e = umin(mx_iclamp((i32)to, (i32)s + MINLEN, (i32)p->len), p->len); rev = false; }
  int att = ATT + (int)(p->att * p->att * SR); att = (int)umin((u32)att, (e - s) / 2);
  *v = (voice){ .buf = p->buf, .pad = pad, .ch = p->ch, .loop = p->mode == LOOP && !cut, .warp = p->warp && p->beats && !cut && e - s >= 2048, .stride = rev ? -p->ch : p->ch, .len = e - s, .age = age++, .keyed = semi != 0, .lp = semi ? semi - 64 : 0, .lk = lf ? (f32)(lf - 1) * 0.005f : -1, .fx = -1, .wait = at, .stop = -1, .ramp = att, .denv = 1.0f / (f32)att, .vel = vel, .gl = -1 };
  v->x = pool + bufs[p->buf].off + (p->start + (rev ? e - 1 : s)) * p->ch;
  bufs[p->buf].refs++; set_rate(v, p->pitch + v->lp); v->tail = (int)umin(REL + (u32)(p->rel * p->rel * 2 * SR), v->left / 2);
}
void smp_pad(int pad, f32 vel, int offset) { smp_hit(pad, vel, offset, 0); }
void smp_hit(int pad, f32 vel, int offset, u32 lock) {
  if ((u32)pad >= NPADS) return;
  bool seq = offset > 0; offset = mx_iclamp(offset >= SMP_SEQ ? offset - SMP_SEQ : offset, 0, BLK - 1); // live hits always come with offset 0
  if (vel > 0) pad_hit(pad, vel > 1 ? 1 : vel, offset, !seq, lock, 0, 0);
  else for (int i = 0; i < NVOICE; i++) if (vs[i].pad == pad && live(&vs[i]) && (pads[pad].mode == GATE || (vs[i].keyed && vs[i].loop))) let_go(&vs[i], vs[i].env < 1 && vs[i].ramp <= ATT && vs[i].wait + TAPMIN > offset ? vs[i].wait + TAPMIN : offset);
}
static void release(voice *v) { v->rel = 1; f32 q = pads[v->pad].rel; int n = v->soft ? REL + (int)(q * q * 2 * SR) : REL; if (!v->loop && (int)v->left <= v->tail) n = v->tail; v->ramp = v->loop || v->warp ? n : (int)umin(n, v->left); v->denv = -v->env / v->ramp; }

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

// ---- warp: the reader runs at the pitch of the pad; whenever it is too far from the place where the beat needs it, it goes on from a similar looking place near there
static u32 alike(const voice *v, i32 lo, i32 hi) {                                  // smallest difference to what the reader would play next
  const int st = v->stride, c1 = v->ch - 1; const i16 *a = v->x + (i32)v->pos * st; i32 ref[32], best = 0x7FFFFFFF; int n = 0; i32 at = lo;
  for (; n < 32 && v->pos + (u32)n * 8 < v->len; n++) ref[n] = (a[n * 8 * st] + a[n * 8 * st + c1]) >> 1;
  for (int pass = 0; pass < 2; pass++) { i32 mid = at, from = pass ? mid - 6 : lo, to = pass ? mid + 6 : hi, step = pass ? 2 : 8;
    for (i32 q = from; q <= to; q += step) { if (q < lo || q > hi) continue; const i16 *b = v->x + q * st; i32 sum = 0; for (int i = 0; i < n && sum < best; i++) { i32 d = ref[i] - ((b[i * 8 * st] + b[i * 8 * st + c1]) >> 1); sum += d < 0 ? -d : d; } if (sum < best) best = sum, at = q; } }
  return (u32)at;
}
static void go_on(voice *v, u32 to, int fade) { v->spos = v->pos; v->sfrac = v->frac; v->sn = v->st = fade; v->pos = to; v->frac = 0; }
static int warp_step(voice *v, int n, int life) {                                   // frames that may be played in one piece; life: frames that the voice still needs
  const f32 r = v->rate, t = (f32)v->tinc + (f32)v->tincf * 2.3283064e-10f; const int st = v->stride, c1 = v->ch - 1; if (n > 128) n = 128;
  if (v->loop) { f32 e = (f32)(v->len - v->tpos) / t; if (!v->rel) life = (int)e + 2; if (e < (f32)n) n = mx_iclamp((i32)e + 1, 1, n); } // up to the start of the next round
  if (v->seam) { v->seam = false; v->scan = v->hit = v->past = 0; v->pk = 0; go_on(v, v->tpos, ATT); } // exactly in time
  for (u32 to = v->tpos + (u32)(560 * t) + 192; v->hit <= v->tpos && v->scan < to && v->scan + 1024 < v->len; v->scan += 64) { // the next hit: it has to land on its place in time, not only near it
    const i16 *x = v->x + (i32)v->scan * st; i32 e = 0; for (int i = 0; i < 16; i++, x += 4 * st) { i32 y = (x[0] + x[c1]) >> 1; e += y < 0 ? -y : y; }
    if (v->scan >= 512 && e > 2 * v->pk + 16 * 400 && v->scan > v->hit + 1000) v->past = v->hit, v->hit = v->scan;
    i32 low = v->pk - (v->pk >> 3); v->pk = e > low ? e : low;
  }
  if (v->sn) return (int)umin((u32)n, (u32)v->sn);
  bool next = v->hit > v->tpos; f32 T = next ? (f32)(v->hit - v->tpos) / t : 1e9f, rest = v->pos < v->len ? (f32)(v->len - v->pos) / r : 0; const f32 LOCK = WFADE + 8;
  if (T >= LOCK && T <= LOCK + 256) { f32 at = (f32)v->hit - T * r, d = (f32)v->pos - at; if (at >= 0 && (d > 16 || d < -16)) go_on(v, (u32)at, WFADE); return n; }
  if (T < LOCK && rest > 140) return n;                                             // on the way to the hit
  i32 d = (i32)(v->pos - v->tpos); bool out = rest < 392 && (f32)life > rest - 2, near = next && v->hit > v->pos && (f32)(v->hit - v->pos) < 392 * r; // the recording ends, or its next hit comes, before its time
  if (d > DRIFT || d < -DRIFT || out || near) {
    bool back = d > 0 || out || near; i32 lo = (i32)v->tpos - (back ? DRIFT : DRIFT * 3 / 8), hi = (i32)v->tpos + (back ? DRIFT * 3 / 8 : DRIFT), top = (i32)v->len - (i32)(648 * r) - 256, seen = (i32)(next ? v->past : v->hit);
    if (out || near) hi = mx_iclamp(hi, -1, (i32)v->pos - (i32)(128 * r));
    if (next) hi = mx_iclamp(hi, -1, (i32)v->hit - (i32)(LOCK * r));
    if (hi > top) hi = top;
    if (lo < 0) lo = 0;
    if (back && seen && lo < seen + 100) lo = seen + 100; // never the same hit twice
    if (hi >= lo && rest > 8) go_on(v, alike(v, lo, hi), rest < WFADE ? (int)rest : WFADE);
    else if (rest < 140 && out) { i32 to = (i32)v->len - (i32)(600 * r); if (to > (i32)v->tpos) to = (i32)v->tpos; go_on(v, to > 0 ? (u32)to : 0, mx_iclamp((i32)rest, 1, ATT)); }
    if (v->sn) n = (int)umin((u32)n, (u32)v->sn);
  }
  return n;
}
static void warp_play(voice *v, f32 *l, f32 *r, int n, f32 a, f32 b, f32 ea, f32 eb) { // gains at the start and at the end
  f32 q = 1.0f / (f32)n;
  if (v->sn) { f32 w0 = (f32)v->sn / (f32)v->st, w1 = (f32)(v->sn - n) / (f32)v->st; voice o = *v; o.pos = v->spos; o.frac = v->sfrac; o.dl = o.dr = 0; o.loop = 0; play(&o, l, r, n, a * w0, b * w0, (ea * w1 - a * w0) * q, (eb * w1 - b * w0) * q); v->spos = o.pos; v->sfrac = o.frac; v->sn -= n;
    w0 = 1 - w0; w1 = 1 - w1; u8 lp = v->loop; v->loop = 0; play(v, l, r, n, a * w0, b * w0, (ea * w1 - a * w0) * q, (eb * w1 - b * w0) * q); v->loop = lp; }
  else { u8 lp = v->loop; v->loop = 0; play(v, l, r, n, a, b, (ea - a) * q, (eb - b) * q); v->loop = lp; }
  u64 t = ((u64)v->tpos << 32 | v->tfrac) + ((u64)v->tinc << 32 | v->tincf) * (u32)n; v->tpos = (u32)(t >> 32); v->tfrac = (u32)t;
  if (v->loop && v->tpos >= v->len) { v->tpos -= v->len; v->seam = true; }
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
      if (v->warp) n = warp_step(v, n, v->rel ? v->ramp : v->loop ? 1 << 30 : (int)v->left);
      f32 e = v->env + v->denv * n, a = v->env * (v->gl + dl * k), b = v->env * (v->gr + dr * k), q = 1.0f / n;
      if (v->warp) warp_play(v, l + k, r + k, n, a, b, e * (v->gl + dl * (k + n)), e * (v->gr + dr * (k + n)));
      else play(v, l + k, r + k, n, a, b, (e * (v->gl + dl * (k + n)) - a) * q, (e * (v->gr + dr * (k + n)) - b) * q);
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
static void slice(int base, int buf, int ch, const u32 *cut, int n, u32 len, f32 pitch) { // cut[0..n-1] start frames, ascending
  if (n > NPADS - base) n = NPADS - base;
  for (int k = 0; k < n; k++) { int i = base + k;
    pad_set(i, buf, cut[k], (k + 1 < n ? cut[k + 1] : len) - cut[k], ch);
    pads[i].mode = ONESHOT; pads[i].choke = 2; pads[i].pitch = pitch;
  }
}
static int room(int pad, u32 want, u32 least) {                                     // when the pool is full the pad gives up its old sound, but only if that helps
  int b = buf_alloc(want, least), old = pads[pad].buf; fading = false;
  if ((b < 0 || bufs[b].len < want) && has_was) { if (b >= 0) unref(b); forget(); b = buf_alloc(want, least); } // the sounds kept for undo go first
  if (b >= 0 || old < 0) return b;
  if (bufs[old].refs > 1) { stop_pad(pad, 0); fading = true; return -1; }            // still sounding: try again after the fade
  bufs[old].refs = 0; b = buf_alloc(want, least);
  if (b < 0) bufs[old].refs = 1; else { pads[pad].buf = -1; unmark(pad); }
  return b;
}
static void retry(int op, int a, int b, f32 f) { if (fading && tries) { again.op = op; again.a = a; again.b = b; again.f = f; again.left = tries; } }
static void start_job(int kind, int pad, int buf, u32 len, int n) {
  job.kind = (u8)kind; job.pad = pad; job.buf = buf; job.len = len; job.n = n; hal_dmb(); job.state = 1;
}
static void rec_stop(int i) {
  rec_t *q = &rec[i]; int ch = i + 1;
  if (again.op == (i ? C_RESAMPLE : C_MIC_REC)) again.left = 0;
  if (q->state != 1) return;
  if (i == 0 && q->n >= MINLEN) { q->state = 2; return; }                          // a mic take goes through the loader thread first
  bufs[q->buf].len = q->n * ch; q->state = 0;
  if (q->n >= MINLEN) { remember(); pad_set(q->pad, q->buf, 0, q->n, ch); mark(q->pad); }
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
void smp_master(const i16 *lr, int n) {
  rec_put(1, lr, n); if (!rcl) return;
  for (int k = 0; k < n;) { u32 m = umin((u32)(n - k), rcl_n - rcl_w); memcpy(rcl + rcl_w * 2, lr + k * 2, m * 4); rcl_w += m; if (rcl_w == rcl_n) rcl_w = 0; k += (int)m; }
  rcl_all += (u32)n; if (rcl_have < rcl_n) rcl_have += (u32)n;
}
#define MARGIN (2u * SR)                                                            // the ring goes on while the loader thread copies
void smp_recall(int pad, u32 back, u32 n, f32 beats) {                              // done in exchange() as soon as the loader thread is free
  u32 most = rcl_have > rcl_n ? rcl_n : rcl_have; if ((u32)pad >= NPADS || !rcl || rcl_n < 2 * MARGIN) return; most = umin(most, rcl_n - MARGIN);
  if (back >= most) return;
  if (n > most - back) { if (beats > 0) return; n = most - back; }
  if (n < MINLEN) return;
  rq.on = 1; rq.pad = (u8)pad; rq.back = back; rq.n = n; rq.at = rcl_all; rq.beats = code_of(beats);
}
static void rec_drop(int pad) {
  for (int i = 0; i < NGRAB; i++) if (gr[i].on && gr[i].pad == pad) gr[i].pad = -1;  // the copy goes on, but nobody wants it any more
  if (again.a == pad) again.left = 0;
  if (job.state && job.kind != J_SLICE && job.pad == pad) job.pad = 255;                      // a take still being worked on is thrown away
  for (int i = 0; i < 2; i++) if (rec[i].state && rec[i].pad == pad) { unref(rec[i].buf); rec[i].state = 0; }
}
static void grabbed(void) {                                                         // the deck copies over several blocks; got < 0 = still at it
  for (int i = 0; i < NGRAB; i++) {
    if (!gr[i].on || gr[i].got < 0) continue;
    int got = mx_iclamp(gr[i].got, 0, (int)bufs[gr[i].buf].len), a = gr[i].pad; gr[i].on = false;
    if (got >= MINLEN && a >= 0) { bufs[gr[i].buf].len = got; gr[i].pad = -1; rec_drop(a); remember(); pad_set(a, gr[i].buf, 0, got, 1); pads[a].beats = gr[i].beats; mark(a); }
    unref(gr[i].buf);
  }
}
static void undo(void) {
  if (!has_was) return;
  kq.on = false; memset(kq.want, 0, sizeof kq.want);
  for (int i = 0; i < NPADS; i++) { pad_t t = pads[i]; if (t.buf != was[i].buf || t.start != was[i].start || t.len != was[i].len) { stop_pad(i, 0); if (t.from == OWN || was[i].from == OWN) mark(i); } pads[i] = was[i]; was[i] = t; }
  for (int i = 0; i < NBANK; i++) { u8 t = bank_kit[i]; bank_kit[i] = bank_was[i]; bank_was[i] = t; }
}
void smp_cmd(int op, int a, int b, f32 f) {
  if (op == C_PANIC || op == C_ALLOFF) { for (int i = 0; i < NVOICE; i++) stop_voice(&vs[i], 0); if (op == C_PANIC) rec_stop(0), rec_stop(1), again.left = 0, kq.on = false, memset(kq.want, 0, sizeof kq.want), rq.on = 0; return; }
  if (op == C_PAD_UNDO) { undo(); return; } if (op == C_CHOP) { if ((u32)a < SMP_MAXCUT && b >= 0) chop[a] = (u32)b; return; }
  if (op == C_BANK || op == C_KIT) { if ((u32)a >= NBANK) return; if (op == C_BANK) bank = (u8)a; else if ((u32)b < NKIT) { if (f != 1) remember(); kq.want[a] = (u8)((b + 1) | (f == 1) << 7); if (kq.bank == a) kq.on = false; } return; }
  if ((u32)a >= NPADS) return;
  pad_t *p = &pads[a];
  switch (op) {
  case C_PAD: smp_pad(a, f, 0); break;
  case C_AUDITION: if (f == f && f > 0 && b >= 0) pad_hit(a, 0.9f, 0, false, 0, (u32)b, (u32)b + (u32)lim(f, 0, 1e8f)); else stop_pad(a, 0); break;
  case C_CHOP_GO: { // cuts chosen by hand, over the pads from (b >> 8) on
    int n = mx_iclamp(b & 255, 0, SMP_MAXCUT), to = b >> 8; pad_t q = *p; if (!n || b < 0 || to >= NPADS || q.buf < 0) break;
    u32 cut[SMP_MAXCUT]; int k = 0; for (int i = 0; i < n; i++) if (chop[i] + MINLEN <= q.len && (!k || q.start + chop[i] >= cut[k - 1] + MINLEN)) cut[k++] = q.start + chop[i];
    if (!k) break;
    remember(); bufs[q.buf].refs++; slice(to, q.buf, q.ch, cut, k, q.start + q.len, q.pitch); unref(q.buf); if (to / NPAD != a / NPAD) for (int i = 0; i < k && to + i < NPADS; i++) mark(to + i); // in the bank of the source the files stay: its whole recording comes back at the next start
  } break;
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
    else if (b == SMP_ATTACK) p->att = lim(f, 0, 1);
    else if (b == SMP_RELEASE) p->rel = lim(f, 0, 1);
    else if (b == SMP_BEATS || b == SMP_WARP) {
      if (b == SMP_BEATS) p->beats = (u8)lim(f, 0, 8); else p->warp = f > 0;
      if (p->warp && !p->beats && p->buf >= 0) { f32 bt = (f32)p->len * tempo * (1.0f / (60 * SR)); int c = 1; while (c < 8 && beats_of(c) * 1.4142f < bt) c++; p->beats = (u8)c; } // the nearest length
      for (int i = 0; i < NVOICE; i++) if (vs[i].pad == a && vs[i].warp && !vs[i].rel) set_rate(&vs[i], p->pitch + vs[i].lp);
    }
    break;
  case C_PAD_SLICE: {
    int n = mx_iclamp(b & 255, 0, SMP_MAXCUT), base = a & -NPAD; if (n > NPADS - base) n = NPADS - base;
    if (b < 0 || !n || p->buf < 0) break;
    if (b & SMP_TRANSIENT) { want_slice = a; want_n = n; break; }
    u32 cut[SMP_MAXCUT], len = bufs[p->buf].len / p->ch;
    if (len < (u32)n * MINLEN) n = (int)(len / MINLEN);                             // too short for so many: a pad below MINLEN would be empty
    for (int i = 0; i < n; i++) cut[i] = (u32)((u64)len * i / n);
    int buf = p->buf; remember(); bufs[buf].refs++; slice(base, buf, p->ch, cut, n, len, p->pitch); unref(buf);
  } break;
  case C_PAD_GRAB: {
    f = lim(f, 0, 64); if ((u32)b >= NDECK || f == 0) break;
    int g = 0; while (g < NGRAB && gr[g].on) g++;
    if (g == NGRAB) break;
    int buf = room(a, 30u * SR, SR / 4); if (buf < 0) { retry(op, a, b, f); break; }
    for (int i = 0; i < NGRAB; i++) if (gr[i].on && gr[i].pad == a) gr[i].pad = -1; // a newer grab for the same pad
    gr[g].on = true; gr[g].beats = code_of(f); gr[g].pad = a; gr[g].buf = buf; deck_grab(b, f, pool + bufs[buf].off, (int)bufs[buf].len, &gr[g].got); grabbed();
  } break;
  case C_PAD_CLEAR: rec_drop(a); remember(); pad_set(a, -1, 0, 0, 1); mark(a); break;
  case C_MIC_REC: case C_RESAMPLE: if (b) rec_start(op == C_RESAMPLE, a); else rec_stop(op == C_RESAMPLE); break;
  }
}
static void kit_pad(int pad, int b, u32 n, int kit, bool keep) { pad_t *p = &pads[pad], o = *p; pad_set(pad, b, 0, n, 1); p->from = KIT; if (keep) { p->beats = o.beats; p->warp = o.warp; p->t0 = o.t0; p->t1 = o.t1; return; } /* the settings came with the song */ p->mode = ONESHOT; p->choke = (u8)kit_choke(kit, pad & (NPAD - 1)); p->pitch = p->pan = p->att = p->rel = 0; p->level = 1; p->flt = 0.5f; p->res = 0.2f; }
static void kit_next(void) {                                                        // one pad after the other
  while (kq.i < NPAD) { int pad = kq.bank * NPAD + kq.i; u32 n = kit_frames(kq.kit, kq.i); kq.i++; if (!n || (kq.gaps && pads[pad].buf >= 0 && pads[pad].from == OWN)) continue;
    int b = buf_alloc(n, n); if (b < 0 && has_was) { forget(); b = buf_alloc(n, n); } if (b < 0) { stop_pad(pad, 0); continue; } job.kit = kq.kit; start_job(J_KIT, pad, b, n, 0); return; }
  kq.on = false; bank_kit[kq.bank] = (u8)(kq.kit + 1);
}
static void exchange(void) {                                                       // hand work to the loader thread and collect results
  grabbed();
  if (again.left) { tries = again.left - 1; again.left = 0; smp_cmd(again.op, again.a, again.b, again.f); tries = 8; }
  if (job.state == 2) {
    hal_dmb(); int b = job.buf;
    if (job.kind == J_SLICE) remember(), slice(job.base, b, job.pad, job.cut, job.n, job.len, job.pitch);
    else if (job.kind == J_KIT) { if (kq.on) kit_pad(job.pad, b, job.len, job.kit, kq.gaps); }
    else if (job.len >= MINLEN && job.pad < NPADS) { int ch = job.kind == J_RECALL ? 2 : 1; bufs[b].len = job.len * (u32)ch; remember(); pad_set(job.pad, b, 0, job.len, ch); if (ch == 2) pads[job.pad].beats = job.beats; mark(job.pad); }
    unref(b); job.state = 0;
  }
  if (job.state == 0) {
    if (rec[0].state == 2) { rec[0].state = 0; start_job(J_TAKE, rec[0].pad, rec[0].buf, rec[0].n, 0); }
    else if (want_slice >= 0) {
      pad_t *p = &pads[want_slice]; want_slice = -1;
      if (p->buf >= 0) { job.pitch = p->pitch; job.base = (u8)((p - pads) & -NPAD); bufs[p->buf].refs++; start_job(J_SLICE, p->ch, p->buf, bufs[p->buf].len / p->ch, want_n); } // for slices job.pad carries the channel count
    }
    else if (rq.on) { rq.on = 0; rq.back += rcl_all - rq.at; rq.at = rcl_all; int b = room(rq.pad, rq.n * 2, rq.n * 2); if (b >= 0) { u32 to = rcl_w + rcl_n - rq.back; job.from = (to + rcl_n - rq.n) % rcl_n; job.beats = rq.beats; start_job(J_RECALL, rq.pad, b, rq.n, 0); } else if (fading && rq.back + rq.n + BLK < rcl_n - MARGIN) rq.on = 1; }
    else { if (!kq.on) for (int i = 0; i < NBANK; i++) if (kq.want[i]) { kq.on = true; kq.gaps = kq.want[i] >> 7; kq.kit = (u8)((kq.want[i] & 127) - 1); kq.bank = (u8)i; kq.i = 0; kq.want[i] = 0; break; } if (kq.on) kit_next(); }
  }
  if (save.state == 2) { hal_dmb(); unref(save.buf); save.state = 0; }
  int i = -1; for (int k = 0; k < NPADS / 32; k++) if (dirty[k]) { i = k * 32 + __builtin_ctz(dirty[k]); break; }
  if (save.state == 0 && i >= 0 && dir_rec[0]) {
    pad_t *p = &pads[i]; unmark(i);
    if (p->buf < 0 || p->from != OWN) { save.pad = i; save.ch = 1; save.buf = -1; save.fd = -1; save.off = save.done = save.bytes = 0; hal_dmb(); save.state = 1; return; } // erased: an empty file, or the old take would be back at the next start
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
void smp_get_set(int i, u8 *b) { const pad_t *p = &pads[i]; b[0] = p->mode; b[1] = (u8)(i32)(p->pitch + 64.5f); b[2] = b200(p->level * 0.5f); b[3] = b200(p->pan * 0.5f + 0.5f); b[4] = p->choke; b[5] = b200(p->flt); b[6] = b200(p->res); b[7] = b200(p->t0); b[8] = b200(p->t1); b[9] = p->beats | (u8)(p->warp << 7); b[10] = b200(p->att); b[11] = b200(p->rel); }
void smp_put_set(int i, const u8 *b) { smp_cmd(C_PAD_MODE, i, b[0] & 3, 0); smp_cmd(C_PAD_MODE, i, SMP_PITCH, (f32)b[1] - 64); smp_cmd(C_PAD_MODE, i, SMP_END, 1); static const u8 K[7] = { SMP_LEVEL, SMP_PAN, SMP_CHOKE, SMP_FILTER, SMP_RESO, SMP_START, SMP_END };
  for (int k = 0; k < 7; k++) { f32 v = (f32)b[2 + k] * 0.005f; smp_cmd(C_PAD_MODE, i, K[k], k == 0 ? v * 2 : k == 1 ? v * 2 - 1 : k == 2 ? (f32)b[4] : v); }
  smp_cmd(C_PAD_MODE, i, SMP_BEATS, (f32)(b[9] & 15)); smp_cmd(C_PAD_MODE, i, SMP_WARP, (f32)(b[9] >> 7)); smp_cmd(C_PAD_MODE, i, SMP_ATTACK, (f32)b[10] * 0.005f); smp_cmd(C_PAD_MODE, i, SMP_RELEASE, (f32)b[11] * 0.005f); }
int smp_kit(int b) { return (u32)b < NBANK ? bank_kit[b] : 0; }
bool smp_looping(int pad) { for (int i = 0; i < NVOICE; i++) if (vs[i].pad == pad && live(&vs[i]) && vs[i].loop) return true; return false; }
void smp_view(eng_view *v) {
  v->pad_on = v->pad_lit = v->pad_full = 0; v->voices = v->bank_full = 0; v->mic_rec = rec[0].state == 1; v->armed_pad = (i8)(rec[0].state ? rec[0].pad : rec[1].state ? rec[1].pad : -1); // the engine adds the synth's voices after this call
  v->bank = bank; memcpy(v->bank_kit, bank_kit, sizeof bank_kit); v->kit_busy = kq.on; for (int i = 0; i < NBANK; i++) v->kit_busy |= kq.want[i] != 0; v->pad_undo = has_was; v->recall_s = (u8)(rcl_n > MARGIN ? umin(rcl_have, rcl_n - MARGIN) / SR : 0); v->last_pad = last_pad; v->last_pos = -1;
  for (int i = 0; i < NPADS; i++) if (pads[i].buf >= 0) v->bank_full |= (u8)(1 << i / NPAD);
  for (int i = 0; i < NPAD; i++) { const pad_t *p = &pads[bank * NPAD + i]; v->pad_mode[i] = p->mode; smp_get_set(bank * NPAD + i, v->pad_set[i]); if (p->buf >= 0) v->pad_full |= (u16)(1 << i); }
  u32 young = 0; for (int i = 0; i < NVOICE; i++) if (vs[i].buf >= 0) { voice *q = &vs[i]; v->voices++; if (!live(q)) continue; v->pad_on |= (u16)(1 << (q->pad & 15)); if (q->pad / NPAD == bank) v->pad_lit |= (u16)(1 << (q->pad & 15));
    if (q->pad == last_pad && (v->last_pos < 0 || (i32)(q->age - young) > 0)) { young = q->age; i32 at = (i32)((q->x - (pool + bufs[q->buf].off)) / q->ch) - (i32)pads[q->pad].start; v->last_pos = q->stride > 0 ? at + (i32)umin(q->pos, q->len) : at - (i32)umin(q->pos, q->len); } }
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
static int find_hits(const i16 *x, int ch, u32 len, int want, u32 *cut) {           // want-1 strongest rises of brightness at least 50 ms apart; cut[0] = 0
  enum { HOP = 128, GAP = SR / 20 };
  want--;
  #define AT(i) ((x[(i) * ch] + x[(i) * ch + ch - 1]) >> 1)                       // both channels
  struct { u32 at; f32 s; } c[SMP_MAXCUT]; int n = 0; f32 avg = 0, prev = 0; i32 z = 0;
  for (u32 h = 0; h + HOP <= len; h += HOP) {
    i32 e = 0; for (int i = 0; i < HOP; i++) { i32 y = AT(h + i), d = y - z; z = y; e += d < 0 ? -d : d; }
    f32 lv = mx_log2(e * (1.0f / HOP) + 16), s = lv - (avg > prev ? avg : prev);    // rise above both the recent mean and the last hop
    avg += (lv - avg) * 0.15f; prev = lv;
    if (s < 0.7f || h < GAP || h + GAP > len || !want) continue;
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
  cut[0] = 0; for (int i = 0; i < n; i++) cut[i + 1] = c[i].at;
  return n + 1;
}
// ---- pictures and cuts, UI thread. Buffers never move; if a pad changes meanwhile, one picture is wrong
static const i16 *part_of(int pad, int *ch, u32 *len) { if ((u32)pad >= NPADS) return NULL; pad_t p = pads[pad]; if (p.buf < 0) return NULL; *ch = p.ch; *len = p.len; u32 at = bufs[p.buf].off + p.start * p.ch; return at + p.len * p.ch <= pool_n ? pool + at : NULL; }
u32 smp_len(int pad) { int ch; u32 n; return part_of(pad, &ch, &n) ? n : 0; }
int smp_hits(int pad, int want, u32 *cut) { int ch; u32 n; const i16 *x = part_of(pad, &ch, &n); return x ? find_hits(x, ch, n, mx_iclamp(want, 1, SMP_MAXCUT), cut) : 0; }
void smp_wave(int pad, u32 from, u32 to, int cols, i8 *lo, i8 *hi) {
  int ch; u32 n; const i16 *x = part_of(pad, &ch, &n); if (to > n) to = n;
  for (int c = 0; c < cols; c++) { i32 a = 32767, b = -32768; if (x && to > from) { u32 s = from + (u32)((u64)(to - from) * (u32)c / (u32)cols), e = from + (u32)((u64)(to - from) * (u32)(c + 1) / (u32)cols), st = (e - s) / 48 + 1; if (e <= s) e = s + 1; for (u32 i = s; i < e && i < n; i += st) { i32 y = x[i * ch]; if (y < a) a = y; if (y > b) b = y; } } if (a > b) a = b = 0; lo[c] = (i8)mx_iclamp(a >> 8, -127, 127); hi[c] = (i8)mx_iclamp(b >> 8, -127, 127); }
}
u32 smp_snap(int pad, u32 at, u32 reach) {
  int ch; u32 n; const i16 *x = part_of(pad, &ch, &n); if (!x || n < 1024) return at; if (at > n - 512) at = n - 512; u32 a = at > reach ? at - reach : 0, e = umin(at + reach, n - 256), best = at; f32 top = 0;
  for (u32 h = a >= 256 ? a : 256; h < e; h += 64) { i32 p = 0, q = 0; for (u32 i = 0; i < 256; i += 4) { i32 y = x[(h - 256 + i) * ch], z = x[(h + i) * ch]; p += y < 0 ? -y : y; q += z < 0 ? -z : z; } f32 s = (f32)(q + 512) / (f32)(p + 2048); if (s > top) top = s, best = h; } // loudest step from one 8 ms piece to the next
  if (top < 2.5f) { best = at; for (u32 i = 0; i < 400 && at + i + 1 < n; i++) if ((x[(at + i) * ch] ^ x[(at + i + 1) * ch]) < 0) { best = at + i + 1; break; } return best; }
  i32 pk = 1; for (u32 i = 0; i < 256; i++) { i32 y = x[(best + i) * ch]; y = y < 0 ? -y : y; if (y > pk) pk = y; } u32 s = best > 64 ? best - 64 : 0; while (s < best + 255) { i32 y = x[s * ch]; if ((y < 0 ? -y : y) * 4 >= pk) break; s++; } return s > ATT ? s - ATT : 0;
}
static char *rec_name(char *d, int pad) { d += sx_copy(d, dir_rec, sizeof dir_rec); *d++ = '/'; if (pad > 98) *d++ = '1', pad -= 100; *d++ = '0' + (pad + 1) / 10; *d++ = '0' + (pad + 1) % 10; sx_copy(d, ".wav", 5); return d; }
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
  if (job.state == 1) { hal_dmb(); switch (job.kind) { case J_SLICE: job.n = (u8)find_hits(pool + bufs[job.buf].off, job.pad, job.len, job.n, job.cut); break; case J_TAKE: finish_take(); break; case J_KIT: kit_render(job.kit, job.pad & (NPAD - 1), pool + bufs[job.buf].off, job.len); break;
    case J_RECALL: { i16 *o = pool + bufs[job.buf].off; u32 a = umin(job.len, rcl_n - job.from); memcpy(o, rcl + job.from * 2, a * 4); if (a < job.len) memcpy(o + a * 2, rcl, (job.len - a) * 4); for (u32 i = 0; i < 64 && i * 2 < job.len; i++) for (int c = 0; c < 2; c++) { o[i * 2 + (u32)c] = (i16)(o[i * 2 + (u32)c] * (i32)i / 64); u32 z = (job.len - 1 - i) * 2 + (u32)c; o[z] = (i16)(o[z] * (i32)i / 64); } } break; } hal_dmb(); job.state = 2; return true; }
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

// ---------------------------------------------------------------- start-up
static struct { char num[NPADS][24], other[NPADS][128]; int n; } found;             // other = the first 128 names in alphabetical order
static void on_file(void *ctx, const char *name, bool is_dir, u32 size) {
  (void)ctx; (void)size; size_t n = strlen(name);
  if (is_dir || name[0] == '.' || n >= 128 || !sx_ends(name, ".wav")) return;
  int v = 0; size_t i = 0; while (name[i] >= '0' && name[i] <= '9' && i < 4) v = v * 10 + name[i++] - '0';
  if (i == n - 4 && v >= 1 && v <= NPADS && !found.num[v - 1][0]) { sx_copy(found.num[v - 1], name, 24); return; }
  int at = found.n; while (at > 0 && sx_cmp_nocase(found.other[at - 1], name) > 0) at--;
  if (at >= NPADS) return;
  if (found.n < NPADS) found.n++;
  memmove(found.other[at + 1 < NPADS ? at + 1 : at], found.other[at], (found.n - 1 - at) * 128); sx_copy(found.other[at], name, 128);
}
static bool load_one(const char *dir, const char *name, int pad, bool own) {
  char p[400]; int n = sx_copy(p, dir, 200); p[n++] = '/'; sx_copy(p + n, name, 128); return wav_load(p, pad, own);
}
int smp_load_dir(const char *dir) {                                                // returns the number of files loaded; 0 = built-in kit
  int count = 0, k = 0, n; if (!pool) return 0;
  n = sx_copy(dir_rec, dir, 190); while (n && dir_rec[n - 1] == '/') dir_rec[--n] = 0;
  memset(&found, 0, sizeof found); hal_list(dir_rec, on_file, NULL);
  for (int i = 0; i < NPADS; i++) if (found.num[i][0]) count += load_one(dir_rec, found.num[i], i, false);
  for (int i = 0; i < NPADS; i++) while (pads[i].buf < 0 && k < found.n) count += load_one(dir_rec, found.other[k++], i, false);
  if (!count) { for (int i = 0; i < NPAD; i++) { u32 k = kit_frames(0, i); int b = buf_alloc(k, k); if (b >= 0) { kit_render(0, i, pool + bufs[b].off, k); kit_pad(i, b, k, 0, false); unref(b); } } bank_kit[0] = 1; }
  sx_copy(dir_rec + n, "/rec", 5);
  for (int i = 0; i < NPADS; i++) { char p[220]; rec_name(p, i); count += wav_load(p, i, true); }
  memset(dirty, 0, sizeof dirty); return count;
}
void smp_init(void) {
  if (!pool) { // steps of a half would waste up to half of the memory
    u32 have = arena_left(), nine = 9u << 20, pics = 23u << 19; have = have > SPARE + 128 ? have - SPARE - 128 : have / 2;
    if (have > nine) have = have - nine > pics ? have - pics : nine;               // 11.5 MB stay free for the visuals that are prepared in advance (viz_threads)
    u32 rb = have < 4u << 20 ? have / 8 : have / 4; if (rb > 20u * SR * 4) rb = 20u * SR * 4; rcl_n = rb / 4 & ~63u; rcl = rcl_n ? arena_alloc(rcl_n * 4, 32) : NULL; if (!rcl) rcl_n = 0; // part of it for what was just played, 20 seconds at most
    have -= rcl_n * 4; pool_n = umin(2 * POOL, have / 2) & ~15u;
    if (pool_n > SR) pool = arena_alloc(pool_n * 2, 32);
  }
  if (!pool) pool_n = 0;
  memset(bufs, 0, sizeof bufs); memset(vs, 0, sizeof vs); memset(rec, 0, sizeof rec); memset(&job, 0, sizeof job); memset(&save, 0, sizeof save); memset(&again, 0, sizeof again); tries = 8; rest[0] = rest[1] = 0;
  memset(dirty, 0, sizeof dirty); has_was = false; memset(&kq, 0, sizeof kq); memset(&rq, 0, sizeof rq); memset(bank_kit, 0, sizeof bank_kit); bank = last_pad = 0; rcl_w = rcl_have = 0; tempo = 120; want_slice = -1; age = 0; memset(gr, 0, sizeof gr); dir_rec[0] = 0;
  for (int i = 0; i < NVOICE; i++) vs[i].buf = -1;
  for (int i = 0; i < NPADS; i++) pads[i] = (pad_t){ .buf = -1, .ch = 1, .level = 1, .flt = 0.5f, .res = 0.2f, .t1 = 1 };
}
