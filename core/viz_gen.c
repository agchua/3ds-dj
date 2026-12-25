// Visual set "gen": generative pictures, everything computed. Fields are column major and bottom up like the screen itself.
#include "viz.h"
#define W 400
#define H 240
typedef struct { f32 r, g, b; } col;
static inline f32 sat(f32 x) { return x < 0 ? 0 : x > 1 ? 1 : x; }
static inline f32 lerp(f32 a, f32 b, f32 t) { return a + (b - a) * t; }
static inline f32 smooth(f32 t) { t = sat(t); return t * t * (3 - 2 * t); }
static inline col hexc(u32 h) { return (col){ (h >> 16) * (1 / 255.0f), (h >> 8 & 255) * (1 / 255.0f), (h & 255) * (1 / 255.0f) }; }
static inline col cmix(col a, col b, f32 t) { return (col){ lerp(a.r, b.r, t), lerp(a.g, b.g, t), lerp(a.b, b.b, t) }; }
static inline col cmul(col a, f32 k) { return (col){ a.r * k, a.g * k, a.b * k }; }
static inline u32 pk32(col c) { return (u32)(sat(c.r) * 247) << 16 | (u32)(sat(c.g) * 247) << 8 | (u32)(sat(c.b) * 247); }
static inline u16 to16(u32 c) { return (u16)((c >> 8 & 0xF800) | (c >> 5 & 0x07E0) | (c >> 3 & 0x1F)); }
static inline u16 pk16(col c) { return to16(pk32(c)); }
static col grad(const u32 *g, int n, f32 t) { t = sat(t) * (n - 1); int i = (int)t; if (i > n - 2) i = n - 2; return cmix(hexc(g[i]), hexc(g[i + 1]), t - i); } // n colour stops
static inline f32 frac(f32 x) { return x - mx_floor(x); }
static inline f32 hash(u32 n) { n = (n ^ 61) ^ (n >> 16); n *= 9; n ^= n >> 4; n *= 0x27d4eb2du; n ^= n >> 15; return (n & 0xFFFF) * (1 / 65536.0f); }
static inline u32 avg32(u32 a, u32 b) { return (a & b) + (((a ^ b) & 0xFEFEFE) >> 1); }
// a song clock that never jumps back when a deck stops, seeks or scratches: palettes and shapes follow it, bars stay aligned
static f32 sbeat, lastb;
static f32 clk(const vctx *c) { f32 d = c->beat - lastb; lastb = c->beat; if (d < 0 || d > 1) d = frac((c->beat - sbeat) * 0.25f) * 4; sbeat += d; if (sbeat >= 23040) sbeat -= 23040; return sbeat; } // 23040 beats = whole number of every cycle below
static inline u32 rnd(vctx *c, u32 n) { return (mx_rand(&c->rng) >> 8) % n; }

// ---- half resolution true colour field, 208 x 120 cells (4 cells of margin on both sides for the stereo shift), enlarged with interpolation and ordered dither
#define FW 208
#define FH 120
static void up32(surf_t *s, const u32 *f, const i8 *sh /*per column, or NULL*/, int shift) {
  u32 tmp[FH + 1];
  for (int x = 0; x < W; x++) { int X = mx_iclamp(x + 8 - shift - (sh ? sh[x] : 0), 0, FW * 2 - 3); const u32 *a = f + (X >> 1) * FH, *q = a; u16 *o = s->px + x * H;
    if (X & 1) { const u32 *b = a + FH; for (int y = 0; y < FH; y++) tmp[y] = avg32(a[y], b[y]); tmp[FH] = tmp[FH - 1]; q = tmp; }
    u32 d0 = x & 1 ? 0x060306 : 0, d1 = x & 1 ? 0x020102 : 0x040204, c = q[0];
    for (int y = 0; y < FH - 1; y++) { u32 n = q[y + 1]; o[0] = to16(c + d0); o[1] = to16(avg32(c, n) + d1); o += 2; c = n; }
    o[0] = to16(c + d0); o[1] = to16(c + d1); } }
static inline void addc(u32 *p, u32 c) { u32 a = *p; u32 r = (a >> 16) + (c >> 16), g = (a >> 8 & 255) + (c >> 8 & 255), b = (a & 255) + (c & 255); if (r > 247) r = 247; if (g > 247) g = 247; if (b > 247) b = 247; *p = r << 16 | g << 8 | b; }
static void fdot(u32 *f, f32 x, f32 y, u32 c) { if (x >= 1 && x < FW - 1 && y >= 1 && y < FH - 1) addc(f + (int)x * FH + (int)y, c); }
static void fline(u32 *f, f32 x0, f32 y0, f32 x1, f32 y1, u32 c) { f32 dx = x1 - x0, dy = y1 - y0, m = dx < 0 ? -dx : dx, n = dy < 0 ? -dy : dy; if (n > m) m = n; int k = mx_iclamp((int)m + 1, 1, 60); f32 q = 1.0f / k; dx *= q; dy *= q; while (k--) { fdot(f, x0, y0, c); x0 += dx; y0 += dy; } }

// ---- two density layers of 8 bit, full resolution, coloured with a 64 x 64 table: light that adds up (glow) or ink that absorbs (paper)
typedef struct { u16 pal[64 * 64]; u8 grain[1024]; int row; } duo_t;
static void duo_init(vctx *c, duo_t *d, int amp) { for (int i = 0; i < 1024; i++) d->grain[i] = (u8)rnd(c, (u32)amp); }
static void duo_pal(duo_t *d, col bg, const col *A, const col *B, bool ink, int rows) {
  while (rows--) { int i = d->row = (d->row + 1) & 63; f32 a = i * (1 / 63.0f); col k = { mx_exp2(-A->r * a), mx_exp2(-A->g * a), mx_exp2(-A->b * a) }, st = { mx_exp2(-B->r / 63), mx_exp2(-B->g / 63), mx_exp2(-B->b / 63) };
    for (int j = 0; j < 64; j++) { col o = ink ? (col){ bg.r * k.r, bg.g * k.g, bg.b * k.b } : (col){ 1 - (1 - bg.r) * k.r, 1 - (1 - bg.g) * k.g, 1 - (1 - bg.b) * k.b }; d->pal[i << 6 | j] = pk16(o); k.r *= st.r; k.g *= st.g; k.b *= st.b; } } }
static inline int mir(int x) { return x < 0 ? -1 - x : x >= W ? 2 * W - 1 - x : x; }
static void duo_draw(surf_t *s, const duo_t *d, const u8 *la, const u8 *lb, int sa, int sb) {
  for (int x = 0; x < W; x++) { const u8 *a = la + mir(x - sa) * H, *b = lb + mir(x - sb) * H, *g = d->grain + ((x * x * 7 + x * 167) & 767); u16 *o = s->px + x * H; const u16 *pal = d->pal;
    for (int y = 0; y < H; y++) { u32 n = g[y], u = a[y] + n, v = b[y] + n; if (u > 255) u = 255; if (v > 255) v = 255; o[y] = pal[(u >> 2) << 6 | v >> 2]; } } }
typedef u32 __attribute__((may_alias)) ua32;
static void fade8(u8 *l, int phase, int every, int sh) { u32 m = sh == 3 ? 0x1F1F1F1F : sh == 4 ? 0x0F0F0F0F : 0x07070707; for (int x = phase; x < W; x += every) { ua32 *p = (ua32 *)(l + x * H); for (int i = 0; i < H / 4; i++) { u32 v = p[i]; if (!v) continue; v -= v >> sh & m; u32 nz = (((v & 0x7F7F7F7F) + 0x7F7F7F7F) | v) & 0x80808080; p[i] = v - (nz >> 7); } } }
static inline void dep(u8 *p, int v) { v += *p; *p = (u8)(v > 255 ? 255 : v); }

// ============================================================ 1. feedback warp
typedef struct { u32 f[2][FW * FH]; int cur; u32 wt[256]; i32 mu[27][16], mv[27][16]; f32 zoom, spin; int ox[2][97], oy[2][97]; f32 mx; } warp_t;
static const u32 WG[] = { 0xFF3D2E, 0xFF9A1F, 0xF7E05A, 0x3CE0A0, 0x2AA8FF, 0x6A4BFF, 0xE03BD0, 0xFF3D2E };
static void warp_step(vctx *c) {
  warp_t *s = c->mem; f32 t = c->t, sb = clk(c); const u32 *A = s->f[s->cur]; u32 *B = s->f[s->cur ^= 1];
  int D = 249; for (int i = 0; i < 256; i++) { int fx = i >> 4, fy = i & 15, d = fx * fy * D >> 8, b = fx * 16 * D / 256 - d, a = fy * 16 * D / 256 - d; s->wt[i] = (u32)(D - a - b - d) | (u32)a << 8 | (u32)b << 16 | (u32)d << 24; }
  f32 slow = mx_sin(t * 0.021f), z0 = 0.976f - 0.028f * c->kick + 0.012f * mx_sin(t * 0.033f), r0 = 0.0016f * mx_sin(t * 0.027f) + 0.0022f * slow, cx = 104 + 16 * mx_sin(t * 0.041f), cy = 60 + 9 * mx_cos(t * 0.053f);
  for (int i = 0; i < 27; i++) for (int j = 0; j < 16; j++) { f32 x = i * 8 - cx, y = j * 8 - cy, r2 = (x * x + y * y) * (1 / 9000.0f), w = r0 + 0.0035f * mx_sin(r2 * 0.6f - t * 0.09f), z = z0 + 0.014f * mx_sin(r2 * 0.5f + t * 0.06f); w *= 6.2831853f;
    f32 u = cx + (x - y * w) * z + 0.7f * mx_sin(y * 0.017f + t * 0.11f), v = cy + (y + x * w) * z + 0.7f * mx_sin(x * 0.013f - t * 0.08f);
    s->mu[i][j] = (i32)(mx_clamp(u, 0, FW - 1.01f) * 65536); s->mv[i][j] = (i32)(mx_clamp(v, 0, FH - 1.01f) * 65536); }
  for (int x = 0; x < FW; x++) { int i = x >> 3, k = x & 7; u32 *o = B + x * FH;
    for (int j = 0; j < 15; j++) { i32 u = s->mu[i][j] + (s->mu[i + 1][j] - s->mu[i][j]) / 8 * k, v = s->mv[i][j] + (s->mv[i + 1][j] - s->mv[i][j]) / 8 * k, u1 = s->mu[i][j + 1] + (s->mu[i + 1][j + 1] - s->mu[i][j + 1]) / 8 * k, v1 = s->mv[i][j + 1] + (s->mv[i + 1][j + 1] - s->mv[i][j + 1]) / 8 * k, du = (u1 - u) >> 3, dv = (v1 - v) >> 3;
      for (int y = 0; y < 8; y++, u += du, v += dv) { const u32 *p = A + (u >> 16) * FH + (v >> 16); u32 q = s->wt[(u >> 8 & 0xF0) | (v >> 12 & 15)], w0 = q & 255, w1 = q >> 8 & 255, w2 = q >> 16 & 255, w3 = q >> 24, a = p[0], b = p[1], d = p[FH], e = p[FH + 1];
        u32 rb = (a & 0xFF00FF) * w0 + (b & 0xFF00FF) * w1 + (d & 0xFF00FF) * w2 + (e & 0xFF00FF) * w3, g = (a >> 8 & 255) * w0 + (b >> 8 & 255) * w1 + (d >> 8 & 255) * w2 + (e >> 8 & 255) * w3; *o++ = (rb >> 8 & 0xFF00FF) | (g & 0xFF00); } } }
  // new light: the sound wave as a flower, a line or a figure of eight, slowly melting into each other
  f32 sel = 0.5f + 0.5f * mx_sin(sb * (1 / 64.0f)), pet = 3 + (int)((sb + 48) * (1 / 64.0f)) % 4 /* changes while the ring is invisible */, rot = t * 0.02f; const i16 *w = c->wave + c->wave_at * 2; f32 lx = 0, ly = 0;
  f32 m = smooth(sel * 2.4f - 0.7f); s->mx = m; for (int q = 0; q < 2; q++) { f32 g = q ? m : 1 - m; if (g < 0.03f) continue;
    for (int i = 0; i <= 96; i++) { f32 a = i * (1 / 96.0f), wv = c->wave ? w[(i % 96) * 8] * (1 / 32768.0f) : 0, r = 25 + 14 * c->bass + 8 * mx_sin(a * pet + t * 0.1f) + 24 * wv; if (i == 96) wv = c->wave ? w[0] * (1 / 32768.0f) : 0;
      f32 x = cx + (q ? mx_sin(a + rot * 0.7f) * 78 : mx_cos(a + rot) * r * 1.25f), y = cy + (q ? mx_sin(2 * a + t * 0.03f) * 30 + 30 * wv : mx_sin(a + rot) * r); s->ox[q][i] = (int)((x - 8) * 2); s->oy[q][i] = (int)(y * 2);
      if (i) { col k = grad(WG, 8, frac(a + t * 0.031f)); fline(B, lx, ly, x, y, pk32(cmul(k, g * (0.30f + 0.22f * c->kick + 0.1f * c->level)))); } lx = x; ly = y; } }
  for (int i = 0; i < 5; i++) { f32 a = i * 0.2f - t * 0.043f, r = 5 + 7 * c->mid + 3 * mx_sin(t * 0.07f + i * 0.4f), x = cx + mx_cos(a) * r * 1.3f, y = cy + mx_sin(a) * r; fline(B, x, y, x + mx_sin(a) * 2, y - mx_cos(a) * 2, pk32(cmul(grad(WG, 8, frac(0.5f + i * 0.2f + t * 0.031f)), 0.16f + 0.34f * c->high))); } // five embers whose smoke fills the heart
  for (int i = 0; i < 32; i++) { f32 e = c->band[i]; if (e < 0.25f) continue; f32 a = i * (1 / 64.0f) + t * 0.013f, r = 46 + e * 14; u32 k = pk32(cmul(grad(WG, 8, frac(i * (1 / 32.0f) + t * 0.05f)), e * 0.55f)); for (int q = 0; q < 2; q++) fline(B, cx + mx_cos(a + q * 0.5f) * r * 1.3f, cy + mx_sin(a + q * 0.5f) * r, cx + mx_cos(a + q * 0.5f) * (r + 2) * 1.3f, cy + mx_sin(a + q * 0.5f) * (r + 2), k); } }
static void mline(surf_t *s, int x0, int y0, int x1, int y1, u16 c, int t) { int dx = x1 - x0, dy = y1 - y0, n = dx < 0 ? -dx : dx, m = dy < 0 ? -dy : dy; if (m > n) n = m; if (!n) return; int fx = x0 * 256 + 128, fy = y0 * 256 + 128; dx = dx * 256 / n; dy = dy * 256 / n; while (n--) { int x = fx >> 8, y = fy >> 8; if ((unsigned)x < W && (unsigned)y < H) { u16 *p = s->px + x * H + y; *p = g_mix(*p, c, t); } fx += dx; fy += dy; } }
static void warp_draw(vctx *c, surf_t *o) { warp_t *s = c->mem; up32(o, s->f[s->cur], NULL, vz_px(c, -0.8f)); int d = vz_px(c, 0.5f); for (int q = 0; q < 2; q++) { int g = (int)((q ? s->mx : 1 - s->mx) * (18 + 10 * c->kick)); if (g > 1) for (int i = 1; i <= 96; i++) mline(o, s->ox[q][i - 1] + d + 8, s->oy[q][i - 1], s->ox[q][i] + d + 8, s->oy[q][i], pk16(cmix(grad(WG, 8, frac(i * (1 / 96.0f) + c->t * 0.031f)), (col){ 1, 1, 1 }, 0.65f)), g); } }

// ============================================================ 2. reaction and diffusion, lit like a relief
#define RW 136
#define RH 80
#define RS 16000
typedef struct { u32 g[(RW + 2) * (RH + 2)], tmp[RH + 2]; u32 look[RW * (RH + 1)]; u16 pal[32 * 128]; int seed, hx, hy, hr; f32 hole, kick, mid; } rd_t; // cell = u | v << 16
static const u32 RP[5][5] = { { 0x07141F, 0x0C3A4C, 0xE2654A, 0xFFB38A, 0xFFF0DC }, { 0x120A22, 0x3A1C5C, 0x20A39E, 0x9BE8C8, 0xF7FFE8 }, { 0x1A0B0B, 0x5A1A28, 0xE0A030, 0xFFDC8C, 0xFFFBE8 }, { 0x06121C, 0x14385E, 0x7C8FE8, 0xE4B8F2, 0xFFF2FA }, { 0x0E1409, 0x2B4420, 0xD9C75B, 0xF29AA0, 0xFFF4E4 } };
static void rd_drop(rd_t *s, int cx, int cy, int r, u32 v) { for (int x = cx - r; x <= cx + r; x++) for (int y = cy - r; y <= cy + r; y++) if (x > 0 && x <= RW && y > 0 && y <= RH && (x - cx) * (x - cx) + (y - cy) * (y - cy) <= r * r) s->g[x * (RH + 2) + y] = v; }
static void rd_init(vctx *c) { rd_t *s = c->mem; for (int i = 0; i < 32 * 128; i++) s->pal[i] = pk16(hexc(RP[0][0])); for (int i = 0; i < (RW + 2) * (RH + 2); i++) s->g[i] = RS;
  f32 r = 3, a = 0; for (int i = 0; i < 1100 && r < 84; i++) { if (hash((u32)(i / 9) * 5 + 1) < 0.8f && i % 9 < 7) rd_drop(s, 68 + (int)(mx_cos(a) * r + 0.5f), 40 + (int)(mx_sin(a) * r + 0.5f), 1, RS / 2 | (RS / 3) << 16); f32 d = 0.24f / r; a += d; r += d * 8.6f; } } // starts as one great broken spiral
static void rd_step(vctx *c) {
  rd_t *s = c->mem; const int N = RH + 2; f32 t = c->t, sb = clk(c);
  if (c->on_beat && c->kick > 0.3f) { s->seed++; f32 a = s->seed * 0.381966f, r = 12 + 26 * hash((u32)s->seed); rd_drop(s, 68 + (int)(mx_cos(a) * r * 1.7f), 40 + (int)(mx_sin(a) * r), 3 + (int)(c->bass * 1.5f), RS / 2 | (RS / 3) << 16); }
  if (c->on_bar && ((int)(c->beat * 0.25f) & 1)) { s->hx = 14 + (int)rnd(c, 108); s->hy = 12 + (int)rnd(c, 56); s->hr = 9 + (int)rnd(c, 8); s->hole = 1; }
  if (s->hole > 0) { int R = (int)s->hole; for (int x = s->hx - R; x <= s->hx + R; x++) for (int y = s->hy - R; y <= s->hy + R; y++) if (x > 0 && x <= RW && y > 0 && y <= RH && (x - s->hx) * (x - s->hx) + (y - s->hy) * (y - s->hy) <= R * R) { u32 *p = &s->g[x * (RH + 2) + y], v = *p >> 16; *p = (*p & 0xFFFF) | (v - (v >> 4)) << 16; } s->hole += c->dt * 7; if (s->hole > s->hr) { s->hole = 0; rd_drop(s, s->hx, s->hy, 2, RS / 2 | (RS / 3) << 16); } } // a clearing melts open from its centre and the coral grows into it again
  // the climate drifts between corals, labyrinths and dividing cells, and differs across the picture
  int it = c->n3ds ? 7 : 3;
  for (int n = 0; n < it; n++) {
    memcpy(s->g, s->g + N, (size_t)N * 4); memcpy(s->g + (RW + 1) * N, s->g + RW * N, (size_t)N * 4); memcpy(s->tmp, s->g, (size_t)N * 4);
    for (int x = 1; x <= RW; x++) { u32 *p = s->g + x * N; p[0] = p[1]; p[N - 1] = p[N - 2]; f32 q = 0.5f + 0.5f * mx_sin(x * 0.0045f + t * 0.007f); int F = (int)(lerp(0.0300f, 0.0560f, q) * 65536), K = (int)((lerp(0.0300f, 0.0560f, q) + lerp(0.0585f, 0.0620f, q) + 0.0022f * mx_sin(t * 0.019f + x * 0.0031f)) * 65536); u32 below = p[0];
      for (int y = 1; y <= RH; y++) { u32 m = p[y], sum = below + p[y + 1] + p[y + N] + s->tmp[y]; below = m; s->tmp[y] = m; int u = (int)(m & 0xFFFF), v = (int)(m >> 16), au = (int)(sum & 0xFFFF) - 4 * u, av = (int)(sum >> 16) - 4 * v; int r = (u * v >> 14) * v >> 14; r += r >> 5;
        u += (au * 7 >> 6) - r + ((F * (RS - u) + 32768) >> 16); v += ((av * 7 + 64) >> 7) + r - ((K * v + 32768) >> 16); u = u < 0 ? 0 : u > RS ? RS : u; v = v < 0 ? 0 : v > RS ? RS : v; p[y] = (u32)u | (u32)v << 16; } } }
  for (int x = 0; x < RW; x++) { const u32 *p = s->g + (x + 1) * N + 1; u32 *o = s->look + x * (RH + 1); for (int y = 0; y < RH; y++) { int v = (int)(p[y] >> 16) * 9 >> 8, q = RS - (int)(p[y] & 0xFFFF), e = 31 - __builtin_clz((u32)q | 32), u = (((e << 3) | (q >> (e - 3) & 7)) - 40) * 5 >> 2 /* logarithm of the missing food = distance to the coral */, l = ((int)(p[y + N] >> 16) - (int)(p[y - N] >> 16) + (int)(p[y - 1] >> 16) - (int)(p[y + 1] >> 16)); l = 124 - (l >> 5); o[y] = (u32)(v > 250 ? 250 : v < u ? (u > 74 ? 74 : u) : v) | (u32)(l < 36 ? 36 : l > 211 ? 211 : l) << 16; } o[RH] = o[RH - 1]; }
  f32 ph = sb * (1 / 64.0f); int a = (int)ph % 5, b = (a + 1) % 5; f32 m = smooth((ph - (int)ph) * 4 - 3); col q[5]; for (int i = 0; i < 5; i++) q[i] = cmix(hexc(RP[a][i]), hexc(RP[b][i]), m);
  if (!(c->frame & 3)) { s->kick += (c->kick - s->kick) * 0.4f; s->mid += (c->mid - s->mid) * 0.4f; } // a quarter of the table per picture: change gently
  for (int l = (int)(c->frame & 3); l < 32; l += 4) { f32 li = (l - 15.5f) * (1 / 15.5f), g = 1 + li * 0.62f + s->kick * 0.12f; for (int v = 0; v < 128; v++) { f32 x = v * (1 / 127.0f); col k;
      if (x < 0.30f) { f32 h = x * 3.33f, w = frac(h * 3 + sb * 0.25f) * 2 - 1; w = (w < 0 ? -w : w) * 4.5f - 3.4f; k = cmix(q[0], q[1], h); if (w > 0) k = cmix(k, q[2], sat(w) * h * (0.16f + 0.42f * s->mid)); } // food lines in the water, one step outward per bar
      else k = x < 0.42f ? cmix(cmul(q[1], 0.7f), q[2], (x - 0.30f) * 8.3f) : cmix(q[2], q[3], (x - 0.42f) * 1.72f);
      k = cmul(k, g); if (li > 0.30f) k = cmix(k, q[4], (li - 0.30f) * (x < 0.30f ? 0.35f : 1.15f)); s->pal[l << 7 | v] = pk16(k); } } }
static void rd_draw(vctx *c, surf_t *o) {
  rd_t *s = c->mem; u32 tmp[RH + 1]; int d = vz_px(c, -0.6f); static const u16 w3[3] = { 0, 85, 171 };
  for (int x = 0; x < W; x++) { int X = mx_iclamp(x + 3 - d, 0, 404), i = X / 3; u32 w = w3[X % 3]; const u32 *a = s->look + i * (RH + 1), *b = a + (RH + 1); for (int y = 0; y <= RH; y++) tmp[y] = (((a[y] * (256 - w) + b[y] * w)) >> 8) & 0xFF00FF;
    // a broad light sweeps over the relief once in two bars
    f32 sw = (x - 200) * (1 / 400.0f) - 0.9f * mx_sin(sbeat * (1 / 16.0f)); u32 lf = (u32)(34 * mx_exp2(-sw * sw * 9)) << 16, d0 = lf + (x & 1 ? 0x060003 : 0x020001), d1 = lf + (x & 1 ? 0x010000 : 0x050002), d2 = lf + (x & 1 ? 0x040001 : 0x000003); u16 *p = o->px + x * H; const u16 *pl = s->pal;
#define RL(z) pl[((z) >> 12 & 0xF80) | ((z) >> 1 & 127)]
    for (int y = 0; y < RH; y++, p += 3) { u32 q0 = tmp[y], q1 = tmp[y + 1], e = ((q0 * 171 + q1 * 85) >> 8 & 0xFF00FF) + d1, f = ((q0 * 85 + q1 * 171) >> 8 & 0xFF00FF) + d2; q0 += d0; p[0] = RL(q0); p[1] = RL(e); p[2] = RL(f); } } }

// ============================================================ 3. ink carried by a slow current, on paper
#define NI 2200
typedef struct { u8 a[W * H], b[W * H]; duo_t d; f32 x[NI], y[NI]; u8 life[NI]; f32 vx[27][17], vy[27][17], psi[29][19]; } ink_t;
static const u32 IK[4][3] = { { 0xF3EAD7, 0x1C2F6B, 0xD0402B }, { 0xEFE9DD, 0x0F5B57, 0xC77B12 }, { 0xF4E6DC, 0x3B1E54, 0x1F8A8C }, { 0xECE8DA, 0x222222, 0xB3202E } };
static void ink_pal(ink_t *s, int rows) { f32 ph = sbeat * (1 / 96.0f); int i = (int)ph & 3, j = (i + 1) & 3; f32 m = smooth((ph - (int)ph) * 5 - 4); col q[3]; for (int k = 0; k < 3; k++) q[k] = cmix(hexc(IK[i][k]), hexc(IK[j][k]), m);
  col A = { -mx_log2(q[1].r + 0.02f) * 1.4f, -mx_log2(q[1].g + 0.02f) * 1.4f, -mx_log2(q[1].b + 0.02f) * 1.4f }, B = { -mx_log2(q[2].r + 0.02f) * 1.4f, -mx_log2(q[2].g + 0.02f) * 1.4f, -mx_log2(q[2].b + 0.02f) * 1.4f }; duo_pal(&s->d, q[0], &A, &B, true, rows); }
static void ink_spawn(vctx *c, ink_t *s, int i) { int g = i % 11; f32 t = sbeat * (1 / 16.0f), k = mx_floor(t) + g; f32 cx = 10 + 380 * hash((u32)(k * 13 + g)), cy = 15 + 210 * hash((u32)(k * 29 + g * 7)); f32 a = mx_randf(&c->rng), r = 6 + 26 * hash((u32)k + 5u) + 3 * mx_randf(&c->rng); s->x[i] = mx_clamp(cx + mx_cos(a) * r, 1, W - 2); s->y[i] = mx_clamp(cy + mx_sin(a) * r, 1, H - 2); s->life[i] = (u8)(90 + rnd(c, 160)); }
static void ink_flow(vctx *c, ink_t *s) { f32 t = c->t * 0.02f, e = 1 + 0.4f * c->energy;
  for (int i = 0; i < 29; i++) for (int j = 0; j < 19; j++) { f32 x = i * 0.055f, y = j * 0.055f; s->psi[i][j] = e * (22 * mx_sin(x * 1.1f + 0.35f * mx_sin(y * 1.3f + t) + t * 0.7f) + 17 * mx_sin(y * 1.7f - x * 0.6f - t * 1.1f + 0.3f * mx_sin(x * 2 - t)) + 7 * mx_sin(x * 2.9f + y * 2.3f + t * 1.9f)); }
  for (int i = 0; i < 27; i++) for (int j = 0; j < 17; j++) { s->vx[i][j] = (s->psi[i + 1][j + 2] - s->psi[i + 1][j]) * 0.09f; s->vy[i][j] = -(s->psi[i + 2][j + 1] - s->psi[i][j + 1]) * 0.09f; } }
static void ink_move(vctx *c, ink_t *s) { f32 sp = 0.75f + 0.5f * c->bass + 1.1f * c->kick; int amt = 20 + (int)(14 * c->level);
  for (int i = 0; i < NI; i++) { f32 x = s->x[i] * (1 / 16.0f), y = s->y[i] * (1 / 16.0f); int a = (int)x, b = (int)y; x -= a; y -= b; const f32 *p = &s->vx[a][b], *q = &s->vy[a][b]; f32 u0 = p[0] + (p[1] - p[0]) * y, u1 = p[17] + (p[18] - p[17]) * y, v0 = q[0] + (q[1] - q[0]) * y, v1 = q[17] + (q[18] - q[17]) * y;
    f32 nx = s->x[i] + (u0 + (u1 - u0) * x) * sp, ny = s->y[i] + (v0 + (v1 - v0) * x) * sp; if (!--s->life[i] || nx < 0 || nx >= W || ny < 0 || ny >= H - 1) { ink_spawn(c, s, i); continue; } s->x[i] = nx; s->y[i] = ny; int iy = (int)ny, w = (int)((ny - iy) * 16); u8 *l = (i % 11 < 6 ? s->a : s->b) + (int)nx * H + iy; dep(l, amt * (16 - w) >> 4); dep(l + 1, amt * w >> 4); } }
static void ink_init(vctx *c) { ink_t *s = c->mem; duo_init(c, &s->d, 7); ink_pal(s, 64); for (int i = 0; i < NI; i++) { ink_spawn(c, s, i); s->life[i] = (u8)(1 + rnd(c, 250)); } ink_flow(c, s); for (int i = 0; i < 60; i++) ink_move(c, s); }
static void ink_step(vctx *c) { ink_t *s = c->mem; int p = (int)(c->frame % 10); clk(c); fade8(s->a, p, 10, 4); fade8(s->b, (p + 5) % 10, 10, 4); ink_flow(c, s); ink_move(c, s); if (c->n3ds) ink_move(c, s); ink_pal(s, 2);
  if (c->on_bar) { u8 *l = (int)(c->beat * 0.25f) & 1 ? s->a : s->b; int cx = 50 + (int)rnd(c, 300), cy = 40 + (int)rnd(c, 160); for (int i = 0; i < 700; i++) { f32 a = mx_randf(&c->rng), r = mx_sqrt(0.5f + 0.5f * mx_randf(&c->rng)); r = 24 * r * r * r; int x = cx + (int)(mx_cos(a) * r), y = cy + (int)(mx_sin(a) * r); dep(l + mx_iclamp(x, 0, W - 1) * H + mx_iclamp(y, 0, H - 1), 90); } } }
static void ink_draw(vctx *c, surf_t *o) { ink_t *s = c->mem; duo_draw(o, &s->d, s->a, s->b, vz_px(c, -0.7f), vz_px(c, 0.5f)); }

// ============================================================ 4. strange attractor, drawn as light on two depths
typedef struct { u8 a[W * H], b[W * H]; duo_t d; i16 sn[1024]; int x, y; } att_t;
// parameter sets chosen by a search: every straight path from one to the next stays chaotic and fills the picture
static const f32 AP[8][4] = { { -1.58f, 2.09f, -1.58f, -0.88f }, { -1.80f, 1.49f, -0.70f, -1.05f }, { -1.86f, 1.78f, 1.07f, -1.56f }, { -1.73f, 1.86f, 1.25f, 1.12f }, { -2.02f, 1.80f, -1.64f, 0.72f }, { -1.33f, 2.07f, -0.48f, 1.58f }, { -1.92f, 1.43f, 1.60f, 1.15f }, { -1.70f, 1.88f, 0.52f, 1.04f } };
static const u32 AC[4][2] = { { 0x3A7BFF, 0xFF8A3A }, { 0x21C7A8, 0xFF4F8A }, { 0x8A4BFF, 0xFFC04A }, { 0xFF3A50, 0x4AC8FF } };
static void att_pal(att_t *s, int rows) { f32 ph = sbeat * (1 / 64.0f); int i = (int)ph & 3, j = (i + 1) & 3; f32 m = smooth((ph - (int)ph) * 4 - 3); col A = cmix(hexc(AC[i][0]), hexc(AC[j][0]), m), B = cmix(hexc(AC[i][1]), hexc(AC[j][1]), m); f32 k = 2.6f; A = (col){ A.r * A.r * k + 0.26f, A.g * A.g * k + 0.26f, A.b * A.b * k + 0.26f }; B = (col){ B.r * B.r * k + 0.26f, B.g * B.g * k + 0.26f, B.b * B.b * k + 0.26f }; duo_pal(&s->d, (col){ 0.018f, 0.016f, 0.045f }, &A, &B, false, rows); }
static void att_init(vctx *c) { att_t *s = c->mem; duo_init(c, &s->d, 4); att_pal(s, 64); for (int i = 0; i < 1024; i++) s->sn[i] = (i16)(mx_sin(i * (1 / 1024.0f)) * 4096); s->x = 400; s->y = 300; }
static void att_step(vctx *c) {
  att_t *s = c->mem; f32 sb = clk(c); { int p = (int)(c->frame & 3); fade8(s->a, p, 4, 4); fade8(s->b, p ^ 2, 4, 4); } att_pal(s, 2);
  f32 ph = sb * (1 / 32.0f), m = smooth((ph - mx_floor(ph)) * 1.35f - 0.35f); int i = (int)ph & 7, j = (i + 1) & 7; f32 P[4]; for (int k = 0; k < 4; k++) P[k] = lerp(AP[i][k], AP[j][k], m) + 0.035f * mx_sin(c->t * 0.05f + k * 0.27f); P[0] += 0.03f * c->kick; P[2] += 0.02f * c->mid;
  // x in 4096ths; angle in 1024ths of a turn = x * a * 1024 / (2 pi) / 4096
  const f32 q = 1024 / 6.2831853f / 4096 * 65536; int a = (int)(P[0] * q), b = (int)(P[1] * q), C = (int)(P[2] * 4096), D = (int)(P[3] * 4096), x = s->x, y = s->y, z; const i16 *S = s->sn;
  f32 r = 0.07f * mx_sin(c->t * 0.013f), e = 1 + 0.05f * c->bass; int cr = (int)(mx_cos(r) * 4096), sr = (int)(mx_sin(r) * 4096), sx = (int)(16 * 160 * e / (1 + (P[2] < 0 ? -P[2] : P[2]))), sy = (int)(16 * 112 * e / (1 + (P[3] < 0 ? -P[3] : P[3])));
#define SN(v) S[((v) >> 16) & 1023]
  // short orbits from random starts: the transients draw veils around the attractor, and periodic windows never empty the picture
  int n = c->n3ds ? 420 : 200; u32 nz = c->rng; while (n--) { x = (int)(mx_rand(&c->rng) >> 19) - 4096; y = (int)(mx_rand(&c->rng) >> 19) - 4096; for (int k = -3; k < 36; k++) { nz = nz * 1664525u + 1013904223u; int nx = SN(a * y) + (C * SN(a * x + (256 << 16)) >> 12) + (int)(nz >> 28), ny = SN(b * x) + (D * SN(b * y + (256 << 16)) >> 12) + (int)(nz >> 24 & 15); z = x; x = nx; y = ny; if (k < 0) continue;
      int X = (x * cr + z * sr) >> 12, Z = (z * cr - x * sr) >> 12, px = 200 + (X * sx >> 16), py = 120 + (y * sy >> 16); if ((unsigned)px < W && (unsigned)py < H) { u8 *l = (Z + ((int)(nz >> 12 & 4095) - 2048) > 0 ? s->a : s->b) + px * H + py; if (*l > 170 && px > 8 && px < W - 9 && py > 8 && py < H - 9) l += ((int)(nz >> 8 & 15) + (int)(nz >> 16 & 3) - 9) * H + (int)(nz >> 20 & 15) - 7; dep(l, 15); } } } // full pixels spill into a glow
  s->x = x; s->y = y; }
static void att_draw(vctx *c, surf_t *o) { att_t *s = c->mem; duo_draw(o, &s->d, s->b, s->a, vz_px(c, -0.9f), vz_px(c, 0.6f)); }

// ============================================================ 5. a shaft of ribs and traceried windows, full resolution
#define TW 272
#define TH 176
typedef struct { u32 tab[TW * TH] /*one quadrant: depth 12 bit | angle 14 | light level 6*/; u16 cv[W * H], pal[64 * 256]; u8 tex[128 * 64] /*half a bay, the other half is its mirror image*/, id[64]; u8 sh[W]; f32 z, tw; } tun_t;
static const u32 TC[4][4] = { { 0x101A48, 0x3BD0FF, 0xFF5E9A, 0xFFE8B0 }, { 0x2A1026, 0xFF9B3A, 0xFF3F5E, 0xFFE27A }, { 0x08302C, 0x5BF0B0, 0xE8F06A, 0xB8FFF0 }, { 0x1E1048, 0xA06BFF, 0x4AA8FF, 0xFFC8F0 } };
static f32 arch(f32 x, f32 y, f32 hw, f32 c, f32 y0, f32 sill) { f32 e = y < y0 ? x - hw : mx_sqrt((x + c) * (x + c) + (y - y0) * (y - y0)) - hw - c, b = sill - y; return e > b ? e : b; } // pointed arch: distance outside its edge
static void tun_init(vctx *c) { tun_t *s = c->mem;
  for (int x = 0; x < TW; x++) for (int y = 0; y < TH; y++) { f32 dx = x + 0.5f, dy = y + 0.5f, r = mx_sqrt(dx * dx + dy * dy), d = 6000 * 16 / (r + 6); int a = mx_iclamp((int)(mx_atan2(dy, dx) * 65536), 0, 16383), l = (int)(r * (1 / 3.2f) + ((x ^ y) & 1) * 0.5f + (y & 1) * 0.25f); s->tab[x * TH + y] = (u32)(d > 4095 ? 4095 : (int)d) << 20 | (u32)a << 6 | (u32)(l > 63 ? 63 : l); }
  // shades 0..31 stone; 128 + 32 + (0..7) glass
  for (int v = 0; v < 128; v++) for (int u = 0; u < 64; u++) { f32 n = hash((u32)(u * 131 + v * 7)), x = 63.5f - u, y = v - 63.5f, ay = y < 0 ? -y : y, m; int g = -1; f32 rib = (x - 52) * (1 / 11.5f), hoop = (ay - 57) * (1 / 6.5f), e = arch(x, y, 36, 22, 2, -48), sx = x - 18, e2 = arch(sx < 0 ? -sx : sx, y, 14.5f, 10, -8, -45), q = mx_sqrt(x * x + (y - 27) * (y - 27)) - 14;
    if (rib > 0 || hoop > 0) { f32 h = rib > hoop ? rib : hoop; m = 9 + 21 * h * (h > 0.55f && h < 0.68f ? 0.6f : 1); }
    else if (e < 0) { if (e2 < 0 || q < 0) { f32 in = e2 < 0 ? -e2 : -q; int p1 = (int)(x + y + 256) % 13, p2 = (int)(x - y + 256) % 13; if (in < 1.4f) m = 15; else if (p1 == 0 || p2 == 0) m = 1; else { m = 0; g = mx_iclamp((int)(2 + in * 0.34f + n * 2), 0, 7); } } else m = 12 + y * 0.06f + (e > -3 ? 4 : 0); }
    else if (e < 6) m = e < 2 ? 24 : e < 3.4f ? 7 : 16; else { int row = v >> 4; m = (v & 15) == 0 || ((u + (row & 1) * 16) & 31) == 0 ? 2 : 5 + n * 2 + 3 * hash((u32)(row * 17 + (u + (row & 1) * 16) / 32)); }
    s->tex[v << 6 | u] = (u8)(g >= 0 ? 160 + g : mx_iclamp((int)m, 0, 31)); }
  for (int i = 0; i < 64; i++) s->id[i] = (u8)((((i >> 3) * 5 + (i & 7) * 3) & 15) << 3); }
static inline __attribute__((always_inline)) void tun_run(u16 *o, const u32 *p, int dp, int n, u32 base, bool minus, int tw, int zz, const tun_t *s) { const u8 *tex = s->tex; // two pixels share light and window; the 6 light bits below the angle do no harm
#define UV(k) int d = (int)((k) >> 20), v = d + zz; u32 q = (k) & 0xFFFFF, a = (u32)(d * tw) + base; a = minus ? a - q : a + q; u32 u = a >> 12; if (u & 64) u = ~u; u32 m = tex[(u32)(v & 254) << 5 | (u & 63)]
  for (u16 *e = o + (n & ~1); o < e; o += 2) { u32 k = p[0], l = p[dp], g; p += 2 * dp; const u16 *pal = s->pal + ((k & 63) << 8); { UV(k); g = s->id[(v >> 5 & 56) | (a >> 19 & 7)]; if (m & 128) m = m - 128 + g; o[0] = pal[m]; } { UV(l); if (m & 128) m = m - 128 + g; o[1] = pal[m]; } }
  if (n & 1) { UV(p[0]); if (m & 128) m = m - 128 + s->id[(v >> 5 & 56) | (a >> 19 & 7)]; *o = s->pal[(p[0] & 63) << 8 | m]; } }
#undef UV
static void tun_step(vctx *c) {
  tun_t *s = c->mem; f32 t = c->t, sb = clk(c); s->z += c->dt * (18 + 26 * c->energy + 70 * c->kick); if (s->z > 4096) s->z -= 4096; s->tw = 0.9f * mx_sin(t * 0.017f) + 0.5f * mx_sin(t * 0.041f); int cx = 200 + (int)(60 * mx_sin(t * 0.031f)), cy = 120 + (int)(40 * mx_sin(t * 0.043f + 0.2f));
  f32 ph = sb * (1 / 64.0f); int i = (int)ph & 3, j = (i + 1) & 3; f32 m = smooth((ph - (int)ph) * 4 - 3); col q[4]; for (int k = 0; k < 4; k++) q[k] = cmix(hexc(TC[i][k]), hexc(TC[j][k]), m);
  u32 mat[160]; for (int k = 0; k < 32; k++) { f32 v = k * (1 / 31.0f); mat[k] = pk32(cmix(cmul(q[0], 0.35f + 2.3f * v), cmix(q[1], q[3], 0.5f), v * v * 0.7f)); }
  int step = (int)(c->beat * 2); for (int w = 0; w < 16; w++) { f32 e = c->band[w * 2], hit = ((step * 7 + w * 5) & 15) < 4 ? 1 - frac(c->beat * 2) : 0, l = 0.60f + 0.55f * e * e + 0.6f * hit; int hue = w * 5 & 3; col g = hue == 0 ? q[1] : hue == 1 ? q[2] : hue == 2 ? cmix(q[2], q[0], 0.35f) : cmul(cmix(q[3], q[2], 0.35f), 0.95f); for (int k = 0; k < 8; k++) mat[32 + w * 8 + k] = pk32(cmix(cmul(g, l * (0.55f + k * 0.08f)), q[3], sat(l - 0.7f) * k * 0.10f)); }
  // colour of every material at every distance: haze takes the contrast first, then the light at the end of the shaft takes over; a pulse runs along it on each beat
  col av = cmix(cmul(q[0], 1.2f), q[2], 0.16f); for (int k = 0; k < 64; k++) { f32 r = k * 1.6f, f = 0.06f + 0.94f * smooth((r - 5) * (1 / 62.0f)), ct = 0.35f + 0.65f * smooth((r - 6) * (1 / 27.0f)), core = mx_exp2(-r * r * 0.0075f), halo = mx_exp2(-r * 0.055f), w = (r - 108 * (1 - c->phase)) * 0.10f, pu = mx_exp2(-w * w) * (0.10f + 0.5f * c->bass) * sat(r * 0.03f);
    col gl = cmix(cmul(cmix(q[2], q[1], 0.25f), halo * (0.62f + 0.2f * c->kick)), cmix(q[3], (col){ 1, 1, 1 }, 0.4f), sat(core * (0.95f + 0.2f * c->kick))); f32 p4 = pu * 0.4f, fa = f * (1 - ct); gl.r += q[1].r * p4 + av.r * fa; gl.g += q[1].g * p4 + av.g * fa; gl.b += q[1].b * p4 + av.b * fa; f32 top = gl.r > gl.g ? gl.r : gl.g; if (gl.b > top) top = gl.b;
    u32 fl = (u32)mx_iclamp((int)(256 * (f * ct < 1 - top ? f * ct : 1 - top)), 0, 256), g0 = pk32(gl); u16 *o = s->pal + (k << 8); for (int n = 0; n < 160; n++) { u32 a = mat[n]; o[n] = to16((((a & 0xFF00FF) * fl >> 8) & 0xFF00FF) + (((a & 0xFF00) * fl >> 8) & 0xFF00) + g0); } }
  int tw = (int)(s->tw * 128) * 4, zz = (int)(s->z * 16); u32 rot = (u32)(frac(t * 0.011f) * 65536) << 6, half = 32768u << 6;
  for (int x = 0; x < W; x++) { int X = x - cx; bool neg = X < 0; if (neg) X = -1 - X; s->sh[x] = (u8)(X > 127 ? 0 : 127 - X); const u32 *p = s->tab + X * TH; u16 *o = s->cv + x * H;
    if (neg) { tun_run(o, p + cy - 1, -1, cy, rot + half, false, tw, zz, s); tun_run(o + cy, p, 1, H - cy, rot + half, true, tw, zz, s); } else { tun_run(o, p + cy - 1, -1, cy, rot, true, tw, zz, s); tun_run(o + cy, p, 1, H - cy, rot, false, tw, zz, s); } } }
static void tun_draw(vctx *c, surf_t *o) { tun_t *s = c->mem; int d = vz_px(c, -1.0f); for (int x = 0; x < W; x++) memcpy(o->px + x * H, s->cv + mx_iclamp(x - d * s->sh[x] / 127, 0, W - 1) * H, H * 2); }

// ============================================================ 6. rose window: a living Voronoi diagram in lead and glass
#define NS 73
typedef struct { u16 cv[W * H]; u8 own[4][H + 4]; u8 grain[1024]; f32 sx[NS], sy[NS]; u8 ring[NS], ord[NS]; f32 lum[NS]; u16 pal[NS][32]; struct { f32 x, y, v, z; } mote[36]; } rose_t;
static const u32 GC[4][6] = { { 0x1B49C8, 0xC81E32, 0xF0B428, 0x1C8F6A, 0x6B2BB0, 0x36A8E0 }, { 0xE0562A, 0xF2C14E, 0x8C1C3C, 0x2C6E8F, 0xF08A5D, 0x46307A }, { 0x0E7C7B, 0x3FD0B0, 0x1D3FA0, 0xE8E27A, 0x7A2A8C, 0xD8436A }, { 0x3A5BD0, 0xA8C8F0, 0x7A3FC0, 0xF0D8A0, 0x2A2F7C, 0xE86A9A } };
static void rose_init(vctx *c) { rose_t *s = c->mem; int n = 0; static const u8 cnt[6] = { 1, 8, 12, 16, 16, 20 }; for (int r = 0; r < 6; r++) for (int i = 0; i < cnt[r]; i++) s->ring[n++] = (u8)r; f32 v = 0; for (int i = 0; i < 1024; i++) { v = v * 0.86f + mx_randf(&c->rng) * 0.9f; s->grain[i] = (u8)mx_iclamp((int)(4 + v * 1.6f), 0, 8); } for (int i = 0; i < NS; i++) s->ord[i] = (u8)i; for (int i = 0; i < 36; i++) { s->mote[i].x = (f32)rnd(c, W); s->mote[i].y = (f32)rnd(c, H); s->mote[i].v = 3 + (f32)rnd(c, 9); s->mote[i].z = 0.3f + hash((u32)i) * 0.7f; } }
static void rose_step(vctx *c) {
  rose_t *s = c->mem; f32 t = c->t, sb = clk(c); static const f32 rad[6] = { 0, 34, 66, 100, 146, 205 }; f32 loose = 0.5f - 0.5f * mx_cos(sb * (1 / 96.0f)); loose = 0.04f + 0.96f * loose * loose; int k = 0, cnt = 0;
  f32 ph = sb * (1 / 64.0f); int a = (int)ph & 3, b = (a + 1) & 3; f32 m = smooth((ph - (int)ph) * 4 - 3), sunx = 200 + 150 * mx_sin(t * 0.013f), suny = 90 + 60 * mx_sin(t * 0.019f);
  for (int i = 0; i < NS; i++) { int r = s->ring[i]; if (i && s->ring[i - 1] != r) k = 0; cnt = r == 0 ? 1 : r == 1 ? 8 : r == 2 ? 12 : r < 5 ? 16 : 20; f32 an = (k + (r & 1) * 0.5f) / cnt + t * 0.0035f * (r & 1 ? 1 : -1) * (0.3f + loose), h1 = hash((u32)i * 3 + 1), h2 = hash((u32)i * 3 + 2), lo = loose * (0.10f + 0.13f * r) /* the heart stays whole */, R = rad[r] * (1 + 0.02f * mx_sin(t * 0.1f + r * 0.2f)) + 3.5f * c->kick * (r == 1 || r == 2);
    s->sx[i] = 200 + mx_cos(an) * R * (r > 3 ? 1.1f : 1) + lo * 28 * mx_sin(t * (0.02f + 0.03f * h1) + h2); s->sy[i] = 120 + mx_sin(an) * R + lo * 24 * mx_sin(t * (0.02f + 0.03f * h2) + h1);
    // light: a wave runs outward on every beat, the bands light their own panes, the sun wanders
    f32 w = c->phase * 7 - r, wave = w > 0 && w < 3 ? (1 - w * 0.33f) * (w < 0.3f ? w * 3.3f : 1) : 0, dx = s->sx[i] - sunx, dy = s->sy[i] - suny, sun = mx_exp2(-(dx * dx + dy * dy) * (1 / 14000.0f)), tgt = 0.40f + 0.42f * sun + 0.34f * c->band[(i * 7 + r) & 31] + 0.36f * wave * (0.35f + 0.65f * c->bass); s->lum[i] += (tgt - s->lum[i]) * 0.35f;
    int q = r == 0 ? 2 : r == 5 ? (k % 3 ? 4 : 0) : (k * (r == 3 ? 3 : 1) + r) % (r & 1 ? 2 : 3) + (r == 2 ? 1 : r == 4 ? 3 : 0); q %= 6; col g = cmix(hexc(GC[a][q]), hexc(GC[b][q]), m); f32 l = s->lum[i];
    for (int j = 0; j < 32; j++) { f32 z = l * (0.45f + j * 0.027f); col o = cmul(g, z * 1.15f); if (z > 0.62f) o = cmix(o, (col){ 1, 0.97f, 0.86f }, (z - 0.62f) * 0.95f); s->pal[i][j] = pk16(o); } k++; }
  for (int i = 1; i < NS; i++) { u8 o = s->ord[i]; int j = i; while (j && s->sy[s->ord[j - 1]] < s->sy[o]) { s->ord[j] = s->ord[j - 1]; j--; } s->ord[j] = o; } // by memory row = descending y
  // each column: lower envelope of parabolas = exact cells as vertical runs
  f32 my[NS]; for (int i = 0; i < NS; i++) my[i] = 239 - s->sy[s->ord[i]];
  for (int x = -1; x <= W; x++) { u8 st[NS]; f32 sg[NS + 1], hh[NS]; int n = 0; f32 px[NS];
    for (int i = 0; i < NS; i++) { f32 dx = x - s->sx[s->ord[i]], h = dx * dx + my[i] * my[i], z = -1; while (n) { int p = st[n - 1]; f32 dy = my[i] - my[p]; if (dy < 0.01f) { if (h < hh[n - 1]) { n--; continue; } z = 1e9f; break; } z = (h - hh[n - 1]) / (2 * dy); if (z <= sg[n - 1]) n--; else break; } if (z > 239) continue; if (!n) z = -1; st[n] = (u8)i; sg[n] = z; hh[n] = h; px[n] = dx; n++; }
    u8 *w = s->own[(x + 4) & 3]; int y = 0; u16 *o = x >= 0 && x < W ? s->cv + x * H : NULL; const u8 *g = s->grain + ((x * 5) & 511);
    for (int i = 0; i < n; i++) { int e = i + 1 < n ? mx_iclamp((int)sg[i + 1] + 1, 0, H) : H, id = s->ord[st[i]]; if (y >= e) continue; memset(w + 2 + y, id, (size_t)(e - y)); if (o) { const u16 *pal = s->pal[id]; const u8 *gg = g + (id * 37 & 255); int Y = (int)my[st[i]], dy = y - Y, d2 = mx_iclamp((int)(px[i] * px[i]) + dy * dy, 0, 1 << 20); for (; y < e; y++, dy++) { int q = 25 - (d2 >> 6) + gg[y] - 4; if (q < 4) q = 4; o[y] = pal[q > 31 ? 31 : q]; d2 += 2 * dy + 1; } } y = e; }
    w[0] = w[1] = w[2]; w[H + 2] = w[H + 3] = w[H + 1];
    if (x >= 1) { u16 *p = s->cv + (x - 1) * H; const u8 *l = s->own[(x + 2) & 3] + 2, *q = s->own[(x + 3) & 3] + 2, *r = w + 2; for (int j = 0; j < H; j += 4) { u32 e0, e1, e2, e3; __builtin_memcpy(&e0, l + j, 4); __builtin_memcpy(&e1, r + j, 4); __builtin_memcpy(&e2, q + j - 1, 4); __builtin_memcpy(&e3, q + j + 1, 4); u32 e = (e0 ^ e1) | (e2 ^ e3); if (e) for (int i = j; i < j + 4; i++, e >>= 8) if (e & 255) p[i] = q[i] != l[i] || q[i] != q[i + 1] ? RGB(34, 32, 40) : RGB(10, 10, 16); } } }
  for (int i = 0; i < 36; i++) { s->mote[i].y -= s->mote[i].v * c->dt * (0.6f + c->mid); s->mote[i].x += mx_sin(t * 0.1f + i * 0.1f) * 0.25f; if (s->mote[i].y < 0) s->mote[i].y += H; if (s->mote[i].x < 0) s->mote[i].x += W; if (s->mote[i].x >= W) s->mote[i].x -= W; } }
static void rose_draw(vctx *c, surf_t *o) { rose_t *s = c->mem; int d = vz_px(c, -0.5f); for (int x = 0; x < W; x++) memcpy(o->px + x * H, s->cv + mir(x - d) * H, H * 2);
  for (int i = 0; i < 36; i++) { int x = (int)s->mote[i].x + vz_px(c, s->mote[i].z), y = (int)s->mote[i].y; f32 tw = 0.5f + 0.5f * mx_sin(c->t * 0.3f + i * 0.37f); if (x < 0 || x >= W || y < 0 || y >= H) continue; u16 *p = o->px + x * H + H - 1 - y; int g = (int)(8 + 20 * tw * (0.4f + 0.6f * c->high)); *p = g_mix(*p, RGB(255, 245, 215), g); if (s->mote[i].z > 0.6f && x > 0 && x < W - 1 && y > 0 && y < H - 1) { p[1] = g_mix(p[1], 0xFFFF, g / 2); p[-1] = g_mix(p[-1], 0xFFFF, g / 2); p[H] = g_mix(p[H], 0xFFFF, g / 2); p[-H] = g_mix(p[-H], 0xFFFF, g / 2); } } }

// ============================================================ 7. kaleidoscope with three mirrors
typedef struct { u16 tab[2][208 * 120]; int build, geo, show; u16 tex[128 * 64]; i8 sn[256]; } kal_t;
static const u32 KC[4][6] = { { 0x0A0F2C, 0x1C4E9A, 0x37C5C0, 0xF6E7B4, 0xF2743C, 0xA81E4E }, { 0x160A1E, 0x6A1B5A, 0xE8437A, 0xFFC27A, 0xFFF3D0, 0x2C8C99 }, { 0x06201C, 0x0F6A50, 0x8CD46A, 0xFFF0A8, 0xE8A02C, 0x9A2C1C }, { 0x10102E, 0x4A3FB0, 0x9A8CF0, 0xF8D8F0, 0x5AD8E8, 0xE85A9A } };
static void kal_cols(kal_t *s, int geo, int from, int n) { u16 *t = s->tab[geo & 1]; f32 R = geo % 3 == 0 ? 104 : geo % 3 == 1 ? 78 : 60, k = 104 / R; for (int x = from; x < from + n && x < 208; x++) for (int y = 0; y < 120; y++) { f32 u = x + 0.5f, v = y + 0.5f; if (geo & 1) { f32 q = u; u = v; v = q; }
      for (int it = 0; it < 12; it++) { if (v < 0) v = -v; f32 d = u * 0.5f - v * 0.8660254f; if (d < 0) { u -= 2 * d * 0.5f; v += 2 * d * 0.8660254f; if (v < 0) v = -v; } if (u > R) { u = 2 * R - u; continue; } if (u * 0.5f - v * 0.8660254f >= -0.01f) break; } // walls: v = 0, 30 degrees, u = R
      t[x * 120 + y] = (u16)(mx_iclamp((int)(u * k), 0, 127) << 6 | mx_iclamp((int)(v * k), 0, 63)); } }
static void kal_init(vctx *c) { kal_t *s = c->mem; for (int i = 0; i < 256; i++) s->sn[i] = (i8)(mx_sin(i * (1 / 256.0f)) * 127); kal_cols(s, 0, 0, 208); s->build = 999; (void)c; }
static void kal_step(vctx *c) {
  kal_t *s = c->mem; f32 t = c->t, sb = clk(c); int g = (int)(t * (1 / 34.0f)); if (g != s->geo && s->build >= 208) { s->geo = g; s->build = 0; } if (s->build < 208) { kal_cols(s, s->geo, s->build, 7); s->build += 7; if (s->build >= 208) s->show = s->geo & 1; }
  f32 ph = sb * (1 / 64.0f); int a = (int)ph & 3, b = (a + 1) & 3; f32 m = smooth((ph - (int)ph) * 4 - 3); col q[6]; for (int k = 0; k < 6; k++) q[k] = cmix(hexc(KC[a][k]), hexc(KC[b][k]), m);
  u16 pal[256]; for (int i = 0; i < 256; i++) { f32 v = i * (1 / 256.0f), l = frac(v * 6 + t * 0.12f); int z = (int)(v * 6 + t * 0.12f) % 3; col k = cmix(q[z], q[z == 2 ? 0 : z + 1], l); l = l < 0.5f ? l : 1 - l; if (l < 0.13f) k = cmix(cmix(q[3], q[4], 0.3f), k, smooth(l * 7.7f)); pal[i] = pk16(cmul(k, 0.66f + 0.16f * c->level + 0.13f * c->kick)); }
  int p1 = (int)(t * 11), p2 = (int)(t * 17), p3 = (int)(t * 23 + 30 * c->bass); const i8 *S = s->sn; for (int x = 0; x < 112; x++) { u16 *o = s->tex + x * 64; int e = S[(x * 3 + p1) & 255] * 2, f = x * 2 - p2; for (int y = 0; y < 64; y++) { int v = e + S[(f + y * 5) & 255] + S[((x * x + y * y) / 36 - p3) & 255]; o[y] = pal[((v + 512) >> 2) & 255]; } }
  surf_t T = { s->tex, 128, 64 }; for (int i = 0; i < 13; i++) { f32 h = hash((u32)i * 5 + 3), sp = 0.012f + 0.02f * h, u = 52 + 54 * mx_sin(t * sp + h * 7), v = u * 0.29f + u * 0.31f * mx_sin(t * sp * 1.37f + h * 3), r = 3 + 6 * hash((u32)i * 5 + 4), e = c->band[(i * 5) & 31]; r *= 0.75f + 0.45f * e + (i % 4 == 0 ? 0.35f * c->kick : 0); int X = (int)u, Y = 63 - (int)v, Rr = (int)r; col k = q[2 + i % 4];
    if (i % 3 == 2) { f32 an = t * 0.05f + h; int dx = (int)(mx_cos(an) * r * 2.6f), dy = (int)(mx_sin(an) * r * 2.6f); u16 k0 = pk16(cmul(q[0], 0.7f)), k1 = pk16(cmix(k, q[3], 0.3f + 0.6f * e)); for (int w = -2; w <= 2; w++) g_line(&T, X - dx, Y - dy + w, X + dx, Y + dy + w, w == -2 || w == 2 ? k0 : k1); continue; }
    g_disc(&T, X, Y, Rr + 2, pk16(cmul(q[0], 0.6f))); g_disc(&T, X, Y, Rr + 1, pk16(q[3])); g_disc(&T, X, Y, Rr, pk16(cmul(k, 0.55f))); g_disc(&T, X, Y - Rr / 5, Rr * 3 / 4, pk16(cmul(k, 0.85f + 0.3f * e))); g_disc(&T, X - Rr / 4, Y - Rr / 3, Rr / 3, pk16(cmix(k, (col){ 1, 1, 1 }, 0.55f + 0.4f * e))); } }
static void kal_draw(vctx *c, surf_t *o) { kal_t *s = c->mem; const u16 *tx = s->tex; int d = vz_px(c, 1.0f); for (int x = 0; x < W; x++) { int e = x < 200 ? 200 - x : x - 200, X = x - 200 + d - d * e / 90; if (X < 0) X = -1 - X; if (X > 207) X = 207; const u16 *p = s->tab[X < s->build && s->build < 208 ? s->geo & 1 : s->show] + X * 120; u16 *u = o->px + x * H + 120, *v = u - 1; for (int y = 0; y < 120; y++) { u16 k = tx[p[y]]; *u++ = k; *v-- = k; } } }

// ============================================================ 8. interference of rings and spirals on two planes
typedef struct { u16 dist[W * H]; u8 ang[W * H]; u8 prof[8 * 256], ring[3744]; u16 spir[3744]; u16 pal[256]; f32 x1, y1, x2, y2, p1, p2; int f1, f2, n; } moi_t;
static const u32 MC[4][4] = { { 0xF4EBD8, 0xD8432E, 0x1E3A5C, 0x14121A }, { 0x0B0E1C, 0x39C6D8, 0xF0508C, 0xFFF2D8 }, { 0xF2E6C4, 0x128A78, 0xE88A24, 0x20162C }, { 0x120A20, 0xF0A83C, 0x6A5BF0, 0xFDF4FF } };
static void moi_init(vctx *c) { moi_t *s = c->mem; for (int k = 0; k < 8; k++) for (int i = 0; i < 256; i++) { f32 a = i * (1 / 128.0f) - 1; if (a < 0) a = -a; s->prof[k << 8 | i] = (u8)(sat((a - 0.16f - k * 0.085f) * 6 + 0.5f) * 15.9f); }
  for (int x = 0; x < W; x++) for (int y = 0; y < H; y++) { f32 u = x + 0.5f, v = y + 0.5f; s->dist[x * H + y] = (u16)(mx_sqrt(u * u + v * v) * 64); s->ang[x * H + y] = (u8)mx_iclamp((int)(mx_atan2(v, u) * 1024), 0, 255); } }
static void moi_step(vctx *c) {
  moi_t *s = c->mem; f32 t = c->t, sb = clk(c); s->x1 = 200 + 120 * mx_sin(t * 0.021f); s->y1 = 120 + 60 * mx_sin(t * 0.034f + 0.1f); s->x2 = 200 - 110 * mx_sin(t * 0.017f + 0.05f); s->y2 = 120 + 70 * mx_cos(t * 0.027f);
  s->p1 += c->dt * (90 + 420 * c->kick); s->p2 += c->dt * (60 + 160 * c->mid); if (s->p1 > 65536) s->p1 -= 65536; if (s->p2 > 65536) s->p2 -= 65536;
  f32 w1 = 14 + 3.5f * mx_sin(t * 0.013f), w2 = 13 + 3 * mx_sin(t * 0.019f + 0.3f); s->f1 = (int)(1024 / w1); s->f2 = (int)(1024 / w2); int sec = (int)(sb * (1 / 32.0f)); static const i8 arms[6] = { 0, 4, -6, 8, 2, -12 }; s->n = arms[sec % 6];
  // line widths swell along the radius, and a ripple runs outward on every beat; both layers become tables over the distance (1/8 pixel)
  int p1 = 65536 - (int)s->p1, p2 = (int)s->p2; for (int i = 0; i < 468; i++) { f32 w = (i - 460 * c->phase) * (1 / 50.0f), wave = mx_exp2(-w * w) * (0.4f + 0.6f * c->bass) * (1 - 0.6f * c->phase);
    int a = mx_iclamp((int)(3.6f + 2.4f * mx_sin(i * (1 / 210.0f) - t * 0.09f) - 4.5f * wave), 0, 7) << 8, b = mx_iclamp((int)(4.2f + 2.4f * mx_sin(i * (1 / 150.0f) + t * 0.07f) - 2.5f * c->high), 0, 7) << 8; for (int k = i * 8; k < i * 8 + 8; k++) { s->ring[k] = (u8)(s->prof[a | (((k * s->f1 >> 5) + p1) & 255)] << 4); s->spir[k] = (u16)(b | (((k * s->f2 >> 5) + p2) & 255)); } }
  f32 ph = sb * (1 / 64.0f); int i = (int)ph & 3, j = (i + 1) & 3; col q[4]; for (int k = 0; k < 4; k++) q[k] = cmix(hexc(MC[i][k]), hexc(MC[j][k]), smooth((ph - (int)ph) * 256 - 252 - k)); // one ink after the other within a beat q[1] = cmix(q[1], q[3], 0.18f * c->kick);
  for (int a = 0; a < 16; a++) for (int b = 0; b < 16; b++) { f32 u = a * (1 / 15.0f), v = b * (1 / 15.0f); s->pal[a << 4 | b] = pk16(cmix(cmix(q[0], q[1], u), cmix(q[2], q[3], u), v)); } }
static void moi_draw(vctx *c, surf_t *o) {
  moi_t *s = c->mem; int d1 = vz_px(c, -0.9f), d2 = vz_px(c, 0.7f), cx1 = (int)s->x1 + d1, cy1 = (int)s->y1, cx2 = (int)s->x2 + d2, cy2 = (int)s->y2; const u8 *pr = s->prof, *R1 = s->ring; const u16 *pal = s->pal, *R2 = s->spir;
  for (int x = 0; x < W; x++) { int a = x - cx1, b = x - cx2; bool neg = b < 0; if (a < 0) a = -1 - a; if (b < 0) b = -1 - b; if (a >= W) a = W - 1; if (b >= W) b = W - 1; const u16 *A = s->dist + a * H, *B = s->dist + b * H; const u8 *G = s->ang + b * H; u16 *q = o->px + x * H; int y = 0;
    while (y < H) { int e = H; if (y < cy1 && cy1 < e) e = cy1; if (y < cy2 && cy2 < e) e = cy2; int i = y - cy1, di = 1, k = y - cy2, dk = 1; bool up = k < 0; if (i < 0) { i = -1 - i; di = -1; } if (k < 0) { k = -1 - k; dk = -1; } int n = neg != up ? -s->n : s->n, base = neg ? s->n * 128 : 0;
      for (; y < e; y++, i += di, k += dk) { int v = R2[B[k] >> 3]; q[y] = pal[R1[A[i] >> 3] | pr[(v & 0x700) | ((v + base + (G[k] * n >> 2)) & 255)]]; } } } }

// ============================================================ 9. a tree through the seasons
#define NP 70
#define SHORE 203
typedef struct { u16 sky[2][H], wat[2][H - SHORE]; u8 hill[2][W]; struct { f32 x, y, z, v; } p[NP]; f32 grow, leaf, year; u32 seed; f32 wind; } tree_t;
typedef struct { vctx *c; surf_t *o; tree_t *s; f32 grow, leaf, wind, cr, sr; u16 bark[11], lf[4]; int nl; } tdraw;
// spring, summer, autumn, winter: sky top, sky low, far hill, near hill, bark, leaf a, leaf b, moon
static const u32 SN4[4][8] = { { 0x1D2350, 0xF0A8A0, 0x7A5A8C, 0x2C2348, 0x2A1828, 0xFFC4D6, 0xFF7FA6, 0xFFF0D8 }, { 0x0A3A5C, 0xA8E0C8, 0x3A7C80, 0x103C40, 0x1C2018, 0x9ADB5A, 0x2F9A5A, 0xFFFBE0 }, { 0x2A1440, 0xF58A3C, 0x8C3A4C, 0x3A1530, 0x1E0E18, 0xFFC23C, 0xE8482C, 0xFFE0A0 }, { 0x060C24, 0x6A8CC0, 0x34507C, 0xC8D8EC, 0x141826, 0xF4FAFF, 0xB4D0F0, 0xF4F8FF } };
static void tree_init(vctx *c) { tree_t *s = c->mem; s->seed = 77; s->grow = 5; for (int x = 0; x < W; x++) { s->hill[0][x] = (u8)(58 + 11 * mx_sin(x * 0.0031f + 0.2f) + 6 * mx_sin(x * 0.0083f)); f32 e = (x - 168) * (1 / 92.0f); s->hill[1][x] = (u8)(12 + 23 * mx_exp2(-e * e) + 1.6f * mx_sin(x * 0.011f)); /* a mound in a lake */ } for (int i = 0; i < NP; i++) { s->p[i].x = (f32)rnd(c, W); s->p[i].y = -10 - (f32)rnd(c, 200); s->p[i].z = hash((u32)i * 11); s->p[i].v = 14 + 16 * hash((u32)i * 7); } }
static void tree_cols(const tree_t *s, col *q) { int i = (int)s->year & 3, j = (i + 1) & 3; f32 m = smooth((s->year - (int)s->year) * 4 - 3); for (int k = 0; k < 8; k++) q[k] = cmix(hexc(SN4[i][k]), hexc(SN4[j][k]), m); }
static void tree_step(vctx *c) {
  tree_t *s = c->mem; f32 b = c->dt * 2.1f, ph; s->year += b * (1 / 36.0f); if (s->year >= 8) { s->year -= 8; s->seed += 101; s->grow = 2; } ph = s->year - (int)s->year; int se = (int)s->year & 3; if (s->grow < 10) s->grow += b * (0.10f + 0.6f * c->kick);
  f32 full = se == 3 ? 0.5f : 1, tl = ph < 0.35f ? ph * 2.86f * full : ph > 0.8f && se >= 2 ? full * (1 - (ph - 0.8f) * 5) : full; if (se == 1) tl = 1; if (s->grow < 7) tl = 0; s->leaf += (tl - s->leaf) * 0.03f; s->wind += ((0.25f + 0.55f * c->energy + 0.6f * c->bass) - s->wind) * 0.05f;
  col q[8]; tree_cols(s, q); for (int y = 0; y < H; y++) { f32 v = y * (1 / 200.0f); col k = cmix(q[1], q[0], smooth(v)); k = cmul(k, 1 + 0.06f * c->kick * (1 - sat(v))); u32 u = pk32(k); s->sky[0][y] = to16(u + (y & 1 ? 0x060306 : 0)); s->sky[1][y] = to16(u + (y & 1 ? 0x020102 : 0x040204)); }
  for (int y = 0; y < H - SHORE; y++) { f32 v = y * (1.0f / (H - SHORE)); u32 u = pk32(cmul(cmix(q[1], cmix(q[2], q[0], 0.35f), 0.25f + 0.75f * v * v), 0.86f + 0.05f * mx_sin(v * v * 9 + c->t * 0.4f))); s->wat[0][y] = to16(u + (y & 1 ? 0x060306 : 0)); s->wat[1][y] = to16(u + (y & 1 ? 0x020102 : 0x040204)); }
  for (int i = 0; i < NP; i++) { s->p[i].y += s->p[i].v * c->dt * (0.7f + 0.8f * c->high); s->p[i].x += (12 * s->wind + 8 * mx_sin(c->t * 0.2f + i * 0.13f)) * c->dt * 2; if (s->p[i].x >= W) s->p[i].x -= W; if (s->p[i].x < 0) s->p[i].x += W; if (s->p[i].y > 225) { s->p[i].y = 40 + (f32)rnd(c, 90); s->p[i].x = 90 + (f32)rnd(c, 200); } } }
static void limb(surf_t *o, f32 x0, f32 y0, f32 x1, f32 y1, f32 w0, f32 w1, u16 c, u16 hi) { f32 dx = x1 - x0, dy = y1 - y0, ax = dx < 0 ? -dx : dx, ay = dy < 0 ? -dy : dy; if (w0 < 1.2f) { g_line(o, (int)x0, (int)y0, (int)x1, (int)y1, c); return; }
  if (ay >= ax) { int n = (int)ay + 1; f32 q = 1.0f / n, sx = dx * q, sy = dy * q, sw = (w1 - w0) * q; for (; n-- >= 0; x0 += sx, y0 += sy, w0 += sw) { int a = (int)(x0 - w0 * 0.5f), b = (int)(w0 + 0.5f); g_rect(o, a, (int)y0, b < 1 ? 1 : b, 1, c); if (b > 3) g_rect(o, a + b - 1 - b / 5, (int)y0, 1 + b / 5, 1, hi); } } else { int n = (int)ax + 1; f32 q = 1.0f / n, sx = dx * q, sy = dy * q, sw = (w1 - w0) * q; for (; n-- >= 0; x0 += sx, y0 += sy, w0 += sw) { int a = (int)(y0 - w0 * 0.5f), b = (int)(w0 + 0.5f); g_vline(o, (int)x0, a, a + (b < 1 ? 1 : b) - 1, c); } } }
static void grow_branch(tdraw *d, int lv, u32 id, f32 x, f32 y, f32 z, f32 dx, f32 dy, f32 dz, f32 len) {
  f32 g = d->grow - lv; if (g <= 0) return; if (g > 1) g = 1; vctx *c = d->c; f32 L = len * g, nx = x + dx * L, ny = y - dy * L, nz = z + dz * L; static const f32 wid[12] = { 13, 9, 6.4f, 4.6f, 3.3f, 2.4f, 1.8f, 1.2f, 1, 1, 1, 1 }; f32 mat = sat((d->grow - lv) * 0.18f + 0.1f);
  limb(d->o, x + vz_px(c, z * 0.014f), y, nx + vz_px(c, nz * 0.014f), ny, wid[lv] * mat, wid[lv + 1] * mat, d->bark[lv], d->bark[10]);
  if (lv >= 7) { f32 h = hash(id * 7 + 1); if (h < d->leaf * (lv == 9 ? 1 : 0.55f)) { int X = (int)nx + vz_px(c, nz * 0.014f) + (int)(h * 5) - 2, Y = (int)ny; u16 k = d->lf[(id * 5 + (nz > 0)) & 3]; int r = h < d->leaf * 0.6f ? 2 : 1; g_rect(d->o, X - r, Y - r + 1, 2 * r + 1, 2 * r - 1, k); g_vline(d->o, X, Y - r, Y + r, k); } }
  if (lv >= 9) return;
  f32 h1 = hash(id * 3 + d->s->seed), h2 = hash(id * 3 + 1 + d->s->seed), h3 = hash(id * 5 + 2 + d->s->seed), cs = mx_cos(h1), sn = mx_sin(h1), rx = cs * d->cr - sn * d->sr, rz = cs * d->sr + sn * d->cr, sp = 0.42f + 0.28f * h2, sway = d->wind * 0.016f * (lv + 2) * mx_sin(c->t * 0.16f + lv * 0.07f + nx * 0.0012f);
  for (int k = 0; k < 2; k++) { f32 m = k ? -1 : 1, q = sp * (k ? 0.75f + 0.5f * h3 : 1.15f - 0.4f * h3), ex = dx * 0.9f + rx * m * q + sway, ey = dy * 0.9f + 0.03f + (h2 - 0.5f) * 0.25f * m, ez = dz * 0.9f + rz * m * q, r = 1 / mx_sqrt(ex * ex + ey * ey + ez * ez); grow_branch(d, lv + 1, id * 2 + (u32)k, nx, ny, nz, ex * r, ey * r, ez * r, len * (0.70f + 0.18f * (k ? h1 : h3))); } }
static void tree_draw(vctx *c, surf_t *o) {
  tree_t *s = c->mem; col q[8]; tree_cols(s, q); for (int x = 0; x < W; x++) memcpy(o->px + x * H, s->sky[x & 1], H * 2);
  int mx = 288 + (int)(44 * mx_sin(s->year * 0.25f)) + vz_px(c, -1.0f), my = 74 - (int)(14 * mx_sin(s->year * 0.25f + 0.3f)); /* the moon wanders behind the tree within a year */ for (int x = -56; x <= 56; x++) { int X = mx + x; if (X < 0 || X >= W) continue; u16 *p = o->px + X * H + H - 1 - my; for (int y = -56; y <= 56; y++) { int r2 = x * x + y * y; if (r2 > 3136) continue; p[y] = g_mix(p[y], pk16(q[7]), r2 < 576 ? ((x + 9) * (x + 9) + (y - 7) * (y - 7) < 60 || (x - 8) * (x - 8) + (y + 4) * (y + 4) < 34 || (x + 2) * (x + 2) + (y + 12) * (y + 12) < 22 ? 26 : 30) : (int)((3136 - r2) * (12 + 6 * c->kick) * (1 / 2560.0f) + ((x ^ y) & 1 ? 0.5f : 0) + (y & 1 ? 0.25f : 0))); } }
  int se = (int)s->year & 3; if (se == 3 || se == 0) for (int i = 0; i < 60; i++) { int x = (int)(hash((u32)i * 3) * W) + vz_px(c, -1.0f), y = (int)(hash((u32)i * 3 + 1) * 120); if (x < 0 || x >= W) continue; u16 *p = o->px + x * H + H - 1 - y; *p = g_mix(*p, 0xFFFF, (int)(6 + 14 * hash((u32)i * 3 + 2) * (0.6f + 0.4f * mx_sin(c->t * 0.3f + i * 0.31f)))); }
  u16 fh = pk16(cmix(q[2], q[1], 0.25f)), fh2 = pk16(q[2]), nh = pk16(q[3]), nh2 = pk16(cmix(q[3], q[5], 0.35f)); int d0 = vz_px(c, -0.7f); for (int x = 0; x < W; x++) { int a = s->hill[0][mx_iclamp(x - d0, 0, W - 1)], b = s->hill[1][x]; g_vline(o, x, H - a, H - a + 12, fh); g_vline(o, x, H - a + 13, SHORE - 1, fh2); memcpy(o->px + x * H, s->wat[x & 1], (H - SHORE) * 2); (void)b; }
  // the moon on the water: one bar of light per line, moved by the bands
  for (int i = 0; i < 24; i++) { int y = SHORE + 1 + i; f32 e = c->band[(i * 5) & 31], w = (2 + i * 0.8f) * (0.75f + 0.45f * mx_sin(c->t * 0.45f + i * 0.31f)) * (0.7f + 0.7f * e), x0 = mx + (1 + i * 0.12f) * mx_sin(c->t * 0.23f + i * 0.23f); u16 k = pk16(q[7]); for (int x = (int)(x0 - w); x <= (int)(x0 + w); x++) if (x >= 0 && x < W) { u16 *p = o->px + x * H + H - 1 - y; *p = g_mix(*p, k, 9 + (int)(9 * e) + (i & 1 ? 0 : 5)); } }
  for (int x = 0; x < W; x++) { int b = s->hill[1][x]; f32 h = hash((u32)x * 7 + 3); g_vline(o, x, H - b, H - 1, nh); if (h > 0.35f) g_vline(o, x, H - b - (int)((h - 0.35f) * (6 + 3 * mx_sin(x * 0.02f + c->t * 0.1f))), H - b, (x * 7) % 5 ? nh : nh2); }
  tdraw d = { .c = c, .o = o, .s = s, .grow = s->grow, .leaf = s->leaf, .wind = s->wind, .cr = mx_cos(c->t * 0.006f), .sr = mx_sin(c->t * 0.006f) }; for (int i = 0; i < 10; i++) d.bark[i] = pk16(cmix(q[4], q[2], i * 0.05f)); d.bark[10] = pk16(cmix(q[4], q[7], 0.30f + 0.2f * c->kick)); f32 gl = 0.88f + 0.22f * c->kick; int s1 = (se + 1) & 3; f32 tr = (s->year - (int)s->year) * 5 - 4; for (int i = 0; i < 4; i++) { static const f32 mm[4] = { 0, 0.5f, 1, 0.8f }; f32 g = smooth(tr * 4 - i); d.lf[i] = pk16(cmul(cmix(cmix(hexc(SN4[se][5]), hexc(SN4[se][6]), mm[i]), cmix(hexc(SN4[s1][5]), hexc(SN4[s1][6]), mm[i]), g), gl * (i == 3 ? 0.8f : 1))); }
  grow_branch(&d, 0, 1, 168, (f32)(H - s->hill[1][168] + 3), 0, 0.05f, 1, 0, 43);
  { f32 mt = sat(s->grow * 0.18f + 0.1f); int by = H - s->hill[1][168] + 5; for (int i = 0; i < 13; i++) { int w = (int)((13 - i) * (13 - i) * 0.075f * mt); g_rect(o, 168 - (int)(6.5f * mt) - w, by - i, w + 2, 1, d.bark[0]); g_rect(o, 168 + (int)(6.5f * mt) - 2, by - i, w * 3 / 4 + 2, 1, d.bark[0]); } } // roots
  if (s->leaf > 0.1f) for (int i = 0; i < NP; i++) { f32 z = s->p[i].z * 1.4f - 0.4f; int x = (int)s->p[i].x + vz_px(c, z), y = (int)s->p[i].y; if (y < 0) continue; u16 k = d.lf[i & 1]; g_rect(o, x, y, 1 + (z > 0.3f), 1 + (z > 0.6f), k); } }

// ============================================================ 10. cellular automaton woven into a hanging cloth
#define KR 68
#define KC2 128
typedef struct { u8 cell[KC2][KR]; u8 sec[KC2]; int head, count, n, m, ca, cb, map; u16 pal[4][8][8][4]; u8 st[KR / 2 + 1], hist[24][KR / 2]; f32 pos, bass, high; } loom_t; // pal[section][light][dye][stitch shade]
static const u32 DYE[6][6] = { { 0x7A1420, 0xE8D5A8, 0x16294A, 0xD07A28, 0x2C5A4A, 0xB03A2A }, { 0x14323C, 0xF0E0C0, 0xC8542C, 0x3A8A88, 0xE8AC4A, 0x5A1E32 }, { 0x2A1A3C, 0xE8C8B8, 0x8C2A5A, 0xE89048, 0x3A5A9A, 0xF4E4D0 }, { 0x20301C, 0xF0E4B8, 0x8C9A3A, 0xC83A2A, 0xE8B23C, 0x365C6C }, { 0x101826, 0xE4E8E4, 0x2A62A0, 0xE0603C, 0x88B8C8, 0xF0C060 }, { 0x4A2010, 0xF4DCB0, 0xD89038, 0x204848, 0xA83228, 0x7C9478 } };
// A phrase of 128 rows (8 bars): border 16, medallions 48, guard 16, medallions 48. Medallions are additive automata (sums modulo 3, 4 or 5 grow nested triangles), woven forward and then backward
static void loom_row(loom_t *s) { int ph = s->count & 127, sec = s->count >> 7, big = ph >= 16 && (ph < 64 || ph >= 80), r = ph < 16 ? ph : ph < 64 ? ph - 16 : ph < 80 ? ph - 64 : ph - 80, half = big ? 24 : 8; u8 row[KR / 2];
  static const u8 wide[7] = { 24, 15, 30, 17, 24, 12, 20 }, sm[3] = { 8, 5, 10 }, rule[6][3] = { { 3, 1, 1 }, { 4, 1, 1 }, { 3, 1, 2 }, { 5, 1, 1 }, { 4, 1, 2 }, { 3, 1, 0 } }, map[6][5] = { { 0, 1, 3, 2, 5 }, { 0, 3, 1, 5, 2 }, { 2, 1, 0, 3, 5 }, { 4, 1, 0, 3, 2 }, { 0, 5, 1, 3, 4 }, { 1, 0, 2, 3, 4 } };
  if (r == 0) { int k = sec * 2 + (ph >= 64); if (big) { s->n = wide[k % 7]; k = (k * 5 + 1) % 6; } else { s->n = sm[k % 3]; k = (k + 2) % 6; } s->m = rule[k][0]; s->ca = rule[k][1]; s->cb = rule[k][2]; s->map = big ? (sec * 2 + (ph >= 64)) % 6 : (sec + 3) % 6;
    memset(s->st, 0, sizeof s->st); int n = s->n; if (s->high > s->bass) { s->st[n - 1] = 1; s->st[n / 2] = 2; } else s->st[0] = 1; if (big && (sec & 1)) s->st[n - 1] = 2; } // bass sets one large figure, treble several small ones
  if (ph < 16) for (int i = 0; i < KR / 2; i++) { int b = r < 8 ? r : 15 - r; row[i] = (u8)(b == 0 || b == 2 ? 1 : b == 1 ? 3 : b == 3 ? 2 : (i % 8 < 4 ? i % 4 : 3 - i % 4) >= 7 - b ? 5 : 0); }
  else if (r >= half) memcpy(row, s->hist[2 * half - 1 - r], sizeof row);
  else { int n = s->n; for (int i = 0; i < KR / 2; i++) { int j = i % (2 * n); if (j >= n) j = 2 * n - 1 - j; row[i] = map[s->map][s->st[j]]; } memcpy(s->hist[r], row, sizeof row); u8 nx[KR / 2]; for (int i = 0; i < n; i++) nx[i] = (u8)((s->ca * (s->st[i ? i - 1 : 0] + s->st[i < n - 1 ? i + 1 : i]) + s->cb * s->st[i]) % s->m); memcpy(s->st, nx, (size_t)n); }
  int h = s->head = (s->head + 1) % KC2; for (int i = 0; i < KR / 2; i++) s->cell[h][KR / 2 + i] = s->cell[h][KR / 2 - 1 - i] = row[i]; s->sec[h] = (u8)(sec & 3); s->count++; if (s->count >= 128 * 84 * 64) s->count = 0; }
static void loom_init(vctx *c) { loom_t *s = c->mem; s->bass = 1; s->count = 0; s->pos = (f32)(int)(c->beat * 4); for (int i = 0; i < 76; i++) loom_row(s); }
static void loom_step(vctx *c) { loom_t *s = c->mem; f32 p = c->beat * 4; int k = 0; s->bass = c->bass; s->high = c->high; if (p < s->pos || p > s->pos + 8) s->pos = (f32)(int)p; while (p >= s->pos + 1 && k++ < 8) { s->pos += 1; loom_row(s); }
  for (int q = 0; q < 4; q++) { int set = (s->count - 1) / 128; set -= (set - q) & 3; const u32 *D = DYE[(set < 0 ? 0 : set) % 6]; int l = (int)(c->frame & 1) * 4; for (int e = 0; e < 4; e++, l++) for (int d = 0; d < 6; d++) { col b = hexc(D[d]); f32 L = 0.42f + l * 0.095f + 0.05f * c->kick; if (d == 3 || d == 5) L *= 1 + 0.25f * c->mid; static const f32 st[4] = { 0.52f, 0.82f, 1.0f, 1.18f }; for (int t = 0; t < 4; t++) s->pal[q][l][d][t] = pk16(cmul(b, L * st[t])); } } }
static void loom_draw(vctx *c, surf_t *o) {
  loom_t *s = c->mem; f32 fr = (c->beat * 4 - s->pos) * 4; int off = mx_iclamp((int)fr, 0, 3); f32 hb = frac(c->beat * 0.5f); static const u8 knit[4][4] = { { 0, 2, 3, 3 }, { 1, 3, 2, 2 }, { 1, 2, 3, 2 }, { 0, 3, 3, 2 } }; // a stitch, column by column, all equally bright so that scrolling cannot flicker
  for (int x = 0; x < W; x++) { f32 a = x * 0.0042f - c->t * 0.07f, w = mx_sin(a) + 0.45f * mx_sin(x * 0.0093f + c->t * 0.045f), sl = mx_cos(a) + 0.8f * mx_cos(x * 0.0093f + c->t * 0.045f); f32 pw = (x - 520 * (1 - hb) + 60) * (1 / 60.0f); pw = pw < 0 ? 1 + pw * 2 : 1 - pw; if (pw > 0) sl += pw * (0.15f + 0.45f * c->bass); /* light runs along the cloth every second beat */ int X = x + off - vz_px(c, w * 0.6f - 0.2f), dy = 16 + (int)(w * (4.5f + 5 * c->bass)), back = (W + 7 - X) >> 2; if (back < 0) back = 0; if (back >= KC2) back = KC2 - 1; int ci = (s->head - back + KC2 * 2) % KC2, lg = mx_iclamp((int)(4.0f + sl * 2.0f + ((x * 5) & 3) * 0.25f), 0, 7);
    const u8 *cl = s->cell[ci], *kn = knit[X & 3]; u16 (*pal)[4] = s->pal[s->sec[ci]][lg]; u16 *p = o->px + x * H, *e = p + H; int r = dy >> 2, f = dy & 3; while (p < e) { const u16 *k = pal[cl[r]]; for (; f < 4 && p < e; f++) *p++ = k[kn[f]]; f = 0; r++; } } }

const viz_t viz_gen[] = {
  { "Warp Bloom", "Generative", "Feedback of the sound wave", NULL, warp_step, warp_draw },
  { "Coral Relief", "Generative", "Reaction and diffusion", rd_init, rd_step, rd_draw },
  { "Ink Currents", "Generative", "Two inks in a flow field", ink_init, ink_step, ink_draw },
  { "Strange Smoke", "Generative", "Morphing strange attractor", att_init, att_step, att_draw },
  { "Lantern Shaft", "Generative", "Shaft lit by the spectrum", tun_init, tun_step, tun_draw },
  { "Rose Window", "Generative", "Voronoi cells in lead", rose_init, rose_step, rose_draw },
  { "Three Mirrors", "Generative", "Kaleidoscope", kal_init, kal_step, kal_draw },
  { "Interference", "Generative", "Rings against spirals", moi_init, moi_step, moi_draw },
  { "Four Seasons", "Generative", "A fractal tree growing by the beat", tree_init, tree_step, tree_draw },
  { "Automaton Loom", "Generative", "Additive automata as cloth", loom_init, loom_step, loom_draw },
  { 0 } };
_Static_assert(sizeof(warp_t) <= VMEM && sizeof(rd_t) <= VMEM && sizeof(ink_t) <= VMEM && sizeof(att_t) <= VMEM && sizeof(tun_t) <= VMEM && sizeof(rose_t) <= VMEM && sizeof(kal_t) <= VMEM && sizeof(moi_t) <= VMEM && sizeof(tree_t) <= VMEM && sizeof(loom_t) <= VMEM, "too big");
