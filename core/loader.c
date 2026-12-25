// Track loader: .djt, .wav, .mp3 -> ADPCM at SR in the deck buffers. Everything here runs on the loader thread except
// loader_request, loader_eject and loader_save_cues, which only leave a note that loader_poll picks up.
//
// Replacing a track while the audio thread plays the old one: the new file is opened and its header parsed first (old track
// still plays), then blocks_ready = 0, new names and cues, generation + 1; then QUIET_US of waiting; only then the buffer is
// overwritten. A trk_fetch that had already read the old generation is long finished by then.
#include "dj.h"

#define IBUF 32768
#define KEEP 4096                       // more than two of the longest MP3 frames
#define RIN 1152                        // most input frames per resampler call
#define MAXT 104                        // taps at 96 kHz
#define NPH 128                         // filter phases, linear interpolation between them
#ifndef QUIET_US                        // the test proves with 0 that it can see torn audio
#define QUIET_US 30000
#endif
#define SLICE_US 20000
#define ANYLEN 0xFFFFFFFFu

enum { J_IDLE, J_OPEN, J_SCAN, J_WAIT, J_WAVE, J_BLOCKS, J_PCM, J_MP3, J_END };

typedef struct { u32 frames; f32 bpm, gain; i32 beat0; u8 key, energy; bool analysed; char title[64], artist[64]; u32 cue[8]; } meta_t;
typedef struct { u32 magic, version, flags /*1 = analysis fields valid*/, spare, cue[8]; f32 bpm; i32 beat0; f32 gain; u8 key, energy, pad[2]; } cue_file;
#define CUE_MAGIC 0x33455543u /* "CUE3" */
_Static_assert(sizeof(cue_file) == 64, "cue file");

typedef struct {                        // windowed sinc, polyphase
  int rate, taps, built;                // built = finished phases, NPH + 1 when complete
  f32 fc; u32 step, stepf, frac; int s, have;
  i16 tab[(NPH + 1) * MAXT] __attribute__((aligned(4)));
  i16 x[2][2][RIN + MAXT + 8] __attribute__((aligned(4))); // [channel][copy]: copy 1 sits one sample later, so every start is word aligned
} rs_t;

typedef struct {
  int phase, next, fd; bool published, need_ana, full, eof, rerr;
  f32 bpm0; i32 beat0;                  // the grid as this job last wrote it: anything else in the track is the user's correction
  char path[256]; meta_t m;
  u32 fpos, fend, astart; int ip, il;   // next file offset, end of audio, start of audio; read position and fill of ib
  u32 wave_off, audio_off, blocks, wave_done; // .djt
  int ch, cont; bool isfloat;           // .wav
  u32 rate, skip, limit, in, nmp3; bool counted; // input frames to drop, to keep, kept so far
  u32 blk, out_lim, next_guess; int bn; // finished blocks, frame limit, fill of pcm_out
  u64 quiet; u32 quiet_n;
  adpcm_state st[2]; void *ana, *mp3; rs_t rs;
  i16 pcm[RIN * 2], pcm_out[BLK * 2]; u8 ib[IBUF];
} job_t;

typedef struct { volatile u32 seq; char path[256]; } req_t;
static track_t trk[NDECK];
static job_t *job[NDECK];
static req_t req[NDECK][4];
static volatile u32 ticket[NDECK], save_req[NDECK];
static u32 seen[NDECK], turn;
static bool grid_ok[NDECK], again[NDECK]; // the track's analysis values are final; cues were saved before that, save once more at the end

// ------------------------------------------------------------------ small helpers
static u64 udiv64(u64 n, u32 d) { u64 q = 0, r = 0; for (int i = 63; i >= 0; i--) { r = r << 1 | (n >> i & 1); q <<= 1; if (r >= d) { r -= d; q |= 1; } } return q; }
static u32 muldiv(u32 a, u32 b, u32 d) { u64 q = d ? udiv64((u64)a * b, d) : 0; return q > 0xFFFFFFFEu ? 0xFFFFFFFEu : (u32)q; }
static u32 le32(const u8 *p) { return p[0] | p[1] << 8 | p[2] << 16 | (u32)p[3] << 24; }
static u32 be32(const u8 *p) { return (u32)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3]; }
static i32 rd(int fd, u32 off, void *buf, u32 n) { // hal_read may hand out less than asked for: go on until it is all there or the file ends
  u32 got = 0;
  while (got < n) { i32 k = hal_read(fd, off + got, (u8 *)buf + got, n - got); if (k < 0 && !got) return k; if (k <= 0) break; got += (u32)k; }
  return (i32)got;
}
static u32 umin(u32 a, u32 b) { return a < b ? a : b; }
static bool sane(f32 x, f32 lo, f32 hi) { return x >= lo && x <= hi; } // false for NaN

static bool put_cp(char *d, int *n, int cap, u32 c) { // one code point as UTF-8, false when full
  if (c < 32 || c == 127) return true;
  if (c > 0x10FFFF || (c >= 0xD800 && c < 0xE000)) c = 0xFFFD;
  int k = c < 0x80 ? 1 : c < 0x800 ? 2 : c < 0x10000 ? 3 : 4;
  if (*n + k >= cap) return false;
  if (k == 1) d[*n] = (char)c;
  else { for (int i = k - 1; i > 0; i--, c >>= 6) d[*n + i] = (char)(0x80 | (c & 63)); d[*n] = (char)((0xF00 >> k & 0xFF) | c); }
  *n += k; return true;
}
static int get_utf8(const u8 *s, int n, u32 *cp) { // a wrong byte is taken as Latin-1
  int k = s[0] >= 0xC2 && s[0] < 0xE0 ? 2 : s[0] >= 0xE0 && s[0] < 0xF0 ? 3 : s[0] >= 0xF0 && s[0] < 0xF5 ? 4 : 1;
  *cp = s[0];
  if (k == 1 || k > n) return 1;
  u32 c = s[0] & (0x7Fu >> k);
  for (int i = 1; i < k; i++) { if ((s[i] & 0xC0) != 0x80) return 1; c = c << 6 | (s[i] & 63); }
  *cp = c; return k;
}
static void set_text(char *d, int cap, const u8 *s, int n, int enc) { // enc as in ID3: 0 Latin-1, 1 UTF-16 with BOM, 2 UTF-16BE, 3 UTF-8
  int o = 0; bool be = enc == 2;
  if (enc == 1 && n >= 2) { if (s[0] == 0xFE && s[1] == 0xFF) { be = true; s += 2; n -= 2; } else if (s[0] == 0xFF && s[1] == 0xFE) { s += 2; n -= 2; } }
  while (n > 0) {
    u32 c; int k = 1;
    if (enc == 1 || enc == 2) {
      if (n < 2) break;
      c = be ? (u32)s[0] << 8 | s[1] : (u32)s[1] << 8 | s[0]; k = 2;
      if (c >= 0xD800 && c < 0xDC00 && n >= 4) {
        u32 e = be ? (u32)s[2] << 8 | s[3] : (u32)s[3] << 8 | s[2];
        if (e >= 0xDC00 && e < 0xE000) { c = 0x10000 + ((c - 0xD800) << 10) + (e - 0xDC00); k = 4; }
      }
    } else if (enc == 3) k = get_utf8(s, n, &c); else c = s[0];
    if (!c || !put_cp(d, &o, cap, c)) break;
    s += k; n -= k;
  }
  while (o > 0 && d[o - 1] == ' ') o--;
  d[o] = 0;
}
static void title_from_path(char *d, int cap, const char *path) {
  int b = 0, n = (int)strlen(path), e = n;
  for (int i = 0; i < n; i++) if (path[i] == '/') b = i + 1;
  for (int i = n - 1; i > b; i--) if (path[i] == '.') { e = i; break; }
  set_text(d, cap, (const u8 *)path + b, e - b, 3);
}

// ------------------------------------------------------------------ resampler
// Kaiser window, about 63 dB. The stop band begins 5.5 % above the lower Nyquist frequency: what folds back stays above 15.4 kHz.
static f32 bessel_i0(f32 x) { f32 t = x * x * .25f, term = 1, sum = 1; for (int k = 1; k < 24; k++) { term *= t / (f32)(k * k); sum += term; if (term < sum * 1e-7f) break; } return sum; }
static void rs_init(rs_t *r, u32 rate) {
  if (r->rate != (int)rate) {
    r->rate = (int)rate; r->built = 0;
    r->taps = rate <= 44100 ? 48 : (int)((48 * rate / 44100 + 3) & ~3u);
    if (r->taps > MAXT) r->taps = MAXT;
    f32 nyq = (f32)umin(rate, SR) * .5f, width = 3.62f / (f32)r->taps * (f32)rate; // full transition band in Hz
    r->fc = (nyq * 1.055f - width * .5f) / (f32)rate;
    u64 q = udiv64((u64)rate << 32, SR); r->step = (u32)(q >> 32); r->stepf = (u32)q;
  }
  r->frac = 0; r->s = 0; r->have = r->taps / 2 - 1;      // zeros in front: output 0 lies on input 0
  memset(r->x, 0, sizeof r->x);
}
static void rs_build(rs_t *r) { // one phase
  f32 h[MAXT], sum = 0, half = (f32)(r->taps / 2), inv = 1.f / half, beta = 6.f;
  i16 *o = r->tab + r->built * r->taps; int mid = r->built <= NPH / 2 ? r->taps / 2 - 1 : r->taps / 2, total = 0;
  for (int k = 0; k < r->taps; k++) {
    f32 t = (f32)(k - (r->taps / 2 - 1)) - (f32)r->built * (1.f / NPH), u = t * inv, w = 1 - u * u;
    f32 s = t > -1e-4f && t < 1e-4f ? 2 * r->fc : mx_sin(r->fc * t) / (3.14159265f * t);
    h[k] = w <= 0 ? 0 : s * bessel_i0(beta * mx_sqrt(w)); sum += h[k];
  }
  sum = 16384.f / sum;
  for (int k = 0; k < r->taps; k++) { f32 v = h[k] * sum; o[k] = (i16)(i32)(v < 0 ? v - .5f : v + .5f); total += o[k]; }
  o[mid] = (i16)(o[mid] + 16384 - total);                 // exact gain at 0 Hz, no hiss at the phase rate
  r->built++;
}

typedef u32 __attribute__((may_alias)) pair_t;            // two i16 at once
static inline i32 mac2(i32 acc, u32 a, u32 b) {
#ifdef __arm__
  __asm__("smlad %0, %1, %2, %0" : "+r"(acc) : "r"(a), "r"(b)); return acc;
#else
  return acc + (i16)a * (i16)b + (i16)(a >> 16) * (i16)(b >> 16);
#endif
}
static bool put_block(int d, job_t *j);
static inline bool put_frame(int d, job_t *j, i32 l, i32 r) {
  j->pcm_out[j->bn * 2] = (i16)l; j->pcm_out[j->bn * 2 + 1] = (i16)r;
  return ++j->bn < BLK || put_block(d, j);
}
static void rs_run(int d, job_t *j, const i16 *lr, int n) { // lr NULL = silence; n <= RIN
  rs_t *r = &j->rs; int h = r->have, taps = r->taps;
  for (int c = 0; c < 2; c++) {
    i16 *a = r->x[c][0] + h, *b = r->x[c][1] + h + 1;
    if (lr) for (int i = 0; i < n; i++) a[i] = b[i] = lr[i * 2 + c];
    else for (int i = 0; i < n; i++) a[i] = b[i] = 0;
  }
  h += n;
  u32 done = j->blk * BLK + (u32)j->bn;
  while (r->s + taps <= h && done < j->out_lim && !j->full) {
    int odd = r->s & 1, at = r->s + odd;
    const pair_t *xl = (const pair_t *)(r->x[0][odd] + at), *xr = (const pair_t *)(r->x[1][odd] + at);
    const pair_t *c0 = (const pair_t *)(r->tab + (r->frac >> 25) * (u32)taps), *c1 = c0 + taps / 2;
    i32 l0 = 1 << 13, l1 = l0, r0 = l0, r1 = l0, f = (i32)(r->frac >> 10 & 0x7FFF);
    for (int k = taps / 2; k > 0; k--) {
      u32 a = *c0++, b = *c1++, p = *xl++, q = *xr++;
      l0 = mac2(l0, a, p); l1 = mac2(l1, b, p); r0 = mac2(r0, a, q); r1 = mac2(r1, b, q);
    }
    i32 l = (i32)(((i64)l0 * (32768 - f) + (i64)l1 * f) >> 29), q = (i32)(((i64)r0 * (32768 - f) + (i64)r1 * f) >> 29);
    put_frame(d, j, mx_iclamp(l, -32768, 32767), mx_iclamp(q, -32768, 32767)); done++;
    u32 nf = r->frac + r->stepf; r->s += (int)r->step + (nf < r->frac); r->frac = nf;
  }
  int drop = r->s < h ? r->s : h, left = h - drop;
  for (int c = 0; c < 2; c++) { memmove(r->x[c][0], r->x[c][0] + drop, (size_t)left * 2); memmove(r->x[c][1] + 1, r->x[c][1] + drop + 1, (size_t)left * 2); }
  r->s -= drop; r->have = left;
}

// ------------------------------------------------------------------ output side
static void analysis(int d, job_t *j, u32 frames) {
  track_t *t = &trk[d]; f32 bpm = 0, gain = 1; i32 beat0 = 0; u8 key = 255, energy = 0;
  ana_finish(j->ana, frames, &bpm, &beat0, &key, &energy, &gain);
  t->key = key; t->energy = energy; t->gain = gain;
  if (t->bpm != j->bpm0 || t->beat0 != j->beat0) return;  // tapped or shifted by the user meanwhile: keep it
  t->beat0 = j->beat0 = beat0; hal_dmb(); t->bpm = j->bpm0 = bpm;
}
static bool put_block(int d, job_t *j) { // pcm_out is full
  track_t *t = &trk[d]; j->bn = 0;
  if (j->blk >= t->cap_blocks) { j->full = true; return false; }
  ana_block(j->ana, j->pcm_out, &t->wave[j->blk]);
  adpcm_encode(j->st, j->pcm_out, t->audio + j->blk * ADPCM_BLOCK);
  hal_dmb();
  t->blocks_ready = t->wave_ready = ++j->blk;
  if (t->frames < j->blk * BLK) t->frames = j->blk * BLK;  // the estimate was too short
  if (j->blk >= j->next_guess) { j->next_guess *= 2; if (j->need_ana) analysis(d, j, j->blk * BLK); }
  if (j->blk >= t->cap_blocks) j->full = true;
  return !j->full;
}
static void feed(int d, job_t *j, const i16 *lr, u32 n) { // decoded input frames, n <= RIN
  u32 k = umin(j->skip, n); j->skip -= k; lr += k * 2; n -= k;
  if (n > j->limit - j->in) n = j->limit - j->in;
  j->in += n;
  if (j->rate == SR) { for (u32 i = 0; i < n && !j->full; i++) put_frame(d, j, lr[i * 2], lr[i * 2 + 1]); }
  else if (n) rs_run(d, j, lr, (int)n);
}

// ------------------------------------------------------------------ job begin and end
static void side_path(char *o, const char *path) { int n = sx_copy(o, path, 256); sx_copy(o + n, ".cue3", 6); }
static void flush_save(int d) {
  track_t *t = &trk[d]; char p[264]; cue_file c;
  if (!save_req[d]) return;
  save_req[d] = 0; hal_dmb();
  if (!t->path[0] || (t->state != TRK_READY && t->state != TRK_LOADING)) return;
  memset(&c, 0, sizeof c); c.magic = CUE_MAGIC; c.version = 1; c.flags = grid_ok[d]; again[d] = !grid_ok[d];
  memcpy(c.cue, t->cue, sizeof c.cue); c.bpm = t->bpm; c.beat0 = t->beat0; c.gain = t->gain; c.key = t->key; c.energy = t->energy;
  side_path(p, t->path);
  int fd = hal_open(p, 1);
  if (fd >= 0) { hal_write(fd, 0, &c, sizeof c); hal_close(fd); }
}
static void clean(meta_t *m) { // values out of files are not trusted
  if (!sane(m->bpm, 20, 400)) m->bpm = 0;
  if (!sane(m->gain, .03f, 32)) m->gain = 1;
  if (m->key > 23) m->key = 255;
  m->beat0 = mx_iclamp(m->beat0, -(1 << 30), 1 << 30);
}
static void load_side(job_t *j) {
  char p[264]; cue_file c; side_path(p, j->path);
  int fd = hal_open(p, 0); if (fd < 0) return;
  i32 n = rd(fd, 0, &c, sizeof c); hal_close(fd);
  if (n != sizeof c || c.magic != CUE_MAGIC || c.version != 1) return;
  memcpy(j->m.cue, c.cue, sizeof c.cue);
  if (c.flags & 1) { j->m.bpm = c.bpm; j->m.beat0 = c.beat0; j->m.gain = c.gain; j->m.key = c.key; j->m.energy = c.energy; j->m.analysed = true; }
}
static void publish(int d, job_t *j, int state, const char *err) {
  track_t *t = &trk[d]; meta_t *m = &j->m;
  flush_save(d);                                          // still the old track's cues
  t->blocks_ready = 0; t->wave_ready = 0; t->state = (u8)state; hal_dmb();
  clean(m);
  t->frames = umin(m->frames, t->cap_blocks * BLK); t->bpm = m->bpm; t->beat0 = m->beat0; t->key = m->key; t->energy = m->energy; t->gain = m->gain;
  memcpy(t->title, m->title, 64); memcpy(t->artist, m->artist, 64); memcpy(t->path, j->path, 256); memcpy(t->cue, m->cue, sizeof t->cue);
  sx_copy(t->error, err, sizeof t->error); hal_dmb();
  j->bpm0 = m->bpm; j->beat0 = m->beat0; grid_ok[d] = !j->need_ana; again[d] = false;
  t->generation++; hal_dmb(); j->published = true;
}
static void stop(job_t *j) { if (j->fd >= 0) hal_close(j->fd); j->fd = -1; j->phase = J_IDLE; }
static void fail(int d, job_t *j, const char *msg) {
  if (!j->m.title[0]) title_from_path(j->m.title, 64, j->path);
  if (!j->published) publish(d, j, TRK_ERROR, msg);
  else { track_t *t = &trk[d]; sx_copy(t->error, msg, sizeof t->error); t->blocks_ready = t->wave_ready = 0; t->frames = 0; hal_dmb(); t->state = TRK_ERROR; }
  stop(j);
}
static void finish(int d, job_t *j, u32 frames) {
  track_t *t = &trk[d];
  if (!frames || !j->blk) { fail(d, j, "no audio in this file"); return; }
  if (j->need_ana) analysis(d, j, frames);
  grid_ok[d] = true; if (again[d]) { again[d] = false; save_req[d] = 1; }
  t->frames = frames;
  for (int i = 0; i < 8; i++) if (t->cue[i] >= frames) t->cue[i] = NO_CUE;
  if (j->full) sx_copy(t->error, "end cut off: track too long", sizeof t->error); // a note; the state is still READY
  else if (j->rerr) sx_copy(t->error, "read error: the end is missing", sizeof t->error);
  hal_dmb(); t->state = TRK_READY; stop(j);
}
static void begin(int d, job_t *j) { // j->path is new
  stop(j);
  if (!j->path[0]) { memset(&j->m, 0, sizeof j->m); j->m.key = 255; for (int i = 0; i < 8; i++) j->m.cue[i] = NO_CUE; publish(d, j, TRK_EMPTY, ""); return; }
  j->published = j->need_ana = j->full = j->eof = j->rerr = false;
  memset(&j->m, 0, sizeof j->m); j->m.gain = 1; j->m.key = 255; for (int i = 0; i < 8; i++) j->m.cue[i] = NO_CUE;
  j->ip = j->il = 0; j->blk = 0; j->bn = 0; j->out_lim = ANYLEN; j->next_guess = 10 * SR / BLK;
  j->skip = 0; j->limit = ANYLEN; j->in = 0; j->nmp3 = 0; j->counted = false; j->wave_done = 0;
  memset(j->st, 0, sizeof j->st);
  j->phase = J_OPEN;
}
static void go(int d, job_t *j, int phase) { // header understood: hand the deck over, then wait
  if (!j->m.title[0]) title_from_path(j->m.title, 64, j->path);
  j->need_ana = phase != J_WAVE; flush_save(d); load_side(j); // the same track may be loaded again with cues not yet written
  if (j->m.analysed) j->need_ana = false;
  if (phase != J_WAVE) { ana_init(j->ana); if (j->rate != SR) rs_init(&j->rs, j->rate); }
  if (!trk[d].cap_blocks) { fail(d, j, "no memory for this deck"); return; }
  publish(d, j, TRK_LOADING, "");
  j->next = phase; j->quiet = hal_us(); j->quiet_n = 0; j->phase = J_WAIT;
}

static bool fill(job_t *j) { // tops up ib, true when something was added
  if (j->ip) { memmove(j->ib, j->ib + j->ip, (size_t)(j->il - j->ip)); j->il -= j->ip; j->ip = 0; }
  u32 n = umin((u32)(IBUF - j->il), j->fend - j->fpos);
  i32 r = n ? rd(j->fd, j->fpos, j->ib + j->il, n) : 0;
  if (r < 0 || (u32)r < n) j->rerr = true;                // the file's size promised more
  if (r <= 0) { if (IBUF > j->il) j->eof = true; return false; }
  j->il += r; j->fpos += (u32)r; return true;
}

// ------------------------------------------------------------------ tags
typedef struct { int fd; u32 off, end; int n, i; bool un; u8 last, buf[256]; } tagr;
static int tag_byte(tagr *r) { // -1 at the end; removes the unsynchronisation zeros when r->un
  for (;;) {
    if (r->i >= r->n) {
      i32 n = r->off < r->end ? rd(r->fd, r->off, r->buf, umin(sizeof r->buf, r->end - r->off)) : 0;
      if (n <= 0) return -1;
      r->off += (u32)n; r->n = n; r->i = 0;
    }
    u8 b = r->buf[r->i++], drop = r->un && r->last == 0xFF && !b;
    r->last = b; if (!drop) return b;
  }
}
static void tag_skip(tagr *r, u32 n) {
  u32 a = (u32)(r->n - r->i);
  if (r->un) { while (n-- && tag_byte(r) >= 0) {} }
  else if (n <= a) r->i += (int)n;
  else { n -= a; r->i = r->n = 0; r->off = n > r->end - r->off ? r->end : r->off + n; }
}
static int tag_get(tagr *r, u8 *d, int n) { int i = 0; for (int b; i < n && (b = tag_byte(r)) >= 0; i++) d[i] = (u8)b; return i; }
static u32 syncsafe(const u8 *p) { return (u32)(p[0] & 127) << 21 | (p[1] & 127) << 14 | (p[2] & 127) << 7 | (p[3] & 127); }
static u32 id3v2(int fd, u32 at, u32 size, meta_t *m) { // returns the tag's length in bytes, 0 = no tag
  u8 h[10], t[400];
  if (at >= size || rd(fd, at, h, 10) != 10 || h[0] != 'I' || h[1] != 'D' || h[2] != '3' || h[3] == 0xFF || ((h[6] | h[7] | h[8] | h[9]) & 0x80)) return 0;
  int v = h[3]; u32 len = syncsafe(h + 6), total = len + 10 + (v == 4 && h[5] & 0x10 ? 10 : 0);
  if (v < 2 || v > 4 || (v == 2 && h[5] & 0x40)) return total;
  tagr r = { .fd = fd, .off = at + 10, .end = umin(size, at + 10 + len), .un = v < 4 && h[5] & 0x80 };
  if (r.un) r.end = umin(r.end, r.off + (1u << 20));      // this kind has to be read byte by byte
  if (v > 2 && h[5] & 0x40 && tag_get(&r, t, 4) == 4) { u32 n = v == 4 ? syncsafe(t) : be32(t); tag_skip(&r, v == 4 ? (n > 4 ? n - 4 : 0) : n); }
  int hl = v == 2 ? 6 : 10;
  for (int i = 0; i < 100 && !(m->title[0] && m->artist[0]); i++) {
    if (tag_get(&r, h, hl) != hl || h[0] < '0' || h[0] > 'Z') break;
    u32 n = v == 2 ? (u32)h[3] << 16 | h[4] << 8 | h[5] : v == 4 && !((h[4] | h[5] | h[6] | h[7]) & 0x80) ? syncsafe(h + 4) : be32(h + 4);
    bool title = v == 2 ? !memcmp(h, "TT2", 3) : !memcmp(h, "TIT2", 4), artist = v == 2 ? !memcmp(h, "TP1", 3) : !memcmp(h, "TPE1", 4);
    u8 fl = v == 2 ? 0 : h[9]; bool packed = v == 4 ? fl & 0x0C : v == 3 && fl & 0xC0;
    if (!n || packed || !(title || artist)) { tag_skip(&r, n); continue; }
    int extra = v == 4 ? (fl & 0x40 ? 1 : 0) + (fl & 1 ? 4 : 0) : v == 3 && fl & 0x20 ? 1 : 0;
    int k = (int)umin(n, sizeof t), got = tag_get(&r, t, k); tag_skip(&r, n - (u32)k);
    if (v == 4 && (fl & 2 || r.un)) { int o = extra; for (int q = extra; q < got; q++) if (!(q > extra && !t[q] && t[q - 1] == 0xFF)) t[o++] = t[q]; got = o; }
    if (got > extra + 1 && t[extra] < 4) set_text(title ? m->title : m->artist, 64, t + extra + 1, got - extra - 1, t[extra]);
  }
  return total;
}

// ------------------------------------------------------------------ .djt
static void open_djt(int d, job_t *j, const djt_header *h, u32 size) {
  if (h->version > 1) { fail(d, j, "made by a newer djprep"); return; }
  if (h->rate != SR) { fail(d, j, "djt has the wrong sample rate"); return; }
  if (h->header_bytes < sizeof *h || h->wave_off < h->header_bytes || h->audio_off < h->header_bytes || h->audio_off >= size || h->wave_off >= size || !h->frames || !h->blocks) { fail(d, j, "damaged djt file"); return; }
  j->blocks = umin(umin(h->blocks, (h->frames - 1) / BLK + 1), umin((size - h->audio_off) / ADPCM_BLOCK, (size - h->wave_off) / (u32)sizeof(wave_pt)));
  if (!j->blocks) { fail(d, j, "damaged djt file"); return; }
  if (j->blocks > trk[d].cap_blocks) { j->blocks = trk[d].cap_blocks; j->full = true; }
  j->m.frames = umin(h->frames, j->blocks * BLK); j->wave_off = h->wave_off; j->audio_off = h->audio_off;
  j->m.bpm = h->bpm; j->m.beat0 = h->beat0; j->m.key = h->key; j->m.energy = h->energy; j->m.gain = h->gain;
  memcpy(j->m.cue, h->cue, sizeof h->cue);
  set_text(j->m.title, 64, (const u8 *)h->title, 64, 3); set_text(j->m.artist, 64, (const u8 *)h->artist, 64, 3);
  go(d, j, J_WAVE);
}
static void step_wave(int d, job_t *j) {
  track_t *t = &trk[d]; u32 k = umin(j->blocks - j->wave_done, 8192);
  i32 n = rd(j->fd, j->wave_off + j->wave_done * 4, t->wave + j->wave_done, k * 4);
  if (n < 4) { fail(d, j, "read error"); return; }
  j->wave_done += (u32)n / 4; hal_dmb(); t->wave_ready = j->wave_done;
  if (j->wave_done >= j->blocks) j->phase = J_BLOCKS;
}
static void step_blocks(int d, job_t *j) {
  track_t *t = &trk[d]; u32 k = umin(j->blocks - j->blk, 124);
  i32 n = rd(j->fd, j->audio_off + j->blk * ADPCM_BLOCK, t->audio + j->blk * ADPCM_BLOCK, k * ADPCM_BLOCK);
  if (n >= ADPCM_BLOCK) { j->blk += (u32)n / ADPCM_BLOCK; hal_dmb(); t->blocks_ready = j->blk; }
  if (n < ADPCM_BLOCK) j->rerr = true;
  if (n < ADPCM_BLOCK || j->blk >= j->blocks) finish(d, j, umin(j->m.frames, j->blk * BLK));
}

// ------------------------------------------------------------------ .wav
static void riff_info(int fd, u32 at, u32 n, meta_t *m) {
  u8 b[1024]; i32 got = rd(fd, at, b, umin(n, sizeof b));
  if (got < 4 || memcmp(b, "INFO", 4)) return;
  for (u32 o = 4; o + 8 < (u32)got;) {
    u32 k = le32(b + o + 4), room = (u32)got - o - 8;
    char *dst = !memcmp(b + o, "INAM", 4) ? m->title : !memcmp(b + o, "IART", 4) ? m->artist : NULL;
    if (dst && !dst[0]) set_text(dst, 64, b + o + 8, (int)umin(k, room), 3);
    if (k >= room) break;
    o += 8 + k + (k & 1);
  }
}
static void open_mp3(job_t *j, u32 from, u32 end) { j->fpos = j->astart = from; j->fend = end; j->ip = j->il = 0; j->eof = false; j->phase = J_SCAN; }
static void open_wav(int d, job_t *j, u32 size) {
  u32 at = 12, data = 0, dlen = 0; u8 h[8], f[40]; int fmt = -1, bits = 0, align = 0;
  for (int i = 0; i < 256 && size - at > 8 && rd(j->fd, at, h, 8) == 8; i++) {
    u32 n = le32(h + 4), body = at + 8, room = size - body;
    if (!memcmp(h, "fmt ", 4) && n >= 16) {
      memset(f, 0, sizeof f);
      if (rd(j->fd, body, f, umin(n, sizeof f)) < 16) break;
      fmt = f[0] | f[1] << 8; j->ch = f[2] | f[3] << 8; j->rate = le32(f + 4); align = f[12] | f[13] << 8; bits = f[14] | f[15] << 8;
      if (fmt == 0xFFFE) fmt = n >= 26 ? f[24] | f[25] << 8 : -1;
    } else if (!memcmp(h, "data", 4) && !data) { data = body; dlen = n && n < room ? n : room; if (!n) break; } // 0 or too long: written by a stream, goes to the end
    else if (!memcmp(h, "LIST", 4)) riff_info(j->fd, body, umin(n, room), &j->m);
    else if (!memcmp(h, "id3 ", 4) || !memcmp(h, "ID3 ", 4)) id3v2(j->fd, body, size, &j->m);
    if (n >= room) break;
    at = body + n;
    if (n & 1) { // the pad byte is missing in some files: then a chunk name follows at once
      bool name = rd(j->fd, at, h, 4) == 4; for (int k = 0; k < 4; k++) name = name && h[k] >= 32 && h[k] < 127;
      if (!name) at++;
    }
  }
  if (fmt < 0) { fail(d, j, "wav without a format"); return; }
  if (!data || !dlen) { fail(d, j, "wav without audio"); return; }
  if (fmt == 0x55) { open_mp3(j, data, data + dlen); return; }
  if (fmt != 1 && fmt != 3) { fail(d, j, "wav is compressed: not supported"); return; }
  if (j->ch < 1 || j->ch > 8) { fail(d, j, "too many channels"); return; }
  if (j->rate < 8000 || j->rate > 96000) { fail(d, j, "sample rate not supported"); return; }
  j->isfloat = fmt == 3; j->cont = (bits + 7) / 8;
  if (align % j->ch == 0 && align / j->ch > j->cont && align / j->ch <= 4) j->cont = align / j->ch;
  if (j->cont < 1 || j->cont > 4 || (j->isfloat && bits != 32)) { fail(d, j, "sample format not supported"); return; }
  j->fpos = data; j->fend = data + dlen; j->m.frames = muldiv(dlen / (u32)(j->cont * j->ch), SR, j->rate);
  go(d, j, J_PCM);
}
static void step_pcm(int d, job_t *j) {
  int fb = j->cont * j->ch, n;
  if (j->il - j->ip < fb) fill(j);
  n = mx_iclamp((j->il - j->ip) / fb, 0, RIN);
  if (!n) { if (j->eof || j->il - j->ip < fb) j->phase = J_END; return; }
  const u8 *p = j->ib + j->ip; j->ip += n * fb;
  int right = j->ch > 1 ? j->cont : 0;                     // more than two channels: front left and right
  if (j->cont == 2 && j->ch == 2) memcpy(j->pcm, p, (size_t)n * 4);
  else for (int i = 0; i < n; i++, p += fb) for (int c = 0; c < 2; c++) {
    const u8 *q = c ? p + right : p; i32 v;
    if (j->isfloat) { f32 x; memcpy(&x, q, 4); v = x != x ? 0 : (i32)(mx_clamp(x, -1, 1) * 32767.f); }
    else if (j->cont == 1) v = (q[0] - 128) * 256;
    else if (j->cont == 2) v = (i16)(q[0] | q[1] << 8);
    else { const u8 *e = q + j->cont - 3; v = ((i32)((u32)e[0] << 8 | (u32)e[1] << 16 | (u32)e[2] << 24) >> 8) + 128; v = v > 0x7FFFFF ? 32767 : v >> 8; }
    j->pcm[i * 2 + c] = (i16)v;
  }
  feed(d, j, j->pcm, (u32)n);
  if (j->full) j->phase = J_END;
}

// ------------------------------------------------------------------ .mp3
typedef struct { u32 rate, bps, spf, bytes, side; } mhead;
static bool mp3_head(const u8 *p, mhead *h) { // Layer III header; bytes 0 = free format
  static const u8 br1[15] = { 0,4,5,6,7,8,10,12,14,16,20,24,28,32,40 }, br2[15] = { 0,1,2,3,4,5,6,7,8,10,12,14,16,18,20 }; // times 8 kbit/s
  static const u16 sr[3] = { 44100, 48000, 32000 };
  int v = p[1] >> 3 & 3, b = p[2] >> 4, s = p[2] >> 2 & 3; bool mono = p[3] >> 6 == 3;
  if (p[0] != 0xFF || (p[1] & 0xE0) != 0xE0 || v == 1 || (p[1] >> 1 & 3) != 1 || b == 15 || s == 3) return false;
  h->rate = sr[s] >> (v == 3 ? 0 : v == 2 ? 1 : 2); h->bps = (v == 3 ? br1[b] : br2[b]) * 8000u; h->spf = v == 3 ? 1152 : 576;
  h->bytes = h->bps ? h->spf / 8 * h->bps / h->rate + (p[2] >> 1 & 1) : 0;
  h->side = v == 3 ? (mono ? 17 : 32) : (mono ? 9 : 17);
  return true;
}
static void step_scan(int d, job_t *j) { // look for the first frame, read the Xing / Info / VBRI frame
  if (j->il - j->ip <= KEEP && !j->eof) fill(j);
  u8 *p = j->ib + j->ip; int n = j->il - j->ip, o = n >= 4 ? mp3_sync(p, n) : -1; mhead h;
  if (o < 0 || o + 4 > n) {
    if (j->eof || j->fpos - j->astart > 2u << 20) { fail(d, j, "no MP3 audio found"); return; }
    if (n > KEEP) j->ip = j->il - KEEP;
    return;
  }
  j->ip += o; p += o; n -= o;
  if (n <= KEEP && !j->eof) { fill(j); return; }           // too near the end of the buffer to be verified: look again
  if (!mp3_head(p, &h)) { j->ip++; return; }
  u32 count = 0, max = umin((u32)n, h.bytes);
  for (u32 q = 4 + h.side; q <= 6 + h.side && !count; q += 2) if (q + 12 <= max && (!memcmp(p + q, "Xing", 4) || !memcmp(p + q, "Info", 4))) {
    u32 fl = be32(p + q + 4), e = q + 8; if (fl & 1) { count = be32(p + e); e += 4; }
    j->ip += (int)max; max = max < e ? 0 : max;
    if (fl & 2) e += 4;
    if (fl & 4) e += 100;
    if (fl & 8) e += 4;
    if (e + 24 <= max && p[e] == 'L' && count && count < 0x200000) { // written by LAME or libavcodec
      u32 delay = (u32)p[e + 21] << 4 | p[e + 22] >> 4, pad = (u32)(p[e + 22] & 15) << 8 | p[e + 23], all = count * h.spf;
      if (all > delay + pad) { j->skip = delay + 529; j->limit = all - delay - pad; } // 529 = delay of any decoder
    }
    if (!count) count = ANYLEN;                            // tag without a count
  }
  if (!count && 54 <= max && !memcmp(p + 36, "VBRI", 4)) { count = be32(p + 50); j->ip += (int)max; }
  j->counted = count && count < 0x200000; j->rate = h.rate;
  u32 in = j->limit != ANYLEN ? j->limit : j->counted ? count * h.spf : h.bps ? muldiv(j->fend - j->astart, h.rate, h.bps / 8) : 0;
  j->m.frames = muldiv(in, SR, h.rate); mp3_init(j->mp3);
  go(d, j, J_MP3);
}
static void step_mp3(int d, job_t *j) {
  if (j->il - j->ip <= KEEP && !j->eof) fill(j);
  int n = j->il - j->ip; mp3_info f = { 0, 0, 0, 0 };
  if (n < 4) { j->phase = J_END; return; }
  int r = mp3_decode(j->mp3, j->ib + j->ip, n, j->pcm, &f);
  if (r > 0) {
    j->ip += r < n ? r : n;
    if (f.samples > 0 && f.samples <= RIN && (f.channels == 1 || f.channels == 2) && (u32)f.rate == j->rate) {
      if (f.channels == 1) for (int i = f.samples - 1; i >= 0; i--) j->pcm[i * 2] = j->pcm[i * 2 + 1] = j->pcm[i];
      feed(d, j, j->pcm, (u32)f.samples);
    }
    if (!j->counted && !(++j->nmp3 & 63)) { // no frame count in the file: refine the guess
      u32 used = j->fpos - (u32)(j->il - j->ip) - j->astart, g = muldiv(j->blk * BLK, j->fend - j->astart, used);
      trk[d].frames = umin(g > j->blk * BLK ? g : j->blk * BLK, trk[d].cap_blocks * BLK);
    }
    if (j->full || j->in >= j->limit) j->phase = J_END;
    return;
  }
  if (!r && j->eof) { j->phase = J_END; return; }
  j->ip++; n--;                                            // damaged: go to the next believable frame
  int o = mp3_sync(j->ib + j->ip, n);
  if (o >= 0 && n - o <= KEEP && !j->eof) { j->ip += o; fill(j); n = j->il - j->ip; o = mp3_sync(j->ib + j->ip, n); } // found near the end, not verified
  if (o >= 0 && o < n) j->ip += o;
  else if (j->eof) j->phase = J_END;
  else if (n > KEEP) j->ip = j->il - KEEP;
}
static void step_end(int d, job_t *j) { // push out the filter's tail, pad the last block
  static const i16 zero[2];
  u32 cap = trk[d].cap_blocks * BLK, want = umin(j->rate == SR ? j->in : muldiv(j->in, SR, j->rate), cap); j->out_lim = want;
  if (j->rate != SR) for (int i = 0; i < 8 && !j->full && j->blk * BLK + (u32)j->bn < want; i++) rs_run(d, j, NULL, MAXT);
  while (j->bn && !j->full) put_frame(d, j, zero[0], zero[1]);
  if (j->full && j->in && muldiv(j->in, SR, j->rate) <= cap && (j->in >= j->limit || (j->fpos >= j->fend && j->il - j->ip < 32))) j->full = false; // fitted exactly
  finish(d, j, umin(want, j->blk * BLK));
}

// ------------------------------------------------------------------ state machine
static void step_open(int d, job_t *j) {
  union { djt_header d; u8 b[512]; } h; memset(&h, 0, sizeof h);
  if ((j->fd = hal_open(j->path, 0)) < 0) { fail(d, j, "cannot open this file"); return; }
  u32 size = hal_size(j->fd); i32 n = rd(j->fd, 0, &h, sizeof h);
  if (n < 12) { fail(d, j, n < 0 ? "read error" : "file is empty"); return; }
  if (h.d.magic == DJT_MAGIC) { if (n < (i32)sizeof h) fail(d, j, "damaged djt file"); else open_djt(d, j, &h.d, size); return; }
  if ((!memcmp(h.b, "RIFF", 4) || !memcmp(h.b, "RF64", 4)) && !memcmp(h.b + 8, "WAVE", 4)) { open_wav(d, j, size); return; }
  if (memcmp(h.b, "ID3", 3) && !sx_ends(j->path, ".mp3")) { fail(d, j, "not a djt, wav or mp3 file"); return; }
  u32 at = 0, end = size, k; u8 t[128];
  for (int i = 0; i < 4 && at < size && (k = id3v2(j->fd, at, size, &j->m)); i++) at = k > size - at ? size : at + k;
  if (end - at > 128 && rd(j->fd, end - 128, t, 128) == 128 && !memcmp(t, "TAG", 3)) {
    end -= 128;
    if (!j->m.title[0]) set_text(j->m.title, 64, t + 3, 30, 3);
    if (!j->m.artist[0]) set_text(j->m.artist, 64, t + 33, 30, 3);
  }
  if (end - at > 32 && rd(j->fd, end - 32, t, 32) == 32 && !memcmp(t, "APETAGEX", 8)) { k = le32(t + 12); if (k >= 32 && k < end - at) end -= k; }
  open_mp3(j, at, end);
}
static bool waiting(const job_t *j) { // nothing to do but wait; false when the time is over, so that the other deck's load cannot hold this one up
  return j->phase == J_WAIT && !(j->next != J_WAVE && j->rate != SR && j->rs.built <= NPH) && hal_us() - j->quiet < QUIET_US;
}
static void step(int d, job_t *j) {
  switch (j->phase) {
  case J_OPEN: step_open(d, j); break;
  case J_SCAN: step_scan(d, j); break;
  case J_WAIT: // the filter table is made meanwhile; it does not touch the deck buffer
    if (j->next != J_WAVE && j->rate != SR && j->rs.built <= NPH) rs_build(&j->rs);
    else if (!waiting(j) || ++j->quiet_n > 1u << 24) j->phase = j->next; // the count is for a clock that stands still
    break;
  case J_WAVE: step_wave(d, j); break;
  case J_BLOCKS: step_blocks(d, j); break;
  case J_PCM: step_pcm(d, j); break;
  case J_MP3: step_mp3(d, j); break;
  case J_END: step_end(d, j); break;
  }
}
static void pick_up(int d) {
  u32 k = ticket[d]; if (k == seen[d]) return;
  req_t *q = &req[d][k & 3]; job_t *j = job[d];
  if (q->seq != k) return;                                 // still being written
  hal_dmb(); char p[256]; memcpy(p, q->path, sizeof p); hal_dmb();
  if (q->seq != k) return;
  seen[d] = k; p[255] = 0; memcpy(j->path, p, sizeof p); begin(d, j);
}
bool loader_poll(void) {
  u64 t0 = hal_us(), now = t0, last; bool pending = false;
  for (int d = 0; d < NDECK; d++) if (!job[d]) {            // the arena was too small at the start
    for (int k = 0; k < NDECK; k++) if (ticket[k] != seen[k]) { seen[k] = ticket[k]; sx_copy(trk[k].error, "not enough memory", sizeof trk[k].error); trk[k].state = TRK_ERROR; trk[k].generation++; }
    return false;
  }
  for (int d = 0; d < NDECK; d++) {
    flush_save(d); pick_up(d); pending |= ticket[d] != seen[d];
  }
  int d = turn++ & 1;
  if (job[d]->phase == J_IDLE || (waiting(job[d]) && job[!d]->phase != J_IDLE)) d = !d;
  job_t *j = job[d]; if (j->phase == J_IDLE) return pending;
  do { step(d, j); u64 t = hal_us(); last = t - now; now = t; }
  while (j->phase != J_IDLE && !waiting(j) && now - t0 + last < SLICE_US && ticket[0] == seen[0] && ticket[1] == seen[1]);
  return true;
}

void loader_init(u32 bytes_per_deck) {
  for (int d = 0; d < NDECK; d++) {
    track_t *t = &trk[d]; job_t *j = arena_alloc(sizeof *j, 8);
    memset(t, 0, sizeof *t); t->key = 255; t->gain = 1; for (int i = 0; i < 8; i++) t->cue[i] = NO_CUE;
    if (j) { memset(j, 0, sizeof *j); j->fd = -1; j->ana = arena_alloc(ana_state_size(), 8); j->mp3 = arena_alloc(mp3_state_size(), 8); if (!j->ana || !j->mp3) j = NULL; }
    job[d] = j; seen[d] = ticket[d] = save_req[d] = 0; grid_ok[d] = again[d] = false;
    u32 n = bytes_per_deck / (ADPCM_BLOCK + sizeof(wave_pt));
    t->audio = arena_alloc(n * ADPCM_BLOCK, 32); t->wave = arena_alloc(n * (u32)sizeof(wave_pt), 32);
    t->cap_blocks = t->audio && t->wave ? n : 0;
  }
}
track_t *loader_track(int deck) { return &trk[deck & 1]; }
void loader_request(int deck, const char *path) { // lock free, so that auto DJ may call it from the loader thread as well
  u32 k = __atomic_add_fetch(&ticket[deck & 1], 1, __ATOMIC_RELAXED); req_t *q = &req[deck & 1][k & 3];
  q->seq = 0; hal_dmb(); sx_copy(q->path, path, sizeof q->path); hal_dmb(); q->seq = k; hal_dmb();
}
void loader_eject(int deck) { loader_request(deck, ""); }
void loader_save_cues(int deck) { hal_dmb(); save_req[deck & 1] = 1; } // written by the next loader_poll

// ------------------------------------------------------------------ library
typedef struct { lib_entry *out; int n, max; char dir[256]; int len; } scan_t;
static void scan_cb(void *ctx, const char *name, bool is_dir, u32 size) {
  scan_t *s = ctx; int n = (int)strlen(name); (void)size;
  if (s->n >= s->max || name[0] == '.' || !n || s->len + n > 255) return;
  if (!is_dir && !sx_ends(name, ".djt") && !sx_ends(name, ".wav") && !sx_ends(name, ".mp3")) return;
  lib_entry *e = &s->out[s->n++];
  set_text(e->name, sizeof e->name, (const u8 *)name, n, 3); e->is_dir = is_dir;
  memcpy(e->path, s->dir, (size_t)s->len); memcpy(e->path + s->len, name, (size_t)n + 1);
}
static bool after(const lib_entry *a, const lib_entry *b) { return a->is_dir != b->is_dir ? b->is_dir : sx_cmp_nocase(a->name, b->name) > 0; }
static void sift(lib_entry *a, int i, int n) {
  lib_entry v; memcpy(&v, &a[i], sizeof v);
  for (int c; (c = 2 * i + 1) < n; i = c) { if (c + 1 < n && after(&a[c + 1], &a[c])) c++; if (!after(&a[c], &v)) break; memcpy(&a[i], &a[c], sizeof v); }
  memcpy(&a[i], &v, sizeof v);
}
int lib_scan(const char *dir, lib_entry *out, int max) {
  scan_t s = { .out = out, .max = max }; int n = sx_copy(s.dir, dir, 255), top = 0;
  while (n > 1 && s.dir[n - 1] == '/' && s.dir[n - 2] != ':') n--;
  for (int i = 0; i < n; i++) if (s.dir[i] == '/') top = i;   // last slash
  bool root = !n || s.dir[n - 1] == ':' || s.dir[n - 1] == '/' || (!top && s.dir[0] != '/');
  if (!root && max > 0) {
    lib_entry *e = &out[s.n++]; memset(e, 0, sizeof *e); sx_copy(e->name, "..", 3); e->is_dir = true;
    if (!top || s.dir[top - 1] == ':') top++;                 // keep the slash of the root
    memcpy(e->path, s.dir, (size_t)top);
  }
  s.dir[n] = 0; char open[256]; sx_copy(open, s.dir, sizeof open);
  if (n && s.dir[n - 1] != '/') s.dir[n++] = '/';
  s.len = n; int first = s.n;
  hal_list(open, scan_cb, &s);
  lib_entry *a = out + first; int k = s.n - first;
  for (int i = k / 2 - 1; i >= 0; i--) sift(a, i, k);
  for (int i = k - 1; i > 0; i--) { lib_entry v; memcpy(&v, &a[0], sizeof v); memcpy(&a[0], &a[i], sizeof v); memcpy(&a[i], &v, sizeof v); sift(a, 0, i); }
  return s.n;
}
