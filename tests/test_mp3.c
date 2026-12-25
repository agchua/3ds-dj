// Test of core/mp3.c against ffmpeg.   python tools/cc.py mp3t.exe tests/test_mp3.c -- [path of ffmpeg]
// 1 tables complete  2 LAME streams of generated sound  3 own random streams with everything LAME never writes (mixed blocks, intensity, odd tables, CRC)
//   (-DDETAIL: only these, with a list of the wrong granules)
// 4 broken streams must fade, not burst; mono <-> stereo inside a stream; feeding in pieces
// 5 damaged data in front of a guard page, under the undefined-behaviour checks.   Files go to build/mp3t.
#define MP3_TAP
#include "../core/mp3.c"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <time.h>
__declspec(dllimport) void *__stdcall VirtualAlloc(void *, size_t, unsigned long, unsigned long);
__declspec(dllimport) int __stdcall VirtualProtect(void *, size_t, unsigned long, unsigned long *);
int _mkdir(const char *);
static int bad; static u32 seed = 12345; static char ff[512];
#define CHECK(c, ...) do { if (!(c)) { bad++; printf("  FAIL: " __VA_ARGS__); printf("\n"); } } while (0)
static u32 rnd(u32 n) { seed ^= seed << 13; seed ^= seed >> 17; seed ^= seed << 5; return seed % n; }
static f32 noise(void) { return (f32)rnd(65536) / 32768 - 1; }
static f32 wave(double turns) { return (f32)sin(turns * 2 * PI); }
static void *slurp(const char *path, long *n) { FILE *f = fopen(path, "rb"); *n = 0; if (!f) return calloc(1, 64); fseek(f, 0, SEEK_END); *n = ftell(f); rewind(f); void *p = malloc((size_t)*n + 64); *n = (long)fread(p, 1, (size_t)*n, f); fclose(f); return p; }
static void spit(const char *path, const void *p, size_t n) { FILE *f = fopen(path, "wb"); fwrite(p, 1, n, f); fclose(f); }
static int run(const char *args) { char c[1600]; snprintf(c, sizeof c, "\"\"%s\" -v error -y -threads 1 %s\"", ff, args); fflush(stdout); return system(c); }

// ------------------------------------------------------------------ decode a whole stream, collect both outputs and what was used
typedef struct { f32 *f; i16 *s; int frames, nch, rate, lost; } pcm_t;
static struct { int bt[4], mixed, ms, is, both, back, scfsi; u32 tabs; } use;
static pcm_t decode_all(const u8 *p, long n) {
  pcm_t r = {0}; void *st = malloc(mp3_state_size()); mp3_init(st); mp3_t *m = st; long cap = 0; i16 out[2304]; mp3_info in;
  for (long at = 0; at + 4 <= n;) {
    int k = mp3_decode(st, p + at, (int)(n - at), out, &in);
    if (k == 0) break;
    if (k < 0) { r.lost++; int o = mp3_sync(p + at + 1, (int)(n - at - 1)); if (o < 0) break; at += 1 + o; continue; }
    hdr h; header(p + at, &h); u32 b = 0; int back = (int)take(p + at + 4 + 2 * h.crc, &b, h.lsf ? 8 : 9); if (back > use.back) use.back = back;
    for (int g = 0; g < in.samples / 576; g++) for (int c = 0; c < in.channels; c++) { gran *q = &m->g[g][c]; use.bt[q->bt]++; use.mixed += q->mixed; for (int i = 0; i < 3; i++) use.tabs |= 1u << q->tab[i]; }
    if (h.mode_ext == 2) use.ms++; if (h.mode_ext == 1) use.is++; if (h.mode_ext == 3) use.both++;
    if (r.frames + in.samples > cap) { cap = cap * 2 + 65536; r.f = realloc(r.f, (size_t)cap * 8); r.s = realloc(r.s, (size_t)cap * 4); }
    memcpy(r.f + r.frames * in.channels, mp3_tap, (size_t)(in.samples * in.channels) * 4); memcpy(r.s + r.frames * in.channels, out, (size_t)(in.samples * in.channels) * 2);
    r.frames += in.samples; r.nch = in.channels; r.rate = in.rate; at += k;
  }
  free(st); return r;
}
// error against ffmpeg's float decoder; prints and checks
static void compare(const char *name, const char *mp3) {
  char a[900]; long n, m; memset(&use, 0, sizeof use);
  snprintf(a, sizeof a, "-c:a mp3float -f mp3 -i %s -f f32le -c:a pcm_f32le build/mp3t/ref.raw", mp3); remove("build/mp3t/ref.raw");
  if (run(a)) printf("  (ffmpeg reported an error)\n");
  u8 *s = slurp(mp3, &n); f32 *ref = slurp("build/mp3t/ref.raw", &m); pcm_t o = decode_all(s, n);
  if (!o.frames || !m) { CHECK(0, "%s: nothing decoded (%d frames, %ld reference bytes)", name, o.frames, m); free(s); free(ref); return; }
  int nc = o.nch, rf = (int)(m / 4 / nc), mid = o.frames / 2, lag = 0; double best = 1e30;
  for (int l = -2400; l <= 2400; l++) { double e = 0; for (int i = 0; i < 3000 && e < best; i++) { int j = mid + i - l; double d = j < 0 || j >= rf ? 1 : (double)(o.f[(mid + i) * nc] / 32768 - ref[j * nc]); e += d * d; } if (e < best) best = e, lag = l; }
  double e16 = 0, ef = 0, sg = 0, mx = 0; long cnt = 0; int where = 0;
  for (int i = 0; i < o.frames; i++) for (int c = 0; c < nc; c++) {
    int j = i - lag; if (j < 0 || j >= rf) continue;
    double r = (double)ref[j * nc + c], f = (double)(o.f[i * nc + c] / 32768), rc = r > 32767. / 32768 ? 32767. / 32768 : r < -1 ? -1 : r, d = o.s[i * nc + c] / 32768. - rc;
    e16 += d * d; ef += (f - r) * (f - r); sg += r * r; cnt++; if (fabs(f - r) > mx) mx = fabs(f - r), where = i;
  }
  #define DB(x) (10 * log10((x) / (double)cnt + 1e-30))
  printf("%-26s %5d Hz %d ch %6d smp lag %5d | signal %6.1f | error 16 bit %7.2f float %7.2f peak %7.1f dBFS (frame %d) | long %d start %d short %d stop %d mixed %d ms %d is %d both %d back %d tabs %08x\n",
    name, o.rate, nc, o.frames, lag, DB(sg), DB(e16), DB(ef), 20 * log10(mx + 1e-15), where / (o.rate >= 32000 ? 1152 : 576), use.bt[0], use.bt[1], use.bt[2], use.bt[3], use.mixed, use.ms, use.is, use.both, use.back, use.tabs);
  CHECK(DB(e16) < -90 && DB(ef) < -90, "%s: error too large", name);
  CHECK(abs(rf - o.frames) <= 3000 && o.lost <= 1, "%s: %d frames, reference %d, lost sync %d", name, o.frames, rf, o.lost);
  #ifdef DETAIL
  { mp3_t *m = calloc(1, sizeof *m); mp3_init(m); i16 out[2304]; mp3_info in; int shown = 0; u32 cnt2[2][2] = {{0}};
    for (long at = 0, k, fr = 0; (k = mp3_decode(m, s + at, (int)(n - at), out, &in)) > 0; at += k) for (int g = 0; g < in.samples / 576; g++, fr++) for (int c = 0; c < nc; c++) {
      double e = 0; for (int i = 0; i < 576; i++) { int j = (int)fr * 576 + i; if (j < rf) e += pow((double)(o.f[j * nc + c] / 32768 - ref[j * nc + c]), 2); }
      gran *q = &m->g[g][c]; bool wrong = e / 576 > 1e-10; cnt2[wrong][q->bt == 2]++;
      if (wrong && shown++ < 14) printf("    gr %ld ch %d err %6.1f | gg %d big %d nz %d wsf %d bt %d mixed %d tab %d %d %d r %d %d sbg %d %d %d pre %d scale %d c1 %d sfc %d p23 %d\n", fr, c, 10 * log10(e / 576), q->gg, q->big, q->nz, q->wsf, q->bt, q->mixed, q->tab[0], q->tab[1], q->tab[2], q->r0, q->r1, q->sbg[0], q->sbg[1], q->sbg[2], q->pre, q->scale, q->c1, q->sfc, q->part23);
    }
    printf("    wrong: %u long %u short, right: %u long %u short\n", cnt2[1][0], cnt2[1][1], cnt2[0][0], cnt2[0][1]); free(m); }
  #endif
  free(s); free(ref); free(o.f); free(o.s);
}

// ------------------------------------------------------------------ generated sound: tones, sweep, noise, drums
__attribute__((unused)) static void lame(const char *name, int rate, int nch, const char *opt) {
  int n = rate * 3, q = n / 4; f32 *x = calloc((size_t)(n * nch), 4); double ph = 0; f32 env = 0, thump = 0, lp = 0;
  for (int i = 0; i < n; i++) {
    double t = (double)i / rate; f32 l, r;
    if (i < q) { l = .3f * wave(440 * t) + .2f * wave(3000 * t); r = .3f * wave(660 * t) + .1f * wave(9000 * t); }
    else if (i < 2 * q) { ph += 30 * pow(rate * .45 / 30, (double)(i - q) / q) / rate; ph -= floor(ph); l = .8f * wave(ph); r = -.5f * l; }
    else if (i < 3 * q) { f32 a = noise(), b = noise(); l = .4f * a + .1f * b; r = .4f * a - .1f * b; }
    else { if ((i - 3 * q) % (rate / 9) == 0) env = 1, thump = 1; env *= 1 - 60.f / rate; thump *= 1 - 12.f / rate; f32 z = noise(); lp += .2f * (z - lp); l = .5f * env * z + .6f * thump * wave(55 * t); r = .5f * env * lp + .6f * thump * wave(55 * t); }
    x[i * nch] = l; if (nch == 2) x[i * nch + 1] = r;
  }
  spit("build/mp3t/in.raw", x, (size_t)(n * nch) * 4); free(x);
  char a[900], f[100]; snprintf(f, sizeof f, "build/mp3t/%s.mp3", name); remove(f);
  snprintf(a, sizeof a, "-f f32le -ar %d -ac %d -i build/mp3t/in.raw -c:a libmp3lame %s -id3v2_version 0 %s", rate, nch, opt, f);
  if (run(a)) { CHECK(0, "%s: encoder failed", name); return; }
  compare(name, f);
}

// ------------------------------------------------------------------ random but legal streams
typedef struct { u8 b[4096]; u32 n; } bw;
static void put(bw *w, u32 v, int n) { while (n--) { if (v >> n & 1) w->b[w->n >> 3] |= (u8)(0x80 >> (w->n & 7)); w->n++; } }
static void synth_stream(const char *path, int ver, int sr, int br, int mode, int ext, int crc, int features /*1 short 2 mixed 4 scfsi*/, int frames) {
  FILE *f = fopen(path, "wb"); static mp3_t dummy; int last[2] = {0, 0}; mp3_init(&dummy);
  for (int fr = 0; fr < frames; fr++) {
    bw o = {0}, md = {0}, sd = {0}; hdr h; int pad = (int)rnd(2);
    put(&o, 0x7FF, 11); put(&o, (u32)ver, 2); put(&o, 1, 2); put(&o, !crc, 1); put(&o, (u32)br, 4); put(&o, (u32)sr, 2); put(&o, (u32)pad, 1); put(&o, 0, 1); put(&o, (u32)mode, 2); put(&o, (u32)ext, 2); put(&o, 0, 4);
    if (!header(o.b, &h)) { CHECK(0, "bad header"); break; }
    int ng = h.lsf ? 1 : 2, budget = (h.bytes - 4 - 2 * crc - h.side) * 8 / (ng * h.nch); gran g[2][2]; memset(g, 0, sizeof g); u32 sc[2] = {0, 0}; h.mode_ext = mode == 1 ? ext : 0;
    for (int gr = 0; gr < ng; gr++) for (int c = 0; c < h.nch; c++) {
      gran *q = &g[gr][c]; u32 at = md.n, stop = at + (u32)budget;
      // only the legal order long - start - short.. - stop, mixed or not all the way: ffmpeg drops overlap that would be zero in legal streams
      int was = last[c] & 3; q->bt = !(features & 1) ? 0 : was == 1 || was == 2 ? (rnd(3) ? 2 : 3) : (u8)(rnd(3) != 0);
      if (was == 1 && q->bt == 3) q->bt = 2;
      if (q->bt) { q->wsf = 1; q->mixed = q->bt == 1 ? (features & 2 && rnd(2)) : last[c] >> 2; }
      last[c] = q->bt | q->mixed << 2;
      if (q->wsf) { for (int i = 0; i < 3; i++) q->sbg[i] = (u8)(rnd(3) ? rnd(3) : 0); }
      q->sfc = (u16)rnd(h.lsf ? 512 : 16); q->pre = !h.lsf && !rnd(4); q->scale = (u8)rnd(2); q->c1 = (u8)rnd(2); q->r0 = (u8)rnd(12); q->r1 = (u8)rnd(8); q->gg = 200;
      if (gr == 1 && features & 4 && q->bt != 2 && g[0][c].bt != 2) sc[c] = rnd(16);
      // scale factors are random bits; the decoder's own function tells how many are used
      u32 end = scale_factors(&dummy, &h, q, c, gr, sc[c], md.b, md.n); while (md.n < end) put(&md, rnd(2), 1);
      if (h.lsf && c == 1 && h.mode_ext & 1) { // ffmpeg ignores positions above 15 and does not know "no position" of MPEG-2: use 0 everywhere when they occur
        bool none = false; memset(dummy.pos, 0, sizeof dummy.pos); scale_factors(&dummy, &h, q, c, gr, sc[c], md.b, at); for (int i = 0; i < 40; i++) none |= dummy.pos[1][i] > 15;
        if (none) for (u32 z = at; z < end; z++) md.b[z >> 3] &= (u8)~(0x80 >> (z & 7));
      }
      if (h.lsf) q->pre = 0;
      for (int i = 0; i < 3; i++) { do q->tab[i] = (u8)rnd(32); while (q->tab[i] == 4 || q->tab[i] == 14); }
      if (q->wsf) q->tab[2] = 0;
      int e0 = q->wsf ? (q->bt == 2 ? 3 * sfb_s[h.sr_i][3] : sfb_l[h.sr_i][8]) : sfb_l[h.sr_i][q->r0 + 1], e1 = q->wsf ? 576 : sfb_l[h.sr_i][q->r0 + q->r1 + 2 > 22 ? 22 : q->r0 + q->r1 + 2];
      int want = 2 * (int)rnd(c == 1 && h.mode_ext & 1 ? 60 : 289), i = 0, top = 1;
      for (; i < want && md.n + 110 < stop; i += 2) {
        int t = q->tab[i < e0 ? 0 : i < e1 ? 1 : 2], src = tab_src[t], lin = tab_lin[t], v[2] = {0, 0}; if (src < 0) continue;
        int side = huff_src[src].side; for (int k = 0; k < 2; k++) v[k] = rnd(2) ? (int)rnd((u32)side) : (int)rnd(side > 3 ? 3 : 2);
        int idx = v[0] * side + v[1]; put(&md, huff_src[src].code[idx], huff_src[src].len[idx]);
        for (int k = 0; k < 2; k++) { int x = v[k]; if (lin && x == 15) { u32 z = rnd(1u << rnd((u32)lin + 1)); put(&md, z, lin); x += (int)z; } if (x) put(&md, rnd(2), 1); if (x > top) top = x; }
      }
      q->big = (u16)(i / 2);
      for (int k = (int)rnd(60); k > 0 && i <= 572 && md.n + 90 < stop; k--, i += 4) { u32 v = rnd(16); if (q->c1) put(&md, 15 - v, 4); else put(&md, quad_code[v], quad_len[v]); for (int b = 0; b < 4; b++) if (v >> b & 1) put(&md, rnd(2), 1); }
      for (int k = i + 4 * 40 <= 572 ? (int)rnd(40) : 0; k > 0; k--) put(&md, rnd(2), 1); // stuffing: read as more fours, the last one cut off (ffmpeg keeps a cut one at line 572, this decoder does not)
      q->part23 = (u16)(md.n - at); int gg = 210 - (int)(4 * 4 / 3. * log2(top)) - 18 - (int)rnd(10); q->gg = (u8)(gg < 0 ? 0 : gg);
    }
    put(&sd, 0, h.lsf ? 8 : 9); put(&sd, 0, h.lsf ? (h.nch == 1 ? 1 : 2) : (h.nch == 1 ? 5 : 3)); if (!h.lsf) for (int c = 0; c < h.nch; c++) put(&sd, sc[c], 4);
    for (int gr = 0; gr < ng; gr++) for (int c = 0; c < h.nch; c++) {
      gran *q = &g[gr][c]; put(&sd, q->part23, 12); put(&sd, q->big, 9); put(&sd, q->gg, 8); put(&sd, q->sfc, h.lsf ? 9 : 4); put(&sd, q->wsf, 1);
      if (q->wsf) { put(&sd, q->bt, 2); put(&sd, q->mixed, 1); put(&sd, q->tab[0], 5); put(&sd, q->tab[1], 5); for (int i = 0; i < 3; i++) put(&sd, q->sbg[i], 3); }
      else { for (int i = 0; i < 3; i++) put(&sd, q->tab[i], 5); put(&sd, q->r0, 4); put(&sd, q->r1, 3); }
      if (!h.lsf) put(&sd, q->pre, 1);
      put(&sd, q->scale, 1); put(&sd, q->c1, 1);
    }
    if (sd.n != (u32)h.side * 8 || md.n > (u32)(h.bytes - 4 - 2 * crc - h.side) * 8) { CHECK(0, "generator overflow"); break; }
    if (crc) { u32 k = 0xFFFF; for (int i = 0; i < 2 + h.side; i++) { k ^= (u32)(i < 2 ? o.b[2 + i] : sd.b[i - 2]) << 8; for (int b = 0; b < 8; b++) k = k & 0x8000 ? (k << 1 ^ 0x8005) & 0xFFFF : k << 1; } put(&o, k, 16); }
    fwrite(o.b, 1, o.n / 8, f); fwrite(sd.b, 1, (size_t)h.side, f); fwrite(md.b, 1, (size_t)h.bytes - o.n / 8 - (size_t)h.side, f);
  }
  fclose(f);
}

// ------------------------------------------------------------------ damaged data; input ends at a page that may not be touched
static u8 *guard_page; // one past the last readable byte
static void fuzz(const char *path, int rounds) {
  long n; u8 *s = slurp(path, &n); u32 size = mp3_state_size(); u8 *box = malloc(size + 128); void *st = box + 64; i16 *pcm = malloc(2304 * 2 + 128); long ok = 0, err = 0; mp3_info in;
  if (n > 60000) n = 60000;
  if (n < 1000) { CHECK(0, "%s missing", path); return; }
  memset(box, 0xA5, size + 128); memset(pcm, 0xA5, 2304 * 2 + 128); mp3_init(st);
  for (int r = 0; r < rounds; r++) {
    int len = 2000 + (int)rnd(4000), at = (int)rnd((u32)(n - 100)); if (len > n - at) len = (int)n - at;
    u8 *p = guard_page - len; memcpy(p, s + at, (size_t)len);
    switch (rnd(4)) {
      case 0: for (int k = 1 + (int)rnd(20); k--;) p[rnd((u32)len)] = (u8)rnd(256); break;
      case 1: for (int k = 1 + (int)rnd(200); k--;) p[rnd((u32)len)] ^= (u8)(1 << rnd(8)); break;
      case 2: for (int k = 0; k + 3 < len; k++) if (p[k] != 0xFF || (p[k + 1] & 0xE6) != 0xE2) { if (!rnd(3)) p[k] = (u8)rnd(256); } else k += 3; break; // headers stay
      default: for (int k = 0; k < len; k++) p[k] = (u8)rnd(256); for (int k = 0; k + 4 < len; k += 100 + (int)rnd(900)) { p[k] = 0xFF; p[k + 1] = (u8)(0xE2 | rnd(4) << 3 | rnd(2)); }
    }
    for (int i = 0; i < len;) {
      int k = mp3_decode(st, p + i, len - i, pcm, &in);
      if (k > 0) { ok++; i += k; if (k > len || in.samples * in.channels > 2304) CHECK(0, "bad info"); continue; }
      err++; int o = mp3_sync(p + i + 1, len - i - 1); if (o < 0) break; if (i + 1 + o + 4 > len) CHECK(0, "sync past the end"); i += 1 + o;
    }
    for (int k = 0; k < 2304; k++) if (!(fabsf(mp3_tap[k]) < 1e30f)) { CHECK(0, "not a number"); break; }
  }
  for (int i = 0; i < 64; i++) if (box[i] != 0xA5 || box[64 + size + i] != 0xA5 || ((u8 *)pcm)[2304 * 2 + i] != 0xA5) { CHECK(0, "wrote outside"); break; }
  // the decoder must heal: same output as a fresh one a few frames later
  void *fresh = malloc(size); mp3_init(fresh); i16 *b = malloc(2304 * 2); int fr = 0, first = -1;
  for (long i = 0; i + 1500 < n; fr++) { int k = mp3_decode(st, s + i, (int)(n - i), pcm, &in); if (k <= 0) break; mp3_decode(fresh, s + i, (int)(n - i), b, &in); if (memcmp(pcm, b, (size_t)(in.samples * in.channels) * 2)) first = fr; i += k; }
  printf("fuzz %-24s %d rounds, %ld frames decoded, %ld refused; equal to a fresh decoder after frame %d of %d\n", path + 11, rounds, ok, err, first, fr); CHECK(fr > 4 && first < 12, "does not heal");
  free(s); free(box); free(pcm); free(fresh); free(b);
}

// ------------------------------------------------------------------ a stream that is cut somewhere: silence is fine, old reservoir bytes played as noise are not
static int peak_of(const i16 *x, int n) { int p = 0; for (int i = 0; i < n; i++) if (abs(x[i]) > p) p = abs(x[i]); return p; }
static void breaks(const char *path, int mode /*0 a header is lost, 1 three frames cut out, 2 junk between two frames*/, int first, int share /*at most one place in so many may burst, 0 none*/) {
  enum { MAXF = 300 }; static i16 ref[MAXF][2304]; static long at[MAXF]; static int pk[MAXF]; long n; u8 *s = slurp(path, &n), *t = malloc((size_t)n + 64); void *st = malloc(mp3_state_size()); mp3_info in; i16 out[2304]; int nf = 0, cnt = 0, loud = 0, worst = 0, lost = 0, late = 0;
  mp3_init(st); for (long i = 0; nf < MAXF; nf++) { int k = mp3_decode(st, s + i, (int)(n - i), ref[nf], &in); if (k <= 0) break; at[nf] = i; pk[nf] = peak_of(ref[nf], in.samples * in.channels); i += k; }
  for (int f = first; f < nf - 14; f++, cnt++) {
    long cut = at[f], from = mode == 0 ? cut : mode == 1 ? at[f + 3] : cut, junk = mode == 2 ? 40 : 0, m = cut + junk + n - from; bool burst = false;
    memcpy(t, s, (size_t)cut); memset(t + cut, 0, (size_t)junk); memcpy(t + cut + junk, s + from, (size_t)(n - from)); if (mode == 0) t[cut + 1] = 0;
    mp3_init(st); int idx = 0, right = -1;
    for (long i = 0; i + 4 <= m;) {
      int k = mp3_decode(st, t + i, (int)(m - i), out, &in); if (!k) break;
      if (k < 0) { int o = mp3_sync(t + i + 1, (int)(m - i - 1)); if (o < 0) break; i += 1 + o; continue; }
      long was = i < cut ? i : i - cut - junk + from; i += k; while (idx < nf && at[idx] < was) idx++;
      if (idx >= nf || at[idx] != was || was < from) continue;
      int near = 0, p = peak_of(out, in.samples * in.channels); for (int j = idx < 2 ? 0 : idx - 2; j < idx + 2 && j < nf; j++) if (pk[j] > near) near = pk[j];
      if (p > near * 3 / 2 + 300) { burst = true; if (p > worst) worst = p; }
      if (memcmp(out, ref[idx], (size_t)(in.samples * in.channels) * 2)) right = -1; else if (right < 0) right = idx;
    }
    loud += burst; if (right < 0) lost++; else if (right - f - (mode == 1 ? 3 : 0) > late) late = right - f - (mode == 1 ? 3 : 0);
  }
  int allowed = share ? cnt / share : 0; static const char *const what[3] = {"header lost", "3 frames cut", "junk between"};
  printf("break %-20s %-12s: %d places, bursts %d (at most %d), worst peak %d; exact again after %d frames at most\n", path + 11, what[mode], cnt, loud, allowed, worst, late);
  CHECK(cnt > 20 && loud <= allowed && !lost && late <= 12, "%s %s", path, what[mode]); free(s); free(t); free(st);
}
static void switches(void) { // loud stereo, then mono silence, then stereo silence: nothing of the loud part may come back on the right
  long a, b, c; u8 *x = slurp("build/mp3t/128k_stereo.mp3", &a), *m = slurp("build/mp3t/sil1.mp3", &b), *s = slurp("build/mp3t/sil2.mp3", &c); void *st = malloc(mp3_state_size()); mp3_init(st); i16 o[2304]; mp3_info in; int p = 0, fr = 0;
  for (long i = 0, k; i < a * 6 / 10 && (k = mp3_decode(st, x + i, (int)(a - i), o, &in)) > 0; i += k) p = peak_of(o, 2304);
  CHECK(p > 3000, "switch: loud part has peak %d", p);
  for (long i = 0, k; (k = mp3_decode(st, m + i, (int)(b - i), o, &in)) > 0; i += k) fr++, p = peak_of(o, 1152);
  CHECK(fr > 10 && in.channels == 1 && p <= 1, "switch: mono part %d frames, %d channels, peak %d", fr, in.channels, p); p = 0;
  for (long i = 0, k; (k = mp3_decode(st, s + i, (int)(c - i), o, &in)) > 0; i += k) { int q = peak_of(o, 2304); if (q > p) p = q; }
  printf("mono to stereo: peak in the silence after it %d\n", p); CHECK(in.channels == 2 && p <= 1, "switch: old sound returns with peak %d", p); free(x); free(m); free(s); free(st);
}
static void pieces(const char *path) { // "0 = needs more data" must change nothing, whatever the length offered
  long n; u8 *s = slurp(path, &n); void *a = malloc(mp3_state_size()), *b = malloc(mp3_state_size()); mp3_init(a); mp3_init(b); i16 x[2304], y[2304]; mp3_info in; int fr = 0, wrong = 0;
  CHECK(mp3_sync(s, 0) == -1 && mp3_sync(s, 3) == -1 && mp3_decode(a, s, 0, x, &in) == 0, "empty input");
  for (long i = 0; fr < 60; fr++) { hdr h; if (i + 4 > n || !header(s + i, &h) || i + h.bytes > n) break; for (int l = 0; l < h.bytes; l += l < 6 || l > h.bytes - 3 ? 1 : 37) wrong += mp3_decode(a, s + i, l, x, &in) != 0;
    int k = mp3_decode(a, s + i, h.bytes, x, &in); wrong += k != h.bytes || in.frame_bytes != k; mp3_decode(b, s + i, (int)(n - i), y, &in); wrong += memcmp(x, y, (size_t)(in.samples * in.channels) * 2) != 0; i += k; }
  CHECK(fr == 60 && !wrong, "%s in pieces: %d frames, %d wrong", path, fr, wrong); free(s); free(a); free(b);
}

int main(int argc, char **argv) {
  const char *home = getenv("USERPROFILE"); if (argc > 1) snprintf(ff, sizeof ff, "%s", argv[1]); else snprintf(ff, sizeof ff, "%s/.stacher/ffmpeg.exe", home ? home : ".");
  clock_t begin = clock(); _mkdir("build"); _mkdir("build/mp3t"); setvbuf(stdout, NULL, _IOLBF, 4096);
  // 1. every table must be a complete prefix code
  for (int t = 0; t < 15; t++) {
    int n = huff_src[t].side * huff_src[t].side; double sum = 0; int clash = 0;
    for (int i = 0; i < n; i++) { int a = huff_src[t].len[i]; sum += ldexp(1, -a); if (huff_src[t].code[i] >> a) clash++, printf("  table %d: code %d too long for %d bits\n", t, i, a);
      for (int j = 0; j < i; j++) { int b = huff_src[t].len[j], m = a < b ? a : b; if (huff_src[t].code[i] >> (a - m) == huff_src[t].code[j] >> (b - m)) { clash++; if (clash < 8) printf("  table %d: entry %d (%d,%d) clashes with %d (%d,%d)\n", t, i, a, huff_src[t].code[i], j, b, huff_src[t].code[j]); } } }
    CHECK(sum == 1 && !clash, "Huffman table %d: sum %.8f, %d clashes", t, sum, clash);
  }
  if (bad) return 1;
  static mp3_t st; mp3_init(&st);
  double worst = 1; // power sum of the window over every phase is constant when no number is wrong
  for (int j = 0; j < 32; j++) { double p = 0; for (int i = 0; i < 16; i++) { int n = j + 32 * i; p += pow(win_d[n <= 256 ? n : 512 - n] / 65536., 2); } p /= 2; if (fabs(p - 1) > fabs(worst - 1)) worst = p; }
  printf("tables: huffman pool %u of %d, state %u bytes, window power sum (ideal 1) worst %.6f\n", huff_used, HUFF_POOL, mp3_state_size(), worst); CHECK(huff_used <= HUFF_POOL, "pool too small"); CHECK(fabs(worst - 1) < 1e-3, "window");
  if (bad) return 1;
  // 2. LAME
  #define NX " -write_xing 0"
  #ifndef DETAIL
  lame("128k_joint", 44100, 2, "-b:a 128k -joint_stereo 1" NX); lame("128k_stereo", 44100, 2, "-b:a 128k -joint_stereo 0" NX); lame("320k", 44100, 2, "-b:a 320k" NX); lame("v0", 44100, 2, "-q:a 0"); lame("v5", 44100, 2, "-q:a 5" NX);
  lame("48k_192", 48000, 2, "-b:a 192k" NX); lame("32k_96", 32000, 2, "-b:a 96k" NX); lame("22k_mono", 22050, 1, "-b:a 64k" NX); lame("24k_joint", 24000, 2, "-b:a 64k" NX); lame("16k_joint", 16000, 2, "-b:a 48k" NX); lame("11k_mono", 11025, 1, "-b:a 32k" NX); lame("8k_mono", 8000, 1, "-b:a 16k" NX);
  #endif
  // 3. random streams: version 3 MPEG-1, 2 MPEG-2, 0 MPEG-2.5; mode 0 stereo 1 joint 3 mono; ext 1 intensity 2 mid/side
  static const struct { const char *name; int ver, sr, br, mode, ext, crc, feat; } rs[] = {
    {"r_long_scfsi",3,0,14,0,0,0,4}, {"r_short",3,0,14,0,0,1,5}, {"r_mixed",3,1,14,0,0,0,7}, {"r_ms",3,2,13,1,2,0,7}, {"r_is_long",3,0,14,1,1,0,4}, {"r_is",3,0,14,1,1,1,7}, {"r_is_ms",3,1,14,1,3,0,7}, {"r_mono",3,0,12,3,0,1,7},
    {"r2_22k",2,0,14,0,0,0,7}, {"r2_24k",2,1,14,0,0,0,7}, {"r2_16k_ms",2,2,13,1,2,1,7}, {"r2_is_long",2,0,14,1,1,0,0}, {"r2_is",2,0,14,1,1,0,7}, {"r2_is_ms",2,2,14,1,3,0,7}, {"r25_11k",0,0,12,0,0,0,7}, {"r25_12k_is",0,1,12,1,3,1,7}, {"r25_8k_short",0,2,8,0,0,0,1}};
  for (u32 i = 0; i < sizeof rs / sizeof *rs; i++) { char f[100]; snprintf(f, sizeof f, "build/mp3t/%s.mp3", rs[i].name); synth_stream(f, rs[i].ver, rs[i].sr, rs[i].br, rs[i].mode, rs[i].ext, rs[i].crc, rs[i].feat, 80); compare(rs[i].name, f); }
  #ifdef DETAIL
  return 1;
  #endif
  // sync: garbage and an ID3v2 tag in front
  { long n; u8 *s = slurp("build/mp3t/128k_joint.mp3", &n), *q = calloc(1, 9000); memcpy(q, "ID3\3\0\0\0\0\7\150", 10); for (int i = 10; i < 1010; i++) q[i] = 0xFF; memcpy(q + 1010, s, 7000); int a = mp3_sync(q, 8010), b = mp3_sync(q + 700, 7310), c = mp3_sync(q, 900); printf("sync: tag %d (1010), 0xFF garbage %d (310), tag cut off %d (-1)\n", a, b, c); CHECK(a == 1010 && b == 310 && c == -1, "sync");
    u8 free_fmt[4] = {0xFF, 0xFB, 0x00, 0}; mp3_info in; i16 o[2304]; CHECK(mp3_decode(&st, free_fmt, 4, o, &in) < 0, "free format accepted");
    clock_t t = clock(); int k = 0; for (int r = 0; r < 20; r++) for (long at = 0; at + 4 < n;) { int u = mp3_decode(&st, s + at, (int)(n - at), o, &in); if (u <= 0) break; at += u; k += in.samples; } printf("this PC with checks on: %.1f ns per stereo sample at 128k\n", (double)(clock() - t) * 1e9 / CLOCKS_PER_SEC / (k ? k : 1)); free(s); free(q); }
  // 4. broken streams
  CHECK(!run("-f lavfi -i \"aevalsrc=0.1*sin(2*PI*220*t)*exp(-4*mod(t\\,0.5))+0.05*sin(2*PI*1330*t)|0.1*sin(2*PI*330*t)*exp(-3*mod(t\\,0.4)):s=44100:d=4\" -c:a libmp3lame -b:a 128k -write_xing 0 -id3v2_version 0 build/mp3t/quiet.mp3"), "encoder: quiet");
  CHECK(!run("-f lavfi -i anullsrc=r=44100:cl=mono -t 1 -c:a libmp3lame -b:a 64k -write_xing 0 -id3v2_version 0 build/mp3t/sil1.mp3") && !run("-f lavfi -i anullsrc=r=44100:cl=stereo -t 1 -c:a libmp3lame -b:a 128k -write_xing 0 -id3v2_version 0 build/mp3t/sil2.mp3"), "encoder: silence");
  static const char *const bf[] = {"build/mp3t/quiet.mp3", "build/mp3t/128k_joint.mp3", "build/mp3t/v5.mp3", "build/mp3t/22k_mono.mp3"};
  for (u32 i = 0; i < sizeof bf / sizeof *bf; i++) { breaks(bf[i], 0, 5, 0); breaks(bf[i], 2, 5, 0); breaks(bf[i], 1, 55, 6); } // a clean cut cannot always be seen; before the decoder checked for it nearly half of them burst in quiet.mp3
  switches(); pieces("build/mp3t/128k_joint.mp3"); pieces("build/mp3t/r2_is_ms.mp3");
  // 5. fuzz
  unsigned long old; u8 *v = VirtualAlloc(0, 5 * 4096, 0x3000, 4); VirtualProtect(v + 4 * 4096, 4096, 1, &old); guard_page = v + 4 * 4096;
  fuzz("build/mp3t/128k_joint.mp3", 3000); fuzz("build/mp3t/320k.mp3", 1500); fuzz("build/mp3t/r_is_ms.mp3", 2000); fuzz("build/mp3t/r2_is_ms.mp3", 3000); fuzz("build/mp3t/r25_8k_short.mp3", 2000); fuzz("build/mp3t/22k_mono.mp3", 2000);
  printf("%.1f s: ", (double)(clock() - begin) / CLOCKS_PER_SEC); printf(bad ? "%d FAILED\n" : "all passed\n", bad); return bad != 0;
}
