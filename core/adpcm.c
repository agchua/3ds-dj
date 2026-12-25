// IMA ADPCM in the block format of dj.h, and the audio thread's cached random access into a track.
#include "dj.h"

static const i16 step_tab[89] = {
  7,8,9,10,11,12,13,14,16,17,19,21,23,25,28,31,34,37,41,45,50,55,60,66,73,80,88,97,107,118,130,143,157,173,190,209,230,253,279,307,337,371,408,449,494,544,598,658,724,796,
  876,963,1060,1166,1282,1411,1552,1707,1878,2066,2272,2499,2749,3024,3327,3660,4026,4428,4871,5358,5894,6484,7132,7845,8630,9493,10442,11487,12635,13899,15289,16818,18500,20350,22385,24623,27086,29794,32767 };
static const i8 index_tab[8] = { -1,-1,-1,-1,2,4,6,8 };

static inline i32 sat16(i32 x) {
#ifdef __arm__
  __asm__("ssat %0, #16, %1" : "=r"(x) : "r"(x)); return x;
#else
  return x < -32768 ? -32768 : x > 32767 ? 32767 : x;
#endif
}

static void encode_ch(adpcm_state *st, const i16 *in, u8 *out) {
  i32 p = sat16(st->pred), ix = mx_iclamp(st->index, 0, 88);
  out[0] = (u8)p; out[1] = (u8)(p >> 8); out[2] = (u8)ix; out[3] = 0; out += 4;
  for (int i = 0; i < BLK; i++, in += 2) {
    i32 s = step_tab[ix], d = *in - p, v = s >> 3; u32 c = 0;
    if (d < 0) { c = 8; d = -d; }
    if (d >= s) { c |= 4; d -= s; v += s; }
    if (d >= s >> 1) { c |= 2; d -= s >> 1; v += s >> 1; }
    if (d >= s >> 2) { c |= 1; v += s >> 2; }
    p = sat16(c & 8 ? p - v : p + v);
    ix = mx_iclamp(ix + index_tab[c & 7], 0, 88);
    if (i & 1) *out++ |= (u8)(c << 4); else *out = (u8)c;
  }
  st->pred = p; st->index = ix;
}
void adpcm_encode(adpcm_state st[2], const i16 *lr, u8 *block) {
  encode_ch(st, lr, block); encode_ch(st + 1, lr + 1, block + ADPCM_BLOCK / 2);
}

static inline i32 nibble(i32 p, i32 *ix, u32 c) {
  i32 s = step_tab[*ix], v = s >> 3, k = *ix + index_tab[c & 7];
  if (c & 4) v += s;
  if (c & 2) v += s >> 1;
  if (c & 1) v += s >> 2;
  *ix = k < 0 ? 0 : k > 88 ? 88 : k;
  return sat16(c & 8 ? p - v : p + v);
}
static void decode_ch(const u8 *b, i16 *o) {
  i32 p = (i16)(b[0] | b[1] << 8), ix = b[2] > 88 ? 88 : b[2]; // a damaged file must not index outside the table
  b += 4;
  for (int i = 0; i < BLK / 2; i++, o += 4) {
    u32 c = *b++;
    p = nibble(p, &ix, c & 15); o[0] = (i16)p;
    p = nibble(p, &ix, c >> 4); o[2] = (i16)p;
  }
}
void adpcm_decode(const u8 *block, i16 *lr) { decode_ch(block, lr); decode_ch(block + ADPCM_BLOCK / 2, lr + 1); }

void trk_fetch(const track_t *t, trk_cache *c, i32 frame, int n, i16 *lr) {
  u32 gen = t->generation; hal_dmb();                 // the loader lowers blocks_ready before it raises generation
  i64 f = frame, end = (i64)t->blocks_ready * BLK;
  if (t->state == TRK_READY && t->frames < end) end = t->frames;
  hal_dmb();
  if (c->gen != gen) { memset(c->tag, 0, sizeof c->tag); c->gen = gen; }
  while (n > 0) {
    int k = n;
    if (f < 0 || f >= end) {
      if (f < 0 && -f < k) k = (int)-f;
      memset(lr, 0, (size_t)k * 4);
    } else {
      u32 b = (u32)f / BLK, o = (u32)f % BLK, slot = b & 63;
      if (k > (int)(BLK - o)) k = (int)(BLK - o);
      if (k > end - f) k = (int)(end - f);
      if (c->tag[slot] != b + 1) { adpcm_decode(t->audio + b * ADPCM_BLOCK, c->pcm[slot]); c->tag[slot] = b + 1; } // tag 0 = empty
      memcpy(lr, c->pcm[slot] + o * 2, (size_t)k * 4);
    }
    lr += k * 2; n -= k; f += k;
  }
}
