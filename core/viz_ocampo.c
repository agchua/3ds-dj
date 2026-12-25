// "ocampo": nine pieces after Hernando R. Ocampo (1911-1978). Flat interlocking cells with cusped corners, graded tones, hot spots that wander.
// Engine: a mosaic map (16 bit: cell << 3 | shade) is built once per piece; every frame a coarse displacement field (4 px nodes) bends it and
// a palette of cells x 8 shades is recoloured from the music. Columns are made in a small buffer and written with a 2x2 box filter as edge smoothing.
#include "viz.h"
#define MW 448
#define MH 288
#define MG 24                         // margin of the map around the screen
#define GN 107                        // displacement nodes: x = 4 i - 8, y = 4 j
#define GM 61
#define NC 900
typedef u32 __attribute__((may_alias)) ua;
typedef struct { f32 x, y, r; u32 n; i16 gx, gy; } cell_t;
static i16 sn[1024], fu[GN][GM], fv[GN][GM]; static u8 fz[GN][GM];
static cell_t ce[2][NC]; static int nc[2]; static u16 idt[2][64][64], pal[2][NC * 8], rampA[128], rampB[128], rampC[128];
static ua b0[121], b1[121];
static inline i32 S(i32 a) { return sn[a & 1023]; }
static u32 hsh(u32 a, u32 b, u32 c) { u32 h = a * 0x9E3779B1u ^ b * 0x85EBCA77u ^ c * 0xC2B2AE3Du; h ^= h >> 15; h *= 0x2C1B3C6Du; h ^= h >> 12; h *= 0x297A2D39u; return h ^ h >> 15; }
static f32 h01(u32 a, u32 b, u32 c) { return (f32)(hsh(a, b, c) >> 8) * (1 / 16777216.0f); }
static f32 smooth(f32 x) { x = mx_clamp(x, 0, 1); return x * x * (3 - 2 * x); }
static f32 fabs1(f32 x) { return x < 0 ? -x : x; }
static f32 lerp(f32 a, f32 b, f32 t) { return a + (b - a) * t; }
static u16 hex(u32 c) { return RGB(c >> 16 & 255, c >> 8 & 255, c & 255); }
static void mkramp(u16 *d, const u32 *st, int k) { for (int i = 0; i < 128; i++) { int p = i * (k - 1) * 256 / 127, q = p >> 8, f = p & 255; if (q >= k - 1) { q = k - 2; f = 256; } int o[3]; for (int j = 0; j < 3; j++) { int a = st[q] >> (16 - 8 * j) & 255, b = st[q + 1] >> (16 - 8 * j) & 255; o[j] = a + ((b - a) * f >> 8); } d[i] = RGB(o[0], o[1], o[2]); } }
static u16 tone(const u16 *r, f32 t) { int i = (int)(t * 127); return r[i < 0 ? 0 : i > 127 ? 127 : i]; }
static void prep(void) { for (int i = 0; i < 1024; i++) sn[i] = (i16)(mx_sin(i / 1024.0f) * 1023); memset(fu, 0, sizeof fu); memset(fv, 0, sizeof fv); memset(fz, 0, sizeof fz); }
static u16 lift(u16 c) { u32 r = c >> 11, g = c >> 5 & 63, b = c & 31; r += (r >> 2) + 1; g += (g >> 2) + 1; b += b >> 3; return (u16)((r > 31 ? 31 : r) << 11 | (g > 63 ? 63 : g) << 5 | (b > 31 ? 31 : b)); }
static void shade8(u16 *d, u16 c, u16 dark) { u16 l = lift(c), k = g_mix(dark, c, 18); for (int i = 0; i < 8; i++) d[i] = i < 5 ? g_mix(k, c, i * 8) : g_mix(c, l, (i - 4) * 10); }
// two neighbouring columns and two neighbouring rows averaged, two pixels per step
static void emit(u16 *restrict dst, const ua *restrict a, const ua *restrict p) {
  ua *d = (ua *)dst; u32 h = (a[0] & p[0]) + (((a[0] ^ p[0]) & 0xF7DEF7DEu) >> 1);
  for (int i = 0; i < 120; i++) { u32 n = i < 119 ? (a[i + 1] & p[i + 1]) + (((a[i + 1] ^ p[i + 1]) & 0xF7DEF7DEu) >> 1) : h >> 16 | (h & 0xFFFF0000u); u32 v = h >> 16 | n << 16; d[i] = (h & v) + (((h ^ v) & 0xF7DEF7DEu) >> 1); h = n; } }

// ---- mosaic builder
typedef void (*uvfn)(f32 x, f32 y, f32 *u, f32 *v);
enum { M_CELL = 0, M_SCALE = 1, M_INNER = 2, M_FINE = 4 };
static int cell_id(int w, int gx, int gy) { u16 *p = &idt[w][gx & 63][gy & 63]; if (!*p) { if (nc[w] >= NC) return NC - 1; *p = (u16)nc[w]; cell_t *c = &ce[w][nc[w]++]; *c = (cell_t){ 0, 0, h01((u32)gx, (u32)gy, 77), 0, (i16)gx, (i16)gy }; } return *p; }
static void b_begin(int w) { memset(idt[w], 0, sizeof idt[w]); memset(ce[w], 0, sizeof ce[w]); nc[w] = 1; }
static void b_cols(int w, u16 *map, uvfn fn, int mode, u32 seed, f32 jit, int x0, int x1) { // x0, x1 multiples of 4
  static f32 nu[2][MH / 4 + 1], nv[2][MH / 4 + 1]; f32 su[9], sv[9]; int cgx = -999, cgy = -999, ids[9]; u32 rn = seed * 31 + (u32)x0 + 1;
  for (int xb = x0; xb < x1; xb += 4) {
    if (!(mode & M_FINE)) for (int e = 0; e < 2; e++) for (int j = 0; j <= MH / 4; j++) fn((f32)(xb + e * 4 - MG), (f32)(j * 4 - MG), &nu[e][j], &nv[e][j]);
    for (int x = xb; x < xb + 4; x++) { f32 fx = (x - xb) * 0.25f; u16 *m = map + x * MH;
      for (int y = 0; y < MH; y++) { f32 u, v; if (mode & M_FINE) fn((f32)(x - MG), (f32)(y - MG), &u, &v); else { int j = y >> 2; f32 fy = (y & 3) * 0.25f, a = nu[0][j] + (nu[1][j] - nu[0][j]) * fx, b = nu[0][j + 1] + (nu[1][j + 1] - nu[0][j + 1]) * fx; u = a + (b - a) * fy; a = nv[0][j] + (nv[1][j] - nv[0][j]) * fx; b = nv[0][j + 1] + (nv[1][j + 1] - nv[0][j + 1]) * fx; v = a + (b - a) * fy; }
        u += 1024; v += 1024; int gx = (int)u, gy = (int)v; int id = 0; f32 sh;
        if (mode & M_SCALE) { f32 du = 0, dv = 0; int bx = gx, by = gy; for (int r = gy + 1; r >= gy - 1; r--) { f32 o = (r & 1) * 0.5f; int cx = (int)(u - o + 0.5f); f32 ddu = (u - o - cx) * 1.72f, ddv = v - r; if (ddu * ddu + ddv * ddv < 1.32f) { bx = cx; by = r; du = ddu; dv = ddv; break; } } id = cell_id(w, bx, by); sh = 1.6f - dv * 1.5f + du * 0.7f; }
        else { if (gx != cgx || gy != cgy) { cgx = gx; cgy = gy; for (int k = 0; k < 9; k++) { int a = gx + k % 3 - 1, b = gy + k / 3 - 1; u32 h = hsh((u32)a, (u32)b, seed); su[k] = a + 0.5f + ((h & 1023) * (1 / 1023.0f) - 0.5f) * jit; sv[k] = b + 0.5f + ((h >> 10 & 1023) * (1 / 1023.0f) - 0.5f) * jit; ids[k] = 0; } }
          f32 d1 = 99, d2 = 99; int q = 0; for (int k = 0; k < 9; k++) { f32 a = u - su[k], b = v - sv[k], d = a * a + b * b; if (d < d1) { d2 = d1; d1 = d; q = k; } else if (d < d2) d2 = d; }
          if (!ids[q]) ids[q] = cell_id(w, gx + q % 3 - 1, gy + q / 3 - 1);
    id = ids[q];
          if (mode & M_INNER) { sh = (d2 - d1) * 6; if (sh > 7) sh = 7; } else sh = 1.5f + (u - su[q]) * 1.3f - (v - sv[q]) * 2.0f; }
        if (!(mode & M_INNER)) { sh += (mx_rand(&rn) >> 24) * (1 / 255.0f) - 0.5f; sh = mx_clamp(sh, 0, 3); }
        m[y] = (u16)(id << 3 | (int)sh); if (!((x | y) & 3)) { cell_t *c = &ce[w][id]; c->x += x - MG; c->y += y - MG; c->n++; } } } } }
static void b_end(int w) { for (int i = 1; i < nc[w]; i++) { cell_t *c = &ce[w][i]; if (c->n) { f32 k = 1.0f / c->n; c->x *= k; c->y *= k; } else { c->x = c->y = -30; } } }
static void build(int w, u16 *map, uvfn fn, int mode, u32 seed, f32 jit) { b_begin(w); b_cols(w, map, fn, mode, seed, jit, 0, MW); b_end(w); }

// ---- displacement field: slow swell plus a finer flutter; amplitudes in px
static void warp(f32 t, f32 a, f32 b, f32 up) { int t1 = (int)(t * 61), t2 = (int)(t * 43), t3 = (int)(t * 137), ia = (int)(a * 16), ib = (int)(b * 16), iu = (int)(up * 16);
  for (int i = 0; i < GN; i++) { int x = i * 4 - 8, wx = S(x * 3 + t2) >> 2, wy = S(x * 5 - t1); for (int j = 0; j < GM; j++) { int y = j * 4;
    int u = (S(y * 4 + t1 + wx) * ia + S(y * 11 - x * 3 + t3) * ib) >> 10, v = (S(x * 4 + y * 2 + t2) * iu + (wy * S(y * 7 + t3) >> 10) * ib) >> 10;
    fu[i][j] = (i16)mx_iclamp(u, -272, 272); fv[i][j] = (i16)mx_iclamp(v, -320, 320); } } }
typedef struct { const i16 *sx; const u8 *csh; const i16 *lim, *sc; } drape_t; // per column: source x, extra shade, lower edge, vertical scale (256 = 1)
static void paint(const vctx *c, surf_t *s, const u16 *map, const u16 *pl, const drape_t *d, void (*below)(u16 *cur, int x, int y0)) {
  int zs = vz_px(c, 1); ua *cur = b0, *prv = b1; int U[GM], V[GM];
  for (int x = 0; x < 400; x++) { int i = (x + 8) >> 2, f = (x + 8) & 3, g = 4 - f; const i16 *a = fu[i], *b = fu[i + 1], *p = fv[i], *q = fv[i + 1]; const u8 *z = fz[i];
    for (int j = 0; j < GM; j++) { U[j] = a[j] * g + b[j] * f + z[j] * zs; V[j] = p[j] * g + q[j] * f; }
    int sx = (d && d->sx ? d->sx[x] : x) + MG, sc = d && d->sc ? d->sc[x] : 256, lim = d && d->lim ? d->lim[x] : 240, runs = (lim + 3) >> 2; const u16 *pp = pl + (d && d->csh ? d->csh[x] : 3); u16 *o = (u16 *)cur + 239; const u16 *mb = map + sx * MH + MG;
    for (int j = 0; j < runs; j++) { const u16 *m = mb + ((U[j] + U[j + 1]) >> 7) * MH; int v = V[j] + j * sc, dv = ((V[j + 1] - V[j]) >> 2) + (sc >> 2); o[0] = pp[m[v >> 6]]; v += dv; o[-1] = pp[m[v >> 6]]; v += dv; o[-2] = pp[m[v >> 6]]; v += dv; o[-3] = pp[m[v >> 6]]; o -= 4; }
    if (lim < 240 && below) below((u16 *)cur, x, lim);
    emit(s->px + x * 240, cur, x ? prv : cur); ua *t = cur; cur = prv; prv = t; } }

// ---- crisp polygons with smooth edges, straight to the surface
static void poly(surf_t *s, const f32 (*p)[2], int n, u16 col) { static f32 cy[400][6], ch[400][6]; static u8 cn[400]; int lo = 400, hi = -1;
  for (int i = 0; i < n; i++) { f32 x0 = p[i][0], x1 = p[(i + 1) % n][0]; f32 a = x0 < x1 ? x0 : x1, b = x0 < x1 ? x1 : x0; a = mx_clamp(a, -1, 401); b = mx_clamp(b, -1, 401); if ((int)a < lo) lo = (int)a; if ((int)b > hi) hi = (int)b; } if (lo < 0) lo = 0; if (hi > 399) hi = 399; if (lo > hi) return; for (int x = lo; x <= hi; x++) cn[x] = 0;
  for (int i = 0; i < n; i++) { const f32 *a = p[i], *b = p[(i + 1) % n]; if (a[0] > b[0]) { const f32 *t = a; a = b; b = t; } f32 dx = b[0] - a[0]; if (dx < 1e-4f || b[0] < 0 || a[0] > 400) continue; int x0 = (int)mx_floor(a[0] + 0.5f), x1 = (int)mx_floor(b[0] + 0.5f) - 1; if (x0 < 0) x0 = 0; if (x1 > 399) x1 = 399; if (x0 > x1) continue; f32 m = (b[1] - a[1]) / dx, y = a[1] + (x0 + 0.5f - a[0]) * m, h = mx_clamp(fabs1(m) * 0.5f, 0.5f, 10);
    for (int x = x0; x <= x1; x++, y += m) if (cn[x] < 6) { int k = cn[x]++; while (k && cy[x][k - 1] > y) { cy[x][k] = cy[x][k - 1]; ch[x][k] = ch[x][k - 1]; k--; } cy[x][k] = y; ch[x][k] = h; } }
  for (int x = lo; x <= hi; x++) for (int k = 0; k + 1 < cn[x]; k += 2) { f32 a = cy[x][k], ha = ch[x][k], b = cy[x][k + 1], hb = ch[x][k + 1]; if (b < -12 || a > 252) continue; int y0 = (int)mx_floor(a - ha), y1 = (int)mx_floor(b + hb), t1 = (int)mx_floor(a + ha + 0.5f), t2 = (int)mx_floor(b - hb - 0.5f); if (y0 < 0) y0 = 0; if (y1 > 239) y1 = 239;
    if (t1 < t2) g_vline(s, x, t1, t2 - 1, col);
    f32 ia = 0.5f / ha, ib = 0.5f / hb; for (int y = y0; y <= y1; y++) { if (t1 < t2 && y >= t1 && y < t2) { y = t2 - 1; continue; } f32 ca = mx_clamp((y + 0.5f - a) * ia + 0.5f, 0, 1), cb = mx_clamp((b - y - 0.5f) * ib + 0.5f, 0, 1), cv = ca + cb - 1; if (cv > 0) { u16 *q = s->px + x * 240 + 239 - y; *q = g_mix(*q, col, (int)(cv * 32.9f)); } } } }
static void leaf(surf_t *s, f32 x0, f32 y0, f32 x1, f32 y1, f32 w, f32 bend, u16 ca, u16 cb) { // two toned: spine divides light and dark; blunt at the root, pointed at the tip
  static const f32 pr[9] = { 0.42f, 0.74f, 0.95f, 1, 0.92f, 0.75f, 0.52f, 0.25f, 0 }; f32 dx = x1 - x0, dy = y1 - y0, L = mx_sqrt(dx * dx + dy * dy); if (L < 1) return; f32 nx = -dy / L, ny = dx / L; f32 p[17][2], sp[9][2];
  for (int i = 0; i < 9; i++) { f32 t = i * 0.125f, k = bend * 4 * t * (1 - t) * (0.6f + 0.8f * t); sp[i][0] = x0 + dx * t + nx * k; sp[i][1] = y0 + dy * t + ny * k; p[i][0] = sp[i][0] + nx * w * pr[i]; p[i][1] = sp[i][1] + ny * w * pr[i]; }
  for (int j = 0; j < 8; j++) { p[16 - j][0] = sp[j][0] - nx * w * pr[j]; p[16 - j][1] = sp[j][1] - ny * w * pr[j]; } poly(s, p, 17, ca); if (ca == cb) return;
  for (int j = 0; j < 8; j++) { f32 q = 0.28f * mx_sin(j * 0.125f); p[16 - j][0] = sp[j][0] + nx * w * q; p[16 - j][1] = sp[j][1] + ny * w * q; } poly(s, p, 17, cb); }
static void blob(surf_t *s, f32 x, f32 y, f32 r, f32 sq, f32 wob, f32 ph, u16 c) { f32 p[20][2]; for (int i = 0; i < 20; i++) { f32 a = i * 0.05f, q = r * (1 + wob * mx_sin(a * 2 + ph) + wob * 0.6f * mx_sin(a * 3 - ph * 1.7f)); p[i][0] = x + mx_cos(a) * q; p[i][1] = y + mx_sin(a) * q * sq; } poly(s, p, 20, c); }
// skeleton of a dancer: a new pose is struck on every beat; limbs lag and ease
enum { J_HIP, J_NECK, J_HEAD, J_EL, J_HL, J_ER, J_HR, J_KL, J_FL, J_KR, J_FR, J_N };
static void pose(int who, i32 b, f32 a[8]) { for (int i = 0; i < 8; i++) a[i] = h01((u32)who * 16 + (u32)i, (u32)(b / 2 * 2 + (i & 1 ? b & 1 : 0)), 5) * 2 - 1; if (b & 1) { a[0] = -a[0]; a[1] = -a[1]; } }
static void skel(const vctx *c, int who, f32 bx, f32 by, f32 z, f32 vig, f32 j[J_N][2]) { i32 b = (i32)c->beat; f32 p[8], q[8], e = 1 - mx_exp2(-c->phase * 7); pose(who, b - 1, p); pose(who, b, q); for (int i = 0; i < 8; i++) p[i] = lerp(p[i], q[i], e); f32 hop = c->kick * 5 * vig * z, br = mx_sin(c->t * 0.11f + who * 0.3f);
#define PT(k, from, ang, len) j[k][0] = j[from][0] + mx_sin(ang) * (len) * z; j[k][1] = j[from][1] - mx_cos(ang) * (len) * z
  j[J_HIP][0] = bx + p[0] * 13 * z * vig; j[J_HIP][1] = by - 66 * z - hop; PT(J_NECK, J_HIP, p[1] * 0.07f * vig + br * 0.015f, 50); PT(J_HEAD, J_NECK, p[2] * 0.09f * vig - br * 0.02f, 40);
  f32 up = 0.23f + 0.09f * p[3]; PT(J_EL, J_NECK, -up, 34); PT(J_HL, J_EL, -0.08f - 0.13f * p[4], 52); up = 0.23f + 0.09f * p[5]; PT(J_ER, J_NECK, up, 34); PT(J_HR, J_ER, 0.08f + 0.13f * p[6], 52);
  PT(J_KL, J_HIP, -0.42f + p[7] * 0.05f, 36); PT(J_KR, J_HIP, 0.42f + p[0] * 0.05f, 36); j[J_FL][0] = bx - (17 + 9 * p[6]) * z; j[J_FL][1] = by; j[J_FR][0] = bx + (17 + 9 * p[4]) * z; j[J_FR][1] = by - (p[5] > 0.35f ? 10 * z : 0); }

// ================================================================== 1 Genesis: the stage curtain
static i16 dsx[400], dlim[400], dsc[400]; static u8 dcs[400]; static u16 sun[340]; static i32 suny; static f32 opn;
static void uv_genesis(f32 x, f32 y, f32 *u, f32 *v) { f32 dx = x - 200, dy = y - 122; *u = dx * (1 / 23.0f) + 0.55f * mx_sin(dy * 0.0125f + 0.1f) + 0.36f * mx_sin(dx * 0.012f + dy * 0.021f); *v = dy * (1 / 33.0f) + dx * dx * (1 / 21000.0f) + 0.42f * mx_sin(dx * 0.0155f + 0.3f) + 0.28f * mx_sin(dx * 0.027f - dy * 0.011f); }
static const u32 R_HOT[] = { 0x2C080E, 0x520C14, 0x7E101A, 0xAE1618, 0xD62412, 0xEE4A10, 0xF88418, 0xFDBC2C, 0xFFEE80 };
static void gen_init(vctx *c) { prep(); mkramp(rampA, R_HOT, 9); static const u32 st[] = { 0xFFF6B0, 0xFFD040, 0xF88A1C, 0xD83A18, 0x7A1430, 0x2C1440, 0x101436, 0x081024 }; mkramp(rampB, st, 8); build(0, c->mem, uv_genesis, M_CELL, 11, 0.86f); }
static void gen_step(vctx *c) { f32 t = c->t, ph = c->beat * (1 / 64.0f); ph -= mx_floor(ph); ph *= 16; f32 o = smooth((ph - 13.2f) / 1.2f) * (1 - smooth((ph - 15.0f) / 1.0f)); opn = o; // four times four bars, then the curtain rises
  warp(t, 7 + 4 * c->bass, 1.5f + 2.5f * c->mid, 5 + 3 * c->energy);
  for (int x = 0; x < 400; x++) { int a = S(x * 23 + (S(x * 5 + (int)(t * 50)) >> 1) + (int)(t * 40)), b = S(x * 9 - (int)(t * 60)); int f = a * 2 + b; dcs[x] = (u8)mx_iclamp(2 + ((f * (3 + (int)(o * 3)) ) >> 12), 0, 4); f32 e = fabs1((f32)(x - 200)) * (1 / 200.0f); f32 lim = 240 - o * 232 * (1 - e * e * e * 0.86f) + o * 6 * a * (1 / 1023.0f); int L = mx_iclamp((int)lim, 0, 240); dlim[x] = (i16)L; dsc[x] = (i16)(L > 20 ? 240 * 256 / L : 256 * 12); f32 k = (x - 200) * (1 + o * 0.25f * (1 - e)); dsx[x] = (i16)mx_iclamp(200 + (int)k + (a * (2 + (int)(o * 5)) >> 10), 0, 399); }
  f32 wave = c->phase * 270, R = 66 + 9 * mx_sin(c->bar) + 10 * mx_sin(t * 0.021f), cxo = 26 * mx_sin(t * 0.013f), lob = t * 0.02f, en = 0.72f + 0.3f * c->energy;
  for (int i = 1; i < nc[0]; i++) { cell_t *e = &ce[0][i]; f32 dx = e->x - 200 - cxo, dy = (e->y - 128) * 1.12f, r = mx_sqrt(dx * dx + dy * dy), an = mx_atan2(dy, dx); f32 q = (r - R) * (1 / 40.0f), ring = 1 / (1 + q * q * (q > 0 ? 1.3f : 2.2f)); f32 lobe = 0.62f + 0.38f * mx_sin(an * 2 + 0.04f + lob) * mx_cos(an * 3 - lob * 2.3f); int bn = (int)(fabs1(an) * 40) + 2; f32 w = (r - wave) * (1 / 34.0f); w = c->kick * 0.26f / (1 + w * w);
    f32 h = 0.19f + ring * lobe * en * 1.02f + (e->r - 0.5f) * 0.34f + 0.24f * c->band[bn] * ring + w - r * 0.0007f + 0.05f * mx_sin(e->r * 7 + t * 0.09f); if (h > 0.8f) h = 0.8f + (h - 0.8f) * 0.5f; shade8(&pal[0][i * 8], tone(rampA, h), 0x4801); }
  for (int i = 0; i < GN; i++) for (int j = 0; j < GM; j++) { int dx = i * 4 - 208, dy = j * 4 - 125, r = (dx * dx + dy * dy) >> 8; fz[i][j] = (u8)(r > 90 ? 0 : (90 - r) * 70 / 90); }
  suny = 128; f32 pu = 1 + 0.12f * c->kick; for (int i = 0; i < 340; i++) { f32 r = mx_sqrt(i * 256.0f) * pu; int k = (int)(r * (1 / 17.0f) + 0.35f * mx_sin(t * 0.1f)); u16 q = tone(rampB, k * (1 / 13.0f)); sun[i] = k & 1 ? q : g_mix(q, 0x1003, 6); } }
static void gen_below(u16 *cur, int x, int y0) { int dx = x - 200, dy = y0 - suny, r = dx * dx + dy * dy, i = y0; for (; i < 240; i++) { int k = r >> 8; u16 q = sun[k > 339 ? 339 : k]; int sh = i - y0; cur[239 - i] = sh < 10 ? g_mix(0x0801, q, 6 + sh * 2) : q; r += 2 * dy + 1; dy++; } }
static void gen_draw(vctx *c, surf_t *s) { drape_t d = { dsx, dcs, dlim, dsc }; paint(c, s, c->mem, pal[0], &d, gen_below); }

// ================================================================== 2 Dancing Mutants: leaf people in an olive thicket
static void uv_thick(f32 x, f32 y, f32 *u, f32 *v) { f32 a = x + y * 0.35f, b = y - x * 0.22f; *u = a * (1 / 23.0f) + 0.6f * mx_sin(b * 0.0135f) + 0.3f * mx_sin(b * 0.03f + a * 0.01f); *v = b * (1 / 44.0f) + 0.45f * mx_sin(a * 0.017f) + 0.2f * mx_sin(a * 0.035f + 0.2f); }
static u16 mcol[4][8]; 
static void mut_init(vctx *c) { prep(); static const u32 a[] = { 0x1C1210, 0x3E1E16, 0x64281E, 0x4E3E18, 0x6E6420, 0x34522A, 0x84842A, 0xA8341E }; mkramp(rampA, a, 8);
  static const u32 q[4][4] = { { 0x4A5A14, 0x8FA01E, 0xD2D840, 0xF4F08C }, { 0x7A1410, 0xC42A18, 0xEE5A24, 0xFFA64C }, { 0x6A4A10, 0xB88A1C, 0xEEC83A, 0xFFF09A }, { 0x1C5A2C, 0x3E9A3C, 0x8CCC48, 0xDCEE84 } }; for (int i = 0; i < 4; i++) for (int j = 0; j < 8; j++) mcol[i][j] = j & 1 ? g_mix(hex(q[i][j >> 1]), hex(q[i][(j >> 1) < 3 ? (j >> 1) + 1 : 3]), 16) : hex(q[i][j >> 1]); build(0, c->mem, uv_thick, M_CELL, 23, 0.9f); }
static void mut_step(vctx *c) { warp(c->t, 8, 2 + 3 * c->mid, 7); f32 sp = 200 + 170 * mx_sin(c->t * 0.017f); for (int i = 1; i < nc[0]; i++) { cell_t *e = &ce[0][i]; f32 d = fabs1(e->x - sp) * (1 / 150.0f); f32 h = e->r * 0.8f + 0.1f * mx_sin(c->t * 0.05f + e->r * 5) + c->band[(int)(e->r * 31)] * 0.18f; u16 q = tone(rampA, h); q = g_mix(q, 0x0861, (int)(mx_clamp(2 + d * 9 - c->kick * 5, 0, 16))); shade8(&pal[0][i * 8], q, 0x0820); } }
static void mutant(const vctx *c, surf_t *s, int who, f32 x, f32 y, f32 z, int pl, f32 depth) { f32 j[J_N][2]; skel(c, who, x + vz_px(c, depth), y, z, 0.6f + 0.6f * c->energy, j); const u16 *k = mcol[pl]; f32 g = h01((u32)who, (u32)(c->beat / 32), 9), g2 = h01((u32)who, (u32)(c->beat / 32) + 1, 9), m = smooth(c->beat / 32 - mx_floor(c->beat / 32)); g = lerp(g, g2, m) - 0.5f; f32 fl = mx_sin(c->t * 0.6f + who * 0.21f) * 5 + 6 * c->high; // mutating proportions
  int lit = c->kick > 0.5f; f32 w = z * (1 + g * 0.35f);
#define LEAF(a, b, ww, bd, q0, q1) leaf(s, j[a][0], j[a][1], j[b][0], j[b][1], (ww) * w, (bd) * z, k[q0], k[q1])
  leaf(s, j[J_HIP][0], j[J_HIP][1] - 16 * z, j[J_HIP][0] - (38 + g * 24) * z, j[J_HIP][1] + (26 + fl) * z, 10 * w, -9 * z, k[1], k[0]); leaf(s, j[J_HIP][0], j[J_HIP][1] - 16 * z, j[J_HIP][0] + (40 - g * 24) * z, j[J_HIP][1] + (22 - fl) * z, 10 * w, 9 * z, k[0], k[1]);
  for (int q = 0; q < 2; q++) { f32 *kn = j[q ? J_KR : J_KL], *ft = j[q ? J_FR : J_FL], sg = q ? -1 : 1; leaf(s, kn[0] + sg * 3 * z, kn[1] - 7 * z, ft[0] - sg * 12 * z, ft[1] + 3 * z, 8 * w, sg * 9 * z, k[2 + q], k[q]); leaf(s, j[J_HIP][0], j[J_HIP][1] - 4 * z, kn[0] - sg * 5 * z, kn[1] + 13 * z, 13 * w, sg * 6 * z, k[3 + q], k[1 + q]); }
  LEAF(J_EL, J_HL, 8, -10 + g * 14, 4, 2); LEAF(J_ER, J_HR, 8.5f, 10 - g * 14, 5, 3); LEAF(J_NECK, J_EL, 9, 5, 3, 1); LEAF(J_NECK, J_ER, 9, -5, 4, 2);
  leaf(s, j[J_HIP][0], j[J_HIP][1] + 9 * z, j[J_NECK][0], j[J_NECK][1] - 14 * z, 15 * w, 5 * z * (who & 1 ? 1 : -1), k[4 + lit], k[2]); leaf(s, j[J_HIP][0], j[J_HIP][1] + 4 * z, lerp(j[J_HIP][0], j[J_NECK][0], 0.8f), lerp(j[J_HIP][1], j[J_NECK][1], 0.8f), 6 * w, 5 * z, k[6], k[5]);
  leaf(s, j[J_NECK][0], j[J_NECK][1] - 2 * z, j[J_HEAD][0] - 13 * z, j[J_HEAD][1] - 4 * z, 8 * w, -7 * z, k[3], k[1]); LEAF(J_NECK, J_HEAD, 12, 6, 6, 4); }
static void mut_draw(vctx *c, surf_t *s) { drape_t d = { 0 }; paint(c, s, c->mem, pal[0], &d, NULL); f32 t = c->t; // back row, then front row
  mutant(c, s, 0, 56 + 10 * mx_sin(t * 0.021f), 214, 0.95f, 3, -0.8f); mutant(c, s, 2, 358 + 8 * mx_sin(t * 0.019f), 222, 1.02f, 0, -0.3f); mutant(c, s, 3, 132 + 14 * mx_sin(t * 0.015f + 0.2f), 236, 1.2f, 2, 0.5f); mutant(c, s, 4, 296 + 12 * mx_sin(t * 0.023f + 0.7f), 244, 1.12f, 1, 0.8f); mutant(c, s, 5, 212 + 12 * mx_sin(t * 0.018f + 0.5f), 246, 1.1f, 0, 1.0f); }

// ================================================================== 3 Mutant Garden: hanging flames, green peaks, red fruit, orange antlers
static i16 lay[10][400]; static u8 spike[256]; static f32 bsw[12];
static void gar_init(vctx *c) { (void)c; prep(); for (int i = 0; i < 256; i++) { f32 p = fabs1(i - 128.0f) * (1 / 128.0f), q = 1 - p; spike[i] = (u8)((0.42f * q + 0.58f * q * q * q) * 255); } }
static int tooth(int x, int per, int ph, int seed) { int a = x * 256 / per + ph + (S(x * 6 + ph) >> 5), k = a >> 8; int amp = 150 + (int)(hsh((u32)k, (u32)seed, 3) % 106); return spike[a & 255] * amp >> 8; }
static void gar_step(vctx *c) { f32 t = c->t; int a = (int)(t * 9), sw = (int)(S((int)(t * 90)) >> 5); for (int i = 0; i < 9; i++) bsw[i] += (c->band[i * 2 + 1] - bsw[i]) * 0.3f;
  int hb = (int)(c->bass * 34 + c->kick * 14), hm = (int)(c->mid * 40), hh = (int)(c->high * 34);
  for (int x = 0; x < 400; x++) { int d = S(x * 2 + 256) >> 6; int T = tooth(x, 88, a + sw, 1), T2 = tooth(x + 31, 70, -a + sw, 2), T3 = tooth(x + 12, 104, a / 2 - sw, 3); int bn = c->band[4 + (x * 24) / 400] * 26;
    lay[0][x] = (i16)(-6 + d + (T3 * (236 + hm) >> 8)); lay[1][x] = (i16)(-16 + d + (T * (188 + hb) >> 8)); lay[2][x] = (i16)(-26 + d + (T * (150 + hb) >> 8)); lay[3][x] = (i16)(-14 + (T2 * (96 + hh) >> 8)); // hanging, back to front
    int P = tooth(x + 50, 118, -a / 2 - sw, 4), P2 = tooth(x + 5, 84, a / 2 + sw, 5); lay[4][x] = (i16)(204 - (P * (172 + bn) >> 8)); lay[5][x] = (i16)(222 - (P * (128 + bn) >> 8)); lay[6][x] = (i16)(214 - (P2 * (84 + bn) >> 8)); int Q = tooth(x + 70, 76, a - sw, 6), Q2 = tooth(x + 22, 92, -a * 2 / 3 + sw, 7); lay[8][x] = (i16)(214 - (Q * (190 + hm) >> 8)); lay[9][x] = (i16)(226 - (Q2 * (150 + hh) >> 8)); lay[7][x] = (i16)(200 + (S(x * 4 + a) >> 7) + (S(x * 9 - a) >> 8)); } }
static void span(u16 *b, int y0, int y1, u16 c) { if (y0 < 0) y0 = 0; if (y1 > 240) y1 = 240; if (y0 >= y1) return; u16 *p = b + 240 - y1; int n = y1 - y0; if ((uintptr_t)p & 2) { *p++ = c; n--; } u32 w = c | (u32)c << 16; for (; n >= 2; n -= 2, p += 2) *(ua *)p = w; if (n) *p = c; }
static void slope(u16 *b, const i16 *l, int x, int num, int off, bool down, u16 c) { // everything above (or below) an outline whose steep parts are smoothed; outline = l * num / 4 + off
  int p = l[x ? x - 1 : 0], q = l[x], n = l[x < 399 ? x + 1 : 399]; int a = (p + q) * num / 8 + off, e = (q + n) * num / 8 + off; if (a > e) { int t = a; a = e; e = t; } if (down) span(b, 0, a, c); else span(b, e, 240, c); int h = e - a; if (h > 0) for (int y = a < 0 ? 0 : a; y < e && y < 240; y++) { int t = ((y - a) * 2 + 1) * 16 / h; b[239 - y] = g_mix(b[239 - y], c, down ? 32 - t : t); } }
static void antler(surf_t *s, f32 x, f32 y, f32 a, f32 L, f32 w, int d, f32 sw, u16 c1, u16 c2) { f32 x1 = x + mx_sin(a) * L, y1 = y - mx_cos(a) * L; leaf(s, x, y, x1, y1, w, L * 0.12f, c1, c2); if (!d) return; f32 mx = lerp(x, x1, 0.45f), my = lerp(y, y1, 0.45f); antler(s, mx, my, a - 0.13f - sw, L * 0.62f, w * 0.72f, d - 1, sw, c2, c1); antler(s, lerp(x, x1, 0.62f), lerp(y, y1, 0.62f), a + 0.12f - sw, L * 0.6f, w * 0.7f, d - 1, sw, c1, c2); }
static void gar_draw(vctx *c, surf_t *s) { ua *cur = b0, *prv = b1; f32 t = c->t; int z0 = vz_px(c, -1), z1 = vz_px(c, -0.6f), z2 = vz_px(c, 0.1f), kk = (int)(c->kick * 12);
  u16 sky[5] = { hex(0x0A0A12), hex(0x141022), hex(0x24122A), hex(0x3C1430), hex(0x481628) }, red2 = g_mix(hex(0xC81E1C), hex(0xFF7030), kk), g1 = hex(0x0C5A46), g2 = g_mix(hex(0x159064), hex(0x5CE08C), kk), g3 = hex(0x064034), g4 = hex(0x38B878);
#define AT(z) (x - (z) < 0 ? 0 : x - (z) > 399 ? 399 : x - (z))
  for (int x = 0; x < 400; x++) { u16 *b = (u16 *)cur; int xa = AT(z0), xb = AT(z1), xc = AT(z2); int sh = S(x * 3 + (int)(t * 20)) >> 6; for (int i = 0; i < 5; i++) span(b, i ? 34 * i + 14 + sh * (i & 1 ? 1 : -1) : 0, 34 * i + 80, sky[i]); slope(b, lay[8], xa, 4, 0, 0, hex(0x4A1638)); slope(b, lay[8], xa, 4, 12, 0, hex(0x6A1C3C)); slope(b, lay[9], xa, 4, 0, 0, hex(0x8E2838)); slope(b, lay[9], xa, 4, 16, 0, hex(0xB23C30));
    slope(b, lay[0], xa, 4, 0, 1, hex(0x5A1026)); slope(b, lay[0], xa, 3, -8, 1, hex(0x34102A)); slope(b, lay[1], xb, 4, 0, 1, hex(0xF0561E)); slope(b, lay[1], xb, 4, -6, 1, red2); slope(b, lay[2], xb, 4, 0, 1, hex(0x8C1420)); slope(b, lay[2], xb, 3, -8, 1, hex(0x4C0E1C)); slope(b, lay[3], xc, 4, 0, 1, hex(0x0A0810));
    slope(b, lay[4], xb, 4, 0, 0, g4); slope(b, lay[4], xb, 4, 6, 0, g2); slope(b, lay[5], xb, 4, 0, 0, g1); slope(b, lay[6], xc, 4, 0, 0, g2); slope(b, lay[6], xc, 4, 9, 0, hex(0x0E7454)); span(b, lay[7][xc], 240, g1); span(b, lay[7][xc] + 16 + (sh >> 1), 240, g3); span(b, lay[7][xc] + 30 - sh, 240, hex(0x04281F));
    emit(s->px + x * 240, cur, x ? prv : cur); ua *q = cur; cur = prv; prv = q; }
  f32 sw = 0.012f * mx_sin(t * 0.13f) + 0.012f * mx_sin(c->beat * 0.5f), grow = 0.9f + 0.1f * mx_sin(t * 0.03f) + 0.08f * c->mid; u16 o1 = hex(0xF08024), o2 = hex(0xB84418); int za = vz_px(c, 0.3f);
  antler(s, 52 + za, 246, -0.03f + sw, 96 * grow, 6.5f, 2, sw, o1, o2); antler(s, 350 + za, 246, 0.03f + sw, 100 * grow, 6.5f, 2, sw, o1, o2); antler(s, 200 + za, 248, sw, 62 * grow, 5.5f, 2, sw, o1, o2);
  static const i16 fr[9][3] = { { 146, 134, 25 }, { 256, 136, 26 }, { 108, 166, 23 }, { 294, 168, 23 }, { 200, 122, 29 }, { 160, 178, 27 }, { 243, 180, 27 }, { 202, 162, 31 }, { 203, 200, 21 } };
  for (int i = 0; i < 9; i++) { f32 r = fr[i][2] * (0.92f + 0.24f * bsw[i] + 0.05f * mx_sin(t * 0.2f + i * 0.37f)), x = fr[i][0] + vz_px(c, 0.45f + i * 0.06f) + 3 * mx_sin(t * 0.09f + i * 0.3f), y = fr[i][1] + 3 * mx_sin(t * 0.07f + i * 0.21f), ph = t * 0.05f + i * 0.27f, d = i < 4 ? (i & 1 ? 1 : -1) : i & 1 ? -0.6f : 0.6f;
    f32 g = 0.5f + 0.5f * mx_sin(t * 0.03f + i * 0.29f), an = d * (0.09f + 0.07f * g) + 0.03f * mx_sin(c->beat * 0.5f + i * 0.21f), tx = x + mx_sin(an) * r * (1.65f + 0.3f * g), ty = y - mx_cos(an) * r * (1.65f + 0.3f * g); // a comma: fruit and flame in one
    u16 k0 = hex(i & 1 ? 0x4A0A18 : 0x640E1C), k1 = hex(i % 3 == 1 ? 0x8E1220 : i % 3 ? 0xB01A20 : 0xC8261E), k2 = g_mix(hex(i % 3 == 1 ? 0xC02420 : 0xE23420), hex(0xFF6428), (int)(bsw[i] * 28)), k3 = g_mix(hex(0xF2602C), hex(0xFFC850), (int)(bsw[i] * 32));
    leaf(s, x - d * r * 0.25f, y - r * 0.2f, tx, ty, r * 0.62f, -d * r * 0.36f, k1, k0); blob(s, x - d * r * 0.09f, y + r * 0.12f, r, 1.02f, 0.06f, ph, k0); blob(s, x, y, r * 0.95f, 1, 0.06f, ph, k1);
    leaf(s, x - d * r * 0.55f, y + r * 0.42f, x + d * r * 0.35f + (tx - x) * 0.30f, y + (ty - y) * 0.52f, r * 0.56f, -d * r * 0.42f, k2, k2); leaf(s, x - d * r * 0.18f, y + r * 0.40f, x + d * r * 0.30f + (tx - x) * 0.20f, y + (ty - y) * 0.30f, r * 0.27f, -d * r * 0.26f, k3, k3); } }

// ================================================================== 4 Vortex: a polar mosaic, red, green, blue and black, turning for ever
#define VA 14
#define VR 7
typedef struct { u16 tex[512 * 512]; u16 pa[GN][GM], pr[GN][GM]; } vor_t; static u16 vtone[NC]; static f32 vrot, vzoom, vtw;
static void vor_init(vctx *c) { vor_t *m = c->mem; prep(); b_begin(0); vrot = vzoom = vtw = 0; f32 su[9], sv[9]; int ids[9], cx = -9, cy = -9; // angle x ln r, periodic both ways: 2 pi x pi
  for (int a = 0; a < 512; a++) { int wa = S(a * 4), wb = S(a * 6 + 300); for (int r = 0; r < 512; r++) { f32 u = (a + (S(r * 6 + (wa >> 4)) * 17 + S(r * 12 + a * 8) * 7) * (1 / 1024.0f)) * (VA / 512.0f) + VA, v = (r + (wb * 17 + S(a * 14 - r * 4) * 9) * (1 / 1024.0f)) * (VR / 512.0f) + VR; int gx = (int)u, gy = (int)v; f32 d1 = 99; int w = 0;
    if (gx != cx || gy != cy) { cx = gx; cy = gy; for (int k = 0; k < 9; k++) { int p = gx + k % 3 - 1, q = gy + k / 3 - 1; u32 h = hsh((u32)(p + VA) % VA, (u32)(q + VR) % VR, 6); su[k] = p + 0.5f + ((h & 1023) * (1 / 1023.0f) - 0.5f) * 0.85f; sv[k] = q + 0.5f + ((h >> 10 & 1023) * (1 / 1023.0f) - 0.5f) * 0.85f; ids[k] = (p + VA) % VA * VR + (q + VR) % VR + 1; } }
    for (int k = 0; k < 9; k++) { f32 x = u - su[k], y = v - sv[k], d = x * x + y * y; if (d < d1) { d1 = d; w = k; } }
    m->tex[a * 512 + r] = (u16)(ids[w] << 3 | (int)mx_clamp(1.8f + (u - su[w]) * 1.6f + (v - sv[w]) * 2.2f, 0, 3)); } }
  for (int i = 0; i < GN; i++) for (int j = 0; j < GM; j++) { f32 x = i * 4 - 208.0f, y = j * 4 - 120.0f; if (x == 0 && y == 0) x = 1; f32 lr = mx_log2(x * x + y * y) * 0.5f; m->pa[i][j] = (u16)(i32)(mx_atan2(y, x) * 65536); m->pr[i][j] = (u16)(i32)(lr * (65536 * 0.22064f)); } // ln r / pi
  static const u32 q[] = { 0x07070C, 0x12121C, 0xC01C1C, 0xE84428, 0x0A7A50, 0x22A864, 0x0E4C8C, 0x1C78B0, 0x8A1420, 0xF08838 }; for (int i = 1; i <= VA * VR; i++) vtone[i] = hex(q[hsh((u32)i, 3, 9) % 10]); }
static void vor_step(vctx *c) { f32 dt = c->dt; vrot += dt * (0.012f + 0.03f * c->energy + 0.05f * c->kick) * (mx_sin(c->t * 0.007f + 0.2f) > -0.3f ? 1 : -1); vzoom += dt * (0.016f + 0.02f * c->energy + 0.10f * c->kick * c->kick); vrot -= mx_floor(vrot); vzoom -= mx_floor(vzoom); vtw = 0.55f + 0.35f * mx_sin(c->t * 0.011f) + 0.05f * mx_sin(c->bar);
  for (int i = 1; i <= VA * VR; i++) { int gv = (i - 1) % VR, ga = (i - 1) / VR; f32 lr = (gv + 0.5f) / VR + vzoom - 0.02f; lr -= mx_floor(lr); f32 k = (lr - 0.02f) + (lr < 0.02f ? 1 : 0); k = mx_exp2((k - 0.72f) * 4.5324f) * 0.84f; // radius now, 1 = about 230 px
    f32 w = (k - c->phase * 1.15f) * 8, hit = c->kick * 0.9f / (1 + w * w), bn = c->band[(ga * 3 + gv) % 32]; u16 q = vtone[i]; f32 far = mx_clamp((k - 0.62f) * 1.3f, 0, 0.7f); q = g_mix(q, 0x0843, (int)(far * 24)); f32 warm = mx_clamp((0.36f - k) * 3.2f, 0, 0.8f); q = g_mix(q, q >> 11 > 12 ? hex(0xF8B030) : lift(q), (int)(warm * 32 * h01((u32)i, 2, 2)));
    q = g_mix(q, hex(0xFFE890), (int)(mx_clamp(hit * 0.7f + bn * 0.28f, 0, 0.8f) * 24)); shade8(&pal[0][i * 8], q, 0x0002); } }
static void vor_draw(vctx *c, surf_t *s) { const vor_t *m = c->mem; const u16 *tx = m->tex, *pl = pal[0] + 3; ua *cur = b0, *prv = b1; u32 A[GM], R[GM]; u32 rot = (u32)(i32)(vrot * 65536), zo = (u32)(i32)(-vzoom * 65536); int tw = (int)(vtw * 256), dz = vz_px(c, 1);
  for (int x = 0; x < 400; x++) { int xx = x + 8 - (x < 200 ? dz * x / 200 : dz * (399 - x) / 200) * -1; if (xx < 0) xx = 0; int i = xx >> 2, f = xx & 3; const u16 *a = m->pa[i], *b = m->pa[i + 1], *p = m->pr[i], *q = m->pr[i + 1];
    for (int j = 0; j < GM; j++) { u32 r = (u32)(p[j] * 4 + (i16)(u16)(q[j] - p[j]) * f) >> 2; A[j] = (u32)(((i32)(a[j] * 4u) + (i16)(u16)(b[j] - a[j]) * f) >> 2) + rot + ((r * (u32)tw) >> 9); R[j] = r + zo; }
    u16 *o = (u16 *)cur + 239; for (int j = 0; j < 60; j++) { u32 u = A[j] & 0xFFFF, v = R[j] & 0xFFFF; i32 du = (i16)(u16)(A[j + 1] - A[j]) >> 2, dv = (i16)(u16)(R[j + 1] - R[j]) >> 2; for (int k = 0; k < 4; k++) { *o-- = pl[tx[(u << 2 & 0x3FE00) | (v >> 7 & 511)]]; u += (u32)du; v += (u32)dv; } }
    emit(s->px + x * 240, cur, x ? prv : cur); ua *t = cur; cur = prv; prv = t; }
  f32 r = 17 + 5 * c->kick + 2 * mx_sin(c->t * 0.1f), X = 200 + dz * 0.8f, ph = c->t * 0.04f; blob(s, X + 1, 121, r + 7, 0.94f, 0.12f, ph, hex(0x4A0A16)); blob(s, X, 120, r, 0.95f, 0.13f, ph + 0.1f, hex(0xC4221A)); // the eye: a sprout in a red seed
  static const f32 sp[4][3] = { { 0, 1.75f, 0.42f }, { 0.31f, 1.15f, 0.34f }, { 0.62f, 1.35f, 0.36f }, { 0.12f, 0.8f, 0.22f } }; for (int k = 0; k < 4; k++) { f32 a = sp[k][0] - vrot * 2 + 0.02f * mx_sin(c->t * 0.17f + k * 0.3f), L = r * sp[k][1] * (0.85f + 0.4f * c->band[k * 5 + 2]); leaf(s, X - mx_cos(a) * r * 0.2f, 120 - mx_sin(a) * r * 0.2f, X + mx_cos(a) * L, 120 + mx_sin(a) * L, r * sp[k][2], r * 0.5f, hex(k & 1 ? 0xF0E860 : 0xB4DC40), hex(k & 1 ? 0xB4DC40 : 0x3C9C48)); } }

// ================================================================== 5 Scallop Choir: mirrored fans of small facets, light travelling outwards through each
static const i16 fan[9][3] = { { 0, 262, 74 }, { 118, 252, 92 }, { 206, 214, 84 }, { 0, 180, 86 }, { 92, 158, 76 }, { 178, 122, 88 }, { 0, 84, 82 }, { 104, 62, 84 }, { 200, 20, 260 } }; static i8 fk[NC]; static f32 fr1[NC], glow[9];
static void uv_choir(f32 x, f32 y, f32 *u, f32 *v) { x = fabs1(x - 199.5f); y += 3 * mx_sin(x * 0.012f); int k = 0; f32 dx = 0, dy = 0, r = 0; for (; k < 9; k++) { dx = x - fan[k][0]; dy = y - fan[k][1]; r = dx * dx + dy * dy; if (r < fan[k][2] * fan[k][2] || k == 8) break; } r = mx_sqrt(r); f32 a = mx_atan2(dy, dx); if (a > 0.25f) a -= 1; f32 w = fan[k][2] < 200 ? 15.5f : 24, rr = r * (1 / w); int ring = (int)rr; f32 cnt = ring < 1 ? 3 : 4 + ring * 5; *v = rr + k * 24 - 98; *u = a * cnt + 0.35f * mx_sin(rr * 0.5f + a * 3) + 0.5f * (ring & 1); }
static void cho_init(vctx *c) { prep(); static const u32 a[] = { 0xFFF4A0, 0xFFD23C, 0xFA8E24, 0xEE4A34, 0xD42464, 0x92248C, 0x4E2A9C, 0x243C98, 0x142458 }; mkramp(rampA, a, 9); static const u32 b[] = { 0xFFF0A8, 0xA8E060, 0x30B884, 0x1888A0, 0x2050A0, 0x3A2A80, 0x702878, 0xA02850, 0x401030 }; mkramp(rampB, b, 9); build(0, c->mem, uv_choir, M_FINE, 41, 0.42f); for (int i = 0; i < 9; i++) glow[i] = 0;
  for (int i = 1; i < nc[0]; i++) { f32 v = ce[0][i].gy - 1024 + 100.5f; // two spare rings keep the fans apart
    int k = (int)(v * (1 / 24.0f)); k = mx_iclamp(k, 0, 8); fk[i] = (i8)k; fr1[i] = (v - 2 - k * 24 > 0 ? v - 2 - k * 24 : 0) * (k == 8 ? 24 / 260.0f : 15.5f / fan[k][2]); } }
static void cho_step(vctx *c) { f32 t = c->t; warp(t, 3 + 2 * c->mid, 1 + 1.5f * c->high, 4 + 3 * c->bass); for (int i = 0; i < GN; i++) for (int j = 0; j < GM; j++) fz[i][j] = (u8)j; // lower rows nearer
  int b = (int)c->beat, on = b & 3; f32 hue = smooth(0.5f + 0.9f * mx_sin(t * 0.009f + 0.70f)); for (int i = 0; i < 9; i++) { f32 want = (i % 4 == on || i == 8) ? c->kick : 0; want = want > c->band[i * 3] * 0.6f ? want : c->band[i * 3] * 0.6f; glow[i] += (want - glow[i]) * (want > glow[i] ? 0.6f : 0.12f); }
  for (int i = 1; i < nc[0]; i++) { int k = fk[i]; f32 r = fr1[i], g = glow[k], ph = c->beat * 0.25f + k * 0.25f; ph -= mx_floor(ph); f32 w = (r - ph * 1.3f) * 6, wv = 0.20f / (1 + w * w); f32 h = r * 0.95f + 0.06f + (ce[0][i].r - 0.5f) * 0.24f - g * 0.22f - wv + 0.05f * mx_sin(t * 0.07f + k * 0.13f); if (k == 8) h = 0.42f + r * 0.7f + (ce[0][i].r - 0.5f) * 0.3f - wv; shade8(&pal[0][i * 8], g_mix(tone(rampA, h), tone(rampB, h), (int)(hue * 32 * ((k & 1) || hue > 0.9f ? 1 : 0.3f))), 0x1006); } }
static void cho_draw(vctx *c, surf_t *s) { paint(c, s, c->mem, pal[0], NULL, NULL); }

// ================================================================== 6 Mutation: a black, orange and blue leaf mosaic that opens, cell by cell, onto the next one
#define KEY 0x0020
static int mcur, mprog, mst; static f32 mopen[NC], mrot; static u32 mseed; static i32 mord;
static void uv_leafy(f32 x, f32 y, f32 *u, f32 *v) { f32 cs = mx_cos(mrot), sn1 = mx_sin(mrot), a = x * cs + y * sn1, b = y * cs - x * sn1; *u = a * (1 / 27.0f) + 0.62f * mx_sin(b * 0.0105f + mrot) + 0.22f * mx_sin(b * 0.026f + a * 0.008f); *v = b * (1 / 52.0f) + 0.40f * mx_sin(a * 0.0125f + mrot * 3) + 0.14f * mx_sin(a * 0.029f); }
static u16 *mmap(vctx *c, int w) { return (u16 *)c->mem + w * MW * MH; }
static void mta_init(vctx *c) { prep(); mcur = 0; mst = 0; mprog = 0; mseed = 100; mrot = 0.12f; mord = 0; for (int i = 0; i < NC; i++) mopen[i] = 0; build(0, mmap(c, 0), uv_leafy, M_INNER, mseed, 0.92f); }
static const u32 LP[4][6] = { { 0x0C0C12, 0x1A1218, 0xF09A1C, 0xF6B83C, 0x6EC0DC, 0x5C2024 }, { 0x140810, 0x3A1020, 0xE8401C, 0xF6C244, 0x2E9C70, 0x8A1C28 }, { 0x08141C, 0x10304A, 0x2A9CB8, 0xBCDC58, 0xF0662A, 0x1C5C5A }, { 0x160C20, 0x34184E, 0xD43A70, 0xF8A03C, 0x7A5CC0, 0x6A1840 } };
static void mta_step(vctx *c) { f32 t = c->t; warp(t, 8 + 4 * c->bass, 1 + 1.5f * c->mid, 6); int nx = !mcur;
  if (mst == 0) { if (mprog == 0) { mseed++; mrot = h01(mseed, 1, 1) * 0.5f; b_begin(nx); } b_cols(nx, mmap(c, nx), uv_leafy, M_INNER, mseed, 0.92f, mprog, mprog + 8); mprog += 8; if (mprog >= MW) { b_end(nx); mst = 1; } }
  else if (mst == 1) { if (c->on_bar) { mst = 2; mord = 0; } } // wait for the bar, then a few cells open on each half beat
  f32 cx = 400 * h01(mseed, 5, 5), cy = 240 * h01(mseed, 6, 6); if (mst == 2) { mord++; bool all = true; f32 lim = mord * (1.1f + 1.2f * c->energy) + c->kick * 30; for (int i = 1; i < nc[mcur]; i++) { cell_t *e = &ce[mcur][i]; f32 dx = e->x - cx, dy = e->y - cy; if (mx_sqrt(dx * dx + dy * dy) + e->r * 90 < lim || mopen[i] > 0) mopen[i] += c->dt * 1.7f * (0.5f + c->kick); if (mopen[i] < 1) all = false; } if (all) { mcur = nx; mst = 0; mprog = 0; for (int i = 0; i < NC; i++) mopen[i] = 0; } }
  for (int w = 0; w < 2; w++) { if (w != mcur && mst < 2) continue; u32 sd = mseed - (w == mcur); const u32 *lp = LP[sd & 3]; for (int i = 1; i < nc[w]; i++) { cell_t *e = &ce[w][i]; static const u8 dk[4] = { 0, 1, 5, 0 }, br[4] = { 2, 4, 3, 4 }; int k = (e->gx + e->gy) & 1 ? dk[(int)(e->r * 3.99f)] : br[(int)(e->r * 3.99f)]; f32 fl = c->band[(e->gx * 5 + e->gy * 3) & 31]; u16 q = hex(lp[k]), hi = g_mix(q, k < 2 || k == 5 ? hex(lp[5]) : 0xFFF5, (int)(5 + 18 * fl)); int bd = 1 + (int)(fl * 4.5f); u16 *d = &pal[w][i * 8]; f32 th = w == mcur && mopen[i] > 0 ? 8 - 9 * smooth(mopen[i] * 1.1f) : 9; for (int j = 0; j < 8; j++) d[j] = j >= th ? KEY : j > 7 - bd ? hi : q; } } }
static void mta_draw(vctx *c, surf_t *s) { const u16 *ma = mmap(c, mcur), *pa = pal[mcur], *pb = pal[!mcur]; int off = (int)(mmap(c, !mcur) - ma), z = vz_px(c, 0.7f), zb = -2 * z * MH; ua *cur = b0, *prv = b1; int U[GM], V[GM];
  for (int x = 0; x < 400; x++) { int i = (x + 8) >> 2, f = (x + 8) & 3, g = 4 - f; for (int j = 0; j < GM; j++) { U[j] = fu[i][j] * g + fu[i + 1][j] * f; V[j] = fv[i][j] * g + fv[i + 1][j] * f; } u16 *o = (u16 *)cur + 239; const u16 *mb = ma + (x + MG - z) * MH + MG;
    for (int j = 0; j < 60; j++) { const u16 *m = mb + ((U[j] + U[j + 1]) >> 7) * MH + j * 4; int v = V[j], dv = ((V[j + 1] - V[j]) >> 2) + 64; for (int k = 0; k < 4; k++, v += dv) { const u16 *q = m + (v >> 6); u16 p = pa[*q]; if (p == KEY) p = pb[q[off - zb]]; *o-- = p; } }
    emit(s->px + x * 240, cur, x ? prv : cur); ua *t = cur; cur = prv; prv = t; } }

// ================================================================== 7 Visual Melody: ribbons of the spectrum streaming by, cut into blades
#define NR 11
typedef struct { u16 th[512][NR]; i16 top[512]; } mel_t; static f32 mpos, mth[NR]; static i32 mhead;
static void mel_push(mel_t *m, i32 X) { int k = X & 511; f32 sum = 0; u16 *q = m->th[k]; f32 v[NR]; for (int i = 0; i < NR; i++) { f32 idle = 0.5f + 0.5f * mx_sin(X * (0.0016f + 0.0005f * i) + i * 0.27f), w = mth[i]; v[i] = 9 + 13 * idle + 26 * w; sum += v[i]; } f32 g = 262 * 16 / sum; for (int i = 0; i < NR; i++) q[i] = (u16)(v[i] * g); m->top[k] = (i16)(16 * (-11 + 10 * mx_sin(X * 0.0021f) + 5 * mx_sin(X * 0.0057f))); }
static void mel_init(vctx *c) { prep(); mel_t *m = c->mem; for (int i = 0; i < NR; i++) mth[i] = 0.25f; mpos = 500; mhead = 500; for (i32 X = 0; X <= 500; X++) mel_push(m, X); static const u32 a[] = { 0x12163C, 0x1C3E8C, 0x1C82A4, 0x28A468, 0x9CC83C, 0xFCDC3C, 0xFA9A20, 0xEE4C1C, 0xB81C24, 0x74122A, 0x2C0C20 }; mkramp(rampA, a, 11); }
static void mel_step(vctx *c) { mel_t *m = c->mem; mpos += c->dt * (46 + 22 * c->energy); if (mpos > 1000000) { mpos -= 983040; mhead -= 983040; } for (int i = 0; i < NR; i++) { f32 b = c->band[1 + i * 2], b2 = c->band[2 + i * 2]; b = b > b2 ? b : b2; mth[i] += (b * b * 1.3f - mth[i]) * (b * b * 1.3f > mth[i] ? 0.055f : 0.03f); } while (mhead < (i32)mpos) mel_push(m, ++mhead); }
static void mel_draw(vctx *c, surf_t *s) { const mel_t *m = c->mem; ua *cur = b0, *prv = b1; int kk = (int)(c->kick * 10); f32 drift = 0.035f * mx_sin(c->t * 0.013f);
  static const i16 len[NR] = { 122, 86, 104, 70, 92, 64, 78, 58, 88, 72, 110 }; u16 col[NR][4]; for (int i = 0; i < NR; i++) { f32 h = i * (1 / 10.0f) + drift; for (int j = 0; j < 4; j++) { static const f32 of[4] = { -0.055f, 0.035f, -0.015f, 0.085f }; u16 q = tone(rampA, mx_clamp(h + of[j], 0, 1)); col[i][j] = j == 0 ? g_mix(q, 0x0002, 9) : j == 3 ? g_mix(q, lift(lift(q)), 14 + kk) : q; } }
  for (int x = 0; x < 400; x++) { u16 *b = (u16 *)cur; int y = -30;
    for (int i = 0; i < NR; i++) { int z = vz_px(c, (i - 5) * 0.2f); i32 X = mhead - 415 + x - z; int k = X & 511; const u16 *th = m->th[k]; int yy = m->top[k]; for (int j = 0; j < i; j++) yy += th[j]; int y1 = (yy + th[i] + 8) >> 4; yy = (yy + 8) >> 4; if (i == NR - 1) y1 = 240; if (yy > y) yy = y < 0 ? 0 : y; int L = len[i]; i32 P = X + 4096 + i * 37 + (S(X * 3 + i * 90) >> 6); int n = P / L, r = P % L; int sh = r * 256 / L, H = y1 - yy; // blades: an S curve from one edge of the ribbon to the other
      int upi = ((n + 1) >> 1) * 5 + i * 3, dni = (n >> 1) * 7 + i, up = upi & 2, dn = (dni & 2) | 1; int cu = (sh * sh >> 8) * (768 - 2 * sh) >> 8, sp = yy + (H * (n & 1 ? cu : 256 - cu) >> 8); span(b, yy, sp, col[i][up]); span(b, sp, y1, col[i][dn]);
      if (H > 26) { int e = (H - 26) * (128 - (sh > 128 ? sh - 128 : 128 - sh)) >> 8; int md = n & 1 ? yy + (H * cu >> 9) : yy + H - (H * cu >> 9); if (e > 0) span(b, md - e, md + e, col[i][(up + 2) & 3 ? (up ^ 2) : 3]); } y = y1; }
    emit(s->px + x * 240, cur, x ? prv : cur); ua *t = cur; cur = prv; prv = t; } }

// ================================================================== 8 Rising Fire: two warped fields cut to tones, flames climbing without end
static u8 ta[1024], tb[256]; static u16 fire[64]; static i16 hA[GN][GM], hB[GN][GM];
static void fir_init(vctx *c) { (void)c; prep(); static const u32 a[] = { 0x080818, 0x0E1440, 0x2A1450, 0x5C1448, 0x961830, 0xCC2418, 0xEC5410, 0xFA8C18, 0xFFC234, 0xFFF08C }; mkramp(rampA, a, 10); for (int i = 0; i < 1024; i++) ta[i] = (u8)(i * 9 / 1024 * 4); for (int i = 0; i < 256; i++) tb[i] = (u8)(i < 70 ? 0 : i < 128 ? 3 : i < 190 ? 6 : 9); }
static void fir_step(vctx *c) { f32 t = c->t; static f32 rise; rise += c->dt * (130 + 160 * c->energy + 220 * c->kick); if (rise > 65536) rise -= 65536; int R = (int)rise, t1 = (int)(t * 53), t2 = (int)(t * 31); int lift = (int)(60 + 130 * c->bass + 110 * c->kick);
  for (int i = 0; i < GN; i++) { int x = i * 4 - 8; int bx = (x < 0 ? 0 : x > 399 ? 399 : x) * 24, bi = bx / 400; f32 bf = (bx - bi * 400) * (1 / 400.0f); int bn = (int)(lerp(c->band[bi + 1], c->band[bi + 2], bf) * 170), hump = S(x * 2 + t2 * 2) >> 3, hump2 = S(x * 5 - t2) >> 4; for (int j = 0; j < GM; j++) { int y = j * 4; int w = (S(y * 4 + R + t1 + S(x * 3 + t2) / 3) * (10 + (240 - y) / 9) >> 10) + (S(y * 9 + R * 2 + x * 4) * 8 >> 10), xx = x + w; int a = S(xx * 7 + (S(y * 3 + R) >> 3)), b = S(xx * 17 + (S(y * 6 + R * 2) >> 2) + 200); a = a < 0 ? -a : a; b = b < 0 ? -b : b;
      int h = y * 3 + (y * y >> 8) - 130 + lift + bn + hump + hump2 + ((800 - a) * 30 >> 6) + ((700 - b) * 13 >> 6); hA[i][j] = (i16)mx_iclamp(h, 8, 1015); hB[i][j] = (i16)((S(xx * 9 + y * 5 + R / 2) + S(xx * 4 - y * 7 - R)) * 4); } }
  for (int i = 0; i < 64; i++) { f32 k = (i >> 2) * (1 / 8.3f), o = ((i & 3) - 1.0f) * 0.055f; fire[i] = tone(rampA, k + o + 0.02f * c->kick); } }
static void fir_draw(vctx *c, surf_t *s) { ua *cur = b0, *prv = b1; int A[GM], B[GM], z = vz_px(c, 0.6f), z2 = vz_px(c, -0.5f); static const u8 mixb[10] = { 0, 0, 0, 2, 0, 0, 1, 0, 0, 3 };
  for (int x = 0; x < 400; x++) { int xa = x + 8 - z, xb = x + 8 - z2, i = xa >> 2, f = xa & 3, k = xb >> 2, q = xb & 3; for (int j = 0; j < GM; j++) { A[j] = hA[i][j] * (4 - f) + hA[i + 1][j] * f; B[j] = hB[k][j] * (4 - q) + hB[k + 1][j] * q; }
    u16 *o = (u16 *)cur + 239; for (int j = 0; j < 60; j++) { int a = A[j], da = (A[j + 1] - a) >> 2, b = B[j] + 32768, db = (B[j + 1] - B[j]) >> 2; for (int n = 0; n < 4; n++) { *o-- = fire[ta[a >> 2] + mixb[tb[b >> 8 & 255]]]; a += da; b += db; } }
    emit(s->px + x * 240, cur, x ? prv : cur); ua *t = cur; cur = prv; prv = t; } }

// ================================================================== 9 Violet Dancers: gold bodies that exist only as light passing over crescents
static f32 lit9[NC];
static void uv_scale(f32 x, f32 y, f32 *u, f32 *v) { f32 a = x + 17 * mx_sin(y * 0.0042f + 0.1f) + 7 * mx_sin(y * 0.011f + x * 0.003f), b = y + 15 * mx_sin(x * 0.0040f) + 7 * mx_sin(x * 0.0095f + y * 0.002f + 0.3f); *u = a * (1 / 21.0f); *v = b * (1 / 11.5f); }
static void dan_init(vctx *c) { prep(); for (int i = 0; i < NC; i++) lit9[i] = 0; static const u32 a[] = { 0x1E0C2C, 0x341240, 0x501A4E, 0x701E4C, 0x8E2648, 0xA83248 }, b[] = { 0x8E2648, 0xC84038, 0xEE7A2C, 0xFAB434, 0xFFDC6C, 0xFFF8C8 }; mkramp(rampA, a, 6); mkramp(rampB, b, 6); static const u32 d[] = { 0x101838, 0x18305C, 0x1E4C74, 0x2A6C80, 0x3A5488, 0x503C80 }; mkramp(rampC, d, 6); build(0, c->mem, uv_scale, M_SCALE, 9, 0); }
static f32 seg(const f32 *a, const f32 *b, f32 x, f32 y, f32 r) { f32 dx = b[0] - a[0], dy = b[1] - a[1], px = x - a[0], py = y - a[1], t = mx_clamp((px * dx + py * dy) / (dx * dx + dy * dy + 1), 0, 1); px -= dx * t; py -= dy * t; return 1.35f - (px * px + py * py) * r * 1.45f; }
static void dan_step(vctx *c) { f32 t = c->t; warp(t, 6 + 3 * c->bass, 1.5f + 2 * c->high, 5); f32 j[3][J_N][2]; for (int i = 0; i < 3; i++) { f32 z = 1.22f + 0.1f * mx_sin(t * 0.02f + i * 0.3f); skel(c, 20 + i, 72 + i * 128 + 26 * mx_sin(t * 0.016f + i * 0.37f), 238, z, 1.0f, j[i]); } int tide = (int)(t * 26); f32 cool = smooth(0.5f + 1.2f * mx_sin(t * 0.008f + 0.85f));
  static const u8 bone[10][2] = { { J_HIP, J_NECK }, { J_NECK, J_HEAD }, { J_NECK, J_EL }, { J_EL, J_HL }, { J_NECK, J_ER }, { J_ER, J_HR }, { J_HIP, J_KL }, { J_KL, J_FL }, { J_HIP, J_KR }, { J_KR, J_FR } }; static const f32 thick[10] = { 1 / 210.0f, 1 / 130.0f, 1 / 85.0f, 1 / 75.0f, 1 / 85.0f, 1 / 75.0f, 1 / 120.0f, 1 / 85.0f, 1 / 120.0f, 1 / 85.0f };
  for (int i = 1; i < nc[0]; i++) { cell_t *e = &ce[0][i]; f32 g = 0; for (int d = 0; d < 3; d++) { if (fabs1(e->x - j[d][J_HIP][0]) > 125) continue; for (int b = 0; b < 10; b++) { f32 q = seg(j[d][bone[b][0]], j[d][bone[b][1]], e->x, e->y, thick[b]); if (q > g) g = q; } } g = mx_clamp(g, 0, 1); lit9[i] += (g - lit9[i]) * (g > lit9[i] ? 0.5f : 0.09f); // the body leaves an afterglow
    f32 w = 0.5f + (S((int)(e->x * 4 + e->y * 3) - tide * 2) + S((int)(e->y * 6 - e->x * 2) + tide)) * (0.24f / 1024), h = w * 0.7f + e->r * 0.34f + c->band[(int)(e->x * 0.06f) & 31] * 0.18f; u16 q = g_mix(tone(rampA, h), tone(rampC, h), (int)(cool * 32)); f32 l = lit9[i]; if (l > 0.12f) q = g_mix(q, tone(rampB, l * (0.66f + 0.2f * e->r) + 0.2f * c->kick * l + 0.06f * w), (int)(mx_clamp(l * 2.2f, 0, 1) * 32)); shade8(&pal[0][i * 8], q, 0x1004); }
  for (int a = 0; a < GN; a++) for (int b = 0; b < GM; b++) { int x = a * 4 - 8, m = 0; for (int d = 0; d < 3; d++) { int q = 60 - (int)fabs1(x - j[d][J_HIP][0]); if (q > m) m = q; } fz[a][b] = (u8)(m); } }
static void dan_draw(vctx *c, surf_t *s) { paint(c, s, c->mem, pal[0], NULL, NULL); }

#define CR "After H.R. Ocampo"
const viz_t viz_ocampo[] = {
  { "Genesis", "Ocampo", CR, gen_init, gen_step, gen_draw }, { "Dancing Mutants", "Ocampo", CR, mut_init, mut_step, mut_draw }, { "Mutant Garden", "Ocampo", CR, gar_init, gar_step, gar_draw },
  { "Vortex", "Ocampo", CR, vor_init, vor_step, vor_draw }, { "Scallop Choir", "Ocampo", CR, cho_init, cho_step, cho_draw }, { "Mutation", "Ocampo", CR, mta_init, mta_step, mta_draw },
  { "Visual Melody", "Ocampo", CR, mel_init, mel_step, mel_draw }, { "Rising Fire", "Ocampo", CR, fir_init, fir_step, fir_draw }, { "Violet Dancers", "Ocampo", CR, dan_init, dan_step, dan_draw }, { 0 } };
