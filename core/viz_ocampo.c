// "ocampo": nine pieces after Hernando R. Ocampo (1911-1978). Flat interlocking cells with cusped corners, graded tones, hot spots that wander.
// Engine: a mosaic map (16 bit: cell << 4 | shade << 1, a byte offset into the palette; two columns per pixel) is built once per piece; every frame a coarse displacement field (4 px nodes)
// bends it and a palette of cells x 8 shades is recoloured from the music. Columns are made in a small buffer and written with a 2x2 box filter.
#include "viz.h"
#define MW 448
#define MH 288
#define MG 24                         // margin of the map around the screen
#define GN 107                        // displacement nodes: x = 4 i - 8, y = 4 j
#define GM 61
#define GH 31                         // the mosaics use every second row of nodes: y = 8 j
#define NC 900
typedef u32 __attribute__((may_alias)) ua;
typedef struct { f32 x, y, r; u32 n; i16 gx, gy; } cell_t;
static i16 sn[1024], fu[GN][GH], fv[GN][GH]; static u8 fz[GN][GH];
static cell_t ce[2][NC]; static int nc[2]; static u16 idt[2][64][64], pal[2][NC * 8], rampA[128], rampB[128], rampC[128];
static ua b0[121], b1[121];
#define PX(p, o) (*(const u16 *)(const void *)((const u8 *)(p) + (o)))
static inline i32 S(i32 a) { return sn[a & 1023]; }
static inline u16 mix(u16 a, u16 b, u32 t) { u32 x = (a | (u32)a << 16) & 0x07E0F81F, y = (b | (u32)b << 16) & 0x07E0F81F; x = (x + (((y - x) * t) >> 5)) & 0x07E0F81F; return (u16)(x | x >> 16); } // t 0..32, unchecked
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
static void shade8(u16 *d, u16 c, u16 dark) { u16 l = lift(c), k = mix(dark, c, 15); for (int i = 0; i < 8; i++) d[i] = i < 5 ? mix(k, c, (u32)i * 8) : mix(c, l, (u32)(i - 4) * 10); }
// two neighbouring columns and two neighbouring rows averaged, two pixels per step
static void emit(u16 *restrict dst, const ua *restrict a, const ua *restrict p) {
  ua *d = (ua *)dst; u32 h = (a[0] & p[0]) + (((a[0] ^ p[0]) & 0xF7DEF7DEu) >> 1);
  for (int i = 0; i < 120; i++) { u32 n = i < 119 ? (a[i + 1] & p[i + 1]) + (((a[i + 1] ^ p[i + 1]) & 0xF7DEF7DEu) >> 1) : h >> 16 | (h & 0xFFFF0000u); u32 v = h >> 16 | n << 16; d[i] = (h & v) + (((h ^ v) & 0xF7DEF7DEu) >> 1); h = n; } }

// ---- mosaic builder
typedef void (*uvfn)(f32 x, f32 y, f32 *u, f32 *v);
enum { M_CELL = 0, M_SCALE = 1, M_INNER = 2, M_FINE = 4 };
static struct { int gx, gy, ids[9], w, mode; u32 seed; f32 jit, su[9], sv[9]; } nb;
static int cell_id(int w, int gx, int gy) { u16 *p = &idt[w][gx & 63][gy & 63]; if (!*p) { if (nc[w] >= NC) return NC - 1; *p = (u16)nc[w]; cell_t *c = &ce[w][nc[w]++]; *c = (cell_t){ 0, 0, h01((u32)gx, (u32)gy, 77), 0, (i16)gx, (i16)gy }; } return *p; }
static void b_begin(int w) { memset(idt[w], 0, sizeof idt[w]); memset(ce[w], 0, sizeof ce[w]); nc[w] = 1; }
static int cellat(f32 u, f32 v, f32 *sh) { // which cell, and the tone inside it: arcs around a heart that sits off centre
  u += 1024; v += 1024; int gx = (int)u, gy = (int)v;
  if (nb.mode & M_SCALE) { f32 du = 0, dv = 0; int bx = gx, by = gy; for (int r = gy + 1; r >= gy - 1; r--) { f32 o = (r & 1) * 0.5f; int cx = (int)(u - o + 0.5f); f32 a = (u - o - cx) * 1.72f, b = v - r; if (a * a + b * b < 1.32f) { bx = cx; by = r; du = a; dv = b; break; } } *sh = 0.2f + (du * du + dv * dv) * 2.4f; return cell_id(nb.w, bx, by); }
  if (gx != nb.gx || gy != nb.gy) { nb.gx = gx; nb.gy = gy; for (int k = 0; k < 9; k++) { int a = gx + k % 3 - 1, b = gy + k / 3 - 1; u32 h = hsh((u32)a, (u32)b, nb.seed); nb.su[k] = a + 0.5f + ((h & 1023) * (1 / 1023.0f) - 0.5f) * nb.jit; nb.sv[k] = b + 0.5f + ((h >> 10 & 1023) * (1 / 1023.0f) - 0.5f) * nb.jit; nb.ids[k] = 0; } }
  f32 d1 = 99, d2 = 99; int q = 0; for (int k = 0; k < 9; k++) { f32 a = u - nb.su[k], b = v - nb.sv[k], d = a * a + b * b; if (d < d1) { d2 = d1; d1 = d; q = k; } else if (d < d2) d2 = d; }
  if (!nb.ids[q]) nb.ids[q] = cell_id(nb.w, gx + q % 3 - 1, gy + q / 3 - 1);
  if (nb.mode & M_INNER) *sh = (d2 - d1) * 6; else { f32 a = u - nb.su[q] + (nb.ids[q] & 1 ? 0.24f : -0.24f), b = v - nb.sv[q] - 0.26f; *sh = 3.7f - (a * a + b * b) * 3.6f; }
  return nb.ids[q]; }
// Columns x0..x1 of the map, sub columns per pixel. The cells are convex, so four rows between two samples of one cell are filled without a search.
static void b_cols(int w, u16 *map, uvfn fn, int mode, u32 seed, f32 jit, int x0, int x1, int sub) {
  static f32 nu[2][MH / 4 + 1], nv[2][MH / 4 + 1], cu[MH / 4 + 1], cv[MH / 4 + 1]; int st = 4 * sub, top = mode & M_INNER ? 7 : 3; f32 is = 1.0f / (f32)sub; nb.gx = nb.gy = -999; nb.w = w; nb.mode = mode; nb.seed = seed; nb.jit = jit;
#define ENC(id, s) (u16)((id) << 4 | mx_iclamp((int)(s), 0, top) << 1)
  for (int xb = x0; xb < x1; xb += st) { f32 px0 = (f32)xb * is - MG;
    if (!(mode & M_FINE)) for (int e = 0; e < 2; e++) for (int j = 0; j <= MH / 4; j++) fn(px0 + (f32)(e * 4), (f32)(j * 4 - MG), &nu[e][j], &nv[e][j]);
    for (int x = xb; x < xb + st; x++) { f32 fx = (f32)(x - xb) * 0.25f * is, px = (f32)x * is - MG; u16 *m = map + x * MH;
      for (int j = 0; j <= MH / 4; j++) if (mode & M_FINE) fn(px, (f32)(j * 4 - MG), &cu[j], &cv[j]); else { cu[j] = nu[0][j] + (nu[1][j] - nu[0][j]) * fx; cv[j] = nv[0][j] + (nv[1][j] - nv[0][j]) * fx; }
      f32 sa, sb; int a = cellat(cu[0], cv[0], &sa), b;
      for (int j = 0; j < MH / 4; j++, m += 4, a = b, sa = sb) { b = cellat(cu[j + 1], cv[j + 1], &sb); m[0] = ENC(a, sa); if (x == xb) { cell_t *c = &ce[w][a]; c->x += px; c->y += (f32)(j * 4 - MG); c->n++; }
        if (a == b && !(mode & (M_SCALE | M_INNER))) for (int k = 1; k < 4; k++) m[k] = ENC(a, sa + (sb - sa) * 0.25f * (f32)k);
        else for (int k = 1; k < 4; k++) { f32 u, v, s; if (mode & M_FINE) fn(px, (f32)(j * 4 + k - MG), &u, &v); else { u = cu[j] + (cu[j + 1] - cu[j]) * 0.25f * (f32)k; v = cv[j] + (cv[j + 1] - cv[j]) * 0.25f * (f32)k; } int id = cellat(u, v, &s); m[k] = ENC(id, s); } } } } }
static void b_end(int w) { for (int i = 1; i < nc[w]; i++) { cell_t *c = &ce[w][i]; if (c->n) { f32 k = 1.0f / (f32)c->n; c->x *= k; c->y *= k; } else { c->x = c->y = -30; } } }
static void build(int w, u16 *map, uvfn fn, int mode, u32 seed, f32 jit) { b_begin(w); b_cols(w, map, fn, mode, seed, jit, 0, MW * 2, 2); b_end(w); } // 516096 bytes

// ---- displacement field: slow swell plus a finer flutter; amplitudes in px
static void warp(f32 t, f32 a, f32 b, f32 up) { int t1 = (int)(t * 61), t2 = (int)(t * 43), t3 = (int)(t * 137), ia = (int)(a * 16), ib = (int)(b * 16), iu = (int)(up * 16);
  for (int i = 0; i < GN; i++) { int x = i * 4 - 8, wx = S(x * 3 + t2) >> 2, wy = S(x * 5 - t1), x3 = x * 3, x4 = x * 4; for (int j = 0; j < GH; j++) { int y = j * 8;
    int u = (S(y * 4 + t1 + wx) * ia + S(y * 11 - x3 + t3) * ib) >> 10, v = (S(x4 + y * 2 + t2) * iu + (wy * S(y * 7 + t3) >> 10) * ib) >> 10;
    fu[i][j] = (i16)mx_iclamp(u, -272, 272); fv[i][j] = (i16)mx_iclamp(v, -320, 320); } } }
typedef struct { const i16 *sx; const u8 *csh; const i16 *lim, *sc; } drape_t; // per column: source x in half pixels, extra shade, lower edge, vertical scale (256 = 1)
static void paint(const vctx *c, surf_t *s, const u16 *map, const u16 *pl, const drape_t *d, void (*below)(u16 *cur, int x, int y0)) {
  int zs = vz_px(c, 1); ua *cur = b0, *prv = b1; int U[GH], V[GH]; // fz: how far a place comes forward, 64 = the full distance
  for (int x = 0; x < 400; x++) { int i = (x + 8) >> 2, f = (x + 8) & 3, g = 4 - f; const i16 *a = fu[i], *b = fu[i + 1], *p = fv[i], *q = fv[i + 1]; const u8 *z = fz[i];
    int lim = d ? d->lim[x] : 240, sc = d ? d->sc[x] : 256, runs = (lim + 7) >> 3; for (int j = 0; j <= runs; j++) { U[j] = a[j] * g + b[j] * f - z[j] * zs; V[j] = p[j] * g + q[j] * f; }
    const u16 *pp = pl + (d ? d->csh[x] : 3), *mb = map + ((d ? d->sx[x] : x * 2) + MG * 2) * MH + MG; u16 *o = (u16 *)cur + 239;
    for (int j = 0; j < runs; j++, o -= 8) { int k = U[j] * 8, e = U[j + 1] - U[j], v = V[j] + j * sc * 2, dv = ((V[j + 1] - V[j]) >> 3) + (sc >> 2); k += e;
#define TWO(n) { const u16 *m = mb + (k >> 8) * MH; o[-(n)] = PX(pp, m[v >> 6]); v += dv; o[-(n) - 1] = PX(pp, m[v >> 6]); v += dv; k += e * 2; }
      TWO(0) TWO(2) TWO(4) TWO(6) }
    if (lim < 240 && below) below((u16 *)cur, x, lim);
    emit(s->px + x * 240, cur, x ? prv : cur); ua *t = cur; cur = prv; prv = t; } }

// ---- crisp polygons with smooth edges, straight to the surface
static void span(u16 *b, int y0, int y1, u16 c) { if (y0 < 0) y0 = 0; if (y1 > 240) y1 = 240; if (y0 >= y1) return; u16 *p = b + 240 - y1; int n = y1 - y0; if ((uintptr_t)p & 2) { *p++ = c; n--; } u32 w = c | (u32)c << 16; for (; n >= 2; n -= 2, p += 2) *(ua *)p = w; if (n) *p = c; }
typedef struct { i32 y; u16 h, inv; } edge_t; // 1/1024 px: where the edge crosses the column, half the height of its slope there, coverage per px
static void poly(surf_t *s, const f32 (*p)[2], int n, u16 col) { static edge_t ed[400][6]; static u8 cn[400]; int lo = 400, hi = -1;
  for (int i = 0; i < n; i++) { int a = (int)mx_clamp(p[i][0], -1, 401); if (a < lo) lo = a; if (a > hi) hi = a; } if (lo < 0) lo = 0; if (hi > 399) hi = 399; if (lo > hi) return; for (int x = lo; x <= hi; x++) cn[x] = 0;
  for (int i = 0; i < n; i++) { const f32 *a = p[i], *b = p[i + 1 < n ? i + 1 : 0]; if (a[0] > b[0]) { const f32 *t = a; a = b; b = t; } f32 dx = b[0] - a[0]; if (dx < 1e-4f || b[0] < 0 || a[0] > 400) continue; int x0 = (int)(mx_clamp(a[0], -1, 400) + 1.5f) - 1, x1 = (int)(mx_clamp(b[0], -1, 400) + 1.5f) - 2; if (x0 < 0) x0 = 0; if (x1 > 399) x1 = 399; if (x0 > x1) continue;
    f32 m = (b[1] - a[1]) / dx, h = mx_clamp(fabs1(m) * 0.5f, 0.5f, 10); int y = (int)(mx_clamp(a[1] + (x0 + 0.5f - a[0]) * m, -2000, 2000) * 1024), st = (int)(mx_clamp(m, -2000, 2000) * 1024); edge_t q = { 0, (u16)(h * 1024), (u16)(4096 / h) };
    for (int x = x0; x <= x1; x++, y += st) if (cn[x] < 6) { edge_t *e = ed[x]; int k = cn[x]++; while (k && e[k - 1].y > y) { e[k] = e[k - 1]; k--; } q.y = y; e[k] = q; } }
  for (int x = lo; x <= hi; x++) for (int k = 0; k + 1 < cn[x]; k += 2) { const edge_t *e = &ed[x][k]; int a = e[0].y, ha = e[0].h, ia = e[0].inv, b = e[1].y, hb = e[1].h, ib = e[1].inv; if (b < -12288 || a > 258048) continue; if (a < -20480) a = -20480; if (b > 266240) b = 266240;
    int y0 = (a - ha) >> 10, y1 = (b + hb) >> 10, t1 = (a + ha + 512) >> 10, t2 = (b - hb - 512) >> 10; if (y0 < 0) y0 = 0; if (y1 > 239) y1 = 239; if (y0 > y1) continue;
    int ca = (((y0 << 10) + 512 - a) * ia >> 10) + 4096; u16 *col0 = s->px + x * 240, *px = col0 + 239; // coverage, 8192 = 1
    if (t1 < t2) { span(col0, t1, t2, col); int l = t1 <= y1 ? t1 - 1 : y1; for (int y = y0; y <= l; y++, ca += ia) if (ca > 255) px[-y] = mix(px[-y], col, ca >= 8192 ? 32 : (u32)ca >> 8); int y = t2 > y0 ? t2 : y0, cb = ((b - (y << 10) - 512) * ib >> 10) + 4096; for (; y <= y1; y++, cb -= ib) if (cb > 255) px[-y] = mix(px[-y], col, cb >= 8192 ? 32 : (u32)cb >> 8); }
    else { int cb = ((b - (y0 << 10) - 512) * ib >> 10) + 4096; for (int y = y0; y <= y1; y++, ca += ia, cb -= ib) { int cv = (ca > 8192 ? 8192 : ca) + (cb > 8192 ? 8192 : cb) - 8192; if (cv > 255) px[-y] = mix(px[-y], col, (u32)cv >> 8); } } } }
static void leaf(surf_t *s, f32 x0, f32 y0, f32 x1, f32 y1, f32 w, f32 bend, u16 ca, u16 cb) { // two toned: spine divides light and dark; blunt at the root, pointed at the tip
  static const f32 pr[9] = { 0.42f, 0.74f, 0.95f, 1, 0.92f, 0.75f, 0.52f, 0.25f, 0 }, wv[8] = { 0, 0.198f, 0.28f, 0.198f, 0, -0.198f, -0.28f, -0.198f }; f32 dx = x1 - x0, dy = y1 - y0, L = mx_sqrt(dx * dx + dy * dy); if (L < 1) return; L = 1 / L; f32 nx = -dy * L, ny = dx * L; f32 p[17][2], sp[9][2];
  for (int i = 0; i < 9; i++) { f32 t = i * 0.125f, k = bend * 4 * t * (1 - t) * (0.6f + 0.8f * t); sp[i][0] = x0 + dx * t + nx * k; sp[i][1] = y0 + dy * t + ny * k; p[i][0] = sp[i][0] + nx * w * pr[i]; p[i][1] = sp[i][1] + ny * w * pr[i]; }
  for (int j = 0; j < 8; j++) { p[16 - j][0] = sp[j][0] - nx * w * pr[j]; p[16 - j][1] = sp[j][1] - ny * w * pr[j]; } poly(s, p, 17, ca); if (ca == cb) return;
  for (int j = 0; j < 8; j++) { p[16 - j][0] = sp[j][0] + nx * w * wv[j]; p[16 - j][1] = sp[j][1] + ny * w * wv[j]; } poly(s, p, 17, cb); }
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
static i16 dsx[400], dlim[400], dsc[400]; static u8 dcs[400]; static u16 sun[340]; static i32 suny, sunw; static f32 opn;
static void uv_genesis(f32 x, f32 y, f32 *u, f32 *v) { f32 dx = x - 200, dy = y - 122; *u = dx * (1 / 23.0f) + 0.55f * mx_sin(dy * 0.0125f + 0.1f) + 0.36f * mx_sin(dx * 0.012f + dy * 0.021f); *v = dy * (1 / 33.0f) + dx * dx * (1 / 21000.0f) + 0.42f * mx_sin(dx * 0.0155f + 0.3f) + 0.28f * mx_sin(dx * 0.027f - dy * 0.011f); }
static const u32 R_HOT[] = { 0x2C080E, 0x520C14, 0x7E101A, 0xAE1618, 0xD62412, 0xEE4A10, 0xF88418, 0xFDBC2C, 0xFFDC58 };
static void gen_init(vctx *c) { prep(); mkramp(rampA, R_HOT, 9); static const u32 st[] = { 0xFFF6B0, 0xFFD040, 0xF88A1C, 0xD83A18, 0x7A1430, 0x2C1440, 0x101436, 0x081024 }; mkramp(rampB, st, 8); for (int i = 0; i < GN; i++) for (int j = 0; j < GH; j++) { int dx = i * 4 - 208, dy = j * 8 - 125, r = (dx * dx + dy * dy) >> 8; fz[i][j] = (u8)(r > 90 ? 0 : (90 - r) * 60 / 90); } build(0, c->mem, uv_genesis, M_CELL, 11, 0.86f); }
static void gen_step(vctx *c) { f32 t = c->t, ph = c->beat * (1 / 64.0f); ph -= mx_floor(ph); ph *= 16; f32 o = smooth((ph - 13.2f) / 1.2f) * (1 - smooth((ph - 15.0f) / 1.0f)); opn = o; // four times four bars, then the curtain rises
  warp(t, 7 + 4 * c->bass, 1.5f + 2.5f * c->mid, 5 + 3 * c->energy);
  for (int x = 0; x < 400; x++) { int a = S(x * 13 + (S(x * 5 + (int)(t * 50)) >> 2) + (int)(t * 40)), b = S(x * 6 - (int)(t * 60)); int f = a * 2 + b; dcs[x] = (u8)mx_iclamp(2 + ((f * (2 + (int)(o * 4)) + 2048) >> 12), 0, 4); f32 e = fabs1((f32)(x - 200)) * (1 / 200.0f); f32 lim = 240 - o * 232 * (1 - e * e * e * 0.86f) + o * 6 * a * (1 / 1023.0f); int L = mx_iclamp((int)lim, 0, 240); dlim[x] = (i16)L; dsc[x] = (i16)(L > 20 ? 240 * 256 / L : 256 * 12); f32 k = (x - 200) * (1 + o * 0.25f * (1 - e)); dsx[x] = (i16)mx_iclamp(400 + (int)(k * 2) + (a * (4 + (int)(o * 10)) >> 10), 0, 799); }
  f32 wave = c->phase * 270, R = 66 + 9 * mx_sin(c->bar) + 10 * mx_sin(t * 0.021f), cxo = 26 * mx_sin(t * 0.013f), lob = t * 0.02f, en = 0.72f + 0.3f * c->energy;
  for (int i = 1; i < nc[0]; i++) { cell_t *e = &ce[0][i]; f32 dx = e->x - 200 - cxo, dy = (e->y - 128) * 1.12f, r = mx_sqrt(dx * dx + dy * dy), an = mx_atan2(dy, dx); f32 q = (r - R) * (1 / 40.0f), ring = 1 / (1 + q * q * (q > 0 ? 1.3f : 2.2f)); f32 lobe = 0.62f + 0.38f * mx_sin(an * 2 + 0.04f + lob) * mx_cos(an * 3 - lob * 2.3f); int bn = (int)(fabs1(an) * 40) + 2; f32 w = (r - wave) * (1 / 34.0f); w = c->kick * 0.26f / (1 + w * w);
    f32 h = 0.19f + ring * lobe * en * 1.02f + (e->r - 0.5f) * 0.34f + 0.24f * c->band[bn] * ring + w - r * 0.0007f + 0.05f * mx_sin(e->r * 7 + t * 0.09f); if (h > 0.8f) h = 0.8f + (h - 0.8f) * 0.5f; shade8(&pal[0][i * 8], tone(rampA, h), 0x4801); }
  suny = 128; f32 pu = 1 + 0.12f * c->kick; for (int i = 0; i < 340; i++) { f32 r = mx_sqrt(i * 256.0f) * pu; int k = (int)(r * (1 / 17.0f) + 0.35f * mx_sin(t * 0.1f)); sun[i] = tone(rampB, (k + (k & 1 ? 1.6f : 0)) * (1 / 14.0f)); } sunw = (int)(t * 47); }
static void gen_below(u16 *cur, int x, int y0) { int dx = x - 200, dy = y0 - suny, r = dx * dx + dy * dy, i = y0; for (; i < 240; i++) { int k = (r + (((S(x * 7 + sunw) + S(i * 9 - sunw) + S(x * 5 - i * 4 + sunw * 2)) * (r >> 5)) >> 10)) >> 8; u16 q = sun[k > 339 ? 339 : k]; int sh = i - y0; cur[239 - i] = sh < 10 ? mix(0x0801, q, (u32)(6 + sh * 2)) : q; r += 2 * dy + 1; dy++; } }
static void gen_draw(vctx *c, surf_t *s) { drape_t d = { dsx, dcs, dlim, dsc }; paint(c, s, c->mem, pal[0], &d, gen_below); }
// ================================================================== 2 Dancing Mutants: leaf people of many kinds before a wall of red fingers
static void uv_thick(f32 x, f32 y, f32 *u, f32 *v) { f32 a = x + 0.16f * y, b = y - x * 0.10f; *u = a * (1 / 19.0f) + 0.75f * mx_sin(b * 0.0072f + 0.1f) + 0.30f * mx_sin(b * 0.017f + a * 0.004f); *v = b * (1 / 52.0f) + 0.55f * mx_sin(a * 0.0085f) + 0.22f * mx_sin(a * 0.021f + 0.2f); }
static u16 mcol[5][8];
static void mut_init(vctx *c) { prep(); static const u32 a[] = { 0x16060E, 0x340A18, 0x5A0E1C, 0x7A141C, 0x4C0E30, 0x8E1C1C, 0xA82A1A, 0x6A1230 }; mkramp(rampA, a, 8);
  static const u32 q[5][4] = { { 0x44580E, 0x8CA41C, 0xD0DC3C, 0xF6F490 }, { 0xA03008, 0xE86A14, 0xFFA428, 0xFFE07C }, { 0x7A5408, 0xC4941A, 0xF4CE3A, 0xFFF4A4 }, { 0x0E4E2C, 0x2C9444, 0x7CCC50, 0xD8F08C }, { 0x9C1430, 0xE03C34, 0xFF7C54, 0xFFD098 } }; for (int i = 0; i < 5; i++) for (int j = 0; j < 8; j++) mcol[i][j] = j & 1 ? g_mix(hex(q[i][j >> 1]), hex(q[i][(j >> 1) < 3 ? (j >> 1) + 1 : 3]), 16) : hex(q[i][j >> 1]); build(0, c->mem, uv_thick, M_CELL, 23, 0.9f); }
static void mut_step(vctx *c) { warp(c->t, 8, 2 + 3 * c->mid, 7); f32 sp = 200 + 150 * mx_sin(c->t * 0.017f), wave = c->phase * 260; for (int i = 1; i < nc[0]; i++) { cell_t *e = &ce[0][i]; f32 dx = fabs1(e->x - sp), dy = fabs1(e->y - 110), r = dx > dy ? dx + 0.4f * dy : dy + 0.4f * dx, w = (r - wave) * (1 / 36.0f); w = c->kick * 0.22f / (1 + w * w); // a glow wanders behind the row; the kick spreads from it
    f32 h = e->r * 0.62f + 0.22f + 0.1f * mx_sin(c->t * 0.05f + e->r * 5) + c->band[(int)(e->r * 31)] * 0.16f + w; u16 q = tone(rampA, h); q = g_mix(q, 0x1003, (int)mx_clamp(r * 0.085f - 2 - w * 40, 0, 20)); shade8(&pal[0][i * 8], q, 0x0801); } }
static void mutant(const vctx *c, surf_t *s, int who, f32 x, f32 y, f32 z, int pl, f32 depth) { f32 j[J_N][2]; skel(c, who, x + vz_px(c, depth), y, z, 0.6f + 0.6f * c->energy, j); const u16 *k = mcol[pl]; f32 fb = c->beat * (1 / 32.0f); u32 ge = (u32)fb; f32 m = smooth((fb - (f32)ge) * 3), g = lerp(h01((u32)who, ge + 65535, 9), h01((u32)who, ge, 9), m) - 0.5f, g2 = lerp(h01((u32)who, ge + 65535, 8), h01((u32)who, ge, 8), m) - 0.5f; f32 fl = mx_sin(c->t * 0.6f + who * 0.21f) * 5 + 6 * c->high; // proportions mutate every eight bars
  int lit = c->kick > 0.5f; f32 w = z * (1 + g * 0.45f), *hip = j[J_HIP], *nk = j[J_NECK], *hd = j[J_HEAD]; const u16 *k1 = mcol[(pl + 2) % 5];
#define LEAF(a, b, ww, bd, q0, q1) leaf(s, j[a][0], j[a][1], j[b][0], j[b][1], (ww) * w, (bd) * z, k[q0], k[q1])
  leaf(s, hip[0], hip[1] - 16 * z, hip[0] - (38 + g * 30) * z, hip[1] + (26 + fl) * z, 10 * w, -9 * z, k[1], k[0]); leaf(s, hip[0], hip[1] - 16 * z, hip[0] + (40 + g2 * 30) * z, hip[1] + (22 - fl) * z, 10 * w, 9 * z, k[0], k[1]);
  if (who & 1) for (int q = 0; q < 2; q++) { f32 *el = j[q ? J_ER : J_EL], sg = q ? 1 : -1, ax = nk[0] + sg * 4 * z, ay = nk[1] + 17 * z, bx = ax + (el[0] - nk[0]) * 1.25f, by = ay - (el[1] - nk[1]) * 0.5f + 6 * z; leaf(s, ax, ay, bx, by, 6 * w, sg * 9 * z, k[2], k[1]); leaf(s, bx - sg * 3 * z, by, bx + sg * (9 + 14 * g2) * z, by - (22 + fl) * z, 5 * w, sg * 6 * z, k1[3], k1[1]); } // a second pair of arms
  for (int q = 0; q < 2; q++) { f32 *kn = j[q ? J_KR : J_KL], *ft = j[q ? J_FR : J_FL], sg = q ? -1 : 1; leaf(s, kn[0] + sg * 3 * z, kn[1] - 7 * z, ft[0] - sg * 12 * z, ft[1] + 3 * z, 8 * w, sg * 9 * z, k[2 + q], k[q]); leaf(s, hip[0], hip[1] - 4 * z, kn[0] - sg * 5 * z, kn[1] + 13 * z, 13 * w, sg * 6 * z, k[3 + q], k[1 + q]); }
  if (depth > 0) for (int q = 0; q < 2; q++) { f32 *el = j[q ? J_ER : J_EL], *h = j[q ? J_HR : J_HL], sg = q ? 1 : -1, vx = (h[0] - el[0]) * 0.42f, vy = (h[1] - el[1]) * 0.42f, mx = h[0] - vx * 0.9f, my = h[1] - vy * 0.9f, f1 = 0.75f + 0.05f * fl; leaf(s, mx, my, mx + vx - sg * vy * f1, my + vy + sg * vx * f1, 3.6f * w, sg * 3 * z, k1[4], k1[4]); leaf(s, mx, my, mx + vx * 0.9f + sg * vy * f1, my + vy * 0.9f - sg * vx * f1, 3.6f * w, -sg * 3 * z, k[1], k[1]); } // nervous fingers
  LEAF(J_EL, J_HL, 8, -10 + g * 14, 4, 2); LEAF(J_ER, J_HR, 8.5f, 10 - g2 * 14, 5, 3); LEAF(J_NECK, J_EL, 9, 5, 3, 1); LEAF(J_NECK, J_ER, 9, -5, 4, 2);
  leaf(s, hip[0], hip[1] + 9 * z, nk[0], nk[1] - 14 * z, 15 * w, 5 * z * (who & 1 ? 1 : -1), k[4 + lit], k[2]); leaf(s, hip[0], hip[1] + 4 * z, lerp(hip[0], nk[0], 0.8f), lerp(hip[1], nk[1], 0.8f), 6 * w, 5 * z, k1[5], k1[3]);
  static const u8 crown[6] = { 3, 0, 2, 4, 3, 5 }; int n = crown[who]; f32 hx = hd[0] - nk[0], hy = hd[1] - nk[1], op = 0.55f + 0.35f * c->kick + 0.5f * g2; for (int q = 0; q < n; q++) { f32 o = (q - (n - 1) * 0.5f) * op * (n > 3 ? 0.75f : 1), l = 1.02f + 0.3f * c->band[(q * 5 + who * 3) & 31] - 0.1f * fabs1(o); leaf(s, nk[0] - hx * 0.05f, nk[1] - hy * 0.05f, nk[0] + (hx - hy * o) * l, nk[1] + (hy + hx * o) * l, (n > 3 ? 5.5f : 7.5f) * w, o * -8 * z, q & 1 ? k1[3] : k[3], q & 1 ? k1[1] : k[1]); }
  if (n == 2) { f32 e = 3 * z; for (int q = 0; q < 2; q++) { f32 o = q ? 0.36f : -0.36f; leaf(s, nk[0], nk[1] + e, nk[0] + (hx - hy * o) * 0.82f, nk[1] + (hy + hx * o) * 0.82f, 8 * w, o * -14 * z, k[6], k[4]); } } else LEAF(J_NECK, J_HEAD, 11, 6, 6, 4); } // two heads or one
static void mut_draw(vctx *c, surf_t *s) { paint(c, s, c->mem, pal[0], NULL, NULL); f32 t = c->t; int sh = (int)(c->beat * (1 / 64.0f)); // back row, then front row; the costumes move along every sixteen bars
  mutant(c, s, 0, 52 + 10 * mx_sin(t * 0.021f), 212, 0.92f, (3 + sh) % 5, -0.8f); mutant(c, s, 2, 350 + 8 * mx_sin(t * 0.019f), 216, 0.98f, (4 + sh) % 5, -0.3f); mutant(c, s, 3, 124 + 14 * mx_sin(t * 0.015f + 0.2f), 236, 1.16f, (2 + sh) % 5, 0.5f); mutant(c, s, 4, 290 + 12 * mx_sin(t * 0.023f + 0.7f), 242, 1.08f, (1 + sh) % 5, 0.8f); mutant(c, s, 5, 207 + 12 * mx_sin(t * 0.018f + 0.5f), 245, 1.1f, sh % 5, 1.0f); }

// ================================================================== 3 Mutant Garden: hanging flames, green peaks, red fruit, orange antlers before a ringed dusk
static i16 lay[10][400], rcp[256]; static u8 spike[256]; static f32 bsw[12], gtr, grd[8]; static u16 grc[8];
static void gar_init(vctx *c) { (void)c; prep(); gtr = 0; for (int i = 0; i < 12; i++) bsw[i] = 0; for (int i = 1; i < 256; i++) rcp[i] = (i16)(8192 / i); static const u32 a[] = { 0xF07848, 0xC83C54, 0x8E2458, 0x5A1A50, 0x341444, 0x1C1030, 0x0C0A18 }; mkramp(rampA, a, 7); for (int i = 0; i < 256; i++) { f32 p = fabs1(i - 128.0f) * (1 / 128.0f), q = 1 - p; spike[i] = (u8)((0.42f * q + 0.58f * q * q * q) * 255); } }
static int tooth(int x, u32 inv, int ph, int seed) { int a = (int)(((u32)x * inv) >> 8) + ph + (S(x * 6 + ph) >> 5), k = a >> 8; int amp = 150 + (int)((hsh((u32)k, (u32)seed, 3) >> 8) * 106ull >> 24); return spike[a & 255] * amp >> 8; }
static void gar_step(vctx *c) { f32 t = c->t; int a = (int)(t * 9), sw = (int)(S((int)(t * 90)) >> 5); for (int i = 0; i < 9; i++) bsw[i] += (c->band[i * 2 + 1] - bsw[i]) * 0.3f;
  gtr += c->dt * (0.12f + 0.25f * c->energy + 0.7f * c->kick); if (gtr >= 2) gtr -= 2; for (int k = 0; k < 8; k++) { int f = (int)gtr; f32 r = ((f32)k + gtr - (f32)f) * 34; grd[k] = r * r; u16 q = tone(rampA, r * (1 / 262.0f)); grc[k] = (k + f) & 1 ? q : g_mix(q, 0x0803, 13); } // rings of dusk open outwards for ever
#define TH(per) (65536u / (per) + 1)
  int hb = (int)(c->bass * 34 + c->kick * 14), hm = (int)(c->mid * 40), hh = (int)(c->high * 34);
  for (int x = 0; x < 400; x++) { int d = S(x * 2 + 256) >> 6; int T = tooth(x, TH(88), a + sw, 1), T2 = tooth(x + 31, TH(70), -a + sw, 2), T3 = tooth(x + 12, TH(104), a / 2 - sw, 3); int bn = (int)(c->band[4 + (x * 15 >> 8)] * 26);
    lay[0][x] = (i16)(-6 + d + (T3 * (236 + hm) >> 8)); lay[1][x] = (i16)(-16 + d + (T * (188 + hb) >> 8)); lay[2][x] = (i16)(-26 + d + (T * (150 + hb) >> 8)); lay[3][x] = (i16)(-14 + (T2 * (96 + hh) >> 8)); // hanging, back to front
    int P = tooth(x + 50, TH(118), -a / 2 - sw, 4), P2 = tooth(x + 5, TH(84), a / 2 + sw, 5); lay[4][x] = (i16)(204 - (P * (172 + bn) >> 8)); lay[5][x] = (i16)(222 - (P * (128 + bn) >> 8)); lay[6][x] = (i16)(214 - (P2 * (84 + bn) >> 8)); int Q = tooth(x + 70, TH(76), a - sw, 6), Q2 = tooth(x + 22, TH(92), -a * 2 / 3 + sw, 7); lay[8][x] = (i16)(214 - (Q * (190 + hm) >> 8)); lay[9][x] = (i16)(226 - (Q2 * (150 + hh) >> 8)); lay[7][x] = (i16)(200 + (S(x * 4 + a) >> 7) + (S(x * 9 - a) >> 8)); } }
static void slope(u16 *b, const i16 *l, int x, int num, int off, bool down, u16 c) { // everything above (or below) an outline whose steep parts are smoothed; outline = l * num / 4 + off
  int p = l[x ? x - 1 : 0], q = l[x], n = l[x < 399 ? x + 1 : 399]; int a = ((p + q) * num >> 3) + off, e = ((q + n) * num >> 3) + off; if (a > e) { int t = a; a = e; e = t; } if (down) span(b, 0, a, c); else span(b, e, 240, c); int h = e - a; if (h > 0) { int k = rcp[h > 255 ? 255 : h], y = a < 0 ? 0 : a, y1 = e < 240 ? e : 240, t = ((y - a) * 2 + 1) * k; for (; y < y1; y++, t += 2 * k) { int w = t >> 9; if (w > 32) w = 32; b[239 - y] = mix(b[239 - y], c, (u32)(down ? 32 - w : w)); } } }
static void antler(surf_t *s, f32 x, f32 y, f32 a, f32 L, f32 w, int d, f32 sw, u16 c1, u16 c2) { f32 x1 = x + mx_sin(a) * L, y1 = y - mx_cos(a) * L; leaf(s, x, y, x1, y1, w, L * 0.12f, c1, c2); if (!d) return; f32 mx = lerp(x, x1, 0.45f), my = lerp(y, y1, 0.45f); antler(s, mx, my, a - 0.13f - sw, L * 0.62f, w * 0.72f, d - 1, sw, c2, c1); antler(s, lerp(x, x1, 0.62f), lerp(y, y1, 0.62f), a + 0.12f - sw, L * 0.6f, w * 0.7f, d - 1, sw, c1, c2); }
static void gar_draw(vctx *c, surf_t *s) { ua *cur = b0, *prv = b1; f32 t = c->t; int z0 = vz_px(c, -1), z1 = vz_px(c, -0.6f), z2 = vz_px(c, 0.1f), kk = (int)(c->kick * 12);
  u16 red2 = g_mix(hex(0xC81E1C), hex(0xFF7030), kk), g1 = hex(0x0C5A46), g2 = g_mix(hex(0x159064), hex(0x5CE08C), kk), g3 = hex(0x064034), g4 = hex(0x38B878), g5 = hex(0x0E7454), g6 = hex(0x04281F), h1 = hex(0x3A1238), h2 = hex(0x561A40), h3 = hex(0x7C2240), h4 = hex(0xA0303A), r0 = hex(0x4A0E26), r1 = hex(0x280C22), r3 = hex(0xF0561E), r4 = hex(0x8C1420), r5 = hex(0x4C0E1C), r6 = hex(0x0A0810); int cx = 200 + z0;
#define AT(z) (x - (z) < 0 ? 0 : x - (z) > 399 ? 399 : x - (z))
  for (int x = 0; x < 400; x++) { u16 *b = (u16 *)cur; int xa = AT(z0), xb = AT(z1), xc = AT(z2), sh = S(x * 3 + (int)(t * 20)) >> 6; f32 dx = (f32)((x - cx) * (x - cx)); span(b, 0, 240, rampA[127]); for (int k = 7; k >= 0; k--) if (grd[k] > dx) { int h = (int)mx_sqrt(grd[k] - dx); span(b, 124 - h, 124 + h, grc[k]); }
    slope(b, lay[8], xa, 4, 0, 0, h1); slope(b, lay[8], xa, 4, 12, 0, h2); slope(b, lay[9], xa, 4, 0, 0, h3); slope(b, lay[9], xa, 4, 16, 0, h4);
    slope(b, lay[0], xa, 4, 0, 1, r0); slope(b, lay[0], xa, 3, -8, 1, r1); slope(b, lay[1], xb, 4, 0, 1, r3); slope(b, lay[1], xb, 4, -6, 1, red2); slope(b, lay[2], xb, 4, 0, 1, r4); slope(b, lay[2], xb, 3, -8, 1, r5); slope(b, lay[3], xc, 4, 0, 1, r6);
    slope(b, lay[4], xb, 4, 0, 0, g4); slope(b, lay[4], xb, 4, 6, 0, g2); slope(b, lay[5], xb, 4, 0, 0, g1); slope(b, lay[6], xc, 4, 0, 0, g2); slope(b, lay[6], xc, 4, 9, 0, g5); span(b, lay[7][xc], 240, g1); span(b, lay[7][xc] + 16 + (sh >> 1), 240, g3); span(b, lay[7][xc] + 30 - sh, 240, g6);
    emit(s->px + x * 240, cur, x ? prv : cur); ua *q = cur; cur = prv; prv = q; }
  f32 sw = 0.012f * mx_sin(t * 0.13f) + 0.012f * mx_sin(c->beat * 0.5f), grow = 0.9f + 0.1f * mx_sin(t * 0.03f) + 0.08f * c->mid; u16 o1 = hex(0xF08024), o2 = hex(0xB84418); int za = vz_px(c, 0.3f);
  antler(s, 52 + za, 246, -0.03f + sw, 96 * grow, 6.5f, 2, sw, o1, o2); antler(s, 350 + za, 246, 0.03f + sw, 100 * grow, 6.5f, 2, sw, o1, o2); antler(s, 200 + za, 248, sw, 62 * grow, 5.5f, 2, sw, o1, o2);
  static const i16 fr[9][3] = { { 146, 134, 25 }, { 256, 136, 26 }, { 108, 166, 23 }, { 294, 168, 23 }, { 200, 122, 29 }, { 160, 178, 27 }, { 243, 180, 27 }, { 202, 162, 31 }, { 203, 200, 21 } };
  f32 ro = 0.055f * mx_sin(t * 0.012f), rs = mx_sin(ro), rk = mx_cos(ro), op = 0.96f + 0.10f * mx_sin(t * 0.017f + 0.2f) + 0.05f * c->bass; // the cluster turns and opens slowly
  for (int i = 0; i < 9; i++) { f32 fx = (fr[i][0] - 201) * op, fy = (fr[i][1] - 160) * op, r = fr[i][2] * (0.92f + 0.24f * bsw[i] + 0.05f * mx_sin(t * 0.2f + i * 0.37f)), x = 201 + fx * rk - fy * rs + vz_px(c, 0.45f + i * 0.06f) + 3 * mx_sin(t * 0.09f + i * 0.3f), y = 158 + fy * rk + fx * rs + 3 * mx_sin(t * 0.07f + i * 0.21f), ph = t * 0.05f + i * 0.27f, d = i < 4 ? (i & 1 ? 1 : -1) : i & 1 ? -0.6f : 0.6f;
    f32 g = 0.5f + 0.5f * mx_sin(t * 0.03f + i * 0.29f), an = d * (0.09f + 0.07f * g) + 0.03f * mx_sin(c->beat * 0.5f + i * 0.21f), tx = x + mx_sin(an) * r * (1.65f + 0.3f * g), ty = y - mx_cos(an) * r * (1.65f + 0.3f * g); // a comma: fruit and flame in one
    u16 k0 = hex(i & 1 ? 0x4A0A18 : 0x640E1C), k1 = hex(i % 3 == 1 ? 0x8E1220 : i % 3 ? 0xB01A20 : 0xC8261E), k2 = g_mix(hex(i % 3 == 1 ? 0xC02420 : 0xE23420), hex(0xFF6428), (int)(bsw[i] * 28)), k3 = g_mix(hex(0xF2602C), hex(0xFFC850), (int)(bsw[i] * 32));
    leaf(s, x - d * r * 0.25f, y - r * 0.2f, tx, ty, r * 0.62f, -d * r * 0.36f, k1, k0); blob(s, x - d * r * 0.09f, y + r * 0.12f, r, 1.02f, 0.06f, ph, k0); blob(s, x, y, r * 0.95f, 1, 0.06f, ph, k1);
    leaf(s, x - d * r * 0.55f, y + r * 0.42f, x + d * r * 0.35f + (tx - x) * 0.30f, y + (ty - y) * 0.52f, r * 0.56f, -d * r * 0.42f, k2, k2); leaf(s, x - d * r * 0.18f, y + r * 0.40f, x + d * r * 0.30f + (tx - x) * 0.20f, y + (ty - y) * 0.30f, r * 0.27f, -d * r * 0.26f, k3, k3); } }

// ================================================================== 4 Vortex: a polar mosaic in graded arms, turning for ever
#define VA 12
#define VR 7
typedef struct { u8 tex[1024 * 512]; u16 pa[GN][GM], pr[GN][GM]; } vor_t; static u16 vtone[VA * VR + 1], vp[256]; static f32 vrot, vzoom, vtw;
static int vor_near(f32 u, f32 v, f32 *sh) { int gx = (int)u, gy = (int)v; if (gx != nb.gx || gy != nb.gy) { nb.gx = gx; nb.gy = gy; for (int k = 0; k < 9; k++) { int p = gx + k % 3 - 1, q = gy + k / 3 - 1; u32 h = hsh((u32)(p + VA) % VA, (u32)(q + VR) % VR, 6); nb.su[k] = p + 0.5f + ((h & 1023) * (1 / 1023.0f) - 0.5f) * 0.85f; nb.sv[k] = q + 0.5f + ((h >> 10 & 1023) * (1 / 1023.0f) - 0.5f) * 0.85f; nb.ids[k] = (p + VA) % VA * VR + (q + VR) % VR; } }
  f32 d1 = 99; int w = 0; for (int k = 0; k < 9; k++) { f32 x = u - nb.su[k], y = v - nb.sv[k], d = x * x + y * y; if (d < d1) { d1 = d; w = k; } } f32 a = u - nb.su[w] + 0.28f, b = v - nb.sv[w] - 0.24f; *sh = 2.75f - (a * a + b * b) * 3.0f; return nb.ids[w]; }
static void vor_init(vctx *c) { vor_t *m = c->mem; prep(); vrot = vzoom = vtw = 0; nb.gx = nb.gy = -999; // angle x ln r, periodic both ways: 2 pi x pi
  for (int a = 0; a < 1024; a++) { int wa = S(a * 2), wb = S(a * 3 + 300); u8 *o = m->tex + a * 512; f32 u0 = 0, v0 = 0, s0 = 0; int i0 = 0; for (int r = 0; r <= 512; r += 4) {
      f32 u = (a * 0.5f + (S(r * 6 + (wa >> 4)) * 17 + S(r * 12 + a * 4) * 7) * (1 / 1024.0f)) * (VA / 512.0f) + VA, v = (r + (wb * 17 + S(a * 7 - r * 4) * 9) * (1 / 1024.0f)) * (VR / 512.0f) + VR, s1; int i1 = vor_near(u, v, &s1);
      if (r) { for (int k = 0; k < 4; k++) { f32 f = k * 0.25f, s = s0 + (s1 - s0) * f; int id = i0; if (k && i0 != i1) id = vor_near(u0 + (u - u0) * f, v0 + (v - v0) * f, &s); *o++ = (u8)(id * 3 + mx_iclamp((int)s, 0, 2)); } }
      u0 = u; v0 = v; s0 = s1; i0 = i1; } }
  for (int i = 0; i < GN; i++) for (int j = 0; j < GM; j++) { f32 x = i * 4 - 208.0f, y = j * 4 - 120.0f; if (x == 0 && y == 0) x = 1; f32 lr = mx_log2(x * x + y * y) * 0.5f; m->pa[i][j] = (u16)(i32)(mx_atan2(y, x) * 65536); m->pr[i][j] = (u16)(i32)(lr * (65536 * 0.22064f)); } // ln r / pi
  static const u32 q[6][4] = { { 0x8A1420, 0xB81C1E, 0xDC3420, 0xF25A2C }, { 0x08080E, 0x14101C, 0x1C1626, 0x0C0C14 }, { 0x0A5A40, 0x128050, 0x24A860, 0x58C870 }, { 0xC85414, 0xE87C1E, 0xF8A02C, 0xFCC44C }, { 0x101C4C, 0x163C80, 0x1C64A8, 0x3890C4 }, { 0x3A0C1E, 0x5C1022, 0x7A1828, 0x280A1A } }; for (int i = 0; i < VA * VR; i++) vtone[i] = hex(q[i / VR / 2][(i % VR * 2 + i / VR % 2 + (int)(hsh((u32)i, 3, 9) >> 31)) & 3]); }
static void vor_step(vctx *c) { f32 dt = c->dt; static f32 way; static bool begun; if (!begun) { begun = true; way = 1; } way += ((mx_sin(c->t * 0.007f + 0.2f) > -0.3f ? 1.0f : -1.0f) - way) * dt * 0.5f; vrot += dt * (0.012f + 0.03f * c->energy + 0.05f * c->kick) * way; vzoom += dt * (0.016f + 0.02f * c->energy + 0.10f * c->kick * c->kick); vrot -= mx_floor(vrot); vzoom -= mx_floor(vzoom); vtw = 0.55f + 0.35f * mx_sin(c->t * 0.011f) + 0.05f * mx_sin(c->bar);
  for (int i = 0; i < VA * VR; i++) { int gv = i % VR, ga = i / VR; f32 lr = (gv + 0.5f) / VR + vzoom - 0.02f; lr -= mx_floor(lr); f32 k = (lr - 0.02f) + (lr < 0.02f ? 1 : 0); k = mx_exp2((k - 0.72f) * 4.5324f) * 0.84f; // radius now, 1 = about 230 px
    f32 w = (k - c->phase * 1.15f) * 7, hit = c->kick / (1 + w * w), bn = c->band[(ga * 3 + gv) % 32]; u16 q = vtone[i], l = lift(lift(q)); q = g_mix(q, 0x0843, (int)(mx_clamp((k - 0.62f) * 1.3f, 0, 0.6f) * 24)); q = g_mix(q, l, (int)(mx_clamp((0.36f - k) * 3.2f, 0, 0.8f) * 24)); // dim rim, warm heart
    q = g_mix(q, g_mix(l, hex(0xFFD070), 10), (int)(mx_clamp(hit * 0.75f + bn * 0.4f, 0, 0.9f) * 28)); u16 dk = mix(0x0002, q, 17); vp[i * 3] = dk; vp[i * 3 + 1] = mix(dk, q, 19); vp[i * 3 + 2] = q; } }
static void vor_draw(vctx *c, surf_t *s) { const vor_t *m = c->mem; const u8 *tx = m->tex; ua *cur = b0, *prv = b1; u32 A[GM], R[GM]; u32 rot = (u32)(i32)(vrot * 65536), zo = (u32)(i32)(-vzoom * 65536); int tw = (int)(vtw * 256), dz = vz_px(c, 1);
  for (int x = 0; x < 400; x++) { int xx = x + 8 - (dz * (x < 200 ? x : 399 - x) >> 8) * 5 / 4; if (xx < 0) xx = 0; int i = xx >> 2, f = xx & 3; const u16 *a = m->pa[i], *b = m->pa[i + 1], *p = m->pr[i], *q = m->pr[i + 1]; // the heart comes out of the screen
    for (int j = 0; j < GM; j++) { u32 r = (u32)(p[j] * 4 + (i16)(u16)(q[j] - p[j]) * f) >> 2; A[j] = (u32)(((i32)(a[j] * 4u) + (i16)(u16)(b[j] - a[j]) * f) >> 2) + rot + ((r * (u32)tw) >> 9); R[j] = r + zo; }
    u16 *o = (u16 *)cur + 239; for (int j = 0; j < 60; j++) { u32 u = A[j] & 0xFFFF, v = R[j] & 0xFFFF; i32 du = (i16)(u16)(A[j + 1] - A[j]) >> 2, dv = (i16)(u16)(R[j + 1] - R[j]) >> 2; for (int k = 0; k < 4; k++) { *o-- = vp[tx[(u << 3 & 0x7FE00) | (v >> 7 & 511)]]; u += (u32)du; v += (u32)dv; } }
    emit(s->px + x * 240, cur, x ? prv : cur); ua *t = cur; cur = prv; prv = t; }
  f32 r = 15 + 3 * c->kick + 1.5f * mx_sin(c->t * 0.1f), X = 200 + dz * 0.97f, ph = c->t * 0.04f; // the heart: a flower that sprouts from a dark seed
  blob(s, X, 120, r * 1.5f, 0.97f, 0.10f, ph + 0.3f, hex(0x14060E)); static const u32 fc[3][2] = { { 0xF8D040, 0xE88820 }, { 0xD8E850, 0x68B83C }, { 0xF8A030, 0xD03C20 } }; for (int k = 0; k < 7; k++) { f32 a = k * (1 / 7.0f) - vrot * 2 + 0.02f * mx_sin(c->t * 0.17f + k * 0.3f), L = r * (1.55f + 0.5f * mx_sin(c->t * 0.021f + k * 0.39f) + 0.9f * c->band[k * 4 + 1]); leaf(s, X + mx_cos(a) * r * 0.3f, 120 + mx_sin(a) * r * 0.3f, X + mx_cos(a) * L, 120 + mx_sin(a) * L, r * 0.42f, r * 0.38f, hex(fc[k % 3][0]), hex(fc[k % 3][1])); }
  blob(s, X, 120, r * 0.72f, 0.96f, 0.12f, ph, hex(0x3A0A16)); blob(s, X, 120, r * (0.40f + 0.16f * c->kick), 0.96f, 0.14f, ph + 0.1f, hex(0xE8401C)); }

// ================================================================== 5 Scallop Choir: overlapping fans of small facets, light travelling outwards through each
static const i16 fan[9][3] = { { 0, 262, 74 }, { 118, 252, 92 }, { 206, 214, 84 }, { 0, 180, 86 }, { 92, 158, 76 }, { 178, 122, 88 }, { 0, 84, 82 }, { 104, 62, 84 }, { 200, 20, 260 } }; static i8 fk[NC]; static f32 fr1[NC], glow[9];
static void uv_choir(f32 x, f32 y, f32 *u, f32 *v) { f32 X = x - 199.5f, ax = fabs1(X); y += 3 * mx_sin(ax * 0.012f); int k = 0; f32 dx = 0, dy = 0, r = 0; for (; k < 9; k++) { dx = ax - fan[k][0]; dy = y - fan[k][1]; r = dx * dx + dy * dy; if (r < fan[k][2] * fan[k][2] || k == 8) break; } int mid = !fan[k][0]; if (mid) dx = X; // the middle fans are not mirrored: no faces
  r = mx_sqrt(r); f32 a = mx_atan2(dy, dx); if (a > 0.25f) a -= 1; f32 rr = r * (k == 8 ? 1 / 24.0f : 1 / 15.5f); int ring = (int)rr; f32 cnt = ring < 1 ? 3 : 4 + ring * 4; *v = mx_clamp(rr, 0.45f, 6.4f) + k * 7 + 1 - 1024; *u = a * cnt + 0.35f * mx_sin(rr * 0.5f + a * 3) + 0.5f * (ring & 1) + (!mid && X < 0 ? 32 : 0); }
static void cho_init(vctx *c) { prep(); static const u32 a[] = { 0xFFF4A0, 0xFFD23C, 0xFA8E24, 0xEE4A34, 0xD42464, 0x92248C, 0x4E2A9C, 0x243C98, 0x142458 }; mkramp(rampA, a, 9); static const u32 b[] = { 0xFFF0A8, 0xA8E060, 0x30B884, 0x1888A0, 0x2050A0, 0x3A2A80, 0x702878, 0xA02850, 0x401030 }; mkramp(rampB, b, 9); build(0, c->mem, uv_choir, M_FINE, 41, 0.42f); for (int i = 0; i < 9; i++) glow[i] = 0; for (int i = 0; i < GN; i++) for (int j = 0; j < GH; j++) fz[i][j] = (u8)(j * 2); // lower rows nearer
  for (int i = 1; i < nc[0]; i++) { int v = ce[0][i].gy - 1, k = v < 0 ? 0 : v / 7, r = v < 0 ? 0 : v % 7; if (k > 8) k = 8; fk[i] = (i8)k; fr1[i] = (f32)r * (k == 8 ? 0.15f : 15.5f / fan[k][2]); } }
static void cho_step(vctx *c) { f32 t = c->t; warp(t, 3 + 2 * c->mid, 1 + 1.5f * c->high, 4 + 3 * c->bass);
  int b = (int)c->beat, on = b & 3; f32 hue = smooth(0.5f + 0.9f * mx_sin(t * 0.009f + 0.70f)); for (int i = 0; i < 9; i++) { f32 want = (i % 4 == on || i == 8) ? c->kick : 0; want = want > c->band[i * 3] * 0.6f ? want : c->band[i * 3] * 0.6f; glow[i] += (want - glow[i]) * (want > glow[i] ? 0.6f : 0.12f); }
  for (int i = 1; i < nc[0]; i++) { int k = fk[i]; f32 r = fr1[i], g = glow[k], ph = c->beat * 0.25f + k * 0.25f; ph -= mx_floor(ph); f32 w = (r - ph * 1.3f) * 6, wv = 0.20f / (1 + w * w); f32 h = r * 1.02f + 0.05f + (ce[0][i].r - 0.5f) * 0.20f - g * 0.22f - wv + 0.05f * mx_sin(t * 0.07f + k * 0.13f); if (k == 8) h = 0.42f + r * 0.7f + (ce[0][i].r - 0.5f) * 0.3f - wv; int m = (int)(smooth(hue * 9.4f - (f32)(k * 4 % 9) - 0.2f) * 32); shade8(&pal[0][i * 8], g_mix(tone(rampA, h), tone(rampB, h), m), 0x1006); } }
static void cho_draw(vctx *c, surf_t *s) { paint(c, s, c->mem, pal[0], NULL, NULL); }

// ================================================================== 6 Mutation: a mosaic of nested leaves that opens, cell by cell, onto the next one
#define KEY 0x0020
static int mcur, mprog, mst; static f32 mopen[NC], mrot; static u32 mseed; static i32 mord;
static void uv_leafy(f32 x, f32 y, f32 *u, f32 *v) { f32 cs = mx_cos(mrot), sn1 = mx_sin(mrot), a = x * cs + y * sn1, b = y * cs - x * sn1; *u = a * (1 / 31.0f) + 0.70f * mx_sin(b * 0.0072f + mrot) + 0.20f * mx_sin(b * 0.019f + a * 0.005f); *v = b * (1 / 60.0f) + 0.42f * mx_sin(a * 0.0095f + mrot * 3) + 0.13f * mx_sin(a * 0.023f); }
static u16 *mmap(vctx *c, int w) { return (u16 *)c->mem + w * MW * MH; }
static void mta_init(vctx *c) { prep(); mcur = 0; mst = 0; mprog = 0; mseed = 100; mrot = 0.12f; mord = 0; for (int i = 0; i < NC; i++) mopen[i] = 0; b_begin(0); b_cols(0, mmap(c, 0), uv_leafy, M_INNER, mseed, 0.88f, 0, MW, 1); b_end(0); }
static const u32 LP[4][8] = { { 0x0C0C14, 0x3A1420, 0xF09A1C, 0xF6C23C, 0x4AACD0, 0x1C5C8C, 0xE8501C, 0xFFF0B0 }, { 0x140814, 0x4C1024, 0xE8401C, 0xF6B844, 0x2E9C70, 0x0E5448, 0xB01E28, 0xFFF0A0 }, { 0x08141C, 0x103A54, 0x2A9CB8, 0xBCDC58, 0xF0662A, 0x1C6C5A, 0xF8B838, 0xF4FFC8 }, { 0x160C20, 0x3C1854, 0xD43A70, 0xF8A03C, 0x7A5CC0, 0x8A1C48, 0xF06048, 0xFFE8B0 } };
static void mta_step(vctx *c) { f32 t = c->t; warp(t, 8 + 4 * c->bass, 1 + 1.5f * c->mid, 6); int nx = !mcur;
  if (mst == 0) { if (mprog == 0) { mseed++; mrot = h01(mseed, 1, 1) * 0.5f; b_begin(nx); } b_cols(nx, mmap(c, nx), uv_leafy, M_INNER, mseed, 0.88f, mprog, mprog + 4, 1); mprog += 4; if (mprog >= MW) { b_end(nx); mst = 1; } }
  else if (mst == 1) { if (c->on_bar) { mst = 2; mord = 0; } } // wait for the bar, then the change spreads from one point
  f32 cx = 400 * h01(mseed, 5, 5), cy = 240 * h01(mseed, 6, 6); if (mst == 2) { mord++; bool all = true; f32 lim = mord * (1.1f + 1.2f * c->energy) + c->kick * 30; for (int i = 1; i < nc[mcur]; i++) { cell_t *e = &ce[mcur][i]; f32 dx = e->x - cx, dy = e->y - cy; if (mopen[i] > 0 || mx_sqrt(dx * dx + dy * dy) + e->r * 90 < lim) mopen[i] += c->dt * 1.7f * (0.5f + c->kick); if (mopen[i] < 1) all = false; } if (all) { mcur = nx; mst = 0; mprog = 0; for (int i = 0; i < NC; i++) mopen[i] = 0; } }
  f32 rip = c->beat * 0.5f; rip = (rip - mx_floor(rip)) * 9 - 1; // on every second beat a contour of light runs from the edges to the hearts
  for (int w = 0; w < 2; w++) { if (w != mcur && mst < 2) continue; u32 sd = mseed - (w == mcur); const u32 *lp = LP[sd & 3]; u16 ink = hex(lp[0]), top = hex(lp[7]); for (int i = 1; i < nc[w]; i++) { cell_t *e = &ce[w][i]; static const u8 dk[4] = { 0, 1, 5, 1 }, br[4] = { 2, 4, 3, 6 }; int dark = (e->gx + e->gy) & 1, k = dark ? dk[(int)(e->r * 3.99f)] : br[(int)(e->r * 3.99f)]; f32 fl = c->band[(e->gx * 5 + e->gy * 3) & 31]; u16 q = hex(lp[k]), h = dark ? hex(lp[br[(int)(e->r * 3.99f)]]) : top; u16 *d = &pal[w][i * 8];
      d[0] = d[1] = mix(q, ink, 9); d[2] = d[3] = d[4] = q; d[5] = d[6] = mix(q, h, (u32)(dark ? 7 : 11) + (u32)(fl * 12)); d[7] = mix(q, h, (u32)(dark ? 14 : 22) + (u32)(fl * 10)); int rj = (int)rip; if (rip >= 0 && rj < 8) d[rj] = mix(d[rj], h, 2 + (u32)(fl * 12 + c->kick * 4));
      if (w == mcur && mopen[i] > 0) { int th = 7 - (int)(9 * mopen[i]); if (th < 0) th = 0; for (int j = th; j < 8; j++) d[j] = KEY; } } } }
static void mta_draw(vctx *c, surf_t *s) { const u16 *ma = mmap(c, mcur), *pa = pal[mcur], *pb = pal[!mcur]; int off = (int)(mmap(c, !mcur) - ma), z = vz_px(c, 0.7f), zb = off + 2 * z * MH; ua *cur = b0, *prv = b1; int U[GH], V[GH];
  for (int x = 0; x < 400; x++) { int i = (x + 8) >> 2, f = (x + 8) & 3, g = 4 - f; for (int j = 0; j < GH; j++) { U[j] = fu[i][j] * g + fu[i + 1][j] * f + 32; V[j] = fv[i][j] * g + fv[i + 1][j] * f; } u16 *o = (u16 *)cur + 239; const u16 *mb = ma + (x + MG - z) * MH + MG;
    for (int j = 0; j < 30; j++) { int k = U[j] * 8, e = U[j + 1] - U[j], v = V[j] + j * 512, dv = ((V[j + 1] - V[j]) >> 3) + 64; k += e; for (int n = 0; n < 4; n++, k += e * 2) { const u16 *m = mb + (k >> 9) * MH, *q = m + (v >> 6); u16 p = PX(pa, *q); if (p == KEY) p = PX(pb, q[zb]); *o-- = p; v += dv; q = m + (v >> 6); p = PX(pa, *q); if (p == KEY) p = PX(pb, q[zb]); *o-- = p; v += dv; } }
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
      if (H > 14) { int T = H * cu >> 8, e = ((T * (256 - cu) >> 8) * (H < 40 ? (H - 14) * 9 : 234) >> 8) - 4, md = n & 1 ? yy + (T >> 1) : yy + H - (T >> 1); if (e > (T * 90 >> 8)) e = T * 90 >> 8; if (e > 0) span(b, md - e, md + e, n & 1 ? col[i][up ^ 2] : col[i][dn ^ 2]); } y = y1; }
    emit(s->px + x * 240, cur, x ? prv : cur); ua *t = cur; cur = prv; prv = t; } }

// ================================================================== 8 Rising Fire: two warped fields cut to tones, flames climbing without end
static u8 ta[1024], tb[256]; static u16 fire[64]; static i16 hA[GN][GM], hB[GN][GM];
static void fir_init(vctx *c) { (void)c; prep(); static const u32 a[] = { 0x080818, 0x0E1440, 0x2A1450, 0x5C1448, 0x961830, 0xCC2418, 0xEC5410, 0xFA8C18, 0xFFC234, 0xFFF08C }; mkramp(rampA, a, 10); for (int i = 0; i < 1024; i++) ta[i] = (u8)(i * 9 / 1024 * 4); for (int i = 0; i < 256; i++) tb[i] = (u8)(i < 70 ? 0 : i < 128 ? 3 : i < 190 ? 6 : 9); }
static void fir_step(vctx *c) { f32 t = c->t; static f32 rise, kk; rise += c->dt * (130 + 160 * c->energy + 220 * c->kick); if (rise > 65536) rise -= 65536; int R = (int)rise, t1 = (int)(t * 53), t2 = (int)(t * 31); kk += (c->kick - kk) * 0.35f; int lift = (int)(60 + 120 * c->bass + 80 * kk);
  for (int i = 0; i < GN; i++) { int x = i * 4 - 8; int bx = (x < 0 ? 0 : x > 399 ? 399 : x) * 24, bi = bx / 400; f32 bf = (bx - bi * 400) * (1 / 400.0f); int bn = (int)(lerp(c->band[bi + 1], c->band[bi + 2], bf) * 170), hump = S(x * 2 + t2 * 2) >> 3, hump2 = S(x * 5 - t2) >> 4; for (int j = 0; j < GM; j++) { int y = j * 4; int w = (S(y * 4 + R + t1 + S(x * 3 + t2) / 3) * (10 + (240 - y) / 9) >> 10) + (S(y * 9 + R * 2 + x * 4) * 8 >> 10), xx = x + w; int a = S(xx * 7 + (S(y * 3 + R) >> 3)), b = S(xx * 17 + (S(y * 6 + R * 2) >> 2) + 200); a = a < 0 ? -a : a; b = b < 0 ? -b : b;
      int h = y * 3 + (y * y >> 8) - 130 + lift + bn + hump + hump2 + ((800 - a) * 30 >> 6) + ((700 - b) * 13 >> 6); hA[i][j] = (i16)mx_iclamp(h, 8, 1015); hB[i][j] = (i16)((S(xx * 9 + y * 5 + R / 2) + S(xx * 4 - y * 7 - R)) * 4); } }
  for (int i = 0; i < 64; i++) { f32 k = (i >> 2) * (1 / 8.3f), o = ((i & 3) - 1.0f) * 0.055f; fire[i] = tone(rampA, k + o + 0.015f * kk); } }
static void fir_draw(vctx *c, surf_t *s) { ua *cur = b0, *prv = b1; int A[GM], B[GM], z = vz_px(c, 0.6f), z2 = vz_px(c, -0.5f); static const u8 mixb[10] = { 0, 0, 0, 2, 0, 0, 1, 0, 0, 3 };
  for (int x = 0; x < 400; x++) { int xa = x + 8 - z, xb = x + 8 - z2, i = xa >> 2, f = xa & 3, k = xb >> 2, q = xb & 3; for (int j = 0; j < GM; j++) { A[j] = hA[i][j] * (4 - f) + hA[i + 1][j] * f; B[j] = hB[k][j] * (4 - q) + hB[k + 1][j] * q; }
    u16 *o = (u16 *)cur + 239; for (int j = 0; j < 60; j++) { int a = A[j], da = (A[j + 1] - a) >> 2, b = B[j] + 32768, db = (B[j + 1] - B[j]) >> 2; for (int n = 0; n < 4; n++) { *o-- = fire[ta[a >> 2] + mixb[tb[b >> 8 & 255]]]; a += da; b += db; } }
    emit(s->px + x * 240, cur, x ? prv : cur); ua *t = cur; cur = prv; prv = t; } }

// ================================================================== 9 Violet Dancers: gold bodies that exist only as light passing over crescents
static f32 lit9[NC];
static void uv_scale(f32 x, f32 y, f32 *u, f32 *v) { f32 a = x + 12 * mx_sin(y * 0.0042f + 0.1f) + 4 * mx_sin(y * 0.011f + x * 0.003f), b = y + 11 * mx_sin(x * 0.0040f) + 4 * mx_sin(x * 0.0095f + y * 0.002f + 0.3f); a += 0.25f * y; *u = a * (1 / 11.0f) + 0.3f * mx_sin(b * 0.021f); *v = b * (1 / 19.0f); }
static void dan_init(vctx *c) { prep(); for (int i = 0; i < NC; i++) lit9[i] = 0; static const u32 a[] = { 0x160A2C, 0x261040, 0x3C1656, 0x541C62, 0x6A2468, 0x7E2C6C }, b[] = { 0x5A1450, 0xA01E44, 0xE04A28, 0xF8901E, 0xFFC83C, 0xFFF6B8 }; mkramp(rampA, a, 6); mkramp(rampB, b, 6); static const u32 d[] = { 0x0C1434, 0x122850, 0x184468, 0x226478, 0x2E5080, 0x40387C }; mkramp(rampC, d, 6); build(0, c->mem, uv_scale, M_CELL, 9, 0.85f); }
static f32 seg(const f32 *a, const f32 *b, f32 x, f32 y, f32 il) { f32 dx = b[0] - a[0], dy = b[1] - a[1], px = x - a[0], py = y - a[1], t = mx_clamp((px * dx + py * dy) * il, 0, 1); px -= dx * t; py -= dy * t; return px * px + py * py; }
static void dan_step(vctx *c) { f32 t = c->t; warp(t, 6 + 3 * c->bass, 1.5f + 2 * c->high, 5); f32 j[2][J_N][2], il[2][10]; int tide = (int)(t * 26); f32 cool = smooth(0.5f + 1.2f * mx_sin(t * 0.008f + 0.85f));
  static const u8 bone[10][2] = { { J_HIP, J_NECK }, { J_NECK, J_HEAD }, { J_NECK, J_EL }, { J_EL, J_HL }, { J_NECK, J_ER }, { J_ER, J_HR }, { J_HIP, J_KL }, { J_KL, J_FL }, { J_HIP, J_KR }, { J_KR, J_FR } }; static const f32 thick[10] = { 1 / 250.0f, 1 / 150.0f, 1 / 75.0f, 1 / 55.0f, 1 / 75.0f, 1 / 55.0f, 1 / 120.0f, 1 / 60.0f, 1 / 120.0f, 1 / 60.0f };
  for (int i = 0; i < 2; i++) { skel(c, 20 + i, 104 + i * 192 + 22 * mx_sin(t * 0.016f + i * 0.37f), 232, 1.17f + 0.06f * mx_sin(t * 0.02f + i * 0.3f), 1.0f, j[i]);
    int odd = ((int)c->beat + i) & 1; f32 up = c->phase * (1 - c->phase) * 90, hx = j[i][J_HIP][0], hy = j[i][J_HIP][1]; for (int q = 0; q < 2; q++) { f32 *k = j[i][q ? J_KR : J_KL], *f = j[i][q ? J_FR : J_FL], sg = q ? 1 : -1; f[0] += sg * (26 + 9 * mx_sin(t * 0.09f + i * 0.4f + q * 0.3f)); if (q == odd) { f[0] += sg * up * 0.5f; f[1] -= up; } k[0] = (hx + f[0]) * 0.5f + sg * 9; k[1] = (hy + f[1]) * 0.5f - 7; } // wide steps, one foot per beat
    for (int b = 0; b < 10; b++) { const f32 *p = j[i][bone[b][0]], *q = j[i][bone[b][1]]; f32 dx = q[0] - p[0], dy = q[1] - p[1]; il[i][b] = 1 / (dx * dx + dy * dy + 1); } }
  for (int i = 1; i < nc[0]; i++) { cell_t *e = &ce[0][i]; if (((u32)i ^ c->frame) & 1) { f32 m = 99; for (int d = 0; d < 2; d++) { if (fabs1(e->x - j[d][J_HIP][0]) > 150) continue; for (int b = 0; b < 10; b++) { f32 q = seg(j[d][bone[b][0]], j[d][bone[b][1]], e->x, e->y, il[d][b]) * thick[b]; if (q < m) m = q; } } f32 g = 1 / (1 + m * m); lit9[i] += (g - lit9[i]) * (g > lit9[i] ? 0.7f : 0.16f); } // half of the cells per frame; the body leaves an afterglow
    f32 w = 0.5f + (S((int)(e->x * 4 + e->y * 3) - tide * 2) + S((int)(e->y * 6 - e->x * 2) + tide)) * (0.24f / 1024), h = w * 0.7f + e->r * 0.34f + c->band[(int)(e->x * 0.06f) & 31] * 0.18f; u16 q = g_mix(tone(rampA, h), tone(rampC, h), (int)(cool * 32)); f32 l = lit9[i]; if (l > 0.06f) q = g_mix(q, tone(rampB, l * (0.78f + 0.14f * e->r) + 0.12f * c->kick * l), (int)(mx_clamp((l - 0.04f) * 4, 0, 1) * 32)); shade8(&pal[0][i * 8], q, 0x1004); }
  for (int a = 0; a < GN; a++) { int x = a * 4 - 8, m = 0; for (int d = 0; d < 2; d++) { int q = 60 - (int)fabs1(x - j[d][J_HIP][0]); if (q > m) m = q; } memset(fz[a], m, GH); } }
static void dan_draw(vctx *c, surf_t *s) { paint(c, s, c->mem, pal[0], NULL, NULL); }

#define CR "After H.R. Ocampo"
const viz_t viz_ocampo[] = {
  { "Genesis", "Ocampo", CR, gen_init, gen_step, gen_draw }, { "Dancing Mutants", "Ocampo", CR, mut_init, mut_step, mut_draw }, { "Mutant Garden", "Ocampo", CR, gar_init, gar_step, gar_draw },
  { "Vortex", "Ocampo", CR, vor_init, vor_step, vor_draw }, { "Scallop Choir", "Ocampo", CR, cho_init, cho_step, cho_draw }, { "Mutation", "Ocampo", CR, mta_init, mta_step, mta_draw },
  { "Visual Melody", "Ocampo", CR, mel_init, mel_step, mel_draw }, { "Rising Fire", "Ocampo", CR, fir_init, fir_step, fir_draw }, { "Violet Dancers", "Ocampo", CR, dan_init, dan_step, dan_draw }, { 0 } };
