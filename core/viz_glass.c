// Visual set after Tiffany Studios glass: mosaics and leaded glass. Original compositions, no pictures.
// Technique: at the start every pixel gets the number of the glass tile it belongs to (rows of long tiles that follow the form, or loose shards). Each frame only the
// colour of the few thousand tiles is worked out (own colour, lamp light, iridescence by tilt), then every pixel looks up its tile. So each tile glints on its own.
#include "viz.h"
#define W 400
#define H 240
#define CW 416                       // canvases are 8 px wider on both sides, for the 3D shift
#define MAXC 6400
#define NONE 0xFFFF
#define HN 16384
#define SET "Glass"
#define CRED "after Tiffany Studios"
typedef struct { f32 r, g, b; } col;
typedef struct { u8 r, g, b, reg, ph, ir, d, hue; i16 x, y; } cell; // colour, region, tilt, strength of the iridescence, distance / 2 from the light, its second colour, middle
typedef struct { u16 back[CW * H], front[CW * H], pal[MAXC * 4]; cell c[MAXC]; u32 key[HN]; u16 kid[HN]; int n, at; f32 T, Tf, ring, ringa; u8 mask[200 * 120]; f32 fx[6], fy[6], fa[6], fs[6]; } glass;
typedef char fits[sizeof(glass) <= VMEM ? 1 : -1];
#define INIT glass *g = c->mem
static inline f32 absf(f32 x) { return x < 0 ? -x : x; }
static inline f32 maxf(f32 a, f32 b) { return a > b ? a : b; }
static inline f32 minf(f32 a, f32 b) { return a < b ? a : b; }
static inline f32 smooth(f32 x) { x = mx_clamp(x, 0, 1); return x * x * (3 - 2 * x); }
static inline f32 frac(f32 x) { return x - mx_floor(x); }
static inline int fl(f32 x) { return (int)mx_floor(x); }
static inline col C3(u32 h) { return (col){ (f32)(h >> 16 & 255), (f32)(h >> 8 & 255), (f32)(h & 255) }; }
static inline col mixc(col a, col b, f32 t) { t = mx_clamp(t, 0, 1); return (col){ a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t, a.b + (b.b - a.b) * t }; }
static inline u32 mixh(u32 h) { h = (h ^ h >> 15) * 0x2C1B3C6Du; h = (h ^ h >> 12) * 0x297A2D39u; return h ^ h >> 15; }
static inline u32 K(int a, int b, int d, int e) { u32 h = mixh((u32)a * 374761393u + (u32)b * 668265263u + (u32)d * 2246822519u + (u32)e * 3266489917u + 77u); return h ? h : 1; }
static inline f32 hf(int x, int y) { return (f32)(K(x, y, 5, 9) >> 8) * (1 / 16777216.0f); }
static f32 vn(f32 x, f32 y) { int ix = fl(x), iy = fl(y); x -= (f32)ix; y -= (f32)iy; x = x * x * (3 - 2 * x); y = y * y * (3 - 2 * y); f32 a = hf(ix, iy), b = hf(ix + 1, iy), d = hf(ix, iy + 1), e = hf(ix + 1, iy + 1); return a + (b - a) * x + (d - a + (a - b - d + e) * x) * y; }
// ---- tiles
static u32 strip(int rg, int part, f32 x, f32 y, f32 turn, f32 w, f32 len) { // rows of long tiles in one direction, laid by hand: the rows wave a little, the joints are staggered
  f32 cs = mx_cos(turn), sn = mx_sin(turn), u = x * cs + y * sn, v = y * cs - x * sn; v += 3.2f * vn(x * 0.035f + (f32)part * 7, y * 0.035f); int row = fl(v / w); f32 l = len * (0.75f + 0.5f * hf(row, part + 31)); return K(rg, part, row, fl(u / l + hf(row, part) * 9)); }
static u32 shard(int rg, f32 x, f32 y, f32 sz) { // loose pieces: the nearest of jittered points
  f32 X = x / sz, Y = y / sz, best = 1e9f; int ix = fl(X), iy = fl(Y); u32 k = 1; for (int j = -1; j <= 1; j++) for (int i = -1; i <= 1; i++) { u32 h = K(ix + i, iy + j, rg, 3); f32 dx = (f32)(ix + i) + 0.1f + (f32)(h & 255) * (0.8f / 255) - X, dy = (f32)(iy + j) + 0.1f + (f32)(h >> 8 & 255) * (0.8f / 255) - Y, d = dx * dx + dy * dy; if (d < best) { best = d; k = h; } } return k ? k : 1; }
typedef u32 (*map_fn)(int x, int y, int *rg); typedef void (*paint_fn)(cell *k, f32 x, f32 y, u32 h, col *o);
static int sx0, sy0;                 // where the light of the scene sits
#ifdef VIZ_SLOTS                     // on the console the tiles are set in a sweep from left to right (about 2 s) instead of stopping the picture
#define COLS(c, slow, fast) ((c)->ahead ? 4096 : (c)->n3ds ? (fast) : (slow))
#else
#define COLS(c, slow, fast) 4096
#endif
static void column(glass *g, u16 *cv, int X, map_fn f, paint_fn paint) { u16 *p = cv + X * H + H; for (int y = 0; y < H; y++) { int rg = 0; u32 k = f(X - 8, y, &rg); p--; if (!k) { *p = NONE; continue; } // numbers the tiles; a new tile gets its colour where it is first met
    u32 h = k & (HN - 1); while (g->key[h] && g->key[h] != k) h = (h + 1) & (HN - 1); int id = g->kid[h];
    if (!g->key[h]) { if (g->n >= MAXC) id = MAXC - 1; else { id = g->n++; g->key[h] = k; g->kid[h] = (u16)id; } cell *q = &g->c[id]; u32 e = mixh((u32)id * 2654435761u + 99); f32 x = (f32)(X - 5), yy = (f32)y + 1, dx = x - (f32)sx0, dy = yy - (f32)sy0; *q = (cell){ .reg = (u8)rg, .x = (i16)(X - 5), .y = (i16)(y + 1), .ph = (u8)(e >> 24), .ir = 90, .hue = (u8)(e >> 8 & 7), .d = (u8)mx_clamp(mx_sqrt(dx * dx + dy * dy) * 0.5f, 0, 255) };
      col o = { 128, 128, 128 }; paint(q, x, yy, e, &o); f32 j = 0.86f + 0.28f * (f32)(e >> 16 & 255) * (1 / 255.0f); q->r = (u8)mx_clamp(o.r * j, 0, 255); q->g = (u8)mx_clamp(o.g * j, 0, 255); q->b = (u8)mx_clamp(o.b * j, 0, 255); }
    *p = (u16)(id << 2 | 1); } }
static void joints(u16 *cv, int X, bool lead) { for (int i = H - 1; i >= 0; i--) { u16 *p = cv + X * H + i; if (*p == NONE) continue; int id = *p >> 2, s = 1; if ((X < CW - 1 && p[H] >> 2 != id) || (i && p[-1] >> 2 != id)) s = 0; else if ((X && p[-H] >> 2 != id) || (i < H - 1 && p[1] >> 2 != id)) s = lead ? 0 : 2; *p = (u16)(id << 2 | s); } }
static void lay(vctx *c, map_fn back, map_fn front, paint_fn paint, bool lead) { glass *g = c->mem; int n = COLS(c, 6, 16); for (; n && g->at <= CW; n--, g->at++) { if (g->at < CW) { column(g, g->back, g->at, back, paint); column(g, g->front, g->at, front, paint); } if (g->at) { joints(g->back, g->at - 1, lead); joints(g->front, g->at - 1, false); } } }
static void bed(vctx *c) { glass *g = c->mem; g->n = 1; g->c[0] = (cell){ .r = 34, .g = 30, .b = 36, .reg = 15, .d = 255 }; for (int i = 0; i < CW * H; i++) { g->back[i] = 1; g->front[i] = NONE; } } // bare mortar
// ---- light
typedef struct { f32 amb[16], band[16]; col tint[16]; u32 flow; int lx, ly, T, Tf; f32 ring, ringa, joint; col lead; } lit;
static const u8 IRC[8][3] = { { 255, 190, 120 }, { 255, 150, 190 }, { 120, 220, 220 }, { 190, 160, 255 }, { 255, 235, 180 }, { 130, 235, 170 }, { 255, 170, 90 }, { 150, 190, 255 } };
static f32 glint[256]; static f32 wave[24];
static void light_init(void) { for (int i = 0; i < 256; i++) { f32 q = 0.5f + 0.5f * mx_cos((f32)i / 256), q2 = q * q, q4 = q2 * q2; glint[i] = q4 * q4 * q2 * 0.8f + q2 * 0.2f; } for (int i = 0; i < 24; i++) wave[i] = 0.5f - 0.5f * mx_cos(((f32)i + 0.5f) / 24); }
static inline u16 pk(f32 r, f32 g, f32 b) { int R = (int)r, G = (int)g, B = (int)b; if (R > 255) R = 255; if (G > 255) G = 255; if (B > 255) B = 255; return (u16)((R & 0xF8) << 8 | (G & 0xFC) << 3 | B >> 3); }
static void shine(vctx *c, glass *g, const lit *l) { int ring = (int)l->ring; u16 ld = pk(l->lead.r, l->lead.g, l->lead.b); bool lead = l->joint < 0;
  for (int i = 0; i < g->n; i++) { const cell *k = &g->c[i]; int rg = k->reg; f32 L = l->amb[rg]; if (l->band[rg] > 0) L += l->band[rg] * c->band[mx_iclamp((k->x + 8) * 20 >> 8, 0, 31)];
    int a = l->flow >> rg & 1 ? (k->ph >> 1) + k->y * 5 - l->Tf : k->ph + ((k->x * l->lx + k->y * l->ly) >> 4) + l->T; f32 q = glint[a & 255] * k->ir * (1 / 255.0f) * (0.35f + 0.65f * L); int dr = k->d - ring + 12; if ((unsigned)dr < 24) { L += l->ringa * wave[dr]; q += l->ringa * wave[dr] * 0.25f; }
    const u8 *ic = IRC[k->hue]; const col *t = &l->tint[rg]; f32 r = k->r * L * t->r + ic[0] * q, gg = k->g * L * t->g + ic[1] * q, b = k->b * L * t->b + ic[2] * q; u16 *p = g->pal + i * 4; p[1] = pk(r, gg, b); if (lead) { p[0] = ld; p[2] = p[1]; } else { p[0] = pk(r * l->joint, gg * l->joint, b * l->joint); p[2] = pk(r * 1.16f + 6, gg * 1.16f + 6, b * 1.16f + 6); } } }
static void show(vctx *c, surf_t *s, f32 zb, f32 zf, const i8 *sway) { INIT; int xb = 8 - vz_px(c, zb), xf = 8 - vz_px(c, zf); const u16 *pal = g->pal;
  if (sway) { i32 off[H]; for (int i = 0; i < H; i++) off[i] = sway[i] * H + i; for (int x = 0; x < W; x++) { const u16 *b = g->back + (x + xb) * H, *f = g->front + (x + xf) * H; u16 *o = s->px + x * H; bool edge = x + xf < 8 || x + xf > CW - 9; for (int i = 0; i < H; i++) { u32 v = f[edge ? i : off[i]]; o[i] = pal[v != NONE ? v : b[i]]; } } return; }
  for (int x = 0; x < W; x++) { const u16 *b = g->back + (x + xb) * H, *f = g->front + (x + xf) * H; u16 *o = s->px + x * H; for (int i = 0; i < H; i++) { u32 v = f[i]; o[i] = pal[v != NONE ? v : b[i]]; } } }
static void run(vctx *c, glass *g, f32 reach) { g->T += c->dt * (22 + 70 * c->level); g->Tf += c->dt * (120 + 160 * c->level); if (g->T > 25600) g->T -= 25600; if (g->Tf > 25600) g->Tf -= 25600; // slow shimmer, flowing water, and a ring of light on the beat
  g->ring += c->dt * 150; if (c->on_beat && g->ring > reach) { g->ring = -10; g->ringa = 0.25f + 0.5f * (c->playing ? c->kick : 0.4f); } g->ringa *= mx_exp2(-c->dt * 0.8f); }
static void plain(const glass *g, lit *l) { for (int i = 0; i < 16; i++) { l->amb[i] = 0.9f; l->band[i] = 0; l->tint[i] = (col){ 1, 1, 1 }; } l->flow = 0; l->lx = 14; l->ly = 9; l->T = (int)g->T; l->Tf = (int)g->Tf; l->ring = g->ring; l->ringa = g->ringa; l->joint = 0.5f; l->lead = (col){ 14, 11, 12 }; }
// ================================================================ 1. GARDEN OF GLASS: canyon, waterfall, blossoming trees, in rows of long tiles
enum { SKY, FAR, NEAR, FALL, POOL, TRUNK, LEAF, BUSH, BLOOM, STONE };
static f32 pdx; static f32 peaks(f32 x, f32 y, const f32 *p, int n, int *who) { f32 m = -1e9f, d = 0; int w = 0; for (int i = 0; i < n; i++, p += 3) { f32 e = x - p[0], a = absf(e), h = p[1] - (a * 0.55f + 4.2f * mx_sqrt(a)) * p[2]; if (h > m) { m = h; w = i; d = e; } } pdx = d + 26 * (vn(y * 0.045f + (f32)w * 5, 2) - 0.5f) + (y - 100) * 0.10f * ((w & 1) ? 1 : -1); *who = w * 2 + (pdx > 0); return m; } // concave slopes; pdx = distance from the wavy crest
static const f32 PF[] = { 40, 74, 0.80f, 104, 98, 0.95f, 146, 118, 1.1f, 187, 92, 1.0f, 262, 106, 0.95f, 300, 84, 0.9f, 352, 88, 0.85f }, PN[] = { -12, 78, 0.62f, 74, 46, 0.62f, 138, 34, 0.6f, 290, 48, 0.6f, 344, 40, 0.6f, 414, 82, 0.66f };
static f32 fallx(f32 y) { return 212 + 5 * mx_sin(y * 0.009f + 0.1f) + 7 * smooth((y - 122) / 8); }
static bool blobs(f32 x, f32 y, const i16 (*b)[3], int n, f32 rough);
static const i16 MB[][3] = { { 118, 182, 17 }, { 150, 186, 13 }, { 176, 188, 9 }, { 258, 188, 11 }, { 284, 182, 17 }, { 312, 180, 14 } };
static u32 gar_back(int X, int Y, int *rg) { f32 x = (f32)X, y = (f32)Y; int a = 0, b = 0; static int col0; static f32 hF, hN, sh; if (!Y || X != col0) { col0 = X; hF = 142 - peaks(x, y, PF, 7, &a) - 12 * vn(x * 0.10f, 3); hN = 172 - peaks(x, y, PN, 6, &b) - 11 * vn(x * 0.10f, 9); sh = 186 + 4 * mx_sin(x * 0.006f) + 3 * vn(x * 0.06f, 5); }
  if (y >= sh) { *rg = POOL; return strip(POOL, 0, x, y, 0, 4.2f, 13); }
  f32 fx = y > 92 ? fallx(y) : 0; if (y > 92 && absf(x - fx) < 3.5f + (y - 92) * 0.10f + 2 * (vn(x * 0.2f, y * 0.12f) - 0.5f)) { *rg = FALL; return strip(FALL, 1, x, y, 0.25f + (x - fx) * 0.003f, 4.6f, 11); }
  if (y > 150 && blobs(x, y, MB, 6, 14)) { u32 k = shard(BUSH, x, y, 5); *rg = k % 100 < 16 ? BLOOM : BUSH; return k; }
  if (y >= hN) { *rg = NEAR; peaks(x, y, PN, 6, &b); int p = b * 16 + fl(vn(x * 0.03f + 5, y * 0.03f) * 4); return strip(NEAR, p, x, y, (pdx > 0 ? 0.12f : -0.12f) + (hf(p, 2) - 0.5f) * 0.12f, 4.8f, 15); }
  if (y >= hF) { *rg = FAR; peaks(x, y, PF, 7, &a); f32 fd = pdx; int p = a * 16 + fl(vn(x * 0.035f, y * 0.03f + 9) * 4); return strip(FAR, p, x, y, (fd > 0 ? 0.17f : -0.17f) + (hf(p, 4) - 0.5f) * 0.12f, 4.4f, 14); }
  *rg = SKY; return strip(SKY, 0, x, y + 5 * mx_sin(x * 0.0023f), 0, 4.4f, 12); }
static bool blobs(f32 x, f32 y, const i16 (*b)[3], int n, f32 rough) { bool any = false; for (int i = 0; i < n && !any; i++) { f32 r = b[i][2] + rough * 0.5f; any = absf(x - b[i][0]) < r && absf(y - b[i][1]) * 1.2f < r; } if (!any) return false; f32 e = (vn(x * 0.11f, y * 0.11f) - 0.5f) * rough; for (int i = 0; i < n; i++) { f32 dx = x - b[i][0], dy = (y - b[i][1]) * 1.2f, r = b[i][2] + e; if (dx * dx + dy * dy < r * r) return true; } return false; }
static const i16 TL[][3] = { { 12, 20, 38 }, { 58, 14, 30 }, { 96, 30, 22 }, { 0, 62, 24 }, { 128, 14, 13 }, { 74, 48, 13 } }, TR[][3] = { { 388, 16, 40 }, { 340, 14, 27 }, { 304, 26, 17 }, { 402, 66, 30 }, { 356, 48, 15 } };
static const i16 BU[][3] = { { 28, 206, 36 }, { 84, 224, 30 }, { 128, 238, 20 }, { 384, 208, 38 }, { 322, 224, 32 }, { 276, 240, 20 }, { -4, 170, 20 }, { 408, 168, 22 } };
static f32 limb(f32 x, f32 y, f32 x0, f32 y0, f32 x1, f32 y1, f32 bend, f32 w0, f32 w1) { f32 dx = x1 - x0, dy = y1 - y0, t = mx_clamp(((x - x0) * dx + (y - y0) * dy) / (dx * dx + dy * dy), 0, 1), b = bend * mx_sin(t * 0.5f), l = mx_sqrt(dx * dx + dy * dy), px = x0 + dx * t - dy / l * b, py = y0 + dy * t + dx / l * b; dx = x - px; dy = y - py; return mx_sqrt(dx * dx + dy * dy) - (w0 + (w1 - w0) * t); }
static u32 gar_front(int X, int Y, int *rg) { f32 x = (f32)X, y = (f32)Y; if (y > 145 && blobs(x, y, BU, 8, 20)) { u32 k = shard(BUSH, x, y, 5.6f); *rg = k % 100 < 34 ? BLOOM : BUSH; return k; }
  if (y < 104 && (blobs(x, y, TL, 6, 26) || blobs(x, y, TR, 5, 26))) { *rg = LEAF; return shard(LEAF, x, y, 6); }
  if (x < 140) { if (limb(x, y, 34, 226, 44, 40, 13, 10, 5) < 0) { *rg = TRUNK; return strip(TRUNK, 0, x, y, 0.25f + 0.02f * mx_sin(y * 0.006f), 4, 12); } if (limb(x, y, 47, 98, 112, 34, -9, 5, 2) < 0) { *rg = TRUNK; return strip(TRUNK, 1, x, y, -0.12f, 3.6f, 10); } }
  if (x > 290) { if (limb(x, y, 372, 226, 366, 36, -14, 10, 5) < 0) { *rg = TRUNK; return strip(TRUNK, 2, x, y, 0.25f - 0.02f * mx_sin(y * 0.006f), 4, 12); } if (limb(x, y, 362, 92, 310, 32, 8, 5, 2) < 0) { *rg = TRUNK; return strip(TRUNK, 3, x, y, 0.13f, 3.6f, 10); } }
  return 0; }
static void gar_paint(cell *k, f32 x, f32 y, u32 h, col *o) { f32 r = (f32)(h & 255) / 255, n = vn(x * 0.03f + 3, y * 0.03f); int a = 0; switch (k->reg) {
  case SKY: *o = y < 60 ? mixc(C3(0x12307E), C3(0x2F6FB8), y / 60 + (r - 0.5f) * 0.3f) : mixc(C3(0x2F6FB8), C3(0x9CC9CE), (y - 60) / 60 + (r - 0.5f) * 0.3f); k->ir = 80; k->hue = r > 0.6f ? 7 : 2; break;
  case FAR: { peaks(x, y, PF, 7, &a); f32 t = 0.42f - pdx * 0.022f + (n - 0.5f) * 0.9f + (r - 0.5f) * 0.45f - (y - 90) * 0.003f; *o = t < 0.5f ? mixc(C3(0x9080BC), C3(0xE6A2B4), t * 2) : mixc(C3(0xE6A2B4), C3(0xFBDF9E), t * 2 - 1); if (y > 118) *o = mixc(*o, C3(0xDCC6DA), (y - 118) / 60); k->ir = 130; k->hue = r < 0.4f ? 1 : r < 0.7f ? 0 : 4; } break;
  case NEAR: { peaks(x, y, PN, 6, &a); f32 t = 0.45f - pdx * 0.014f + (n - 0.5f) * 1.1f + (r - 0.5f) * 0.45f; *o = t < 0.5f ? mixc(C3(0x6C4C82), C3(0xC27682), t * 2) : mixc(C3(0xC27682), C3(0xF2B36A), t * 2 - 1); k->ir = 110; k->hue = r < 0.5f ? 6 : 1; } break;
  case FALL: *o = mixc(C3(0x8FC6D8), C3(0xF4FBF4), r); k->ir = 190; k->hue = 4; break;
  case POOL: { f32 t = (y - 183) / 57, m = 1 - absf(x - 215) / 130; *o = mixc(C3(0xBFE3DA), mixc(C3(0x1D6A8C), C3(0xC98A7C), n * 1.5f - 0.45f), t * 1.5f + 0.25f - 0.5f * maxf(m, 0) + (r - 0.5f) * 0.4f); k->ir = 150; k->hue = r < 0.4f ? 2 : r < 0.8f ? 4 : 0; } break;
  case TRUNK: *o = mixc(C3(0x5A3042), C3(0xE08A45), r * 0.8f + (x < 200 ? x - 28 : 384 - x) * 0.012f); k->ir = 90; k->hue = 6; break;
  case LEAF: *o = mixc(C3(0x1E3F33), C3(0x8A9A3C), 0.9f - y / 100 + (r - 0.5f) * 0.9f); if (h % 11 == 0) *o = C3(0xD9A441); k->ir = 90; k->hue = r < 0.5f ? 5 : 4; break;
  case BUSH: *o = mixc(C3(0x1C3A34), C3(0x55803F), r * 1.1f - (y - 190) / 90); k->ir = 70; k->hue = 5; break;
  default: *o = h % 3 ? mixc(C3(0xF3C6CF), C3(0xFFF1DE), r) : C3(0xE77F92); k->ir = 150; k->hue = h & 1 ? 1 : 4; } }
static void gar_init(vctx *c) { light_init(); sx0 = 216; sy0 = 176; bed(c); if (c->ahead) lay(c, gar_back, gar_front, gar_paint, false); }
static void gar_step(vctx *c) { INIT; lay(c, gar_back, gar_front, gar_paint, false); run(c, g, 125); lit l; plain(g, &l); f32 d = frac(c->beat / 128 + 0.02f); // a day of 32 bars: gold, dusk, night, dawn
  static const col DAY[4][3] = { { { 1, 1, 1 }, { 1.05f, 1, 0.95f }, { 1, 1, 0.95f } }, { { 0.95f, 0.75f, 0.95f }, { 1.12f, 0.8f, 0.8f }, { 0.9f, 0.75f, 0.85f } }, { { 0.42f, 0.55f, 1.0f }, { 0.42f, 0.5f, 0.95f }, { 0.4f, 0.55f, 0.85f } }, { { 1.2f, 0.95f, 0.95f }, { 1.1f, 0.88f, 0.98f }, { 0.85f, 0.9f, 0.95f } } };
  f32 q = d * 4; int i = (int)q & 3, j = (i + 1) & 3; q = smooth((q - (f32)i) * 2.2f - 1.2f); col T[3]; for (int k = 0; k < 3; k++) T[k] = (col){ DAY[i][k].r + (DAY[j][k].r - DAY[i][k].r) * q, DAY[i][k].g + (DAY[j][k].g - DAY[i][k].g) * q, DAY[i][k].b + (DAY[j][k].b - DAY[i][k].b) * q };
  l.tint[SKY] = T[0]; l.tint[FAR] = l.tint[NEAR] = T[1]; l.tint[TRUNK] = l.tint[LEAF] = l.tint[BUSH] = l.tint[BLOOM] = T[2]; l.tint[FALL] = l.tint[POOL] = (col){ 0.35f + 0.65f * T[0].r, 0.4f + 0.6f * T[0].g, 1 };
  l.flow = 1u << FALL; l.amb[FALL] = 0.8f; l.amb[FAR] = 0.86f + 0.1f * c->mid; l.amb[NEAR] = 0.8f + 0.12f * c->bass; l.amb[BUSH] = 0.8f; l.amb[LEAF] = 0.82f; l.amb[BLOOM] = 0.62f; l.band[BLOOM] = 0.65f; l.amb[POOL] = 0.75f; l.band[POOL] = 0.3f; l.joint = 0.66f; shine(c, g, &l); }
static void gar_draw(vctx *c, surf_t *s) { show(c, s, -0.9f, 0.6f, NULL); }
// ================================================================ 2. WISTERIA WINDOW: leaded glass, daylight behind it, clusters that sway
enum { OPAL, HILL, LAKE, BRANCH, VINE, WIS };
static const i16 WC[][4] = { { 22, 26, 112, 17 }, { 58, 40, 84, 14 }, { 92, 22, 136, 18 }, { 131, 36, 78, 13 }, { 166, 24, 104, 16 }, { 203, 40, 62, 12 }, { 238, 24, 92, 15 }, { 275, 34, 128, 18 }, { 312, 26, 76, 13 }, { 347, 38, 116, 17 }, { 383, 24, 88, 15 } }; // x, top, length, half width
static f32 hillh(f32 x) { return 158 - 20 * mx_sin(x * 0.0016f + 0.05f) - 10 * mx_sin(x * 0.0041f + 0.4f); }
static u32 wis_back(int X, int Y, int *rg) { f32 x = (f32)X, y = (f32)Y, hh = hillh(x), h2 = 172 - 9 * mx_sin(x * 0.003f + 0.55f);
  if (y > 186) { *rg = LAKE; return strip(LAKE, 0, x, y + 3 * mx_sin(x * 0.006f), 0, 10, 42); } if (y > h2) { *rg = HILL; return strip(HILL, 1, x, y - h2, 0, 14, 34); } if (y > hh) { *rg = HILL; return strip(HILL, 0, x, y - hh, 0.02f, 16, 40); }
  *rg = OPAL; return shard(OPAL, x, y * 1.35f + 3 * mx_sin(x * 0.01f), 27); }
static u32 wis_front(int X, int Y, int *rg) { f32 x = (f32)X, y = (f32)Y;
  for (int i = 0; i < 11; i++) { f32 t = (y - WC[i][1]) / WC[i][2]; if (t < 0 || t > 1 || absf(x - WC[i][0]) > 36) continue; f32 sd = x > WC[i][0] ? 1.0f : 0.0f, cx = WC[i][0] + 4 * mx_sin(t * 0.8f + (f32)i * 0.3f), lump = 0.74f + 0.42f * absf(mx_sin(y * 0.021f + sd * 0.23f + (f32)i * 0.17f)), w = WC[i][3] * 1.32f * mx_sqrt(minf(t * 4, 1)) * mx_sqrt(maxf(1 - t * t * 0.4f - t * 0.6f, 0)) * lump + 1.5f + 6 * (vn(x * 0.16f, y * 0.16f) - 0.5f); if (absf(x - cx) < w) { *rg = WIS; return shard(WIS + i, x, y, 7.6f); } }
  f32 top = 40 + 12 * mx_sin(x * 0.0065f) + 16 * (vn(x * 0.07f, y * 0.07f) - 0.5f); f32 by = 17 + 9 * mx_sin(x * 0.0031f + 0.1f) + 3 * mx_sin(x * 0.011f); if (absf(y - by) < 4.5f + 2 * vn(x * 0.05f, 1)) { *rg = BRANCH; return strip(BRANCH, 0, x, y - by, 0, 9, 26); } if (y < top) { *rg = VINE; return shard(VINE, x * 0.8f, y, 10.5f); }
  if (limb(x, y, 392, 246, 368, 14, 14, 11, 6) < 0) { *rg = BRANCH; return strip(BRANCH, 1, x, y, 0.27f, 9, 24); } return 0; }
static void wis_paint(cell *k, f32 x, f32 y, u32 h, col *o) { f32 r = (f32)(h & 255) / 255; switch (k->reg) {
  case OPAL: *o = y < 90 ? mixc(C3(0x9FC4C6), C3(0xF6E3B0), y / 90 + (r - 0.5f) * 0.5f) : mixc(C3(0xF6E3B0), C3(0xF2A877), (y - 90) / 70 + (r - 0.5f) * 0.5f); k->ir = 60; k->hue = 4; break;
  case HILL: *o = y > 172 ? mixc(C3(0x2C5F4C), C3(0x4F8A5A), r) : mixc(C3(0x5C6FA3), C3(0x9A83B8), r); k->ir = 50; break;
  case LAKE: *o = mixc(C3(0xF1B98C), C3(0x2F7F9C), (y - 186) / 40 + (r - 0.5f) * 0.6f); k->ir = 120; k->hue = r < 0.5f ? 4 : 2; break;
  case BRANCH: *o = mixc(C3(0x4A3326), C3(0x86603A), r); k->ir = 30; k->hue = 6; break;
  case VINE: *o = h % 7 == 0 ? C3(0xC9C24F) : mixc(C3(0x2C6B45), C3(0x86B04A), r); k->ir = 60; k->hue = 5; break;
  default: { f32 t = 0.5f; int i_hue = 0; for (int i = 0; i < 11; i++) if (absf(x - WC[i][0]) < WC[i][3] + 5) i_hue = i, t = (y - WC[i][1]) / WC[i][2]; *o = mixc(mixc(i_hue & 1 ? C3(0x5A46C0) : C3(0x7A3FB4), C3(0xA58AEC), t * 1.7f + (r - 0.5f) * 0.8f), C3(0xF6ECFF), t * 1.6f - 0.6f + (r - 0.5f) * 0.5f); k->ir = 80; k->hue = r < 0.5f ? 3 : 1; } } }
static void wis_init(vctx *c) { light_init(); sx0 = 176; sy0 = 128; bed(c); if (c->ahead) lay(c, wis_back, wis_front, wis_paint, true); }
static i8 swayv[H]; static void wis_step(vctx *c) { INIT; lay(c, wis_back, wis_front, wis_paint, true); run(c, g, 125); lit l; plain(g, &l); l.joint = -1; f32 e = 0.5f + 0.5f * mx_sin(c->beat / 64); for (int i = 0; i < 6; i++) l.tint[i] = (col){ 1.02f, 0.92f + 0.1f * e, 0.82f + 0.24f * e }; l.amb[OPAL] = 0.86f + 0.1f * c->level; l.amb[HILL] = 0.85f + 0.12f * c->bass; l.amb[LAKE] = 0.8f; l.band[LAKE] = 0.3f; l.amb[WIS] = 0.74f; l.band[WIS] = 0.6f; l.amb[VINE] = 0.75f + 0.25f * c->mid; shine(c, g, &l);
  for (int i = 0; i < H; i++) { f32 y = (f32)(H - 1 - i) - 46, k = y > 0 ? minf(y * (1 / 110.0f), 1) : 0; swayv[i] = (i8)mx_iclamp((int)mx_floor(k * k * 4.6f * mx_sin(c->beat / 8 - y * 0.0016f) + 0.5f), -5, 5); } }
static void wis_draw(vctx *c, surf_t *s) { show(c, s, -0.6f, 0.45f, swayv); }
// ================================================================ 3. PEACOCK: the fan is a spectrum, every eye listens to one band
enum { NIGHT, BARB, E0, E1, E2, E3, QUILL, NECK, GOLD };
#define PX 200.0f
#define PY 226.0f
static int pea_eye(f32 x, f32 y, f32 *d, f32 *a, int *idx) { f32 dx = x - PX, dy = PY - y, R = mx_sqrt(dx * dx + dy * dy), an = mx_atan2(dy, dx); if (an < -0.25f) an += 1; // the eye that lies on top here, inner rows cover outer ones
  for (int r = 0; r < 5; r++) { int n = 7 + r * 2; f32 rr = 66 + (f32)r * 33 + (r == 4 ? 4 : 0), s = 12.5f + (f32)r * 2.2f, st = 0.60f / (f32)n; if (absf(R - rr) > s * 1.35f) continue; int i = fl((an + 0.05f) / st); if (i < 0 || i >= n) continue; f32 ac = ((an + 0.05f) - ((f32)i + 0.5f) * st) * 6.2832f * rr, al = R - rr, w = s * (al > 0 ? 1.12f : 1.3f), e = mx_sqrt(ac * ac / (s * s) + al * al / (w * w)); if (e < 1) { *d = e; *a = mx_atan2(al, ac) + 0.5f; *idx = r * 16 + i; return r; } } return -1; }
static u32 pea_back(int X, int Y, int *rg) { f32 x = (f32)X, y = (f32)Y, d, a; int id; if (pea_eye(x, y, &d, &a, &id) >= 0) { f32 s = 12.5f + (f32)(id >> 4) * 2.2f; int q = d < 0.34f ? 0 : d < 0.56f ? 1 : d < 0.78f ? 2 : 3; if (q == 0 && absf(a - 0.75f) > 0.44f && d > 0.12f) q = 1; static const f32 per[4] = { 3, 6, 9, 13 }; *rg = E0 + q; return K(20 + q, id, fl(a * per[q] * s * (1 / 14.0f) + (f32)q * 0.37f), 1); }
  f32 dx = x - PX, dy = PY - y, R = mx_sqrt(dx * dx + dy * dy), an = mx_atan2(dy, dx); if (an < -0.25f) an += 1; if (R > 226 + 5 * mx_cos(an * 30) || an < -0.055f || an > 0.555f) { *rg = NIGHT; int row = fl(R / 7.5f); return K(40, row, fl(an * (f32)row * 3.1f + hf(row, 8)), 2); }
  f32 f = (an + 0.05f) * 25, ac = f - mx_floor(f) - 0.5f; int n = fl(f); if (absf(ac) < 1.1f / (R * 0.25f + 2)) { *rg = QUILL; return K(41, n, fl(R / 12), 3); } *rg = BARB; return K(42, n * 2 + (ac > 0), fl((R - absf(ac) * R * 0.32f) / 5), fl(absf(ac) * R * 0.24f / 7)); }
static f32 neckw(f32 y) { f32 t = (y - 104) / 136; return 8 + 34 * t * t * (1.6f - 0.6f * t); }
static u32 pea_front(int X, int Y, int *rg) { f32 x = (f32)X, y = (f32)Y, nx = PX + 11 * mx_sin((y - 104) * 0.0042f) * (1 - (y - 104) / 150), hx = x - 199, hy = y - 98;
  for (int i = -2; i <= 2; i++) { f32 t = (90 - y) / (27 - absf((f32)i) * 2.5f); if (t > 0 && t < 1 && absf(x - 199 - (f32)i * 11 * t) < 0.9f + (t > 0.78f ? 1.4f : 0)) { *rg = GOLD; return K(50, i, t > 0.78f, 0); } }
  if (hx * hx + (hy - 4) * (hy - 4) < 5) { *rg = GOLD; return K(51, 1, 1, 1); } if (hx > 7 && hx < 21 && absf(hy - 3) < (21 - hx) * 0.27f) { *rg = GOLD; return K(52, hy > 3, 0, 0); }
  if (hx * hx + hy * hy < 118 || (y >= 98 && absf(x - nx) < neckw(maxf(y, 104)))) { *rg = NECK; int row = fl(y / 5.5f); f32 sx = (x - nx) / (4.6f + (y - 98) * 0.02f) + (row & 1) * 0.5f + 100; f32 q = frac(sx) - 0.5f; row = fl((y + q * q * 9) / 5.5f); return K(53, row, fl(sx), 0); } return 0; }
static void pea_paint(cell *k, f32 x, f32 y, u32 h, col *o) { f32 r = (f32)(h & 255) / 255; switch (k->reg) {
  case NIGHT: *o = mixc(C3(0x15193F), C3(0x2C2A66), r); k->ir = 45; k->hue = 3; break; case BARB: *o = h % 5 == 0 ? C3(0x9A7A34) : mixc(C3(0x17543E), C3(0x4E9A4A), r); k->ir = 150; k->hue = r < 0.5f ? 5 : 4; break; case QUILL: *o = C3(0xE2C68A); k->ir = 60; k->hue = 4; break;
  case E0: *o = mixc(C3(0x161A6E), C3(0x2F2FA8), r); k->ir = 110; k->hue = 7; break; case E1: *o = mixc(C3(0x108FA8), C3(0x3CC9C4), r); k->ir = 150; k->hue = 2; break; case E2: *o = mixc(C3(0xA4602A), C3(0xE0A24A), r); k->ir = 140; k->hue = 6; break; case E3: *o = mixc(C3(0x4E8F3E), C3(0xB6C65A), r); k->ir = 140; k->hue = r < 0.5f ? 5 : 4; break;
  case NECK: { f32 t = (x - PX) * 0.012f + (r - 0.5f) * 0.7f; *o = mixc(C3(0x1238A6), t > 0 ? C3(0x1CB6C4) : C3(0x5A2FB0), absf(t) * 1.6f); k->ir = 170; k->hue = r < 0.5f ? 7 : 2; } break; default: *o = C3(0xF0D27A); k->ir = 80; k->hue = 4; }
  if (k->reg >= E0 && k->reg <= E3) { f32 d, a; int id = 0; if (pea_eye(x, y, &d, &a, &id) >= 0 || 1) { int row = id >> 4; k->x = (i16)mx_iclamp((row * 6 + (id & 15) % 6) * 13, 0, 399); } } } // x now picks the band: bass near the bird, treble at the rim
static void pea_init(vctx *c) { light_init(); sx0 = 200; sy0 = 215; bed(c); if (c->ahead) lay(c, pea_back, pea_front, pea_paint, false); }
static void pea_step(vctx *c) { INIT; lay(c, pea_back, pea_front, pea_paint, false); run(c, g, 118); lit l; plain(g, &l); l.lx = 5; l.ly = 26; l.amb[NIGHT] = 0.8f; l.amb[BARB] = 0.62f + 0.2f * c->level; l.amb[E0] = 0.75f; l.band[E0] = 0.8f; l.amb[E1] = 0.5f; l.band[E1] = 0.85f; l.amb[E2] = 0.55f; l.band[E2] = 0.6f; l.amb[E3] = 0.6f; l.band[E3] = 0.45f; l.amb[NECK] = 0.95f + 0.2f * c->bass; l.amb[GOLD] = 1; l.joint = 0.36f; shine(c, g, &l); }
static void pea_draw(vctx *c, surf_t *s) { show(c, s, -0.5f, 0.8f, NULL); }
// ================================================================ 4. KOI UNDER GLASS: the tiles stand still, the fish swim through them
enum { DEEP, KOR, KOW, KOB, SHADE, PAD, PETAL, HEART };
static const i16 PADS[][3] = { { 46, 52, 34 }, { 104, 30, 20 }, { 352, 190, 38 }, { 292, 214, 22 }, { 372, 122, 18 } };
static u32 koi_back(int X, int Y, int *rg) { *rg = DEEP; return shard(DEEP, (f32)X, (f32)Y, 4.35f); }
static u32 koi_front(int X, int Y, int *rg) { for (int i = 0; i < 2; i++) { f32 dx = (f32)X - (i ? 340 : 60), dy = ((f32)Y - (i ? 176 : 44)) * 1.15f, R = mx_sqrt(dx * dx + dy * dy), a = mx_atan2(dy, dx) + 0.5f; for (int q = 0; q < 3; q++) { int n = 6 + q * 2; f32 rr = q == 0 ? 8.5f : q == 1 ? 15 : 21.5f, f = frac(a * (f32)n + (f32)q * 0.5f) - 0.5f; if (R < rr * (1 - 1.5f * f * f)) { if (R < 3.6f) { *rg = HEART; return K(60, i, fl(a * 3), 0); } *rg = PETAL; return K(61 + q, i, fl(a * (f32)n + (f32)q * 0.5f), f > 0); } } }
  for (int i = 0; i < 5; i++) { f32 dx = (f32)X - PADS[i][0], dy = ((f32)Y - PADS[i][1]) * 1.12f, R = mx_sqrt(dx * dx + dy * dy), a = frac(mx_atan2(dy, dx) + 0.5f + (f32)i * 0.23f), rr = PADS[i][2]; if (R > rr || (a < 0.055f && R > 3)) continue; int row = fl(R / 7), n = 5 + row * 5; *rg = PAD; return K(70, i, row, fl(a * (f32)n + hf(row, i))); } return 0; }
static void koi_paint(cell *k, f32 x, f32 y, u32 h, col *o) { (void)x; f32 r = (f32)(h & 255) / 255; switch (k->reg) { case DEEP: *o = mixc(C3(0x0B3F55), C3(0x1E8A8C), r * 0.8f + 0.35f * vn(x * 0.02f, y * 0.02f)); k->ir = 90; k->hue = r < 0.5f ? 2 : 5; break; case PAD: *o = h % 9 == 0 ? C3(0xB9B24A) : mixc(C3(0x2C6E3C), C3(0x7DB24E), r); k->ir = 80; k->hue = 5; break; case PETAL: *o = mixc(C3(0xF08CB0), C3(0xFFE6EE), r); k->ir = 110; k->hue = 1; break; default: *o = C3(0xFFD04A); k->ir = 90; k->hue = 4; } }
static void koi_init(vctx *c) { INIT; light_init(); sx0 = 200; sy0 = 120; bed(c); if (c->ahead) lay(c, koi_back, koi_front, koi_paint, false); for (int i = 0; i < 6; i++) { g->fx[i] = 60 + 56 * (f32)i; g->fy[i] = 70 + 100 * hf(i, 1); g->fa[i] = hf(i, 2); } }
static void dab(glass *g, f32 x, f32 y, f32 r, u8 v, bool under) { x *= 0.5f; y *= 0.5f; r *= 0.5f; int x0 = mx_iclamp((int)(x - r), 0, 199), x1 = mx_iclamp((int)(x + r + 1), 0, 199), y0 = mx_iclamp((int)(y - r), 0, 119), y1 = mx_iclamp((int)(y + r + 1), 0, 119); f32 r2 = r * r; for (int i = x0; i <= x1; i++) for (int j = y0; j <= y1; j++) { f32 dx = (f32)i - x, dy = (f32)j - y; if (dx * dx + dy * dy <= r2) { u8 *p = &g->mask[i * 120 + j]; if (!under || !*p) *p = v; } } }
static void koi_step(vctx *c) { INIT; lay(c, koi_back, koi_front, koi_paint, false); run(c, g, 118); memset(g->mask, 0, sizeof g->mask); static const f32 BW[10] = { 5.2f, 8, 9.4f, 9.6f, 8.8f, 7.4f, 5.8f, 4.4f, 3.3f, 2.8f }; static const u8 PAT[6][10] = { { 2, 1, 1, 2, 1, 1, 2, 2, 1, 1 }, { 1, 1, 1, 1, 1, 1, 1, 1, 1, 1 }, { 2, 1, 2, 2, 3, 1, 1, 2, 2, 2 }, { 2, 2, 2, 1, 2, 2, 2, 1, 2, 2 }, { 3, 1, 1, 3, 1, 3, 1, 1, 3, 3 }, { 2, 2, 1, 1, 2, 3, 2, 2, 2, 2 } };
  for (int i = 0; i < 5; i++) { f32 sp = (15 + 7 * hf(i, 3)) * (1 + 1.3f * c->kick), ho = 0.12f * mx_sin(c->t * (0.031f + 0.006f * (f32)i) + hf(i, 5)); f32 cx = 200 - g->fx[i], cy = 120 - g->fy[i]; if (cx * cx * 0.42f + cy * cy > 9800) { f32 w = frac(mx_atan2(cy, cx) - g->fa[i] + 0.5f) - 0.5f; ho += w > 0 ? 0.16f : -0.16f; } g->fa[i] = frac(g->fa[i] + ho * c->dt * 1.6f); g->fx[i] += mx_cos(g->fa[i]) * sp * c->dt * 1.6f; g->fy[i] += mx_sin(g->fa[i]) * sp * c->dt * 1.6f; g->fs[i] = frac(g->fs[i] + c->dt * (0.5f + sp * 0.022f));
    f32 k = 1.16f + 0.3f * hf(i, 7), x = g->fx[i] + mx_cos(g->fa[i]) * 26 * k, y = g->fy[i] + mx_sin(g->fa[i]) * 26 * k, a = g->fa[i]; f32 px[10], py[10]; for (int s = 0; s < 10; s++) { px[s] = x; py[s] = y; f32 b = a + 0.045f * (f32)s * 0.35f * mx_sin(g->fs[i] - (f32)s * 0.1f) - ho * 0.03f * (f32)s; x -= mx_cos(b) * 6.6f * k; y -= mx_sin(b) * 6.6f * k; }
    for (int s = 0; s < 10; s++) dab(g, px[s], py[s], BW[s] * k, PAT[i][s], false); // body, then fins and tail in the plain colour, then the shadow on the ground
    f32 fc = mx_cos(a), fs = mx_sin(a), fl2 = 1.5f * mx_sin(g->fs[i]); for (int m = -1; m <= 1; m += 2) for (int j = 0; j < 4; j++) { f32 out = 7.5f + (f32)j * 2.1f + fl2 * 0.5f, bk = (f32)j * 2.7f; dab(g, px[2] - (fc * bk + fs * (f32)m * out) * k, py[2] - (fs * bk - fc * (f32)m * out) * k, (3.3f - (f32)j * 0.25f) * k, 4, true); if (j < 2) dab(g, px[5] - (fc * bk + fs * (f32)m * (out - 1.5f)) * k, py[5] - (fs * bk - fc * (f32)m * (out - 1.5f)) * k, 2.4f * k, 4, true); }
    f32 tx = px[9] - px[7], ty = py[9] - py[7], tl = 1 / mx_sqrt(tx * tx + ty * ty + 0.01f); tx *= tl; ty *= tl; for (int m = -1; m <= 1; m += 2) for (int j = 0; j < 6; j++) dab(g, px[9] + (tx * 2.6f - ty * (f32)m * 1.15f) * (f32)j * k, py[9] + (ty * 2.6f + tx * (f32)m * 1.15f) * (f32)j * k, (2.6f + (f32)j * 0.18f) * k, 4, true);
    for (int s = 0; s < 10; s++) dab(g, px[s] + 9, py[s] + 13, BW[s] * k, 5, true); }
  static const u32 KC[6] = { 0, 0xF2641E, 0xFBF1E2, 0x2B2540, 0xFBC9A0, 0x072B3C }; static u8 now[MAXC]; if (c->t < 0.05f) memset(now, 0, sizeof now); lit l; plain(g, &l); l.amb[DEEP] = 0.66f + 0.16f * c->level; l.amb[PAD] = 0.8f; l.band[PAD] = 0.3f; l.amb[PETAL] = 0.8f + 0.25f * c->mid; l.joint = 0.5f; shine(c, g, &l);
  for (int i = 0; i < g->n; i++) { cell *k = &g->c[i]; if (k->reg != DEEP) continue; int m = g->mask[mx_iclamp(k->x >> 1, 0, 199) * 120 + mx_iclamp(k->y >> 1, 0, 119)]; if (!m) continue; col o = C3(KC[m]); f32 j = (m == 5 ? 0.8f : 0.86f) + 0.18f * (f32)(k->ph >> 2 & 15) * (1 / 15.0f), q = m == 5 ? 0 : 60 * glint[(k->ph + l.T * 2) & 255]; if (m < 5) j += 0.12f * c->bass; f32 r = o.r * j + q, gg = o.g * j + q, b = o.b * j + q; u16 *p = g->pal + i * 4; p[0] = pk(r * 0.62f, gg * 0.62f, b * 0.62f); p[1] = pk(r, gg, b); p[2] = pk(r * 1.12f + 8, gg * 1.12f + 8, b * 1.12f + 8); } }
static void koi_draw(vctx *c, surf_t *s) { show(c, s, -0.8f, 0.5f, NULL); }
// ================================================================ 5. THE LAMP: a leaded shade that turns, dragonflies and poppies, warm light on the wall
#define TU 1024
#define TV 128
typedef struct { u16 tex[TU * TV]; u8 bg[W * H]; u32 map[42000]; u16 at[W], len[W], off[W]; u16 pal[1500 * 4], bp[256]; cell c[1500]; u32 key[4096]; u16 kid[4096]; int n, u, x, spans; f32 rot, T; } lamp;
typedef char fits2[sizeof(lamp) <= VMEM ? 1 : -1];
enum { AMBER, UPPER, WING, BODY, EYE, POPPY, SEED, LEAFG, RIM };
static u32 lamp_tile(int U, int V, int *rg) { f32 u = (f32)U, v = (f32)V; if (V > 117) { *rg = RIM; return K(80, fl(u / 16), V > 122, 0); } if (V < 8) { *rg = RIM; return K(81, fl(u / 64), 0, 0); }
  { int i = fl(u / 256); f32 x = u - (f32)i * 256 - 128, y = v - 31, ax = absf(x) * 0.62f; if (y > -2 && y < 42 && ax < 3.6f - y * 0.03f) { *rg = BODY; return K(82, i, fl(y / 7), 0); } if (y > -9 && y <= -2 && ax < 6) { *rg = EYE; return K(83, i, x > 0, 0); }
    for (int w = 0; w < 2; w++) { f32 cx = 27, cy = w ? 14 : 2, s = w ? 0.10f : -0.07f, wx = (ax - 4) , wy = y - cy - wx * s * 3; if (wx > 0 && wx < 56) { f32 q = (wx - cx) / 29; if (absf(wy) < 6.4f * mx_sqrt(maxf(1 - q * q, 0))) { *rg = WING; return K(84 + w, i * 2 + (x > 0), fl(wx / 9), wy > 0); } } } }
  { int i = fl(u / 128); f32 x = (u - (f32)i * 128 - 64) * 0.92f, y = v - 92 + (i & 1) * 5, R = mx_sqrt(x * x + y * y), a = mx_atan2(y, x) + 0.5f; if (R < 5.5f) { *rg = SEED; return K(86, i, 0, 0); } f32 f = frac(a * 6) - 0.5f; if (R < 23 - 14 * f * f) { *rg = POPPY; return K(87, i, fl(a * 6), R > 13); } f32 lx = absf(x) - 44, ly = y - 2; if (absf(ly) + absf(lx) * 0.55f < 13) { *rg = LEAFG; return K(88, i * 2 + (x > 0), ly > lx * 0.3f, lx > 0); } }
  *rg = V < 52 ? UPPER : AMBER; return shard(90, u * 0.8f, v, 15); }
static void lamp_make(lamp *g, int nu, int nx);
static void lamp_init(vctx *c) { lamp *g = c->mem; light_init(); g->n = 1; if (c->ahead) lamp_make(g, 4096, 4096); }
static void lamp_make(lamp *g, int nu, int nx) {
  for (int m = nu; m && g->u <= TU; m--, g->u++) { int U = g->u; if (U < TU) for (int V = 0; V < TV; V++) { int rg = 0; u32 k = lamp_tile(U, V, &rg), h = k & 4095; while (g->key[h] && g->key[h] != k) h = (h + 1) & 4095; if (!g->key[h]) { int id = g->n < 1499 ? g->n++ : 1499; g->key[h] = k; g->kid[h] = (u16)id; u32 q = mixh(k); f32 r = (f32)(q & 255) / 255; col o; cell *e = &g->c[id]; e->hue = 4; e->ir = 60;
        switch (rg) { case AMBER: o = mixc(C3(0xE8912E), C3(0xF8D27A), r); break; case UPPER: o = mixc(C3(0x3E9A86), C3(0xBFD27A), r); break; case WING: o = mixc(C3(0x9FD8E8), C3(0xE8F6F0), r); e->ir = 130; e->hue = 2; break; case BODY: o = mixc(C3(0x1F6FA8), C3(0x37A6C4), r); break; case EYE: o = C3(0xF03A2A); break; case POPPY: o = mixc(C3(0xC81E1E), C3(0xF8602E), r); e->hue = 6; break; case SEED: o = C3(0x4A2A5A); break; case LEAFG: o = mixc(C3(0x2F7A3C), C3(0x7DB648), r); e->hue = 5; break; default: o = mixc(C3(0xB87424), C3(0xE0A848), r); }
        e->r = (u8)o.r; e->g = (u8)o.g; e->b = (u8)o.b; e->reg = (u8)rg; e->ph = (u8)(q >> 16); e->x = (i16)U; e->y = (i16)V; } g->tex[U * TV + V] = g->kid[h]; }
    if (--U < 0) continue;
    for (int V = 0; V < TV; V++) { u16 *p = &g->tex[U * TV + V]; u16 a = *p, r = g->tex[((U + 1) & (TU - 1)) * TV + V]; if (U == TU - 1) r = a; if ((r && r != a) || (V < TV - 1 && p[1] && p[1] != a)) *p = 0; } } // the lead
  static const u8 bay[16] = { 0, 8, 2, 10, 12, 4, 14, 6, 3, 11, 1, 9, 15, 7, 13, 5 };
  for (; nx && g->x < W; nx--, g->x++) { int n = g->spans, X = g->x; { g->at[X] = (u16)n; int y0 = -1, m = 0; for (int i = 0; i < H; i++) { f32 y = (f32)(H - 1 - i), dx = (f32)X - 200, t = 0.5f, co = 0, R = 1; bool in = false; for (int k = 0; k < 7; k++) { f32 q = 1 - mx_clamp(t, 0, 1); R = 13 + 154 * mx_sqrt(1 - q * q * mx_sqrt(q)); co = R > absf(dx) ? mx_sqrt(1 - dx * dx / (R * R)) : 0; t = (y - 25) / (90 + 0.13f * R * co); } in = t >= 0 && t < 1 && R > absf(dx) && co > 0; if (in && n < 42000) { if (y0 < 0) y0 = i; int u = (int)(mx_atan2(dx, R * co) * TU + TU), lv = co > 0.72f ? 0 : co > 0.45f ? 1 : co > 0.22f ? 2 : 3; g->map[n++] = (u32)(u & (TU - 1)) | (u32)(t * 127.9f) << 10 | (u32)lv << 17; m++; } } g->off[X] = (u16)(y0 < 0 ? 0 : y0); g->len[X] = (u16)m; g->spans = n; }
    for (int y = 0; y < H; y++) { f32 dx = (f32)X - 200, D = (bay[(X & 3) * 4 + (y & 3)] - 7.5f) / 16, v; int base = 0; // wall 0.., bronze 128.., table 192..
      f32 fw = y < 26 ? (y > 12 ? 5 + 12 * mx_sqrt(1 - (f32)(26 - y) / 14) : y > 4 ? 4 : 0) : y > 122 && y < 176 ? 5 + 2 * mx_cos((f32)(y - 122) / 27) : y >= 176 && y < 206 ? 7 + 46 * smooth((f32)(y - 176) / 26) : 0;
      if (absf(dx) < fw) { base = 128; f32 q = dx / fw; v = 63 * mx_clamp(0.18f + 0.75f * maxf(0, 1 - 7 * (q + 0.45f) * (q + 0.45f)) + 0.35f * maxf(0, 1 - 20 * (q - 0.5f) * (q - 0.5f)), 0, 1); }
      else if (y > 196) { base = 192; f32 ry = ((f32)y - 206) * 3.4f, r = mx_sqrt(dx * dx + ry * ry); v = 63 * mx_clamp(1 - r / 230, 0, 1) * (0.82f + 0.18f * vn((f32)X * 0.012f, (f32)y * 0.33f)) + 1; }
      else { f32 dn = (f32)y - 118, up = 24 - (f32)y, a = mx_exp2(-(dx * dx + (dn > 0 ? dn * dn * 1.6f : dn * dn * 3)) / 26000), b = up > 0 ? mx_exp2(-(dx * dx) / (400 + up * 60)) * 0.8f : 0; f32 st = frac((f32)X / 28) < 0.5f ? 1 : 0.88f; v = 127 * mx_clamp((a * 0.8f + b) * st, 0, 1); }
      g->bg[X * H + (H - 1 - y)] = (u8)(base + mx_iclamp((int)(v + D + 0.5f), 0, base ? 63 : 127)); } } }
static void lamp_step(vctx *c) { lamp *g = c->mem; lamp_make(g, COLS(c, 20, 60), COLS(c, 8, 24)); f32 bps = c->v->bpm > 1 && c->playing ? c->v->bpm / 60 : 2; g->rot = frac(g->rot + c->dt * bps / 48); g->T += c->dt * (30 + 60 * c->level); if (g->T > 25600) g->T -= 25600; f32 pu = maxf(c->kick, 0.3f * (1 - c->phase) * (1 - c->phase)), glow = 0.74f + 0.16f * c->level + 0.14f * pu; static const f32 LV[4] = { 1, 0.86f, 0.66f, 0.44f };
  for (int i = 0; i < 4; i++) g->pal[i] = pk(22 * LV[i], 17 * LV[i], 15 * LV[i]);
  for (int i = 1; i < g->n; i++) { const cell *k = &g->c[i]; f32 L = glow; if (k->reg == POPPY || k->reg == SEED) L = 0.55f + 0.7f * c->band[(k->x >> 7) * 3 + 1]; else if (k->reg == WING) L = 0.75f + 0.35f * c->high; else if (k->reg == EYE) L = 0.6f + 0.7f * pu; else if (k->reg == AMBER) L *= 0.9f + 0.0016f * (f32)k->y; f32 q = glint[(k->ph + (int)g->T) & 255] * k->ir * (1 / 255.0f); const u8 *ic = IRC[k->hue]; for (int v = 0; v < 4; v++) g->pal[i * 4 + v] = pk((k->r * L + ic[0] * q) * LV[v], (k->g * L + ic[1] * q) * LV[v], (k->b * L + ic[2] * q) * LV[v]); }
  for (int i = 0; i < 128; i++) { f32 q = (f32)i / 127 * (glow * 1.05f), w = q * q; g->bp[i] = pk(26 + 205 * q * 0.92f, 13 + 100 * q * 0.5f + 90 * w, 22 + 18 * q + 38 * w); } for (int i = 0; i < 64; i++) { f32 q = (f32)i / 63; g->bp[128 + i] = pk(30 + 200 * q, 18 + 130 * q * q + 20 * q, 14 + 60 * q * q); q *= glow * 1.05f; g->bp[192 + i] = pk(20 + 200 * q, 9 + 84 * q + 60 * q * q, 10 + 30 * q + 40 * q * q); } }
static void lamp_draw(vctx *c, surf_t *s) { lamp *g = c->mem; int zb = vz_px(c, -0.9f), zf = vz_px(c, 0.5f), rot = (int)(g->rot * TU); for (int x = 0; x < W; x++) { int X = x - zb; X = X < 0 ? 0 : X > W - 1 ? W - 1 : X; const u8 *b = g->bg + X * H; u16 *o = s->px + x * H; for (int i = 0; i < H; i++) o[i] = g->bp[b[i]]; X = x - zf; if (X < 0 || X > W - 1 || !g->len[X]) continue; const u32 *m = g->map + g->at[X]; o += g->off[X]; for (int i = g->len[X]; i; i--) { u32 v = *m++; int id = g->tex[((((int)(v & 1023) + rot) & (TU - 1)) << 7) + (v >> 10 & 127)]; *o++ = g->pal[id * 4 + (v >> 17)]; } } }
const viz_t viz_glass[] = {
  { "Garden of Glass", SET, CRED, gar_init, gar_step, gar_draw },
  { "Wisteria Window", SET, CRED, wis_init, wis_step, wis_draw },
  { "Peacock", SET, CRED, pea_init, pea_step, pea_draw },
  { "Koi under Glass", SET, CRED, koi_init, koi_step, koi_draw },
  { "Dragonfly Lamp", SET, CRED, lamp_init, lamp_step, lamp_draw },
  { 0 } };
