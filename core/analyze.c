// Streaming track analysis: waveform points, tempo and beat grid, downbeat, key, energy, auto gain.
// Per block: 3 band split -> onset envelope (log energy rise, one value per band every 128 frames = 3.9 ms), running autocorrelation of the
// envelope; every 0.25 s one 2048 point FFT at SR/8 -> pitch histogram and a coarse chroma history. ana_finish only reads the state, so it
// may be called at any time. Tempo and downbeat use the first 12 minutes; everything else has no length limit.
#include "dj.h"
#define HOP 128
#define FO ((f32)SR / HOP)            // envelope rate, 255.7 Hz
#define NENV 184320                   // 12 minutes of hops
#define NLAG 464                      // multiple of 4; autocorrelation lags of 2 hops (one block): 4 beats at 68 bpm
#define NFFT 2048
#define MFFT (NFFT / 2)
#define DEC 8
#define TAPS 64
#define CHOP 8192                     // frames between two chroma frames
#define NCHR (NENV / (CHOP / HOP))
#define SEG 1024                      // hops per segment of the fine tempo search
#define NSEG (NENV / SEG)
#define NBEAT 2400
#define BIN0 32                       // 64 Hz
#define BIN1 860                      // 1.7 kHz
#define PC 120                        // pitch class histogram: 10 steps per semitone
typedef struct {
  f32 lp[4], fol[3], le[3], lmax[3], ac_mean, ac_v1, ac_v2;
  u32 nhop, nblk, nchr; int ndec, lagpos;
  f32 lu_sum[72], cur_sum; u32 lu_n[72]; f32 peak, flux;
  f32 ac[NLAG], ring[2 * NLAG], fir[TAPS], x[TAPS + BLK], dec[NFFT], z[NFFT], pw[BIN1 + 8], sn[NFFT + NFFT / 4], hist[PC], bass[PC];
  u8 env[3][NENV], chr[NCHR][12];
  f32 seg[3][NSEG][2], bl[NBEAT], bm[NBEAT], bn[NBEAT]; // work space of ana_finish
} ana;
u32 ana_state_size(void) { return sizeof(ana); }
static inline f32 absf(f32 x) { return x < 0 ? -x : x; }
static inline f32 minf(f32 a, f32 b) { return a < b ? a : b; }

void ana_init(void *st) {
  ana *a = st; memset(a, 0, sizeof *a);
  for (int b = 0; b < 3; b++) a->fol[b] = 1e-6f, a->le[b] = mx_log2(1e-6f), a->lmax[b] = -12;
  for (int i = 0; i < NFFT + NFFT / 4; i++) a->sn[i] = mx_sin(i * (1.0f / NFFT));
  f32 s = 0; // low pass 1.6 kHz before keeping every 8th sample
  for (int i = 0; i < TAPS; i++) { f32 t = i - (TAPS - 1) * 0.5f; s += a->fir[i] = mx_sin(t * (1600.0f / SR)) / t * (0.54f - 0.46f * mx_cos((i + 0.5f) / TAPS)); }
  for (int i = 0; i < TAPS; i++) a->fir[i] /= s;
}

static void fft(f32 *z, const f32 *sn) { // MFFT complex points in place
  for (int i = 1, j = 0; i < MFFT; i++) {
    int m = MFFT >> 1; for (; j & m; m >>= 1) j ^= m;
    j |= m;
    if (i < j) { f32 r = z[2 * i], q = z[2 * i + 1]; z[2 * i] = z[2 * j]; z[2 * i + 1] = z[2 * j + 1]; z[2 * j] = r; z[2 * j + 1] = q; }
  }
  for (int len = 1; len < MFFT; len <<= 1) for (int k = 0, step = MFFT / len; k < len; k++) {
    f32 c = sn[k * step + NFFT / 4], s = -sn[k * step];
    for (int i = k; i < MFFT; i += 2 * len) {
      f32 *p = z + 2 * i, *q = p + 2 * len, r = q[0] * c - q[1] * s, m = q[0] * s + q[1] * c;
      q[0] = p[0] - r; q[1] = p[1] - m; p[0] += r; p[1] += m;
    }
  }
}

static void chroma(ana *a) {
  f32 *z = a->z, *p = a->pw, c12[12] = {0}, top = 0; const f32 *sn = a->sn;
  for (int i = 0; i < NFFT; i++) z[i] = a->dec[i] * (1 - sn[i + NFFT / 4]);
  fft(z, sn);
  for (int k = BIN0 - 6; k < BIN1 + 7; k++) {
    int m = MFFT - k; f32 er = z[2 * k] + z[2 * m], ei = z[2 * k + 1] - z[2 * m + 1], dr = z[2 * k] - z[2 * m], di = z[2 * k + 1] + z[2 * m + 1];
    f32 c = sn[k + NFFT / 4], s = sn[k], xr = er + c * di - s * dr, xi = ei - s * di - c * dr;
    p[k] = xr * xr + xi * xi; if (p[k] > top) top = p[k];
  }
  f32 floor = top * 1e-5f + 1e-3f; // 50 dB under the strongest partial, and near silence
  for (int k = BIN0; k <= BIN1; k++) {
    f32 v = p[k];
    if (v < floor || v < p[k - 1] || v <= p[k + 1] || v < 1.3f * (p[k - 6] + p[k - 5] + p[k - 4] + p[k + 4] + p[k + 5] + p[k + 6])) continue; // partials, not noise
    f32 l = mx_log2(p[k - 1] + 1e-9f), m = mx_log2(v), r = mx_log2(p[k + 1] + 1e-9f), q = l - 2 * m + r, f = (k + (q < -1e-4f ? 0.5f * (l - r) / q : 0)) * ((f32)SR / DEC / NFFT);
    f32 pc = 12 * mx_log2(f * (1 / 261.62557f)) + 120, w = mx_sqrt(mx_sqrt(v)), h; // semitones above C, positive
    pc -= 12 * mx_floor(pc * (1 / 12.0f)); h = pc * 10;
    int i = (int)h; f32 t = h - i; if (i >= PC) i = 0;
    a->hist[i] += w * (1 - t); a->hist[(i + 1) % PC] += w * t;
    if (f < 200) a->bass[i] += w * (1 - t), a->bass[(i + 1) % PC] += w * t;
    c12[(int)(pc + 0.5f) % 12] += w;
  }
  if (a->nchr < NCHR) {
    f32 m = 1e-6f; for (int i = 0; i < 12; i++) if (c12[i] > m) m = c12[i];
    for (int i = 0; i < 12; i++) a->chr[a->nchr][i] = (u8)(c12[i] / m * 255);
    a->nchr++;
  }
}

static void onset(ana *a, const f32 *e) { // e: energy sums of the three bands over one hop
  static const f32 rel[3] = { 0.94f, 0.88f, 0.85f }; f32 q[3];
  for (int b = 0; b < 3; b++) {
    f32 v = e[b] * (1.0f / HOP) + 1e-6f, f = a->fol[b] * rel[b]; q[b] = 0;
    a->fol[b] = f = v > f ? v : f; f32 l = mx_log2(f), d = l - a->le[b]; a->le[b] = l; a->lmax[b] -= 0.0004f; if (l > a->lmax[b]) a->lmax[b] = l;
    if (d > 0.15f) q[b] = minf(255, d * 24 * mx_exp2((b ? 0.25f : 0.5f) * (l - a->lmax[b]))); // steps count less when the band is quiet for this track
    if (a->nhop < NENV) a->env[b][a->nhop] = (u8)q[b];
  }
  a->nhop++; f32 s = q[0] + q[1] + 0.6f * q[2]; a->flux += (q[0] > 40 ? q[0] : 0) + (q[2] > 40 ? q[2] : 0); // real hits only, not beating partials
  a->ac_v1 += s;
}

void ana_block(void *st, const i16 *lr, wave_pt *out) {
  ana *a = st; f32 *x = a->x, l1 = a->lp[0], l2 = a->lp[1], h1 = a->lp[2], h2 = a->lp[3], pk[3] = {0}, sq = 0; int peak = 0;
  memmove(x, x + BLK, TAPS * sizeof *x);
  for (int half = 0; half < 2; half++) {
    f32 e0 = 0, e1 = 0, e2 = 0, p0 = 0, p1 = 0, p2 = 0;
    for (int i = half * HOP; i < (half + 1) * HOP; i++) {
      int l = lr[2 * i], r = lr[2 * i + 1], al = l < 0 ? -l : l, ar = r < 0 ? -r : r; if (al > peak) peak = al;
      if (ar > peak) peak = ar;
      f32 fl = l * (1 / 32768.0f), fr = r * (1 / 32768.0f), v = fl * 0.56f + fr * 0.44f + 1e-12f; // unequal, so that a track with one side inverted does not cancel; the offset keeps denormals out of the filters
      sq += fl * fl + fr * fr; x[TAPS + i] = v;
      l1 += 0.0469f * (v - l1); l2 += 0.0469f * (l1 - l2); h1 += 0.489f * (v - h1); h2 += 0.489f * (h1 - h2); // -3 dB at 160 Hz and 2.3 kHz
      f32 mi = h2 - l2, hi = v - h2; e0 += l2 * l2; e1 += mi * mi; e2 += hi * hi;
      f32 a0 = absf(l2), a1 = absf(mi), a2 = absf(hi); if (a0 > p0) p0 = a0;
      if (a1 > p1) p1 = a1;
      if (a2 > p2) p2 = a2;
    }
    onset(a, (f32[3]){ e0, e1, e2 });
    if (p0 > pk[0]) pk[0] = p0;
    if (p1 > pk[1]) pk[1] = p1;
    if (p2 > pk[2]) pk[2] = p2;
  }
  a->lp[0] = l1; a->lp[1] = l2; a->lp[2] = h1; a->lp[3] = h2;
  if (out) *out = (wave_pt){ (u8)(peak >= 32640 ? 255 : peak >> 7), (u8)minf(255, pk[0] * 255), (u8)minf(255, pk[1] * 357), (u8)minf(255, pk[2] * 510) }; // band peaks; mid x1.4 and high x2 so that all three show
  if (peak > a->peak) a->peak = peak;
  // running autocorrelation of the lightly smoothed envelope without its slow mean
  f32 s = a->ac_v1; a->ac_v1 = 0; f32 v = s + a->ac_v2; a->ac_v2 = s; a->ac_mean += 0.005f * (v - a->ac_mean); v = (v - a->ac_mean) * (1 / 256.0f);
  if (a->nhop <= NENV) {
    int w = a->lagpos = a->lagpos ? a->lagpos - 1 : NLAG - 1; f32 *r = a->ring; r[w] = r[w + NLAG] = v; r += w;
    if (absf(v) > 1e-4f) for (f32 *c = a->ac, *e = c + NLAG; c < e; c += 4, r += 4) { f32 p0 = v * r[0], p1 = v * r[1], p2 = v * r[2], p3 = v * r[3]; c[0] += p0; c[1] += p1; c[2] += p2; c[3] += p3; }
  }
  for (int i = 0; i < BLK; i += DEC) { // the filter is symmetric: half the products. Four sums, because the ARM11 waits 8 cycles for a sum it needs again
    const f32 *p = x + i + DEC, *q = p + TAPS - 1, *h = a->fir; f32 y0 = 0, y1 = 0, y2 = 0, y3 = 0;
    for (int k = 0; k < TAPS / 2; k += 4, p += 4, q -= 4, h += 4) { f32 s0 = p[0] + q[0], s1 = p[1] + q[-1], s2 = p[2] + q[-2], s3 = p[3] + q[-3]; y0 += s0 * h[0]; y1 += s1 * h[1]; y2 += s2 * h[2]; y3 += s3 * h[3]; }
    a->dec[a->ndec++] = y0 + y1 + (y2 + y3);
  }
  a->cur_sum += sq;
  if (++a->nblk % (CHOP / BLK) == 0) { // every 0.25 s
    f32 ms = a->cur_sum * (1.0f / (2 * CHOP)); int b = mx_iclamp((int)(3.0103f * mx_log2(ms + 1e-9f) + 70), 0, 71); a->lu_sum[b] += ms; a->lu_n[b]++; a->cur_sum = 0;
  }
  if (a->ndec == NFFT) { chroma(a); memcpy(a->dec, a->dec + NFFT / 2, NFFT / 2 * sizeof(f32)); a->ndec = NFFT / 2; }
}

// ------------------------------------------------------------------ results
static f32 ac_at(const ana *a, f32 lag) { int i = (int)lag; if (i >= NLAG - 1) return 0; f32 t = lag - i; return a->ac[i] + (a->ac[i + 1] - a->ac[i]) * t; }
static f32 env_at(const ana *a, int n) { return a->env[0][n] + a->env[1][n] + 0.5f * a->env[2][n]; }

static f32 coarse_tempo(const ana *a, f32 *conf) { // comb over 1 2 3 4 beats, weighted towards usual dance tempos
  f32 best = 0, bb = 0;
  for (f32 bpm = 69; bpm < 183; bpm *= 1.004f) {
    f32 L = 60 * FO * 0.5f / bpm, s = ac_at(a, L) + ac_at(a, 2 * L) + 0.5f * ac_at(a, 3 * L) + ac_at(a, 4 * L), o = mx_log2(bpm * (1 / 128.0f));
    s *= mx_exp2(-o * o); if (s > best) best = s, bb = bpm;
  }
  *conf = a->ac[0] > 0 ? best / (3.5f * a->ac[0]) : 0; if (bb == 0) return 0;
  // half or double: when notes half a beat apart resemble each other as much as beats do, the beat is the shorter one
  f32 L = 60 * FO * 0.5f / bb; if (bb < 91 && ac_at(a, L * 0.5f) > 0.75f * ac_at(a, L)) bb *= 2; else if (bb > 138 && ac_at(a, L) < 0.42f * ac_at(a, 2 * L)) bb *= 0.5f;
  int c = (int)(4 * 60 * FO * 0.5f / bb + 0.5f), p = c; for (int i = c - 5; i <= c + 5; i++) if (i > 0 && i < NLAG - 1 && a->ac[i] > a->ac[p]) p = i;
  if (p < NLAG - 1 && a->ac[p] > a->ac[p - 1] && a->ac[p] >= a->ac[p + 1]) { f32 l = a->ac[p - 1], m = a->ac[p], r = a->ac[p + 1]; bb = 4 * 60 * FO * 0.5f / (p + 0.5f * (l - r) / (l - 2 * m + r)); }
  return bb > 180.5f ? bb * 0.5f : bb < 69.5f ? bb * 2 : bb; // always inside 70..180
}

static f32 fine_tempo(ana *a, int n, f32 bpm) { // coherent sum of the envelope over the whole track at 1, 2 and 4 times the beat rate; returns hops per beat
  // two hops are taken as one step: 4 times the beat rate is still far below the rate of the steps
  static const u8 mul[3] = { 1, 2, 4 }; int ns = 0; f32 f0 = bpm / (60 * FO);
  for (int s = 0; s * SEG + SEG / 2 <= n; s++) ns = s + 1;
  for (int h = 0; h < 3; h++) { // each segment starts again at phase 0; the shift between segments is added in the search
    f32 c = mx_cos(2 * f0 * mul[h]), d = -mx_sin(2 * f0 * mul[h]);
    for (int s = 0; s < ns; s++) {
      f32 r = 1, i = 0, xr = 0, xi = 0; int e = mx_iclamp(n - s * SEG, 0, SEG);
      for (int k = 0; k + 1 < e; k += 2) { f32 v = env_at(a, s * SEG + k) + env_at(a, s * SEG + k + 1), t = r * c - i * d; xr += v * r; xi += v * i; i = r * d + i * c; r = t; }
      a->seg[h][s][0] = xr; a->seg[h][s][1] = xi;
    }
  }
  f32 step = 0.2f / (4.0f * n), best = -1, bf = f0; int m = (int)(0.012f * f0 / step) + 1;
  for (int j = -m; j <= m; j++) {
    f32 f = f0 + j * step, sum = 0;
    for (int h = 0; h < 3; h++) {
      f32 t = f * mul[h] * SEG; t -= mx_floor(t); f32 c = mx_cos(t), d = -mx_sin(t), r = 1, i = 0, xr = 0, xi = 0;
      // the middle of a segment also turns by the difference to f0; it is the same for all segments and drops out of the magnitude
      for (int s = 0; s < ns; s++) { const f32 *z = a->seg[h][s]; xr += z[0] * r - z[1] * i; xi += z[0] * i + z[1] * r; f32 q = r * c - i * d; i = r * d + i * c; r = q; }
      sum += mx_sqrt(xr * xr + xi * xi);
    }
    if (sum > best) best = sum, bf = f;
  }
  return 1 / bf;
}

static f32 beat_phase(const ana *a, int n, f32 P) { // folds the envelope into one beat; a beat has a kick or snare, an off beat has bass and hats
  enum { B = 64 }; f32 f[3][B] = {{0}}, best = -1; int bi = 0; u32 inc = (u32)(4294967296.0f / P), ph = 0;
  for (int i = 0; i < n; i++, ph += inc) { int b = ph >> 26; f[0][b] += a->env[0][i]; f[1][b] += a->env[1][i]; f[2][b] += a->env[2][i]; }
  for (int k = 0; k < 3; k++) {
    f32 t[B], m = 1e-6f; for (int i = 0; i < B; i++) { t[i] = 0; for (int d = -3; d <= 3; d++) t[i] += f[k][(i + d + B) % B] * (d == 3 || d == -3 ? 0.5f : 1); if (t[i] > m) m = t[i]; } // about +-20 ms, for loose timing
    for (int i = 0; i < B; i++) f[k][i] = t[i] / m;
  }
  for (int i = 0; i < B; i++) { f32 s = 1.8f * f[0][i] + f[1][i] + 0.3f * f[2][i] + 1.5f * f[0][i] * f[1][i]; if (s > best) best = s, bi = i; }
  return (bi + 0.5f) * P / B;
}

static void fit_grid(const ana *a, int n, f32 *start, f32 *period) { // least squares line through the onsets next to the predicted beats
  static const int win[4] = { 12, 8, 5, 5 }; f32 t0 = *start, P = *period, thr = 0;
  for (int it = 0; it < 4; it++) {
    int K = (int)((n - t0) / P), cnt = 0, w = win[it]; f32 mid = K * 0.5f, S = 0, X = 0, Y = 0, XX = 0, XY = 0, tot = 0;
    for (int k = 0; k < K; k++) {
      f32 t = t0 + P * k, bv = 0; int c = (int)t, bj = -1;
      for (int j = c - w; j <= c + w; j++) if (j > 0 && j < n - 1) { f32 v = env_at(a, j) * (1 - absf(j + 0.5f - t) * 0.5f / (w + 1)); if (v > bv) bv = v, bj = j; }
      if (bj < 0 || bv <= thr) continue;
      f32 l = env_at(a, bj - 1), m = env_at(a, bj), r = env_at(a, bj + 1), y = bj + 0.5f + (r - l) / (l + m + r) - t, x = k - mid;
      S += m; X += m * x; Y += m * y; XX += m * x * x; XY += m * x * y; tot += bv; cnt++;
    }
    f32 det = S * XX - X * X; if (cnt < 8 || det <= 0) return;
    f32 b = (S * XY - X * Y) / det, c = (Y - b * X) / S; t0 += c - b * mid; P += b; thr = 0.4f * tot / cnt; *start = t0; *period = P;
  }
}

static f32 env_max(const u8 *e, int c, int n) { int m = 0; for (int j = c - 3; j <= c + 3; j++) if (j >= 0 && j < n && e[j] > m) m = e[j]; return m; }
static f32 chr_at(const ana *a, f32 x, int i) { x = mx_clamp(x, 0, a->nchr - 1.001f); int j = (int)x; f32 t = x - j; return a->chr[j][i] * (1 - t) + a->chr[j + 1][i] * t; }
static int downbeat(ana *a, int n, f32 t0, f32 P) { // which of 4 beats starts the bar
  int K = mx_iclamp((int)((n - t0) / P), 0, NBEAT); f32 ml = 1e-3f, mm = 1e-3f, mn = 1e-3f, s[4] = {0}, ent[4] = {0}, ne = 0;
  for (int k = 0; k < K; k++) {
    f32 t = t0 + P * k, nov = 0; int c = (int)t; a->bl[k] = env_max(a->env[0], c, n); a->bm[k] = env_max(a->env[1], c, n) + 0.5f * env_max(a->env[2], c, n);
    if (a->nchr > 3) { f32 x = t * ((f32)HOP / CHOP) - 1; for (int i = 0; i < 12; i++) nov += absf(chr_at(a, x + 1.1f, i) - chr_at(a, x - 1.1f, i)); }
    a->bn[k] = nov; ml += a->bl[k]; mm += a->bm[k]; mn += nov;
  }
  for (int k = 0; k < K; k++) {
    int p = k & 3; f32 l = a->bl[k] / ml, m = a->bm[k] / mm; s[p] += 3 * a->bn[k] / mn + l; // harmony changes and kicks on the one,
    s[p] -= 0.7f * m; s[(p + 2) & 3] -= 0.7f * m; s[(p + 1) & 3] += 0.7f * m; s[(p + 3) & 3] += 0.7f * m; // snare on two and four,
    if (a->bl[k] * K > 0.6f * ml) { bool quiet = true; for (int j = 1; j <= 4; j++) if (k >= j && a->bl[k - j] * K > 0.25f * ml) quiet = false; if (quiet) ent[p]++, ne++; } // the kick enters after a break
  }
  int b = 0; for (int p = 0; p < 4; p++) { if (ne > 0) s[p] += 0.35f * ent[p] / ne; if (s[p] > s[b]) b = p; }
  return b;
}

static u8 find_key(const ana *a, f32 t0, f32 P, f32 db) { // the grid (P = 0: unknown) is used to find the chord on the first of every four bars: it separates relative major and minor
  static const f32 prof[2][12] = { { 5, 2, 3.5f, 2, 4.5f, 4, 2, 4.5f, 2, 3.5f, 1.5f, 4 }, { 5, 2, 3.5f, 4.5f, 2, 4, 2, 4.5f, 3.5f, 2, 3.2f, 3 } };
  f32 c[12], bs[12], best = -1, tot = 0, tb = 1e-6f, mean = 0, var = 0; int off = 0;
  for (int o = 0; o < 10; o++) { f32 s = 0; for (int i = 0; i < 12; i++) for (int d = -1; d <= 1; d++) s += a->hist[(i * 10 + o - 5 + d + PC) % PC]; if (s > best) best = s, off = o - 5; } // tuning
  for (int i = 0; i < 12; i++) { c[i] = bs[i] = 0; for (int d = -3; d <= 3; d++) { int j = (i * 10 + off + d + PC) % PC; c[i] += a->hist[j]; bs[i] += a->bass[j]; } tot += c[i]; tb += bs[i]; }
  if (tot < 1e-3f) return 255;
  f32 all = 0, flat = 0; for (int i = 0; i < PC; i++) all += a->hist[i];
  for (int i = 0; i < 12; i++) { f32 d = c[i] / tot - 1 / 12.0f; flat += d * d; }
  if (flat < 0.01f || all < 25 * a->nchr * mx_exp2(db * (1 / 12.04f))) return 255; // noise spreads evenly over the notes (0.003, music 0.05 and more); drums alone have few steady partials for their level (below 17, music 95 and more)
  for (int i = 0; i < 12; i++) c[i] = c[i] / tot + 0.3f * bs[i] / tb, mean += c[i] / 12;
  for (int i = 0; i < 12; i++) var += (c[i] - mean) * (c[i] - mean);
  f32 q[12] = {0}, qs = 1e-6f;
  if (P > 0) {
    int j = 0; for (; j < (int)a->nchr; j++) { int m = 0; for (int i = 0; i < 12; i++) m |= a->chr[j][i]; if (m) break; }
    f32 bar = 1 / (4 * P), first = mx_floor(((j + 1.5f) * (CHOP / HOP) - t0) * bar + 0.5f); // the bar in which the music starts
    for (; j < (int)a->nchr; j++) { f32 x = ((j + 1) * (CHOP / HOP) - t0) * bar - first, b = mx_floor(x); x -= b; if (((int)b & 3) == 0 && x > 0.1f && x < 0.9f) for (int i = 0; i < 12; i++) q[i] += a->chr[j][i], qs += a->chr[j][i]; }
  }
  f32 top = -9, sc[24], tri[24]; int key = 255;
  for (int m = 0; m < 2; m++) {
    f32 pm = 0, pv = 0; for (int i = 0; i < 12; i++) pm += prof[m][i] / 12;
    for (int i = 0; i < 12; i++) pv += (prof[m][i] - pm) * (prof[m][i] - pm);
    for (int k = 0; k < 12; k++) { f32 s = 0; for (int i = 0; i < 12; i++) s += (c[(i + k) % 12] - mean) * (prof[m][i] - pm); s /= mx_sqrt(pv * var) + 1e-9f; tri[m * 12 + k] = (1.5f * q[k] + q[(k + (m ? 3 : 4)) % 12] + q[(k + 7) % 12]) / qs; sc[m * 12 + k] = s += 0.1f * tri[m * 12 + k]; if (s > top) top = s, key = m * 12 + k; }
  }
  if (top < 0.35f) return 255;
  int rel = key < 12 ? (key + 9) % 12 + 12 : (key - 9) % 12; if (sc[rel] + 0.4f * tri[rel] > sc[key] + 0.4f * tri[key]) key = rel;
  return (u8)key;
}

// loudness: mean power of the 0.25 s pieces that are not more than 10 dB under the plain mean
f32 ana_level(const void *st) {
  const ana *a = st; f32 sum = 0, cnt = 0; for (int i = 3; i < 72; i++) sum += a->lu_sum[i], cnt += a->lu_n[i];
  f32 db = -70; if (cnt > 0) { int g = mx_iclamp((int)(3.0103f * mx_log2(sum / cnt + 1e-9f) + 60), 0, 71); sum = cnt = 0; for (int i = g; i < 72; i++) sum += a->lu_sum[i], cnt += a->lu_n[i]; if (cnt > 0) db = 3.0103f * mx_log2(sum / cnt + 1e-9f); }
  return db;
}

void ana_finish(void *st, u32 frames, f32 *bpm, i32 *beat0, u8 *key, u8 *energy, f32 *gain) {
  ana *a = st; int n = mx_iclamp((int)a->nhop, 0, NENV); if (frames / HOP < (u32)n) n = frames / HOP;
  *bpm = 0; *beat0 = 0; f32 kt = 0, kp = 0;
  f32 db = ana_level(a);
  *gain = db <= -69 ? 1 : mx_clamp(mx_db(-14 - db), 0.25f, 4);
  f32 conf = 0, t = n >= 1024 ? coarse_tempo(a, &conf) : 0;
  if (t > 0 && conf > 0.06f) {
    f32 P = fine_tempo(a, n, t), t0 = beat_phase(a, n, P); fit_grid(a, n, &t0, &P);
    while (t0 >= P - 2) t0 -= P;
    while (t0 < -2) t0 += P;
    t0 += P * downbeat(a, n, t0, P); while (t0 >= 4 * P - 2) t0 -= 4 * P;
    kt = t0; kp = P; t0 = (t0 - 0.5f) * HOP; *bpm = 60 * FO / P; *beat0 = (i32)mx_floor(t0 + 0.5f);
  }
  *key = find_key(a, kt, kp, db);
  // energy: how strong and frequent the hits are; density compared with the peaks and tempo only count when there are hits
  f32 hit = a->nhop ? mx_clamp(a->flux / a->nhop * (1 / 1.2f), 0, 1) : 0, dense = mx_clamp((db - 6.0206f * mx_log2(a->peak * (1 / 32768.0f) + 1e-6f) + 22) * (1 / 16.0f), 0, 1);
  f32 e = 0.45f * hit + (0.25f * dense + 0.3f * mx_clamp((*bpm - 80) * (1 / 80.0f), 0, 1)) * minf(1, 2.5f * hit);
  *energy = db <= -69 ? 1 : (u8)mx_iclamp((int)(1.5f + 9 * e), 1, 10);
}
