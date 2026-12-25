// "Motorsport": thirteen original pieces around a race weekend. Everything is drawn by code; circuits, codes and names are invented.
#include "viz.h"
#define W 400
#define HH 240
#define CV (W * HH)
#define H(x) RGB(((x) >> 16) & 255, ((x) >> 8) & 255, (x) & 255)
#define MASK 0x07E0F81Fu
#define PXY(s, x, y) (s)->px[(x) * HH + HH - 1 - (y)]
#define ME(T) T *m = c->mem
typedef struct { f32 x, y; } p2;
static const u8 bay[4][4] = {{0,8,2,10},{12,4,14,6},{3,11,1,9},{15,7,13,5}};

// ---------------------------------------------------------------- tools
static inline u32 ex(u16 c) { return (c | (u32)c << 16) & MASK; }
static inline u16 pk(u32 x) { x &= MASK; return (u16)(x | x >> 16); }
static inline u16 mix(u16 a, u16 b, int t) { u32 x = ex(a), y = ex(b); return pk(x + (((y - x) * (u32)t) >> 5)); } // t 0..32
static inline u16 add(u16 a, u32 y) { u32 s = ex(a) + y, o = s & 0x08010020u; o -= o >> 5; return pk(s | o); }
static inline u16 mixf(u16 a, u16 b, f32 t) { return mix(a, b, (int)(mx_clamp(t, 0, 1) * 32)); }
static inline f32 fmn(f32 a, f32 b) { return a < b ? a : b; }
static inline f32 fmx(f32 a, f32 b) { return a > b ? a : b; }
static inline f32 fab(f32 a) { return a < 0 ? -a : a; }
static inline f32 fra(f32 a) { return a - mx_floor(a); }
static inline f32 lrp(f32 a, f32 b, f32 t) { return a + (b - a) * t; }
static inline f32 smo(f32 t) { t = mx_clamp(t, 0, 1); return t * t * (3 - 2 * t); }
static inline f32 app(const vctx *c, f32 a, f32 b, f32 rate) { return a + (b - a) * fmn(1, rate * c->dt); }
static inline int bars(const vctx *c) { return (int)c->beat >> 2; }
static inline u16 dit(int r, int g, int b, int x, int y) { int d = bay[x & 3][y & 3]; r += d >> 1; g += d >> 2; b += d >> 1; return RGB(r > 255 ? 255 : r, g > 255 ? 255 : g, b > 255 ? 255 : b); }
static f32 bnd(const vctx *c, f32 f) { f = mx_clamp(f, 0, 1) * 30.99f; int i = (int)f; return lrp(c->band[i], c->band[i + 1], f - i); }
static u32 hsh(u32 x) { x ^= x >> 15; x *= 0x2C1B3C6Du; x ^= x >> 12; x *= 0x297A2D39u; return x ^ x >> 15; }
static f32 hf(u32 x) { return (f32)(hsh(x + 77) & 0xFFFF) * (1 / 65536.0f); }
// colour out of 24 bit stops, spread over 0..1
static void ramp(const u32 *st, int n, f32 t, int *r, int *g, int *b) { t = mx_clamp(t, 0, 0.9999f) * (n - 1); int i = (int)t; f32 f = t - i; u32 p = st[i], q = st[i + 1]; *r = (int)lrp((f32)(p >> 16 & 255), (f32)(q >> 16 & 255), f); *g = (int)lrp((f32)(p >> 8 & 255), (f32)(q >> 8 & 255), f); *b = (int)lrp((f32)(p & 255), (f32)(q & 255), f); }
static void vgrad(u16 *cv, int y0, int y1, const u32 *st, int n) { for (int y = y0; y < y1; y++) { int r, g, b; ramp(st, n, (f32)(y - y0) / (y1 - y0), &r, &g, &b); for (int x = 0; x < W; x++) cv[x * HH + HH - 1 - y] = dit(r, g, b, x, y); } }
static void blit(surf_t *s, const u16 *cv, int dx) { for (int x = 0; x < W; x++) memcpy(s->px + x * HH, cv + mx_iclamp(x - dx, 0, W - 1) * HH, HH * 2); }

static inline void bl(u16 *p, u16 c, f32 a) { int t = (int)(a * 32 + 0.5f); if (t > 0) *p = t >= 32 ? c : mix(*p, c, t); }
// one column of a shape: edges run from t0 to t1 (top) and b0 to b1 (bottom) across the column, w = share of the column that is covered
static void span(surf_t *s, int x, f32 t0, f32 t1, f32 b0, f32 b1, f32 w, u16 c) {
  if (t0 > t1) { f32 q = t0; t0 = t1; t1 = q; } if (b0 > b1) { f32 q = b0; b0 = b1; b1 = q; }
  if (b1 <= 0 || t0 >= HH || b1 <= t0) return;
  int ya = t0 < 0 ? 0 : (int)t0, yb = b1 >= HH ? HH : (int)(b1 + 0.999f), sa = t1 <= 0 ? 0 : t1 >= HH ? HH : (int)(t1 + 0.999f), sb = b0 <= 0 ? 0 : b0 >= HH ? HH : (int)b0;
  if (yb > HH) yb = HH;
  if (sa > HH) sa = HH;
  u16 *p = s->px + x * HH + HH - 1; f32 k = t1 - t0 < 0.02f ? 1 : 1 / (1 + t1 - t0), q = b1 - b0 < 0.02f ? 1 : 1 / (1 + b1 - b0);
  if (w > 0.985f && sb > sa) { g_vline(s, x, sa, sb - 1, c); for (int y = ya; y < sa; y++) bl(p - y, c, (y + 1 - t0) * k); for (int y = sb; y < yb; y++) bl(p - y, c, (b1 - y) * q); }
  else for (int y = ya; y < yb; y++) bl(p - y, c, (fmn(1, (y + 1 - t0) * k) + fmn(1, (b1 - y) * q) - 1) * w);
}
static f32 PT[W + 2], PB[W + 2];
static void poly(surf_t *s, const p2 *p, int n, u16 c) { // convex, smooth edges
  f32 x0 = 1e9f, x1 = -1e9f, ar = 0, lt = 1e9f, lb = -1e9f, rt = 1e9f, rb = -1e9f;
  for (int i = 0; i < n; i++) { const p2 *a = p + i, *b = p + (i + 1 == n ? 0 : i + 1); if (a->x < x0) x0 = a->x; if (a->x > x1) x1 = a->x; ar += (a->x - p->x) * (b->y - p->y) - (b->x - p->x) * (a->y - p->y); }
  if (x1 <= 0 || x0 >= W || x1 - x0 < 0.02f) return;
  for (int i = 0; i < n; i++) { if (p[i].x < x0 + 0.01f) { lt = fmn(lt, p[i].y); lb = fmx(lb, p[i].y); } if (p[i].x > x1 - 0.01f) { rt = fmn(rt, p[i].y); rb = fmx(rb, p[i].y); } }
  for (int i = 0; i < n; i++) { p2 a = p[i], b = p[i + 1 == n ? 0 : i + 1]; f32 *o = (b.x > a.x) == (ar > 0) ? PT : PB; if (b.x < a.x) { p2 q = a; a = b; b = q; }
    if (b.x - a.x < 0.005f || b.x < 0 || a.x > W) continue;
  f32 k = (b.y - a.y) / (b.x - a.x); int i0 = a.x <= 0 ? 0 : (int)(a.x + 0.9999f), i1 = b.x >= W ? W : (int)b.x; f32 y = a.y + (i0 - a.x) * k; for (int j = i0; j <= i1; j++) { o[j] = y; y += k; } }
  int xa = x0 < 0 ? 0 : (int)x0, xb = x1 >= W ? W - 1 : (int)(x1 + 0.9999f) - 1;
  for (int x = xa; x <= xb; x++) { bool l = x <= x0, r = x + 1 >= x1; span(s, x, l ? lt : PT[x], r ? rt : PT[x + 1], l ? lb : PB[x], r ? rb : PB[x + 1], fmn((f32)(x + 1), x1) - fmx((f32)x, x0), c); }
}
static void quad(surf_t *s, f32 a, f32 b, f32 cx, f32 d, f32 e, f32 f, f32 g, f32 h, u16 c) { p2 p[4] = {{a, b}, {cx, d}, {e, f}, {g, h}}; poly(s, p, 4, c); }
static void tw(surf_t *s, f32 x0, f32 y0, f32 x1, f32 y1, f32 w0, f32 w1, f32 e, u16 c) { // tapered line, e = overlap at the ends
  f32 dx = x1 - x0, dy = y1 - y0, l = dx * dx + dy * dy; if (l < 1e-4f) return; l = 1 / mx_sqrt(l); dx *= l; dy *= l; x0 -= dx * e; y0 -= dy * e; x1 += dx * e; y1 += dy * e; w0 *= 0.5f; w1 *= 0.5f;
  quad(s, x0 + dy * w0, y0 - dx * w0, x1 + dy * w1, y1 - dx * w1, x1 - dy * w1, y1 + dx * w1, x0 - dy * w0, y0 + dx * w0, c); }
static void ln(surf_t *s, f32 x0, f32 y0, f32 x1, f32 y1, f32 w, u16 c) { tw(s, x0, y0, x1, y1, w, w, 0, c); }
static void box(surf_t *s, f32 x, f32 y, f32 w, f32 h, f32 sl, u16 c) { quad(s, x + sl, y, x + w + sl, y, x + w, y + h, x, y + h, c); }
static void ell(surf_t *s, f32 cx, f32 cy, f32 rx, f32 ry, u16 c) { if (rx < 0.3f || cx + rx <= 0 || cx - rx >= W) return; f32 x0 = cx - rx, x1 = cx + rx, k = ry / rx, r2 = rx * rx; int xa = x0 < 0 ? 0 : (int)x0, xb = x1 >= W ? W - 1 : (int)(x1 + 0.9999f) - 1; f32 l = fmx((f32)xa, x0), hl = mx_sqrt(r2 - (l - cx) * (l - cx)) * k;
  for (int x = xa; x <= xb; x++) { f32 r = fmn((f32)(x + 1), x1), hr = mx_sqrt(r2 - (r - cx) * (r - cx)) * k; if (rx < 3 && l < cx && r > cx) span(s, x, cy - ry, cy - ry, cy + ry, cy + ry, r - l, c); else span(s, x, cy - hl, cy - hr, cy + hl, cy + hr, r - l, c); l = r; hl = hr; } }
static void arc(surf_t *s, f32 cx, f32 cy, f32 r, f32 w, f32 a0, f32 a1, int n, u16 c) { f32 x = cx + mx_cos(a0) * r, y = cy + mx_sin(a0) * r; for (int i = 1; i <= n; i++) { f32 a = lrp(a0, a1, (f32)i / n), u = cx + mx_cos(a) * r, v = cy + mx_sin(a) * r; tw(s, x, y, u, v, w, w, 0.4f, c); x = u; y = v; } }
static u8 fal[258]; static i8 si8[256];
static void tabs(void) { if (fal[0]) return; for (int i = 0; i < 258; i++) { f32 t = i < 255 ? 1 - i / 255.0f : 0; fal[i] = (u8)(255 * t * t); } for (int i = 0; i < 256; i++) si8[i] = (i8)(127 * mx_sin(i / 256.0f)); }
static void glow(surf_t *s, f32 fx, f32 fy, f32 fr, u16 col, f32 amp) { // additive soft light, dithered
  if (fr < 2 || amp < 0.02f || fx < -400 || fx > 800 || fy < -400 || fy > 700) return;
  if (amp > 1) amp = 1;
  tabs(); int cx = (int)fx, cy = (int)fy, r = (int)fr, am = (int)(amp * 256), rr = r * r; u32 tab[34], e = ex(col), inv = (255u << 16) / (u32)(rr + 1); for (int i = 0; i < 34; i++) tab[i] = ((e * (u32)(i > 31 ? 31 : i)) >> 5) & MASK;
  int x0 = mx_iclamp(cx - r, 0, W), x1 = mx_iclamp(cx + r + 1, 0, W); for (int x = x0; x < x1; x++) { int d = (x - cx) * (x - cx), q = (int)mx_sqrt((f32)(rr - d)), ya = mx_iclamp(cy - q, 0, HH), yb = mx_iclamp(cy + q + 1, 0, HH); u16 *p = s->px + x * HH + HH - 1 - ya; const u8 *by = bay[x & 3];
    for (int y = ya; y < yb; y++, p--) { int k = (fal[((u32)(d + (y - cy) * (y - cy)) * inv) >> 16] * am + (by[y & 3] << 7)) >> 11; if (k) *p = add(*p, tab[k]); } } }

// ---------------------------------------------------------------- lettering: strokes on a 4 x 6 grid, squared like a dashboard
static const char *const GL[36] = { "103041453616050110", "112026 1636", "01103041420646", "01103041423313 334445361605", "36300444", "400003334445361605", "30100105163645443303", "004016", "103041423313020110 1304051636454433", "16364541301001021343",
  "0602204246 0444", "003041423303 334445360600", "4130100105163645", "00204244260600", "40000646 0333", "400006 0333", "413010010516464323", "0006 4046 0343", "2026", "4045361605", "0006 400346", "000646", "0600234046", "06004640", "103041453616050110", "06003041423303", "103041453616050110 2446", "06003041423303 2346", "413010010213334445361605", "0040 2026", "000516364540", "002640", "0016233640", "0046 4006", "002340 2326", "00400646" };
static f32 gadv(char ch, f32 h, f32 w) { f32 g = h * 0.17f + w; return ch == 'I' || ch == '.' || ch == ':' ? g : ch == ' ' ? h * 0.42f : ch == '-' || ch == '+' ? h * 0.36f + g : h * 0.6f + g; }
static f32 vtw(const char *t, f32 h, f32 w) { f32 x = 0; for (; *t; t++) x += gadv(*t, h, w); return x - h * 0.17f; }
static f32 vt(surf_t *s, f32 x, f32 y, f32 h, f32 w, f32 sl, const char *t, u16 c) { // y = top; w = stroke; sl = slant
  f32 v = (h - w) / 6, u = h * 0.15f; x += w * 0.5f; y += w * 0.5f;
  for (; *t; t++) { char ch = *t; f32 a = gadv(ch, h, w), o = x + (h - w) * sl;
    if (x < W + 20 && x + a > -20) {
      if (ch == '.' || ch == ':') { box(s, x - w * 0.55f, y + 6 * v - w * 0.6f, w * 1.1f, w * 1.1f, 0, c); if (ch == ':') box(s, x - w * 0.55f + sl * 3 * v, y + 2.6f * v - w * 0.6f, w * 1.1f, w * 1.1f, 0, c); }
      else if (ch == '-' || ch == '+') { ln(s, x + sl * 3 * v, y + 3 * v, x + sl * 3 * v + h * 0.36f, y + 3 * v, w, c); if (ch == '+') ln(s, x + sl * 3 * v + h * 0.18f, y + 3 * v - h * 0.18f, x + sl * 3 * v + h * 0.18f, y + 3 * v + h * 0.18f, w, c); }
      else { int k = ch >= '0' && ch <= '9' ? ch - '0' : ch >= 'A' && ch <= 'Z' ? ch - 'A' + 10 : -1; if (k >= 0) { f32 xo = ch == 'I' ? o - 2 * u : o; const char *g = GL[k]; f32 px = 0, py = 0; bool on = false; for (; *g; g++) { if (*g == ' ') { on = false; continue; } f32 gx = (f32)(g[0] - '0'), gy = (f32)(g[1] - '0'), qx = xo + gx * u - gy * v * sl, qy = y + gy * v; g++; if (on) tw(s, px, py, qx, qy, w, w, w < 3 ? w * 0.3f : 0, c); if (w >= 3) ell(s, qx, qy, w * 0.5f, w * 0.5f, c); px = qx; py = qy; on = true; } } } }
    x += a; }
  return x; }
static void vtc(surf_t *s, f32 cx, f32 y, f32 h, f32 w, f32 sl, const char *t, u16 c) { vt(s, cx - vtw(t, h, w) * 0.5f, y, h, w, sl, t, c); }
static void vtr(surf_t *s, f32 rx, f32 y, f32 h, f32 w, f32 sl, const char *t, u16 c) { vt(s, rx - vtw(t, h, w), y, h, w, sl, t, c); }
static char *pad(char *d, int v, int n) { char b[12]; if (v < 0) v = 0; sx_int(b, v); int l = (int)strlen(b); while (l++ < n) *d++ = '0'; for (char *q = b; *q;) *d++ = *q++; *d = 0; return d; }

// ================================================================ 1. Redline: rev counter, gear changes on the bar
typedef struct { u16 cv[2][CV]; f32 rpm, vel, punch, spd, tr[8]; int gear, prev, pal, cur, col; } rev_t; // two dials: shown and next
static const u8 rev_g[17] = {1,2,3,4,5,6,7,8,6,4,5,6,7,5,3,2,1};
static const u32 rev_c[4][5] = { // needle, figures, low LED, back centre, back edge
  {0xFF3B1F, 0xF4EDE0, 0x2FE07A, 0x2A2B31, 0x08080B}, {0xFFB000, 0xFFE3B0, 0xE8E2D0, 0x33241A, 0x0B0705}, {0x3FE0FF, 0xE6F6FF, 0x5B8CFF, 0x152A3C, 0x03070D}, {0xE8FF3A, 0xEFF5DD, 0x35D0A0, 0x1D3029, 0x040907} };
#define RCX 200.0f
#define RCY 214.0f
static p2 rpt(f32 f, f32 r) { f32 a = 0.514f + f * 0.472f; return (p2){RCX + mx_cos(a) * r, RCY + mx_sin(a) * r}; }
static u16 rcol(int pal, f32 f) { return f < 0.62f ? H(rev_c[pal][2]) : f < 0.82f ? H(0xFFC21A) : H(0xFF2A1A); }
static void rseg(surf_t *s, int i, f32 r0, f32 r1, u16 c, int dx) { p2 a = rpt(i / 56.0f, r0), b = rpt(i / 56.0f, r1), d = rpt((i + 0.76f) / 56.0f, r1), e = rpt((i + 0.76f) / 56.0f, r0); quad(s, a.x + dx, a.y, b.x + dx, b.y, d.x + dx, d.y, e.x + dx, e.y, c); }
static void rev_dial(rev_t *m, int pal, int n) { if (m->col >= W) return; surf_t s = {m->cv[m->cur ^ 1], W, HH}; const u32 *k = rev_c[pal]; u32 st[3] = {k[3], 0, k[4]}; st[1] = ((k[3] >> 1) & 0x7F7F7F) + ((k[4] >> 1) & 0x7F7F7F);
  for (; n > 0 && m->col < W; n--, m->col++) for (int y = 0, x = m->col; y < HH; y++) { f32 dx = x - RCX, dy = y - RCY, d = mx_sqrt(dx * dx + dy * dy); int r, g, b; ramp(st, 3, d < 116 ? 1 - d * 0.0035f : (d - 116) * 0.011f, &r, &g, &b); if (d < 116) { r >>= 1; g >>= 1; b >>= 1; } else { int q = ((x + y) >> 2 & 1) ^ ((x - y + 400) >> 3 & 1); r += q * 5; g += q * 5; b += q * 6; } PXY(&s, x, y) = dit(r, g, b, x, y); }
  if (m->col < W) return;
  arc(&s, RCX, RCY, 116, 1.6f, 0.5f, 1, 70, mix(H(k[1]), H(k[4]), 20)); arc(&s, RCX, RCY, 171, 4, 0.514f + 0.83f * 0.472f, 0.986f, 14, H(0xB01810));
  for (int i = 0; i < 56; i++) rseg(&s, i, 178, 198, mix(H(k[4]), rcol(pal, i / 56.0f), 6), 0);
  for (int i = 0; i <= 50; i++) { p2 a = rpt(i / 50.0f, i % 5 ? 165 : 158), b = rpt(i / 50.0f, 173); ln(&s, a.x, a.y, b.x, b.y, i % 5 ? 1 : 2.2f, i % 5 ? mix(H(k[1]), H(k[4]), 16) : H(k[1])); }
  for (int i = 0; i <= 10; i++) { char t[4]; sx_int(t, i); p2 a = rpt(i / 10.0f, 144); vtc(&s, a.x, a.y - 6, 13, 1.8f, 0.08f, t, i > 8 ? H(0xFF4A36) : H(k[1])); } }
static void rev_init(vctx *c) { ME(rev_t); tabs(); m->pal = bars(c) >> 5 & 3; rev_dial(m, m->pal, W); m->cur ^= 1; m->col = 0; m->gear = rev_g[bars(c) & 15]; m->rpm = 0.5f; }
static void rev_step(vctx *c) { ME(rev_t); int b = bars(c), g = rev_g[b & 15], nx = rev_g[(b & 15) + 1]; if ((b & 31) >= 30) rev_dial(m, (m->pal + 1) & 3, 8);
  if ((b >> 5 & 3) != m->pal) { int p = b >> 5 & 3; if (p != ((m->pal + 1) & 3)) m->col = 0; rev_dial(m, p, W); m->pal = p; m->cur ^= 1; m->col = 0; }
  if (g != m->gear) { m->prev = m->gear; m->gear = g; m->punch = 1; if (g > m->prev) m->vel = -2.2f; }
  f32 t = c->bar, up = 0.60f + 0.385f * (1 - (1 - t) * (1 - t)), dn = 0.88f - 0.36f * t + 0.16f * mx_exp2(-c->phase * 7), tgt = (nx > g ? up : dn) + 0.025f * c->kick + 0.012f * mx_sin(c->t * 7) * c->mid; if (!c->playing) tgt = tgt * 0.55f - 0.12f;
  m->vel += ((tgt - m->rpm) * 210 - m->vel * 21) * fmn(c->dt, 0.034f); m->rpm = mx_clamp(m->rpm + m->vel * fmn(c->dt, 0.034f), 0.04f, 1); m->punch *= mx_exp2(-c->dt * 6); for (int i = 7; i; i--) m->tr[i] = m->tr[i - 1]; m->tr[0] = m->rpm; m->spd = app(c, m->spd, m->rpm * (38 + 40 * g), 5); }
static void rev_draw(vctx *c, surf_t *s) { ME(rev_t); const u32 *k = rev_c[m->pal]; blit(s, m->cv[m->cur], vz_px(c, -0.5f)); int d1 = vz_px(c, 0.1f), d2 = vz_px(c, 0.7f), d3 = vz_px(c, 0.4f); u16 ac = H(k[0]), fg = H(k[1]);
  bool sh = m->rpm > 0.93f; int run = (int)(c->beat * 12) & 7, n = (int)(m->rpm * 56);
  for (int i = 0; i < 56; i++) if (i <= n) { u16 q = sh ? mix(H(0x1C4CFF), H(0x9CCBFF), ((i - run) & 7) * 4) : rcol(m->pal, i / 56.0f); f32 r1 = 198 + (i == n || sh ? 3 : 0) + 4 * c->kick * (i > n - 6); rseg(s, i, 178, r1, i == n ? H(0xFFFFFF) : q, d1); }
  for (int i = 0; i < 80; i++) { f32 f = (i + 0.5f) / 80, q = fab(f - 0.5f) * 2, e = bnd(c, 1 - q); p2 a = rpt(f, 119), b = rpt(f, 121 + 16 * e); ln(s, a.x + d1, a.y, b.x + d1, b.y, 2.2f, mixf(H(k[4]), ac, 0.32f + e * 0.95f)); }
  for (int i = 7; i > 0; i--) { p2 a = rpt(m->tr[i], 112), b = rpt(m->tr[i], 174); tw(s, a.x + d2, a.y, b.x + d2, b.y, 4, 1.4f, 0, mixf(H(k[4]), ac, 0.42f - i * 0.05f)); }
  p2 a = rpt(m->rpm, 108), b = rpt(m->rpm, 177); glow(s, b.x + d2, b.y, 36 + 14 * c->kick, ac, 0.55f + 0.4f * c->kick); tw(s, a.x + d2, a.y, b.x + d2, b.y, 6.5f, 2, 0, ac); tw(s, a.x + d2, a.y, b.x + d2, b.y, 2, 0.8f, 0, H(0xFFFFFF));
  if (m->rpm > 0.8f) glow(s, 200 + d1, 205, 95, ac, (m->rpm - 0.8f) * 1.7f + 0.12f * c->kick);
  char t[12]; sx_int(t, m->gear); f32 h = 80 * (1 + 0.16f * m->punch); vtc(s, 200 + d3, 163 - h * 0.5f, h, 11 + 4 * m->punch + 1.5f * c->kick, 0.10f, t, mixf(sh ? H(0xFF5040) : fg, H(0xFFFFFF), m->punch));
  pad(t, (int)m->spd, 3); vtc(s, 192 + d1, 213, 17, 2.4f, 0.1f, t, fg); vt(s, 222 + d1, 222, 8, 1.1f, 0.1f, "KPH", mix(fg, H(k[4]), 14)); }

// ================================================================ 2. Laps: telemetry, one ridge per lap
#define LN 200
typedef struct { u16 cv[CV]; u8 v[14][LN], hot[14][LN], th[LN], br[LN]; int lap, at, head; f32 sp, last, peak; } lap_t;
static f32 lap_shape(int lapset, f32 x) { static const u8 crn[3][9][2] = {{{8,55},{17,30},{27,62},{41,25},{52,48},{60,70},{73,28},{84,45},{94,66}}, {{6,40},{20,66},{30,22},{38,50},{55,30},{63,58},{78,20},{88,60},{97,50}}, {{12,26},{22,60},{35,45},{44,24},{58,64},{69,34},{77,52},{86,22},{95,58}}}; f32 v = 1, X = x * 100;
  for (int i = 0; i < 9; i++) { f32 d = X - crn[lapset][i][0], a = 1 - crn[lapset][i][1] * 0.01f; if (d < -50) d += 100; if (d > 50) d -= 100; f32 q = d < 0 ? 1 + d * 0.30f : 1 - d * 0.085f; if (q > 0) { q = q * q * (3 - 2 * q); v = fmn(v, 1 - a * q); } } return v; }
static void lap_init(vctx *c) { ME(lap_t); static const u32 st[4] = {0x05070F, 0x0A1322, 0x101A2E, 0x05060C}; vgrad(m->cv, 0, HH, st, 4); surf_t s = {m->cv, W, HH}; m->lap = bars(c) >> 2;
  for (int i = 0; i < 9; i++) { f32 x = 20 + i * 45; ln(&s, x, 196, 86 + i * 28.5f, 46, 0.8f, H(0x1B2A42)); }
  for (int k = 0; k < 14; k++) for (int i = 0; i < LN; i++) { f32 x = i / (f32)LN, v = lap_shape((m->lap - k + 300) / 8 % 3, x) * (0.9f + 0.07f * mx_sin(x * 5 + k * 0.37f)) + 0.03f * mx_sin(x * 23 + k * 1.7f); m->v[k][i] = (u8)(mx_clamp(v, 0, 1) * 255); }
  for (int k = 0; k < 14; k++) for (int i = 1; i < LN; i++) m->hot[k][i] = m->v[k][i] < m->v[k][i - 1]; }
static void lap_step(vctx *c) { ME(lap_t); int b = bars(c), lap = b >> 2, at = (int)(((b & 3) + c->bar) * 0.25f * LN); if (at >= LN) at = LN - 1;
  if (lap != m->lap) { while (m->at < LN - 1) { int i = ++m->at; f32 v = 0.9f * lap_shape(m->lap / 8 % 3, i / (f32)LN) + 0.03f * mx_sin(i * 0.115f); m->hot[m->head][i] = i && v < 0.9f * lap_shape(m->lap / 8 % 3, (i - 1) / (f32)LN) + 0.03f * mx_sin((i - 1) * 0.115f); m->v[m->head][i] = (u8)(v * 255); } m->lap = lap; m->head = (m->head + 13) % 14; m->at = -1; memset(m->v[m->head], 0, LN); memset(m->th, 0, LN); memset(m->br, 0, LN); }
  if (at < m->at) m->at = at;
  while (m->at < at) { int i = ++m->at; f32 x = i / (f32)LN, v = lap_shape(lap / 8 % 3, x); v = v * (0.82f + 0.12f * c->level) + 0.10f * (c->kick - 0.4f) * (c->playing ? 1 : 0) + 0.10f * (bnd(c, x) - 0.4f) * (c->playing ? 1 : 0) + 0.02f * mx_sin(x * 40); v = mx_clamp(v, 0.05f, 1); bool dn = v < m->last - 0.004f; m->v[m->head][i] = (u8)(v * 255); m->hot[m->head][i] = dn;
    m->th[i] = (u8)(dn ? 20 * c->high : 150 + 105 * c->mid * (c->playing ? 1 : 0.6f)); m->br[i] = (u8)(dn ? mx_clamp((m->last - v) * 9, 0.25f, 1) * 255 : 0); m->last = v; m->peak = fmx(m->peak * 0.999f, v); }
  m->sp = app(c, m->sp, m->last * 338, 9); }
static void lap_draw(vctx *c, surf_t *s) { ME(lap_t); blit(s, m->cv, vz_px(c, -0.9f)); f32 roll = smo(((bars(c) & 3) + c->bar) * 4);
  for (int k = 13; k >= 0; k--) { const u8 *v = m->v[(m->head + k) % 14], *ho = m->hot[(m->head + k) % 14]; f32 q = k == 0 ? 0 : k - 1 + roll, z = 1 / (1 + q * 0.075f), y0 = 48 + 148 * (z - 0.49f) / 0.51f, wd = 372 * z, x0 = 200 - wd * 0.5f + (1 - z) * 26, amp = 104 * z; int dx = vz_px(c, 0.7f - q * 0.13f), xa = (int)x0; f32 inv = LN / wd; int n = k ? LN - 1 : m->at; f32 fd = 1 - q / 13.5f;
    u16 cold = mixf(H(0x14243C), k ? H(0x39B6D8) : H(0xE6FBFF), fd * fd), hot = mixf(H(0x2A1830), k ? H(0xFF4B2E) : H(0xFF7A4A), fd * fd), body = mixf(H(0x0A1322), H(0x12304A), fd * 0.55f), foot = mixf(H(0x0A1322), H(0x060A14), 0.6f); f32 py = -1; if (k == 0 && n < 1) continue;
    for (int i = 0; i < (int)wd; i++) { f32 u = i * inv; int a = (int)u; if (a >= n) break; f32 h = lrp(v[a], v[a + 1], u - a) * (1 / 255.0f), y = y0 - h * amp; if (py < 0) py = y; int x = xa + i + dx; if ((unsigned)x < W) { int yb = (int)y0, ym = (int)y + (int)(10 * z); if (ym > yb) ym = yb; g_vline(s, x, (int)y, ym, body); if (ym < yb) g_vline(s, x, ym, yb, foot); bool hh = ho[a]; f32 t = k ? 0.65f + 0.5f * fd : 1.2f; span(s, x, py - t, y - t, py + t, y + t, 1, hh ? hot : cold); if (hh && k < 5 && !(i & 1)) for (int r = 3; r < 26 - k * 4 && y + r < y0; r += 2) { int yy = (int)y + r; if ((unsigned)yy < HH) PXY(s, x, yy) = mix(PXY(s, x, yy), hot, 13 - r / 2); } } py = y; } }
  int d = vz_px(c, 0.8f); f32 hx = 14 + 372.0f * m->at / LN, hy = 196 - m->last * 104; if (m->at > 0) { ln(s, hx + d, 40, hx + d, 236, 0.8f, H(0x4C6A88)); glow(s, hx + d, hy, 20 + 16 * c->kick, m->hot[m->head][m->at] ? H(0xFF5A30) : H(0x40C8F0), 0.8f); ell(s, hx + d, hy, 3, 3, H(0xFFFFFF)); }
  for (int i = 0; i < 372; i++) { int a = i * LN / 372, x = 14 + i + d; if ((unsigned)x >= W) continue; g_vline(s, x, 220, 220, H(0x2A3C55)); if (a < m->at) { int t = m->th[a] * 17 >> 8, r = m->br[a] * 14 >> 8; if (t) { g_vline(s, x, 219 - t, 219, H(0x0F5A4A)); g_vline(s, x, 219 - t, 220 - t, H(0x3BE8A8)); } if (r) { g_vline(s, x, 221, 221 + r, H(0x7A1C1C)); g_vline(s, x, 221 + r, 222 + r, H(0xFF4B2E)); } } }
  char t[16]; d = vz_px(c, 0.3f); pad(t, (int)m->sp, 3); vtr(s, 386 + d, 10, 30, 4, 0.1f, t, H(0xF2FAFF)); vtr(s, 386 + d, 45, 8, 1.1f, 0.1f, "KPH", H(0x6E8CA8)); vt(s, 14 + d, 10, 8, 1.1f, 0.1f, "LAP", H(0x6E8CA8)); pad(t, m->lap % 78 + 1, 2); vt(s, 14 + d, 22, 19, 2.8f, 0.1f, t, H(0xF2FAFF)); }

// ================================================================ 3. Two decks, one circuit
#define TN 128
typedef struct { u16 cv[CV]; p2 a[TN], b[TN], cur[TN]; f32 sx[TN], sy[TN], sb[TN], sp[TN], morph, pulse; u8 ord[TN]; int id, col; f32 pos[2]; } trk_t;
static const i8 cir[5][14][2] = { {{-44,10},{-40,-14},{-22,-24},{-4,-14},{8,-26},{28,-28},{44,-14},{36,2},{18,0},{10,10},{24,20},{8,28},{-12,18},{-28,26}}, {{-46,22},{-20,25},{10,25},{36,23},{46,10},{34,2},{42,-10},{30,-22},{12,-13},{0,-24},{-16,-20},{-14,-4},{-30,0},{-46,8}}, {{-40,-20},{-20,-28},{0,-21},{20,-28},{42,-20},{46,0},{30,8},{14,-4},{2,4},{10,20},{-8,28},{-24,14},{-40,20},{-48,0}}, {{-30,-28},{-10,-19},{6,-28},{30,-26},{46,-8},{28,-3},{40,12},{34,26},{14,22},{0,10},{-14,24},{-36,26},{-46,8},{-28,-6}}, {{-46,26},{-26,17},{-6,26},{16,18},{40,26},{46,10},{24,4},{6,6},{14,-12},{4,-28},{-10,-24},{-8,-4},{-24,2},{-44,8}} };
static const char *const cir_n[5] = {"CALDERA RING", "NORTH QUAY", "SALTMARSH", "MONTE VESPER", "TWIN PINES"};
static const u32 cir_c[5][4] = { {0x0C2A2C, 0x1E5450, 0xF2E8D0, 0x2B7F78}, {0x141B38, 0x2B3A6C, 0xF0EDE6, 0x4058B0}, {0x2B1A22, 0x5C3340, 0xFFE9D2, 0xA04858}, {0x1D1430, 0x44306C, 0xF4E6FF, 0x7A50B8}, {0x142416, 0x2F5630, 0xF3F0D8, 0x4F8A48} };
static void cir_make(int id, p2 *o) { p2 f[225]; f32 len[225]; const i8 (*k)[2] = cir[id]; for (int i = 0; i <= 224; i++) { int g = (i >> 4) % 14; f32 t = (i & 15) / 16.0f, t2 = t * t, t3 = t2 * t, w0 = -0.5f * t3 + t2 - 0.5f * t, w1 = 1.5f * t3 - 2.5f * t2 + 1, w2 = -1.5f * t3 + 2 * t2 + 0.5f * t, w3 = 0.5f * t3 - 0.5f * t2; const i8 *a = k[(g + 13) % 14], *b = k[g], *d = k[(g + 1) % 14], *e = k[(g + 2) % 14]; f[i] = (p2){a[0] * w0 + b[0] * w1 + d[0] * w2 + e[0] * w3, a[1] * w0 + b[1] * w1 + d[1] * w2 + e[1] * w3}; len[i] = 0; if (i) { f32 dx = f[i].x - f[i - 1].x, dy = f[i].y - f[i - 1].y; len[i] = len[i - 1] + mx_sqrt(dx * dx + dy * dy); } }
  int j = 0; for (int i = 0; i < TN; i++) { f32 l = len[224] * i / TN; while (j < 223 && len[j + 1] < l) j++; f32 t = (l - len[j]) / (len[j + 1] - len[j] + 1e-6f); o[i] = (p2){lrp(f[j].x, f[j + 1].x, t), lrp(f[j].y, f[j + 1].y, t)}; } }
static void cir_map(trk_t *m, int n) { const u32 *k = cir_c[m->id]; f32 q = m->id * 0.37f; u16 bg = H(k[0]), li = H(k[1]); // contour map, n columns at a time
  for (; n > 0 && m->col < W; n--, m->col++) { int x = m->col; f32 a = mx_sin(x * 0.0031f + q), b = x * 0.0024f, e = mx_sin(x * 0.0062f - q); for (int y = 0; y < HH; y++) { f32 v = 2.6f * mx_sin(a * 0.35f + y * 0.0029f + q) + 1.8f * mx_sin(b - y * 0.0043f + q * 3) + 0.9f * mx_sin(y * 0.0071f + e * 0.3f) + 1.1f * e, f = fra(v * 2.1f), dd = fab(f - 0.5f) * 2; int lv = (int)(mx_floor(v * 2.1f)) & 3; int t = dd > 0.86f ? (int)((dd - 0.86f) * 200) : 0; u16 base = mix(bg, 0, 3 + lv * 2 + (bay[x & 3][y & 3] >> 3)); m->cv[x * HH + HH - 1 - y] = mix(base, li, lv == 0 ? t : t >> 1); } }
  }
static void trk_init(vctx *c) { ME(trk_t); m->id = (bars(c) >> 4) % 5; cir_make(m->id, m->a); memcpy(m->b, m->a, sizeof m->a); m->morph = 1; cir_map(m, W); }
static void trk_step(vctx *c) { ME(trk_t); int id = (bars(c) >> 4) % 5; if (id != m->id) { m->id = id; memcpy(m->a, m->cur, sizeof m->a); cir_make(id, m->b); m->morph = 0; m->col = 0; } cir_map(m, 16); m->morph = fmn(1, m->morph + c->dt * 0.55f); f32 q = smo(m->morph), an = c->t * 0.011f + 0.02f * mx_sin(c->t * 0.05f), ca = mx_cos(an), sa = mx_sin(an); m->pulse = c->kick; f32 y0 = 1e9f, y1 = -1e9f, xm = 0; for (int i = 0; i < TN; i++) { f32 X = m->cur[i].x * ca - m->cur[i].y * sa, Y = m->cur[i].x * sa + m->cur[i].y * ca; y0 = fmn(y0, Y); y1 = fmx(y1, Y); xm = fmx(xm, fab(X)); } f32 yc = (y0 + y1) * 0.5f, sc = fmn(3.7f, fmn(172 / (xm + 1), 150 / ((y1 - y0) * 0.63f + 1)));
  for (int i = 0; i < TN; i++) { m->cur[i] = (p2){lrp(m->a[i].x, m->b[i].x, q), lrp(m->a[i].y, m->b[i].y, q)}; f32 X = m->cur[i].x * ca - m->cur[i].y * sa, Y = m->cur[i].x * sa + m->cur[i].y * ca, p, f = i / (f32)TN; Y -= yc; p = 1 / (1 - Y * 0.0045f); f32 h = 14 + 7 * mx_sin(f * 2 + 0.1f) + 5 * mx_sin(f * 3 + 0.4f), e = bnd(c, fab(f - 0.5f) * 2); h += e * 24; m->sp[i] = p; m->sx[i] = 200 + X * sc * p; f32 g = 126 + Y * sc * 0.63f * p; m->sb[i] = g + 12; m->sy[i] = g - h * p; }
  int cnt[65] = {0}; u8 key[TN]; for (int i = 0; i < TN; i++) { key[i] = (u8)mx_iclamp((int)((m->sb[i] + m->sb[(i + 1) % TN]) * 0.13f), 0, 63); cnt[key[i] + 1]++; } for (int i = 0; i < 64; i++) cnt[i + 1] += cnt[i]; for (int i = 0; i < TN; i++) m->ord[cnt[key[i]]++] = (u8)i;
  for (int d = 0; d < 2; d++) { const deck_view *v = &c->v->d[d]; f32 b = v->loaded ? v->beat : c->beat * (d ? 0.94f : 1) + d * 2; m->pos[d] = fra(b * (1 / 32.0f) + 64); } }
static p2 trk_at(const trk_t *m, f32 f, f32 side, f32 *pp, p2 *dir) { f = fra(f) * TN; int i = (int)f; if (i >= TN) i = 0; int j = (i + 1) % TN; f32 t = f - i, dx = m->sx[j] - m->sx[i], dy = m->sy[j] - m->sy[i], l = dx * dx + dy * dy; l = l > 0.01f ? 1 / mx_sqrt(l) : 0; dx *= l; dy *= l; f32 p = lrp(m->sp[i], m->sp[j], t); if (pp) *pp = p; if (dir) *dir = (p2){dx, dy}; return (p2){lrp(m->sx[i], m->sx[j], t) - dy * side * p, lrp(m->sy[i], m->sy[j], t) + dx * side * p}; }
static void trk_draw(vctx *c, surf_t *s) { ME(trk_t); const u32 *k = cir_c[m->id]; static const u32 cc[2] = {0xFF6A1F, 0x3FD2FF}; blit(s, m->cv, vz_px(c, -0.8f)); u16 bone = H(k[2]), wl = H(k[3]), bg = H(k[0]);
  f32 X[TN], nx[TN], ny[TN]; { f32 ux[TN], uy[TN]; for (int i = 0; i < TN; i++) { X[i] = m->sx[i] + vz_px(c, (m->sp[i] - 0.95f) * 3); } for (int i = 0; i < TN; i++) { int j = (i + 1) % TN; f32 dx = X[j] - X[i], dy = m->sy[j] - m->sy[i], l = dx * dx + dy * dy; l = l > 1e-4f ? 1 / mx_sqrt(l) : 0; ux[i] = dx * l; uy[i] = dy * l; }
    for (int i = 0; i < TN; i++) { int h = (i + TN - 1) % TN; f32 dx = ux[h] + ux[i], dy = uy[h] + uy[i], l = dx * dx + dy * dy; if (l < 0.3f) { dx = ux[i]; dy = uy[i]; l = 1; } l = m->sp[i] / mx_sqrt(l); nx[i] = -dy * l; ny[i] = dx * l; } }
  for (int o = 0; o < TN; o++) { int i = m->ord[o], j = (i + 1) % TN; f32 x0 = X[i], x1 = X[j], y0 = m->sy[i], y1 = m->sy[j], dx = x1 - x0, dy = y1 - y0, e = bnd(c, fab(i / (f32)TN - 0.5f) * 2), l = dx * dx + dy * dy; if (l < 0.01f) continue; l = 0.7f / mx_sqrt(l); dx *= l; dy *= l;
    if (fab(dx) > 0.02f) { u16 w0 = mixf(mix(bg, 0, 10), wl, (x1 > x0 ? 0.40f : 0.2f) + 0.75f * e), w1 = mix(w0, mix(bg, 0, 12), 15); f32 q = dx > 0 ? 0.7f : -0.7f, a = y0 + fab(ny[i]) * 5, b = y1 + fab(ny[j]) * 5, a2 = lrp(a, m->sb[i], 0.55f), b2 = lrp(b, m->sb[j], 0.55f); if (m->sb[i] > a && m->sb[j] > b) { quad(s, x0, a, x1 + q, b, x1 + q, b2, x0, a2, w0); quad(s, x0, a2, x1 + q, b2, x1 + q, m->sb[j], x0, m->sb[i], w1); } }
    u16 ed = i % 16 < 6 ? i & 1 ? H(0xE03A28) : H(0xFFFFFF) : bone;
#define OFF(k) (p2){x0 + nx[i] * (k), y0 + ny[i] * (k)}
#define OFE(k) (p2){x1 + nx[j] * (k) + dx, y1 + ny[j] * (k) + dy}
    for (int z = 0; z < 3; z++) { f32 u = z == 0 ? -3.6f : z == 1 ? -5.2f : 3.4f, v = z == 0 ? 3.6f : z == 1 ? -3.4f : 5.2f; p2 r[4] = {OFF(u), OFE(u), OFE(v), OFF(v)}; if ((r[1].x - r[0].x) * dx + (r[1].y - r[0].y) * dy > 0 && (r[2].x - r[3].x) * dx + (r[2].y - r[3].y) * dy > 0) poly(s, r, 4, z ? ed : H(0x1C1D22)); } }
  { p2 d; f32 p; p2 a = trk_at(m, 0.001f, 0, &p, &d); int q = vz_px(c, 0.4f); for (int i = -2; i < 2; i++) ln(s, a.x + q - d.y * (i + 0.05f) * 2 * p, a.y + d.x * i * 2 * p, a.x + q - d.y * (i + 0.95f) * 2 * p, a.y + d.x * (i + 1) * 2 * p, 3.5f, i & 1 ? H(0xFFFFFF) : 0); }
  for (int d = 0; d < 2; d++) { f32 pw = c->v->d[d].loaded ? 0.45f + 0.55f * c->v->d[d].level : 0.7f; u16 cl = H(cc[d]); f32 sd = d ? 1.9f : -1.9f, p = 1; p2 q = {0, 0}, dir = {1, 0}; for (int i = 26; i >= 0; i--) { p2 r = trk_at(m, m->pos[d] - i * 0.0042f, sd, &p, &dir); f32 dx = (f32)vz_px(c, (p - 0.95f) * 3); r.x += dx; if (i < 26) tw(s, q.x, q.y, r.x, r.y, 3 * p, 3 * p, 0.5f, mixf(H(0x1C1D22), i < 5 ? mix(cl, 0xFFFF, 14 - i * 2) : cl, (1 - i / 27.0f) * (0.6f + 0.4f * pw))); q = r; }
    glow(s, q.x, q.y, (13 + 13 * c->kick * pw) * p, cl, 0.32f + 0.3f * c->kick); f32 nx = -dir.y * 3.2f * p, ny = dir.x * 3.2f * p, fx = dir.x * 8.5f * p, fy = dir.y * 8.5f * p; p2 bd[5] = {{q.x + fx, q.y + fy}, {q.x + nx, q.y + ny}, {q.x + nx - fx * 0.7f, q.y + ny - fy * 0.7f}, {q.x - nx - fx * 0.7f, q.y - ny - fy * 0.7f}, {q.x - nx, q.y - ny}}; poly(s, bd, 5, H(0xFFFFFF)); poly(s, (p2[3]){{q.x + fx * 0.6f, q.y + fy * 0.6f}, {q.x + nx * 0.5f - fx * 0.5f, q.y + ny * 0.5f - fy * 0.5f}, {q.x - nx * 0.5f - fx * 0.5f, q.y - ny * 0.5f - fy * 0.5f}}, 3, cl); }
  int dx = vz_px(c, 0.3f); vt(s, 14 + dx, 216, 12, 1.7f, 0.1f, cir_n[m->id], bone); f32 gap = m->pos[0] - m->pos[1]; gap -= mx_floor(gap + 0.5f); int ld = gap >= 0 ? 0 : 1; char t[16]; for (int i = 0; i < 2; i++) { int d = i ? !ld : ld; f32 y = 12 + i * 16; box(s, 330 + dx, y, 3, 10, 1, H(cc[d])); vt(s, 340 + dx, y, 10, 1.5f, 0.1f, d ? "B" : "A", bone); if (i) { t[0] = '+'; sx_fix(t + 1, fab(gap) * 32, 1); vtr(s, 388 + dx, y, 10, 1.4f, 0.1f, t, bone); } else vtr(s, 388 + dx, y, 10, 1.4f, 0.1f, "P1", bone); } }

// ================================================================ 4. Lights out
typedef struct { u16 bg[CV], off[CV], on[CV]; f32 b0, dist, quiet, k, cy, fl; int n; } lit_t;
#define LHZ 172
static void gantry(surf_t *s, f32 k, int dx, int lit) { // k = size, 1 = standing at the line
#define GX(x) (200 + ((x) - 200) * k + dx)
#define GY(y) (LHZ + ((y) - LHZ) * k)
  u16 st = H(0x15161C), hi = H(0x3A3B48), bk = H(0x07070A); f32 w = 2.2f * k; ln(s, GX(-60), GY(16), GX(460), GY(16), w, hi); ln(s, GX(-60), GY(33), GX(460), GY(33), w, hi); for (int i = 0; i < 26; i++) { f32 x = -60 + i * 20.0f; ln(s, GX(x), GY(i & 1 ? 16 : 33), GX(x + 20), GY(i & 1 ? 33 : 16), w * 0.7f, H(0x272833)); }
  for (int i = 0; i < 5; i++) { f32 x = 48 + i * 76.0f; box(s, GX(x - 5), GY(30), 10 * k, 12 * k, 0, st); f32 a = GX(x - 30), b = GY(38), e = GX(x + 30), f = GY(142), r = 7 * k; p2 p[8] = {{a + r, b}, {e - r, b}, {e, b + r}, {e, f - r}, {e - r, f}, {a + r, f}, {a, f - r}, {a, b + r}}; poly(s, p, 8, hi); for (int j = 0; j < 8; j++) { p[j].x = GX(x) + (p[j].x - GX(x)) * 0.94f; p[j].y = GY(90) + (p[j].y - GY(90)) * 0.965f; } poly(s, p, 8, bk);
    for (int j = 0; j < 2; j++) { f32 y = 65 + j * 50.0f; ell(s, GX(x), GY(y), 23 * k, 23 * k, H(0x1D1D25)); if (i < lit) { ell(s, GX(x), GY(y), 21 * k, 21 * k, H(0xE01010)); ell(s, GX(x), GY(y), 16 * k, 16 * k, H(0xFF3A22)); ell(s, GX(x), GY(y), 9 * k, 9 * k, H(0xFF9070)); } else { ell(s, GX(x), GY(y), 21 * k, 21 * k, H(0x240709)); ell(s, GX(x), GY(y) + 2 * k, 17 * k, 17 * k, H(0x1A0507)); if (k > 0.4f) arc(s, GX(x), GY(y), 16 * k, 1.6f * k, 0.6f, 0.78f, 7, H(0x5A2A30)); } } } }
static void rearcar(surf_t *s, f32 x, f32 y, f32 q, u16 acc, f32 lv) { // open wheeler from behind, q = half width of the body, y = ground
  u16 k = H(0x07070B), g = H(0x1C1D28), rd = H(0xFF1C10); ell(s, x, y, q * 1.5f, q * 0.16f, H(0x050508)); glow(s, x, y - q * 0.5f, q * (1.6f + 0.5f * lv), rd, 0.45f + 0.25f * lv);
  ln(s, x - q, y - q * 0.42f, x + q, y - q * 0.42f, q * 0.12f, g); for (int j = -1; j <= 1; j += 2) { f32 w = q * 0.23f, r = q * 0.12f, a = x + j * q * 1.12f, t = y - q * 0.82f; p2 p[8] = {{a - w, t + r}, {a - w + r, t}, {a + w - r, t}, {a + w, t + r}, {a + w, y - r}, {a + w - r, y}, {a - w + r, y}, {a - w, y - r}}; poly(s, p, 8, k); if (q > 9) box(s, a - w * 0.5f, t + r, w * 0.35f, q * 0.62f, 0, g); }
  quad(s, x - q * 0.22f, y - q * 0.95f, x + q * 0.22f, y - q * 0.95f, x + q * 0.62f, y - q * 0.12f, x - q * 0.62f, y - q * 0.12f, H(0x101119)); ell(s, x, y - q * 0.98f, q * 0.17f, q * 0.17f, acc);
  box(s, x - q * 0.8f, y - q * 1.32f, q * 1.6f, q * 0.17f, 0, k); if (q > 6) box(s, x - q * 0.8f, y - q * 1.32f, q * 1.6f, q * 0.05f, 0, acc); for (int j = -1; j <= 1; j += 2) { box(s, x + j * q * 0.8f - q * 0.05f, y - q * 1.34f, q * 0.1f, q * 0.62f, 0, k); box(s, x + j * q * 0.8f - q * 0.045f, y - q * 1.12f, q * 0.09f, q * 0.3f, 0, H(0xFF5A40)); }
  box(s, x - q * 0.1f, y - q * 0.5f, q * 0.2f, q * 0.24f, 0, mixf(H(0xFF3A22), H(0xFFE8DC), lv)); }
static void lit_init(vctx *c) { ME(lit_t); tabs(); static const u32 sk[5] = {0x04050C, 0x0A0C1C, 0x1A1430, 0x46203F, 0xB4503A}, rd[3] = {0x2A1A22, 0x12121A, 0x08080D}; vgrad(m->bg, 0, LHZ, sk, 5); vgrad(m->bg, LHZ, HH, rd, 3); surf_t s = {m->bg, W, HH};
  for (int x = 0; x < W; x++) { f32 d = fab(x - 200.0f) / 200; int h = (int)(4 + d * d * 34 + 3 * mx_sin(x * 0.013f)) + (d > 0.34f ? 9 + ((x / 26) & 1) * 5 : 0); g_vline(&s, x, LHZ - h, LHZ, H(0x0B0A14)); for (int y = LHZ - h + 3; y < LHZ - 2; y += 3) if (d > 0.36f && hf((u32)(x * 991 + y)) > 0.9f) PXY(&s, x, y) = hf((u32)(x * 31 + y * 7)) > 0.5f ? H(0x7A5A48) : H(0x3C3A58); }
  quad(&s, 193, LHZ, 207, LHZ, 560, HH, -160, HH, H(0x15151E)); for (int x = 0; x < W; x++) for (int y = LHZ; y < HH; y++) { int q = (int)(hf((u32)(x / 5 * 57 + y * 1301)) * 7) * (y - LHZ) / 68; u16 *p = &PXY(&s, x, y); *p = add(*p, ex(RGB(q * 3, q * 2, q * 3))); }
  ln(&s, 194, LHZ, -140, HH, 2, H(0x8A8088)); ln(&s, 206, LHZ, 540, HH, 2, H(0x8A8088));
  memcpy(m->off, m->bg, CV * 2); memcpy(m->on, m->bg, CV * 2); surf_t a = {m->off, W, HH}, b = {m->on, W, HH}; gantry(&a, 1, 0, 0);
  for (int i = 0; i < 5; i++) { f32 x = 48 + i * 76.0f; for (int q = -36; q <= 36; q++) { int X = (int)x + q; f32 e = 1 - q * q / 1296.0f; for (int y = LHZ + 2; y < HH; y++) { f32 n = hf((u32)(y / 2 * 977 + X / 7)), l = e * e * (0.25f + 0.75f * n) * (1 - (y - LHZ) / 90.0f); int k = (int)(l * 27 + bay[X & 3][y & 3] * 0.06f); u16 *p = &PXY(&b, X, y); *p = add(*p, ((ex(H(0xFF2414)) * (u32)k) >> 5) & MASK); } } }
  gantry(&b, 1, 0, 5); for (int i = 0; i < 5; i++) for (int j = 0; j < 2; j++) glow(&b, 48 + i * 76.0f, 65 + j * 50.0f, 38, H(0xFF2810), 0.75f); m->b0 = (f32)((int)c->beat & ~31); m->k = 1; }
static void lit_step(vctx *c) { ME(lit_t); f32 cy = c->beat - m->b0; if (cy < 0 || cy > 40) { m->b0 = (f32)((int)c->beat & ~31); cy = c->beat - m->b0; } m->quiet = c->playing && c->bass < 0.22f ? m->quiet + c->dt : m->quiet > 2 && c->kick < 0.9f ? m->quiet : 0;
  if (cy >= 32 || (m->quiet > 2 && c->kick > 0.9f && cy > 12)) { m->b0 = mx_floor(c->beat); cy = c->beat - m->b0; m->quiet = 0; m->fl = 1; } m->fl *= mx_exp2(-c->dt * 3); m->cy = cy; f32 sp = cy < 6 ? smo(cy * 0.5f) : cy < 12 ? 1 - smo((cy - 6) / 6) : 0; m->dist += sp * c->dt * 3.4f;
  m->k = cy < 2 ? 1 + 14 * cy * cy * cy : cy < 7 ? 0 : cy < 12 ? 1 / (1 + (12 - cy) * (12 - cy) * 0.9f) : 1; m->n = cy < 12 ? 0 : mx_iclamp((int)((cy - 12) * 0.25f) + 1, 0, 5); }
static void lit_draw(vctx *c, surf_t *s) { ME(lit_t); f32 cy = m->cy; int far = vz_px(c, -0.9f), gd = vz_px(c, 0.5f); f32 sp = cy < 6 ? smo(cy * 0.5f) : cy < 12 ? 1 - smo((cy - 6) / 6) : 0;
  if (cy >= 12) { for (int x = 0; x < W; x++) { int q = mx_iclamp(x - gd, 0, W - 1), i = q < 10 ? 0 : (q - 10) / 76; memcpy(s->px + x * HH, (i < m->n ? m->on : m->off) + q * HH, HH * 2); }
    f32 nw = cy - 12 - (m->n - 1) * 4; for (int i = 0; i < m->n; i++) for (int j = 0; j < 2; j++) { f32 x = 48 + i * 76.0f + gd, y = 65 + j * 50.0f, e = (i == m->n - 1 && m->n < 6 ? mx_exp2(-nw * 4) : 0) + 0.55f * c->kick; ell(s, x, y, 9 + 9 * e, 9 + 9 * e, mixf(H(0xFF9070), H(0xFFF0E0), e)); } 
    for (int i = 0; i < 32; i++) { int h = (int)(c->band[i] * 11); if (h) { f32 x = 200 + (i - 15.5f) * 5.2f; box(s, x + far, (f32)(LHZ - h), 3.2f, (f32)h, 0, H(0xD86A48)); } } }
  else { blit(s, m->bg, far);
    for (int i = 27; i >= 0; i--) { f32 z = i + 1 - fra(m->dist * 4), iz = 1 / (z * 0.42f + 0.12f), z2 = z + 0.16f + sp * 0.5f, i2 = 1 / (z2 * 0.42f + 0.12f); int id = (int)mx_floor(m->dist * 4) + i; f32 e = c->band[(id * 5) & 31], fd = mx_clamp(1.25f - z * 0.045f, 0, 1); int dx = vz_px(c, 1.1f - z * 0.12f); u16 q = id % 7 == 0 ? H(0x54D8E8) : H(0xFFB060);
      for (int sd = -1; sd <= 1; sd += 2) { tw(s, 200 + sd * i2 * 78 + dx, LHZ - i2 * 26, 200 + sd * iz * 78 + dx, LHZ - iz * 26, 2.2f * i2, 2.6f * iz * (0.6f + 0.8f * e), 0, mixf(H(0x1A1430), q, fd * (0.55f + 0.45f * e))); tw(s, 200 + sd * i2 * 128 + dx, LHZ - i2 * 74, 200 + sd * iz * 128 + dx, LHZ - iz * 74, 2 * i2, 3 * iz * (0.6f + 0.8f * e), 0, mixf(H(0x1A1430), id & 1 ? q : H(0xFF5A48), fd * (0.35f + 0.5f * e))); tw(s, 200 + sd * i2 * 78 + dx, LHZ + i2 * 22, 200 + sd * iz * 78 + dx, LHZ + iz * 22, 1.2f * i2, 2 * iz, 0, mixf(H(0x15151E), q, fd * 0.3f)); } }
    for (int i = 11; i >= 0; i--) { f32 z = i + 1 - fra(m->dist * 2.2f), a = 1 / (z * 0.7f + 0.1f), b = 1 / (z * 0.7f + 0.42f); int dx = vz_px(c, 0.9f - z * 0.2f); quad(s, 200 - b * 1.4f + dx, LHZ + b * 26, 200 + b * 1.4f + dx, LHZ + b * 26, 200 + a * 1.4f + dx, LHZ + a * 26, 200 - a * 1.4f + dx, LHZ + a * 26, H(0xB8B0B4)); }
    if (m->k > 0.02f && m->k < 12) gantry(s, m->k, gd, 0); }
  if (cy < 9 || cy >= 9.2f) for (int i = 6; i >= 0; i--) { static const u32 ac[4] = {0xF0B030, 0x48C8E0, 0xE8E4DA, 0xE8603A}; f32 z = 0.62f + i * 0.46f, a = 1 / z; if (cy < 9) { z += cy * cy * (0.05f + 0.012f * i); a = z < 7 ? 1 / z : 0; } else a *= m->k; if (a < 0.09f) continue; int dx = vz_px(c, 0.75f - i * 0.12f - (cy < 9 ? cy * 0.12f : 0)); f32 b = 0.35f * c->bass + 0.65f * c->kick; if (cy < 9 && cy > 0.2f) b = 0.3f; rearcar(s, 200 + (i & 1 ? 37 : -37) * a + dx, LHZ + 27 * a - b * 0.5f * (cy >= 12) * ((int)(c->beat * 16 + i) & 1), 15 * a, H(ac[i & 3]), b); }
  if (m->fl > 0.05f) for (int i = 0; i < 44; i++) { f32 a = hf((u32)i * 7 + 3), r0 = 40 + 160 * hf((u32)i * 13) + 160 * (1 - m->fl), r1 = r0 + 40 + 90 * m->fl, x = mx_cos(a), y = mx_sin(a); tw(s, 200 + x * r0, LHZ + y * r0, 200 + x * r1, LHZ + y * r1, 0.5f, 2.6f * m->fl, 0, H(0xFFF2E0)); } }

// ================================================================ 5. Night stint: wet track through the windscreen, wiper on the bar
#define ND 150
typedef struct { u16 cv[CV]; struct { f32 x, y, r, v; } d[ND]; f32 dist, bend, flash, wip, lastw; int nx; f32 gap[2]; } rain_t;
static void rain_init(vctx *c) { ME(rain_t); tabs(); static const u32 sk[4] = {0x020409, 0x050B1A, 0x0D1A34, 0x2A3350}, rd[4] = {0x161D2E, 0x0A0F1A, 0x060910, 0x030408}; vgrad(m->cv, 0, 118, sk, 4); vgrad(m->cv, 118, HH, rd, 4); surf_t s = {m->cv, W, HH}; for (int x = 0; x < W; x++) for (int y = 0; y < 118; y++) { int r, g, b; ramp(sk, 4, y / 118.0f, &r, &g, &b); f32 dx = (x - 200) * 0.0052f, dy = (118 - y) * 0.0095f, l = 1 / (1 + 5 * (dx * dx + dy * dy)); l *= l; PXY(&s, x, y) = dit(r + (int)(l * 58), g + (int)(l * 34), b + (int)(l * 22), x, y); }
  for (int x = 0; x < W; x++) { int h = (int)(8 + 6 * mx_sin(x * 0.0041f) + 4 * mx_sin(x * 0.017f + 0.2f) + 1.5f * mx_sin(x * 0.071f)); g_vline(&s, x, 118 - h, 118, H(0x04060C)); }
  for (int x = 0; x < W; x++) for (int y = 119; y < HH; y++) { int r, g, b; ramp(rd, 4, (y - 118) / 122.0f, &r, &g, &b); f32 v = (y - 118) / 122.0f, u = (x - 200) / (34 + 250 * v), q = 1 - u * u, l = 0; if (q > 0) { f32 tr = fab(fab(u) - 0.40f); l = q * q * (0.20f + 0.8f * smo(v * 2.2f)) * (1.1f - 0.55f * v); l *= tr < 0.12f ? 0.62f + tr * 3.1f : 1; } PXY(&s, x, y) = dit(r + (int)(l * 92), g + (int)(l * 88), b + (int)(l * 82), x, y); } // headlights on wet asphalt with two dry lines
  for (int i = 0; i < ND; i++) { f32 z = hf((u32)i * 5); m->d[i].x = hf((u32)i) * W; m->d[i].y = hf((u32)i * 3 + 1) * HH; m->d[i].r = 1 + 5 * z * z * z; m->d[i].v = 0; } m->gap[0] = 4; m->gap[1] = 7; }
static void rain_step(vctx *c) { ME(rain_t); m->dist += c->dt * (1.5f + 1.4f * c->energy); m->bend = app(c, m->bend, mx_sin(c->beat * (1 / 64.0f)) * 26 + 14 * mx_sin(c->beat * (1 / 23.0f)) + (c->playing ? (c->band[14] - c->band[8]) * 30 : 0), 1.5f); m->flash *= mx_exp2(-c->dt * 4); if (c->on_bar && (hsh((u32)bars(c)) & 7) == 3) m->flash = 1;
  f32 q = fra(c->beat * 0.125f) * 8, a = q < 1.5f ? smo(q / 1.5f) : q < 3 ? 1 - smo((q - 1.5f) / 1.5f) : 0; m->lastw = m->wip; m->wip = a; f32 lo = fmn(m->lastw, a), hi = fmx(m->lastw, a); bool sweep = hi - lo > 1e-4f;
  for (int i = 0; i < ND; i++) if (m->d[i].r > 0) { if (sweep) { f32 f = (0.40f - mx_atan2(300 - m->d[i].y, m->d[i].x - 200)) / 0.30f; if (f > lo - 0.02f && f < hi + 0.02f) { m->d[i].r = 0; continue; } }
    m->d[i].v = (m->d[i].r > 3 && c->kick > 0.8f ? 34 * m->d[i].r : m->d[i].v) * mx_exp2(-c->dt * 3); m->d[i].y += m->d[i].v * c->dt; if (m->d[i].y > HH + 4) m->d[i].r = 0; }
  int nw = 1 + (int)(c->high * 4 + c->level * 3); while (nw--) { int i = m->nx; m->nx = (i + 1) % ND; if (m->d[i].r > 0 && (mx_rand(&c->rng) & 3)) continue; m->d[i].x = (f32)(mx_rand(&c->rng) % W); m->d[i].y = (f32)(mx_rand(&c->rng) % HH); f32 z = fab(mx_randf(&c->rng)); m->d[i].r = 1 + 5 * z * z * z; m->d[i].v = 0; }
  for (int d = 0; d < 2; d++) m->gap[d] = app(c, m->gap[d], (d ? 5.6f : 3.3f) + 1.5f * mx_sin(c->beat * (d ? 0.021f : 0.033f) + d * 0.4f) - 0.9f * c->v->d[d].level * (c->v->d[d].loaded ? 1 : 0), 1); }
static void wet(surf_t *s, f32 x, f32 y0, f32 y1, f32 hw, u16 col, f32 amp, u32 ph) { // light lying on the water: soft column, broken by ripples
  if (y1 > HH) y1 = HH;
  if (y1 - y0 < 3 || hw < 0.8f || amp < 0.03f) return;
  u32 e = ex(col), tab[33]; for (int i = 0; i < 33; i++) tab[i] = ((e * (u32)(i > 31 ? 31 : i)) >> 5) & MASK;
  int xa = mx_iclamp((int)(x - hw), 0, W), xb = mx_iclamp((int)(x + hw) + 1, 0, W), a = (int)y0, b = (int)y1; f32 ih = 1 / (hw * hw); int st = 65536 / (b - a);
  for (int X = xa; X < xb; X++) { f32 w = 1 - (X + 0.5f - x) * (X + 0.5f - x) * ih; if (w <= 0) continue; int A = (int)(w * amp * 256), F = 65536; u16 *p = &PXY(s, X, a); u32 q = ph + (u32)(si8[(u32)(X * 11) & 255] >> 2); const u8 *by = bay[X & 3];
    for (int y = a; y < b; y++, p--, F -= st) { int n = si8[((u32)(y * 23) + q) & 255] + 135, k = ((A * (F >> 8) >> 8) * n + (by[y & 3] << 8)) >> 12; if (k > 0) *p = add(*p, tab[k & 31]); } } }
static void gtrear(surf_t *s, f32 x, f32 y, f32 a, int d, f32 lv) { // closed sports car from behind, a = scale, y = ground
  u16 k = H(0x05070C), body = H(0x121724), rim = H(0x36425E), rd = H(0xFF2018), id = d ? H(0x3FD2FF) : H(0xFF8A30);
#define Q4(x0, y0, x1, y1, x2, y2, x3, y3, cc) quad(s, x + (x0) * a, y - (y0) * a, x + (x1) * a, y - (y1) * a, x + (x2) * a, y - (y2) * a, x + (x3) * a, y - (y3) * a, cc)
  glow(s, x, y - 9 * a, 44 * a, H(0x6A2A30), 0.45f); ell(s, x, y, 31 * a, 3 * a, H(0x020306));
  for (int j = -1; j <= 1; j += 2) box(s, x + j * 22 * a - 5 * a, y - 11 * a, 10 * a, 11.5f * a, 0, k);
  p2 b[8] = {{x - 28 * a, y - 5 * a}, {x - 28.5f * a, y - 13 * a}, {x - 24 * a, y - 18 * a}, {x - 15 * a, y - 20 * a}, {x + 15 * a, y - 20 * a}, {x + 24 * a, y - 18 * a}, {x + 28.5f * a, y - 13 * a}, {x + 28 * a, y - 5 * a}}; poly(s, b, 8, body);
  Q4(-10, 30, 10, 30, 18, 19.5f, -18, 19.5f, k); Q4(-9, 28.8f, 9, 28.8f, 14.5f, 21, -14.5f, 21, H(0x1C2740)); Q4(-10, 30.4f, 10, 30.4f, 10, 29.4f, -10, 29.4f, rim); Q4(-1, 30, 1, 30, 1.6f, 19, -1.6f, 19, k);
  Q4(-20, 6, 20, 6, 17, 0.8f, -17, 0.8f, k); for (int j = -2; j <= 2; j++) Q4(j * 6 - 0.4f, 6, j * 6 + 0.4f, 6, j * 5.4f + 0.4f, 1, j * 5.4f - 0.4f, 1, H(0x222A3C));
  Q4(-28, 33.5f, 28, 33.5f, 28, 31, -28, 31, k); Q4(-28, 33.8f, 28, 33.8f, 28, 32.9f, -28, 32.9f, rim); for (int j = -1; j <= 1; j += 2) { Q4(j * 28 - 0.8f, 34, j * 28 + 0.8f, 34, j * 28 + 0.8f, 16, j * 28 - 0.8f, 16, k); Q4(j * 11 - 0.6f, 31, j * 11 + 0.6f, 31, j * 10 + 0.6f, 19, j * 10 - 0.6f, 19, k); }
  if (d) { Q4(-26, 15.2f, 26, 15.2f, 26, 13, -26, 13, mixf(H(0xD01810), H(0xFF6A50), lv)); Q4(-25, 14.6f, 25, 14.6f, 25, 13.6f, -25, 13.6f, mixf(H(0xFF6A50), H(0xFFF0E4), lv)); } // one bar of light, or two pairs of rings
  for (int j = -1; j <= 1; j += 2) { f32 lx = x + j * 21 * a, ly = y - 14 * a; glow(s, lx, ly, (d ? 20 : 24) * a * (0.8f + 0.5f * lv) + 5, rd, 0.55f + 0.35f * lv); if (!d) for (int o = 0; o < 2; o++) { f32 ox = lx - j * o * 7.5f * a; ell(s, ox, ly, 3.3f * a, 3.3f * a, H(0xFF3A24)); ell(s, ox, ly, (1.4f + 0.9f * lv) * a, (1.4f + 0.9f * lv) * a, H(0xFFE0D0)); } }
  Q4(-6, 11.5f, 6, 11.5f, 6, 6.8f, -6, 6.8f, mixf(id, 0xFFFF, 0.15f)); if (a > 0.7f) vtc(s, x, y - 11 * a, 3.8f * a, 0.9f * a, 0, d ? "B" : "A", k); }
static void rain_draw(vctx *c, surf_t *s) { ME(rain_t); blit(s, m->cv, vz_px(c, -1)); u32 rip = (u32)(c->t * 70);
#define RX(z, x) (200 + (x) / (z) + m->bend * (1 - 1 / ((z) * 0.35f + 1)) * 3.2f)
  if (m->flash > 0.05f) { glow(s, 120, 40, 190, H(0x6A86C8), m->flash * 0.55f); f32 x = 92, y = 0; for (int i = 0; i < 7; i++) { u32 h = (u32)(bars(c) * 13 + i); f32 u = x + 26 * hf(h) - 9, v = y + 9 + 7 * hf(h * 3); tw(s, x, y, u, v, 2.4f - i * 0.3f, 2.1f - i * 0.3f, 0.3f, mixf(H(0x0D1A34), H(0xE8F0FF), m->flash * 1.6f)); x = u; y = v; } }
  f32 fr = fra(m->dist);
  for (int i = 15; i >= -1; i--) { f32 z0 = (i + 1 - fr) * 0.55f + 0.16f, z2 = z0 + 0.56f, z = fmx(z0, 0.3f), a = 1 / z, b = 1 / z2, z3 = z0 + 0.2f, b3 = 1 / fmx(z3, 0.3f); int dx = vz_px(c, 1 - z * 0.25f); f32 fd = mx_clamp(1.05f - z * 0.12f, 0, 1); u16 ln1 = mixf(H(0x161D2E), H(0xC8CCD0), fd * 0.62f); if (z2 < 0.34f) continue;
    if (z3 > 0.31f) quad(s, RX(z3, -1.5f) + dx, 118 + 44 * b3, RX(z3, 1.5f) + dx, 118 + 44 * b3, RX(z, 1.5f) + dx, 118 + 44 * a, RX(z, -1.5f) + dx, 118 + 44 * a, mixf(H(0x161D2E), H(0xE4DEC8), fd * 0.8f));
    for (int sd = -1; sd <= 1; sd += 2) quad(s, RX(z2, sd * 58 - 1) + dx, 118 + 44 * b, RX(z2, sd * 58 + 1) + dx, 118 + 44 * b, RX(z, sd * 58 + 1) + dx, 118 + 44 * a, RX(z, sd * 58 - 1) + dx, 118 + 44 * a, ln1); }
  for (int i = 15; i >= 0; i--) { f32 z = (i + 1 - fr) * 0.55f + 0.16f, a = 1 / z; int dx = vz_px(c, 1 - z * 0.25f), id = (int)mx_floor(m->dist) + i; f32 fd = mx_clamp(1.1f - z * 0.11f, 0, 1);
    for (int sd = -1; sd <= 1; sd += 2) { f32 px = RX(z, sd * 78) + dx, e = c->band[(id * 7 + (sd > 0) * 3) & 31]; if (px < -60 || px > 460) continue; int k = (id * 3 + (sd > 0)) % 5; u16 q = k == 0 ? H(0x38C8D8) : k == 1 ? H(0xFF6A3A) : k == 2 ? H(0xFFE0A8) : H(0xFFA838); f32 r = 3 + 11 * a; if (r > 32) r = 32; f32 hh = 118 - (30 + 14 * (id & 1)) * a, g = fd * (0.32f + 0.55f * e) * (z > 3.2f ? 0.6f : 1);
      f32 wy = 118 + 3 + 10 * a; wet(s, px, wy, wy + 14 + 58 * a, r * 0.62f, q, g * 1.1f, rip + (u32)id * 40); glow(s, px, hh, r * 1.7f, q, z > 4 ? g * 0.35f : g * 0.9f); if (z > 6) { ell(s, px, hh, 1.6f, 1.6f, mixf(H(0x1C2C40), q, 0.8f)); continue; }
      u32 fl = ((ex(q) * (u32)(g * 15)) >> 5) & MASK, rm = ((ex(q) * (u32)(g * 9)) >> 5) & MASK; int ir = (int)r; for (int X = (int)px - ir; X <= (int)px + ir; X++) if ((unsigned)X < W) { int o = (int)mx_sqrt((f32)(ir * ir - (X - (int)px) * (X - (int)px))), y0 = mx_iclamp((int)hh - o, 0, HH), y1 = mx_iclamp((int)hh + o, 0, HH); if (y0 >= y1) continue; u16 *p = &PXY(s, X, y0); for (int y = y0; y < y1; y++, p--) *p = add(*p, fl); if (r > 7) { PXY(s, X, y0) = add(PXY(s, X, y0), rm); PXY(s, X, y1 - 1) = add(PXY(s, X, y1 - 1), rm); } }
      if (z < 5) { box(s, px - a, 118 + 8 * a, 2 * a, 11 * a, 0, mixf(H(0x141C28), H(0xB8BCC8), fd * 0.8f)); box(s, px - a, 118 + 9.5f * a, 2 * a, 3 * a, 0, mixf(H(0x141C28), H(0xFF3020), fd)); } } }
  int fst = m->gap[0] > m->gap[1] ? 0 : 1; for (int j = 0; j < 2; j++) { int d = j ? !fst : fst; f32 z = m->gap[d] * 0.42f, a = 1 / z, x = RX(z, (d ? 31 : -27) + 4 * mx_sin(c->beat * 0.04f + d)) + vz_px(c, 0.8f - z * 0.25f), y = 118 + 44 * a, lv = 0.25f + 0.75f * c->kick; for (int q = -1; q <= 1; q += 2) wet(s, x + q * 19 * a, y + 1, y + 74 * a, 8 * a, H(0xFF2A1C), 0.75f + 0.3f * lv, rip + (u32)q * 50); gtrear(s, x, y, a, d, lv); }
  for (int i = 0; i < 34; i++) { f32 t = fra(hf((u32)i * 3) + c->t * (1.1f + hf((u32)i * 11))), an = hf((u32)i * 17), z = 1.15f - t, r = 24 / z, r2 = 24 / (z + 0.05f); f32 X = mx_cos(an), Y = mx_sin(an) * 0.8f; ln(s, 200 + m->bend + X * r2, 112 + Y * r2, 200 + m->bend + X * r, 112 + Y * r, 0.7f + t * 0.4f, mixf(H(0x10182A), H(0x9FB4D0), t * (0.25f + 0.5f * c->high))); }
  int gl = vz_px(c, 1); for (int i = 0; i < ND; i++) { f32 r = m->d[i].r; if (r <= 0) continue; f32 x = m->d[i].x + gl, y = m->d[i].y; int sx = mx_iclamp((int)(x + (x - 200) * 0.05f), 0, W - 1), sy = mx_iclamp((int)(236 - y), 0, HH - 1), s2 = mx_iclamp((int)(y - 9), 0, HH - 1); u16 un = PXY(s, sx, sy), up = PXY(s, sx, s2);
    if (r < 1.9f) { ell(s, x, y, r * 0.8f, r * 0.9f, mix(un, H(0xB8CCE0), 7)); continue; }
    if (m->d[i].v > 8) tw(s, x, y - m->d[i].v * 0.20f, x, y, 0.8f, r * 1.5f, 0, mix(up, H(0x9FB4D0), 6));
    ell(s, x, y, r, r * 1.1f, mix(up, H(0x02040A), 17)); ell(s, x, y + r * 0.22f, r * 0.78f, r * 0.76f, mix(un, H(0x8FA8C8), 7)); ell(s, x + r * 0.1f, y + r * 0.62f, r * 0.46f, r * 0.22f, mix(un, H(0xE8F2FF), 16)); if (r > 3) ell(s, x - r * 0.34f, y - r * 0.42f, 0.8f, 0.8f, H(0xF4F8FF)); }
  if (m->wip > 0.003f) { f32 an = 0.6f + m->wip * 0.30f, X = mx_cos(an), Y = mx_sin(an); tw(s, 200 + gl + X * 40, 300 + Y * 40, 200 + gl + X * 292, 300 + Y * 292, 8, 4, 0, H(0x020305)); tw(s, 198 + gl + X * 40, 300 + Y * 40, 198 + gl + X * 292, 300 + Y * 292, 1.4f, 0.9f, 0, H(0x3A4658)); }
  for (int x = 0; x < W; x++) { f32 u = (x - 200) / 200.0f; int y = 227 + (int)(10 * u * u); g_vline(s, x, y, HH - 1, H(0x020306)); g_vline(s, x, y, y, H(0x1C2434)); }
  int n = (int)(c->level * 11.9f); for (int i = 0; i < 12; i++) ell(s, 145 + i * 10.0f + gl, 235, 1.9f, 1.9f, i < n ? i < 6 ? H(0x36D880) : i < 9 ? H(0xFFC21A) : H(0xFF3A24) : H(0x141A26)); }

// ================================================================ 6. Tunnel run
typedef struct { f32 r, g, b; } rgbf;
static inline rgbf rgb(u32 h) { return (rgbf){(f32)(h >> 16 & 255), (f32)(h >> 8 & 255), (f32)(h & 255)}; }
static inline rgbf rmx(rgbf a, rgbf b, f32 t) { t = mx_clamp(t, 0, 1); return (rgbf){a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t, a.b + (b.b - a.b) * t}; }
static inline rgbf rsc(rgbf a, f32 t) { return (rgbf){a.r * t, a.g * t, a.b * t}; }
static inline u16 rpk(rgbf o, f32 a, f32 g, f32 b) { int x = (int)(o.r + a), y = (int)(o.g + g), z = (int)(o.b + b); return RGB(x > 255 ? 255 : x, y > 255 ? 255 : y, z > 255 ? 255 : z); }
#define TLW 262
#define TLH 280
typedef struct { u16 lut[TLW * TLH]; u16 col[2][8][256]; i16 bend[256]; f32 tr, cur, cur2, ex, glowv; } tun_t;
static const u32 tun_c[4][4] = { {0xFFA63A, 0x6B3A1E, 0x2A1712, 0xFFF0C8}, {0x3CF0E0, 0x1B4A5C, 0x0C1C28, 0xE8FFFF}, {0xFF4E8A, 0x5A1E58, 0x1C0E2C, 0xFFE0F0}, {0xDDF25A, 0x2F5038, 0x0F1E1A, 0xFAFFE0} }; // lamp, wall, road, strip
static void tun_init(vctx *c) { ME(tun_t); tabs(); (void)c; for (int x = 0; x < TLW; x++) for (int y = 0; y < TLH; y++) { f32 X = (x + 0.5f) / 172, Y = (y - 140 + 0.5f) / 112, r, X2 = X * X, Y2 = Y * Y; int q = 1; f32 fl = Y > 0 ? Y / 0.62f : 0, w = mx_sqrt(mx_sqrt(X2 * X2 + Y2 * Y2)); if (Y <= 0) w = mx_sqrt(mx_sqrt(X2 * X2 * 1.05f + Y2 * Y2 * 1.25f)); r = fl > w ? fl : w; f32 px = X / (r + 1e-4f), py = Y / (r + 1e-4f);
    if (fl > w) q = px < 0.022f ? 5 : px > 0.80f && px < 0.835f ? 5 : px > 0.93f ? 6 : 0; else if (py > 0.36f) q = 6; else if (py > 0.02f && py < 0.075f) q = 2; else if (py < -0.62f) q = px > 0.40f && px < 0.60f ? 4 : 3; else q = 1; int ri = (int)(r * 170); m->lut[x * TLH + y] = (u16)(mx_iclamp(ri, 0, 255) | q << 8); } }
static void tun_step(vctx *c) { ME(tun_t); m->tr = fra(c->beat * (1 / 64.0f)) * 128; int bk = bars(c); const u32 *k = tun_c[bk >> 4 & 3]; f32 out = (bk & 15) == 15 ? c->bar : 0, in = (bk & 15) == 0 ? 1 - smo(c->bar * 3) : 0; m->ex = out * out; 
  f32 mel = 0, ws = 0.05f; for (int i = 6; i < 22; i++) { mel += c->band[i] * (i - 14); ws += c->band[i]; } m->cur = app(c, m->cur, mx_sin(c->beat * (1 / 37.0f)) * 1.1f + mel / ws * (c->playing ? 0.35f : 0), 1.2f); m->cur2 = app(c, m->cur2, m->cur, 0.8f); m->glowv = 0.55f + 0.25f * c->bass + 0.35f * c->kick;
  rgbf far = rmx(rgb(k[2]), rgb(k[0]), 0.22f + 0.2f * c->energy); static const f32 amb[7] = {0.25f, 0.42f, 1, 0.30f, 0.12f, 0.75f, 0.6f};
  for (int i = 0; i < 256; i++) { f32 z = 74.0f / (i + 1.5f), v = z + m->tr, f = fra(v), fog = 1 / (1 + z * z * 0.028f), d = fab(f - 0.5f) * 2; f32 zb = fmn(z, 8.5f); m->bend[i] = (i16)mx_clamp(m->cur * zb * zb * 0.42f + (m->cur2 - m->cur) * zb * 3, -60, 60); int id = (int)mx_floor(v * 0.5f); f32 e = c->band[(id * 5) & 31]; d = fab(fra(v * 0.5f) - 0.5f) * 2;
    f32 lamp = d < 0.34f ? 1 : 0, wash = (1 - d) * (1 - d) * (0.45f + 0.55f * e) * m->glowv * 1.4f, day = in; if (out > 0) { f32 R = 6 + m->ex * 260, u = 1 - i / (R * 1.35f); if (u > 0) day = fmx(day, fmn(1, u * 1.9f)); }
    for (int q = 0; q < 7; q++) { rgbf o; f32 am = amb[q];
      if (q == 4) o = lamp > 0 ? rmx(rgb(k[0]), rgb(0xFFFFFF), 0.35f + 0.5f * e * m->glowv) : rsc(rgb(k[2]), 0.5f); else if (q == 2) o = rmx(rgb(k[0]), rgb(k[3]), 0.3f + 0.5f * e);
      else { if (q == 1 && fra(v * 4) < 0.07f) am *= 0.55f; o = rsc(rgb(q == 0 || q == 5 ? k[2] : k[1]), am + 0.5f * wash); o = rmx(o, rgb(k[0]), wash * (q == 0 ? 0.42f : q == 3 ? 0.50f : 0.55f)); if (q == 5 && f < 0.55f) o = rmx(o, rgb(k[3]), 0.65f); if (q == 6) o = fra(v * 2) < 0.5f ? rmx(o, rgb(k[3]), 0.4f) : rsc(o, 0.6f); }
      o = rmx(far, o, fog * 1.15f); o = rmx(o, rgb(0xFFF6E6), day); m->col[0][q][i] = rpk(o, 1, 0.5f, 1); m->col[1][q][i] = rpk(o, 5, 2.5f, 5); } } }
static void tun_draw(vctx *c, surf_t *s) { ME(tun_t); int off = (int)(m->cur * 9); u16 *d = s->px; i16 bd[256]; for (int i = 0; i < 256; i++) bd[i] = (i16)(m->bend[i] + off + (c->depth > 0 ? vz_px(c, i < 60 ? -0.9f : (i - 100) * 0.007f) : 0));
  for (int x = 0; x < W; x++) { int X = x - 200, a0 = X < 0 ? -X : X; const u16 *near = m->lut + a0 * TLH; const u16 (*k0)[256] = m->col[x & 1], (*k1)[256] = m->col[~x & 1]; for (int yy = HH + 21; yy > 21; yy -= 2) { // two pixels share the bend of the road
      int a = X - bd[near[yy] & 255]; if (a < 0) a = -a; if (a >= TLW) a = TLW - 1; a = X - bd[m->lut[a * TLH + yy] & 255]; if (a < 0) a = -a; if (a >= TLW) a = TLW - 1; const u16 *q = m->lut + a * TLH + yy; u32 v = q[0], w = q[-1]; d[0] = k1[v >> 8][v & 255]; d[1] = k0[w >> 8][w & 255]; d += 2; } }
  { const u32 *k = tun_c[bars(c) >> 4 & 3]; f32 z = 0.98f, bx = 200 + bd[80] + 16 * mx_sin(c->beat * 0.031f) + vz_px(c, 0.7f), y = 194 + 1.5f * mx_sin(c->beat * 0.5f), a = 1 / z; u16 bl0 = H(0x07070B), bd2 = mixf(H(0x14141C), H(k[0]), 0.10f + 0.25f * (1 - fab(fra(m->tr * 0.5f) - 0.5f) * 2)); // car ahead, seen from behind
    for (int j = -1; j <= 1; j += 2) box(s, bx + j * 25 * a - 6, y - 10, 12, 13, 0, bl0);
  ell(s, bx, y + 3, 38, 3, bl0); p2 b0[6] = {{bx - 32, y - 12}, {bx - 27, y - 18}, {bx + 27, y - 18}, {bx + 32, y - 12}, {bx + 30, y - 2}, {bx - 30, y - 2}}; poly(s, b0, 6, bd2); quad(s, bx - 13, y - 28, bx + 13, y - 28, bx + 21, y - 17, bx - 21, y - 17, bl0); quad(s, bx - 10, y - 26, bx + 10, y - 26, bx + 14, y - 19, bx - 14, y - 19, mixf(bl0, H(k[0]), 0.35f)); box(s, bx - 35, y - 27, 70, 3, 0, bl0); box(s, bx - 35, y - 28, 2.5f, 10, 0, bl0); box(s, bx + 32.5f, y - 28, 2.5f, 10, 0, bl0);
    for (int j = -1; j <= 1; j += 2) { box(s, bx + j * 21 - 7, y - 13, 14, 3, 0, H(0xFF3A28)); glow(s, bx + j * 21, y - 12, 14 + 14 * c->kick, H(0xFF2010), 0.55f + 0.4f * c->kick); } } }

// ================================================================ 7. Corniche: a poster of a coast road
typedef struct { i32 cx[HH], hw[HH]; u8 st[HH]; f32 z[HH]; f32 dist, crv, head, lat; u16 pal[16]; f32 cur[3]; } cor_t;
#define CHZ 104
static const u32 cor_c[4][15] = { // sky x4, sun, far hill, near hill, sea, glitter, grass, grass 2, road, road 2, body, ink
  {0xF6D9A0, 0xF4BE7C, 0xEE9A62, 0xE4744E, 0xFFF3D0, 0xB85A58, 0x7C3B4E, 0x1F7F8C, 0xF7D9A8, 0x5B8A4A, 0x4C7A42, 0x4A3B48, 0x54434F, 0xD42A1E, 0x2A1A28},
  {0x9ADBD8, 0xB8E4D2, 0xDCEBC8, 0xF6EFC4, 0xFFFFFF, 0x4C9AA0, 0x2C6E72, 0x1668A0, 0xE8FFFF, 0xA8B84A, 0x94A63E, 0x6A6870, 0x74727A, 0xF07818, 0x18303A},
  {0x3B2A5C, 0x6E3A70, 0xB84E70, 0xF07C5C, 0xFFD27A, 0x4E2B60, 0x2E1C44, 0x3A3A7C, 0xFFB07A, 0x3E5A4C, 0x344E44, 0x342A40, 0x3D3149, 0xF2C230, 0x160E22},
  {0x0A1630, 0x10244A, 0x1A3764, 0x28507E, 0xF4F0DC, 0x14304E, 0x0C1E36, 0x123A60, 0xCFE4F0, 0x1E4A48, 0x1A403F, 0x1E2230, 0x252A3A, 0xE8E4D6, 0x050A16} };
static void cor_step(vctx *c) { ME(cor_t); int b = bars(c), a = b >> 3 & 3, n = (a + 1) & 3; f32 t = (b & 7) >= 6 ? smo(((b & 7) - 6 + c->bar) * 0.5f) : 0; for (int i = 0; i < 15; i++) m->pal[i] = mixf(H(cor_c[a][i]), H(cor_c[n][i]), t);
  f32 mel = 0, ws = 0.05f; for (int i = 5; i < 22; i++) { mel += c->band[i] * (i - 13); ws += c->band[i]; } f32 tg = 0.9f * mx_sin(c->beat * (1 / 32.0f)) + 0.6f * mx_sin(c->beat * (1 / 11.0f)) + (c->playing ? mel / ws * 0.35f : 0); m->crv = app(c, m->crv, tg, 1.6f); f32 sp = 5.5f + 3 * c->energy + 1.5f * c->kick; m->dist = c->t == 0 ? 0 : m->dist + sp * c->dt; if (m->dist > 4096) m->dist -= 4096; m->head += m->crv * c->dt * 26; m->lat = app(c, m->lat, -m->crv * 0.38f, 2);
  for (int y = CHZ + 1; y < HH; y++) { f32 z = 100.0f / (y - CHZ), w = 1.62f * (y - CHZ) + 3; m->z[y] = z; m->hw[y] = (i32)(w * 256); m->cx[y] = (i32)((200 + m->crv * 1.05f * z * z / (1 + z * 0.045f) + (0.30f - m->lat * 0.2f) * -w * 0.55f) * 256); f32 v = z * 1.9f + m->dist; m->st[y] = (u8)((int)mx_floor(v * 0.5f) & 1) | (u8)(((int)mx_floor(v * 1.0f) & 1) << 1) | (u8)((fra(v * 0.25f) < 0.42f) << 2); } }
static void cor_init(vctx *c) { tabs(); cor_step(c); }
static void tree(surf_t *s, f32 x, f32 y, f32 h, bool cyp, u16 dk, u16 li, f32 sw) { if (h < 3) return;
  if (cyp) { p2 a[7] = {{x + sw * 0.5f, y - h}, {x + h * 0.075f, y - h * 0.72f}, {x + h * 0.115f, y - h * 0.36f}, {x + h * 0.07f, y - h * 0.06f}, {x - h * 0.07f, y - h * 0.06f}, {x - h * 0.115f, y - h * 0.36f}, {x - h * 0.075f, y - h * 0.72f}}, b[4] = {{x + sw * 0.5f, y - h}, {x + h * 0.075f, y - h * 0.72f}, {x + h * 0.115f, y - h * 0.36f}, {x + h * 0.03f, y - h * 0.10f}}; ln(s, x, y, x, y - h * 0.1f, h * 0.05f + 0.6f, dk); poly(s, a, 7, dk); poly(s, b, 4, li); return; }
  tw(s, x, y, x + h * 0.07f, y - h * 0.66f, h * 0.06f + 0.5f, h * 0.035f + 0.4f, 0, dk); if (h > 14) { tw(s, x + h * 0.05f, y - h * 0.45f, x - h * 0.15f, y - h * 0.74f, h * 0.03f, h * 0.02f, 0, dk); tw(s, x + h * 0.05f, y - h * 0.5f, x + h * 0.26f, y - h * 0.72f, h * 0.03f, h * 0.02f, 0, dk); }
  ell(s, x + h * 0.08f + sw, y - h * 0.76f, h * 0.38f, h * 0.10f, dk); ell(s, x - h * 0.06f + sw, y - h * 0.84f, h * 0.27f, h * 0.10f, dk); ell(s, x + h * 0.20f + sw, y - h * 0.87f, h * 0.22f, h * 0.10f, dk); ell(s, x + h * 0.22f + sw, y - h * 0.895f, h * 0.18f, h * 0.055f, li); ell(s, x - h * 0.04f + sw, y - h * 0.86f, h * 0.2f, h * 0.05f, li); }
static void cor_draw(vctx *c, surf_t *s) { ME(cor_t); const u16 *k = m->pal; const u16 cream = H(0xF3E7CC); int far = vz_px(c, -1), mid = vz_px(c, -0.7f); f32 sx = 20 + 460 * fra((242 - m->head * 0.05f) / 460) + far, sy = 66; f32 sr = 27 + 3 * c->kick;
  u16 kr = H(0xD8342A), kw = H(0xF8F0E0); g_clear(s, cream);
  for (int x = 8; x < W - 8; x++) { g_vline(s, x, 8, 37, k[0]); g_vline(s, x, 38, 61, k[1]); g_vline(s, x, 62, 82, k[2]); g_vline(s, x, 83, CHZ, k[3]); }
  ell(s, sx, sy, sr + 9 + 4 * c->bass, sr + 9 + 4 * c->bass, mix(k[2], k[4], 9)); ell(s, sx, sy, sr, sr, k[4]);
  for (int i = 0; i < 4; i++) { f32 x = fra(i * 0.27f + c->t * 0.0022f * (1 + i % 2) - m->head * 0.0002f) * 480 - 40 + far, y = 26 + i * 12.0f + (i % 2) * 5; u16 q = mix(k[i > 1 ? 2 : 1], k[4], 12); box(s, x, y, 58 - i * 6, 3.4f, 3, q); box(s, x + 14, y - 4, 32 - i * 3, 4.2f, 3, q); }
  for (int x = 8; x < W - 8; x++) { f32 h1 = (x - far) * 0.004f + m->head * 0.0016f, h2 = (x - mid) * 0.0046f + m->head * 0.0032f; int a = (int)(CHZ - 11 - 9 * mx_sin(h1) - 5 * mx_sin(h1 * 2.7f) - 2 * mx_sin(h1 * 7)), b = (int)(CHZ + 1 - 11 * mx_sin(h2 + 0.3f) - 6 * mx_sin(h2 * 2.3f) - 7); g_vline(s, x, a, CHZ, k[5]); if (b < CHZ) g_vline(s, x, b, CHZ, k[6]);
    int X = x * 256; u16 *p = &PXY(s, x, CHZ + 1); for (int y = CHZ + 1; y < 208; y++, p--) { int dd = c->depth > 0 ? vz_px(c, (y - 150) * 0.012f) * 256 : 0; int u = X - m->cx[y] - dd, hw = m->hw[y], kb = (hw >> 4) + 128, a2 = u < 0 ? -u : u, st = m->st[y]; u16 q;
      int e = a2 - hw; // kerb outside the road edge, 1 px smooth step
      u16 road = st & 1 ? k[11] : k[12], out; if (u > 0) { int q2 = e - kb - (hw >> 4); out = q2 < 0 ? k[9] : q2 < (hw >> 3) ? kw : k[7]; if (q2 >= 0 && q2 < 256) out = mix(k[9], kw, q2 >> 3); } else out = st & 1 ? k[9] : k[10]; u16 kc = st & 2 ? kr : kw;
      if (e < -128) { q = road; int l = a2 - (hw >> 6) - 40; if (st & 4 && l < 128) q = l < -128 ? kw : mix(kw, road, (l + 128) >> 3); int l2 = e + (hw >> 4); if (l2 > 0 && l2 < (hw >> 5) + 100) q = mix(road, kw, 26); } else if (e < 128) q = mix(road, kc, (e + 128) >> 3); else if (e < kb - 128) q = kc; else if (e < kb + 128) q = mix(kc, out, (e - kb + 128) >> 3); else q = out;
      *p = q; } }
  { f32 fr = fra(m->dist * 0.25f), id0 = mx_floor(m->dist * 0.25f); for (int i = 6; i >= 0; i--) { f32 z = (i + 1 - fr) * (4 / 1.9f), w = 162 / z + 3; u32 id = (u32)((int)id0 + i) & 1023; f32 r = hf(id * 5), x = 200 + m->crv * 1.05f * z * z / (1 + z * 0.045f) - (0.30f - m->lat * 0.2f) * w * 0.55f - w * (1.2f + 0.45f * r) + vz_px(c, (100 / z - 46) * 0.012f), h = (86 + 34 * hf(id * 3)) / z; if (z < 0.6f || x < -90 || x > 300) continue; f32 far2 = mx_clamp(z * 0.05f, 0, 0.6f); bool cy = (hsh(id) & 3) == 0; u16 dk = mixf(mix(k[6], k[14], 10), k[5], far2), li = mixf(mix(k[9], k[6], 7), k[5], far2); f32 y = CHZ + 100 / z; ell(s, x + h * 0.2f, y, h * 0.34f, h * 0.035f, mix(k[10], k[14], 10)); tree(s, x, y, h, cy, dk, li, h * 0.02f * mx_sin(c->t * 0.3f + r) + h * 0.03f * c->kick); } }
  for (int i = 0; i < 26; i++) { f32 yy = CHZ + 3 + hf((u32)i * 3) * 34, x = 392 - hf((u32)i * 7) * 150 * (1 - (yy - CHZ) * 0.012f), w = 5 + 26 * bnd(c, i / 26.0f); int y = (int)yy; if (y > 207 || (int)(x * 256) - m->cx[y] < m->hw[y] * 5 / 4 + 900) continue; for (int X = (int)(x - w * 0.5f); X < x + w * 0.5f; X++) if (X < W - 8 && X >= 8) PXY(s, X, y) = k[8]; }
  { f32 x = 200 + m->lat * 34 + vz_px(c, 0.6f), y = 192 + 1.2f * mx_sin(c->beat * 0.5f) - 1.2f * c->kick, ro = m->crv * 2.2f; u16 ink = k[14], bod = k[13]; ell(s, x, y + 9, 47, 4, mix(k[11], ink, 20)); // cigar shaped racer from behind
    ln(s, x - 34, y - 4, x + 34, y - 4, 2.2f, ink); ln(s, x - 32, y + 2, x + 32, y - 8, 1.6f, ink); ln(s, x - 32, y - 8, x + 32, y + 2, 1.6f, ink);
    for (int j = -1; j <= 1; j += 2) { box(s, x + j * 27 - 4, y - 21, 8, 15, 0, mix(ink, k[12], 6)); f32 wx = x + j * 36; p2 w8[8] = {{wx - 9, y - 15}, {wx - 6, y - 19}, {wx + 6, y - 19}, {wx + 9, y - 15}, {wx + 9, y + 6}, {wx + 6, y + 10}, {wx - 6, y + 10}, {wx - 9, y + 6}}; poly(s, w8, 8, ink); box(s, wx - 5.5f, y - 16, 2, 23, 0, mix(ink, kw, 6)); }
    ell(s, x + ro, y - 21, 6.5f, 7.5f, kw); ell(s, x + ro, y - 18, 6.6f, 3.2f, ink); ell(s, x, y - 7, 15, 12, bod); ell(s, x, y - 5, 10.5f, 8.2f, mix(bod, ink, 12)); ell(s, x, y - 14.5f, 10, 3, mix(bod, kw, 8)); for (int j = -1; j <= 1; j += 2) { ell(s, x + j * 5, y - 2, 2.8f, 2.8f, ink); if (c->kick > 0.5f) ell(s, x + j * 5, y - 2, 1.8f, 1.8f, H(0xFFB040)); } ell(s, x, y - 8, 4.2f, 4.2f, kw); }
  g_rect(s, 0, 208, W, 32, cream); g_rect(s, 0, 0, W, 8, cream); g_rect(s, 0, 0, 8, HH, cream); g_rect(s, W - 8, 0, 8, HH, cream); vt(s, 10, 215, 16, 3.1f, 0, "CORNICHE", H(0x2A1A28)); char t[20] = "ROUND "; pad(t + 6, bars(c) / 8 % 24 + 1, 2); vtr(s, 390, 215, 16, 3.1f, 0, t, kr);
  for (int i = 0; i < 4; i++) box(s, 166 + i * 18.0f, 220, 12, 6, 4, i == ((int)c->beat & 3) ? kr : mix(cream, H(0x2A1A28), 7)); }

// ================================================================ 8. Timing tower: mini sectors as a mosaic
#define NC 9
typedef struct { u16 cv[CV]; f32 y[NC], best[24], sc[NC]; u8 rk[NC], col[NC][24]; f32 age[NC]; int at, lap; f32 fl; } twr_t;
static const char *const drv[NC] = {"VEX", "ORO", "KAI", "LUM", "SOL", "NYX", "TAO", "RUE", "PAZ"};
static const u32 drc[NC] = {0xFF6A1F, 0x3FD2FF, 0xF2E64B, 0xE8406A, 0x9C7BFF, 0x44D890, 0xF2F2F2, 0xC08A54, 0x4A78FF};
static const u32 sec[5] = {0x161A24, 0xE8C22C, 0x22C868, 0xB43CF0, 0x232A38};
#define RY(r) (31 + (r) * 22.6f)
static void twr_tiles(twr_t *m, int car, int upto, u32 seed) { for (int i = 0; i < 24; i++) if (i <= upto) { f32 q = hf(seed + (u32)(car * 97 + i * 13)); m->col[car][i] = q > 0.90f ? 3 : q > 0.52f ? 2 : 1; } }
static void twr_init(vctx *c) { ME(twr_t); static const u32 st[3] = {0x0A0C14, 0x10131E, 0x07080D}; vgrad(m->cv, 0, HH, st, 3); surf_t s = {m->cv, W, HH}; for (int i = -6; i < 22; i++) box(&s, i * 22.0f, 0, 9, HH, 60, H(0x0E111A)); m->lap = (int)c->beat >> 4; m->at = -1;
  for (int i = 0; i < NC; i++) { m->rk[i] = (u8)i; m->y[i] = RY(i); m->sc[i] = i * 1.3f; twr_tiles(m, i, 23, (u32)m->lap * 7); } 
  for (int i = 0; i < 3; i++) { f32 x = 152 + i * 80.0f; vt(&s, x, 12, 8, 1.2f, 0.1f, i == 0 ? "SECTOR 1" : i == 1 ? "SECTOR 2" : "SECTOR 3", H(0x7C879C)); ln(&s, x, 25, x + 74, 25, 1, H(0x2C3546)); } }
static void twr_step(vctx *c) { ME(twr_t); int lap = (int)c->beat >> 4, at = (int)(fra(c->beat * 0.0625f) * 24); if (lap != m->lap || at < m->at) { m->lap = lap; m->at = -1; m->fl = 1; } m->fl *= mx_exp2(-c->dt * 5);
  while (m->at < at) { m->at++; for (int i = 0; i < NC; i++) { f32 e = c->playing ? c->band[(i * 3 + m->at) % 30] : 0.2f; e = e * 0.75f + 0.4f * hf((u32)(lap * 131 + i * 17 + m->at)); m->col[i][m->at] = e > 0.80f ? 3 : e > 0.42f ? 2 : 1; m->sc[i] += (0.5f - e) * 0.5f; m->age[i] = 1; } }
  for (int i = 0; i < NC; i++) m->age[i] *= mx_exp2(-c->dt * 7);
  if (c->on_beat) for (int r = 0; r < NC - 1; r++) { int k = (r + ((int)c->beat & 1) * 4) % (NC - 1), a = m->rk[k], b = m->rk[k + 1]; if (m->sc[b] < m->sc[a] - 0.15f) { m->rk[k] = (u8)b; m->rk[k + 1] = (u8)a; break; } }
  f32 mn = m->sc[m->rk[0]]; for (int i = 0; i < NC; i++) m->sc[i] = (m->sc[i] - mn) * (1 - 0.02f * c->dt); for (int r = 0; r < NC; r++) { int i = m->rk[r]; if (m->sc[i] > r * 2.2f + 2) m->sc[i] = r * 2.2f + 2; m->y[i] = app(c, m->y[i], RY(r), 7); } }
static void twr_draw(vctx *c, surf_t *s) { ME(twr_t); blit(s, m->cv, vz_px(c, -0.7f)); int d0 = vz_px(c, 0.2f), d1 = vz_px(c, 0.6f); char t[16]; pad(t, m->lap % 58 + 1, 2); vt(s, 12 + d0, 9, 13, 1.9f, 0.1f, "LAP", H(0xF2F4F8)); vt(s, 48 + d0, 9, 13, 2.4f, 0.1f, t, mixf(H(0xFF4A2E), 0xFFFF, m->fl));
  for (int q = 0; q < NC; q++) { int r = NC - 1 - q, i = m->rk[r]; f32 y = m->y[i], mv = fab(y - RY(r)), h = 19; int up = mv > 1 ? vz_px(c, 0.5f) : 0; u16 tc = H(drc[i]); f32 x = 10 + d0 + up; box(s, x + (r == 0 ? 0 : 0), y, 130, h, 3, r == 0 ? H(0xF2F4F8) : mixf(H(0x1A1F2C), H(0x323B50), mv * 0.06f)); u16 ink = r == 0 ? H(0x0A0C14) : H(0xF2F4F8); t[0] = (char)('1' + r); t[1] = 0; vt(s, x + 7, y + 4, 11, 1.9f, 0.1f, t, ink); box(s, x + 22, y + 3, 4, h - 6, 2, tc); vt(s, x + 33, y + 4, 11, 1.9f, 0.1f, drv[i], ink);
    if (r) { t[0] = '+'; sx_fix(t + 1, m->sc[i] + 0.04f * r, 1); vtr(s, x + 126, y + 5.5f, 8, 1.2f, 0.1f, t, H(0x9AA6BC)); } else vtr(s, x + 126, y + 5.5f, 8, 1.3f, 0.1f, "INT", ink);
    for (int k = 0; k < 24; k++) { f32 X = 150 + k * 9.6f + (k >> 3) * 3.2f + d1 + up; bool done = k <= m->at; int cl = m->col[i][k]; u16 q2 = H(sec[cl]); f32 e = c->band[(k * 31 / 23)], hh = done ? 5 + 12 * e : 3; if (!done) q2 = mix(H(0x12151F), q2, 6 + (int)(4 * m->fl)); else { q2 = mixf(mix(H(0x10131E), q2, 15), q2, 0.25f + e * 1.1f); hh = h - 4; } if (k == m->at) q2 = mixf(q2, 0xFFFF, m->age[i]); box(s, X, y + (h - hh) * 0.5f, 7.6f, hh, hh * 0.16f, q2); } }
  f32 px = 150 + (m->at + 1) * 9.6f + (m->at >> 3) * 3.2f + d1; if (m->at < 23) ln(s, px + 2, 28, px - 0, 236, 1, H(0x596680)); for (int i = 0; i < 3; i++) if ((m->at >> 3) == i) box(s, 152 + i * 80.0f + d1, 24, 9.4f * ((m->at & 7) + 1), 2.4f, 0, mixf(H(0xFF4A2E), 0xFFFF, c->kick)); }

// ================================================================ 9. Pit wall: the race trace, stints and rain radar
#define PN 8
#define PL 48
typedef struct { u16 cv[CV]; f32 g[PN][PL], pace[PN]; u8 pit[PN][PL], cmp[PN], left[PN]; int lap, box; f32 mid, sc, fl, lab[PN]; f32 rx[7], ry[7], rr[7]; } pit_t;
static const u32 cmpc[4] = {0xFF3A34, 0xF5CE2E, 0xEDEFF2, 0x37C86A};
static void pit_lap(vctx *c, pit_t *m, bool live) { m->lap++; for (int i = 0; i < PN; i++) { f32 p = m->g[i][(m->lap - 1) & (PL - 1)], e = live && c->playing ? c->band[i * 4] - 0.45f : 0; f32 wear = 1 - m->left[i] / 22.0f; p += 0.25f * mx_randf(&c->rng) + 0.35f * e - wear * 0.42f + 0.18f + (0.0f - p) * 0.018f + m->pace[i]; m->pit[i][m->lap & (PL - 1)] = 0;
    if (m->left[i] == 0 || (live && m->left[i] < 5 && (mx_rand(&c->rng) & 7) == 0)) { p -= 2.6f; m->cmp[i] = (u8)(mx_rand(&c->rng) % 3); m->left[i] = (u8)(12 + mx_rand(&c->rng) % 10); m->pit[i][m->lap & (PL - 1)] = 1; m->box = i; if (live) m->fl = 1; } else m->left[i]--; m->g[i][m->lap & (PL - 1)] = p; } 
  for (int i = 0; i < PN; i++) m->pit[i][m->lap & (PL - 1)] |= (u8)(m->cmp[i] << 4); }
static void pit_init(vctx *c) { ME(pit_t); tabs(); static const u32 st[3] = {0x07131E, 0x0B2030, 0x050E17}; vgrad(m->cv, 0, HH, st, 3); surf_t s = {m->cv, W, HH}; for (int i = 0; i < 17; i++) ln(&s, 10 + i * 24.0f, 28, 10 + i * 24.0f, 158, 0.6f, H(0x16344A)); for (int i = 0; i < 6; i++) ln(&s, 10, 32 + i * 25.0f, 390, 32 + i * 25.0f, 0.6f, H(0x16344A));
  for (int i = 3; i; i--) arc(&s, 346, 198, i * 12.6f, 0.9f, 0, 1, 40, H(0x1E5A50));
  ln(&s, 308, 198, 384, 198, 0.7f, H(0x1E5A50)); ln(&s, 346, 160, 346, 236, 0.7f, H(0x1E5A50)); vt(&s, 10, 10, 9, 1.4f, 0.1f, "GAP TO LEADER", H(0x5C8CA4)); 
  for (int i = 0; i < PN; i++) { m->cmp[i] = (u8)(i % 3); m->left[i] = (u8)(6 + i * 7 % 17); m->g[i][0] = 3 - i * 0.8f; m->pace[i] = (3.5f - i) * 0.018f; } m->lap = 0; for (int i = 0; i < PL - 1; i++) pit_lap(c, m, false); for (int i = 0; i < 7; i++) { m->rx[i] = mx_randf(&c->rng) * 30; m->ry[i] = mx_randf(&c->rng) * 30; m->rr[i] = 5 + 8 * hf((u32)i); } }
static void pit_step(vctx *c) { ME(pit_t); if (c->on_beat) pit_lap(c, m, true); f32 lo = 1e9f, hi = -1e9f; for (int i = 0; i < PN; i++) for (int k = 0; k < 43; k++) { f32 v = m->g[i][(m->lap - k) & (PL - 1)]; lo = fmn(lo, v); hi = fmx(hi, v); } f32 ts = fmn(20, 116 / (hi - lo + 0.5f)); if (c->t < 0.1f) { m->mid = (lo + hi) * 0.5f; m->sc = ts; } m->mid = app(c, m->mid, (lo + hi) * 0.5f, 1.6f); m->sc = app(c, m->sc, ts, 1.6f); m->fl *= mx_exp2(-c->dt * 1.8f);
  int o[PN]; f32 y[PN]; for (int i = 0; i < PN; i++) { int j = i; f32 v = 92 - (m->g[i][m->lap & (PL - 1)] - m->mid) * m->sc; while (j > 0 && y[j - 1] > v) { y[j] = y[j - 1]; o[j] = o[j - 1]; j--; } y[j] = v; o[j] = i; } for (int q = 0; q < 6; q++) for (int i = 0; i < PN - 1; i++) { f32 d = 12.5f - (y[i + 1] - y[i]); if (d > 0) { y[i] -= d * 0.5f; y[i + 1] += d * 0.5f; } } { f32 hi2 = 149; for (int i = PN - 1; i >= 0; i--) { y[i] = fmn(y[i], hi2); hi2 = y[i] - 12; } } for (int i = 0; i < PN; i++) { if (c->t < 0.1f) m->lab[o[i]] = y[i]; m->lab[o[i]] = app(c, m->lab[o[i]], y[i], 9); } for (int i = 0; i < 7; i++) { m->rx[i] += c->dt * (1.6f + c->energy); m->ry[i] -= c->dt * 0.7f; if (m->rx[i] > 50) { m->rx[i] = -50; m->ry[i] = mx_randf(&c->rng) * 34; } } }
static void pit_draw(vctx *c, surf_t *s) { ME(pit_t); blit(s, m->cv, vz_px(c, -0.8f)); f32 ph = smo(c->phase * 1.8f), xs = 8.0f; char t[12];
  for (int i = PN - 1; i >= 0; i--) { u16 cl = H(drc[i]); int dx = vz_px(c, 0.6f - i * 0.12f); f32 px = 0, py = 0; bool on = false; for (int k = PL - 2; k >= 0; k--) { int id = (m->lap - k) & (PL - 1); f32 x = 344 - (k + ph - 1) * xs + dx, y = 92 - (m->g[i][id] - m->mid) * m->sc; if (k == 0) { f32 a = ph; x = 344 + dx; y = lrp(py, y, a); } y = mx_clamp(y, 28, 156); if (x < 10 + dx) { px = x; py = y; on = true; continue; } if (on) tw(s, px, py, x, y, i < 2 ? 2.8f : 1.9f, i < 2 ? 2.8f : 1.9f, 0.4f, mixf(H(0x0B2030), cl, 1.05f - k * 0.017f)); if ((m->pit[i][id] & 1) && k) { ell(s, x, y, 3.4f, 3.4f, H(0x0B2030)); ell(s, x, y, 2.1f, 2.1f, H(cmpc[m->pit[i][id] >> 4])); } px = x; py = y; on = true; }
    glow(s, px, py, 10 + 12 * c->band[i * 4], cl, 0.5f + 0.4f * c->kick); ell(s, px, py, 3, 3, 0xFFFF); ln(s, px, py, 356 + dx, m->lab[i], 1, cl); box(s, 356 + dx, m->lab[i] - 5.5f, 34, 11, 0, cl); vt(s, 359 + dx, m->lab[i] - 4, 8, 1.4f, 0, drv[i], H(0x07131E)); }
  for (int i = 0; i < 5; i++) { f32 y = 168 + i * 13.5f; vt(s, 10, y + 1, 8, 1.2f, 0.1f, drv[i], H(drc[i])); int run = 0, st = PL - 2; for (int k = PL - 2; k >= 0; k--) { int id = (m->lap - k) & (PL - 1), cm = m->pit[i][id] >> 4; run = k; bool end = k == 0 || (m->pit[i][(m->lap - k + 1) & (PL - 1)] & 1); if (end) { f32 x0 = 46 + (PL - 2 - st) * 5.2f, x1 = 46 + (PL - 2 - run + 1) * 5.2f - 1.4f; u16 q = H(cmpc[cm]); if (x1 > x0) { box(s, x0, y, x1 - x0, 9.5f, 2, mix(H(0x0B2030), q, 9)); f32 f = (x1 - x0); box(s, x0, y + 7, f, 2.5f, 0.5f, q); if (k == 0) box(s, x1 - 2, y - 1, 3, 11.5f, 2, mixf(q, 0xFFFF, c->kick)); } st = k - 1; } } }
  f32 sw = c->beat * 0.125f; for (int i = 0; i < 7; i++) { f32 x = m->rx[i], y = m->ry[i], d2 = x * x + y * y; if (d2 > 33 * 33) continue; f32 a = fra(sw - mx_atan2(y, x)); int dx = vz_px(c, 0.4f); for (int j = 0; j < 8; j++) { f32 sp = j < 4 ? 1.5f : j < 6 ? 0.8f : 0.3f, rr = m->rr[i] * (j < 4 ? 0.55f : j < 6 ? 0.42f : 0.28f) * (0.8f + 0.5f * c->band[i * 4]), u = x + (hf((u32)(i * 9 + j)) - 0.5f) * m->rr[i] * sp, v = y + (hf((u32)(i * 5 + j * 3)) - 0.5f) * m->rr[i] * sp; if (u * u + v * v < (36 - rr) * (36 - rr)) ell(s, 346 + u + dx, 198 + v, rr, rr, mixf(H(0x0B2030), j < 4 ? H(0x1F6FA8) : j < 6 ? H(0x2FC486) : H(0xF5CE2E), (1 - a) * 0.75f + 0.18f)); } }
  for (int i = 0; i < 9; i++) { f32 a = sw - i * 0.012f; ln(s, 346, 198, 346 + mx_cos(a) * 37.8f, 198 + mx_sin(a) * 37.8f, 1.2f, mixf(H(0x0B2030), H(0x7CFFD8), 0.8f - i * 0.085f)); } arc(s, 346, 198, 38.5f, 1.6f, 0, 1, 44, H(0x4CC8AC));
  if (m->fl > 0.12f) { f32 w = 116 * smo((1 - m->fl) * 7) * smo((m->fl - 0.12f) * 12); box(s, 200 - w * 0.5f, 7, w, 17, 4, H(cmpc[0])); if (w > 90) vtc(s, 201, 10, 11, 2, 0.1f, "BOX BOX", 0xFFFF); } else vtc(s, 201, 10, 11, 1.7f, 0.1f, drv[m->box], H(0x7FA8BC)); pad(t, m->lap % 78, 2); vtr(s, 390, 8, 14, 2.2f, 0.1f, t, H(0xF2F6F8)); }

// ================================================================ 10. Tyre temperature: a racing car through a thermal camera
#define TR 96
#define TW2 34
typedef struct { u16 cv[CV]; u8 hist[2][TR][TW2]; u8 fire[2][64][102]; u16 pal[256]; u16 row[172]; f32 spin, base[2], brk; int top; } tyr_t;
static const u32 thr[9] = {0x05030F, 0x160A3C, 0x3A1070, 0x7A1A86, 0xC02C70, 0xEE5A3A, 0xFB9A22, 0xFCD94A, 0xFFFFE8};
static void tyr_init(vctx *c) { ME(tyr_t); tabs(); for (int i = 0; i < 256; i++) { int r, g, b; ramp(thr, 9, i / 255.0f, &r, &g, &b); m->pal[i] = RGB(r, g, b); } for (int y = 0; y < 172; y++) { f32 q = (y - 85.5f) / 86; m->row[y] = (u16)((mx_atan2(q, mx_sqrt(1 - q * q)) * 2 + 0.5f) * 46.9f * 16); } 
  surf_t s = {m->cv, W, HH}; for (int x = 0; x < W; x++) for (int y = 0; y < HH; y++) { f32 v = 14 + 10 * mx_sin(x * 0.0023f + 0.1f) * mx_sin(y * 0.004f) + (y > 205 ? 16 + (y - 205) * 0.7f : y * 0.02f); PXY(&s, x, y) = m->pal[mx_iclamp((int)(v + bay[x & 3][y & 3] * 0.35f), 0, 255)]; }
  for (int j = -1; j <= 1; j += 2) for (int i = 0; i < 3; i++) ln(&s, 200 + j * 26, 108 + i * 22.0f, 200 + j * 78, 98 + i * 32.0f + (i == 1 ? -8 : 0), i == 1 ? 3 : 4.5f, m->pal[88 + i * 16]);
#define SYM(a, b, d, e, f, g, h, i, t) do { quad(&s, 200 + (a), b, 200 + (d), e, 200 + (f), g, 200 + (h), i, m->pal[t]); quad(&s, 200 - (a), b, 200 - (d), e, 200 - (f), g, 200 - (h), i, m->pal[t]); } while (0)
  for (int i = 0; i < 6; i++) { f32 q = i * 2.2f; SYM(0, 112 + q, 46 - q, 118 + q, 58 - q, 146, 0, 146, 44 + i * 7); SYM(0, 146, 58 - q, 146, 52 - q, 180 - q, 0, 184 - q, 44 + i * 7); } for (int j = -1; j <= 1; j += 2) for (int i = 0; i < 7; i++) ell(&s, 200 + j * 37, 144, 14 - i * 1.7f, 17 - i * 2.1f, m->pal[i == 0 ? 30 : 92 + i * 22]);
  SYM(0, 180, 64, 180, 66, 186, 0, 186, 36); SYM(0, 44, 7, 46, 19, 92, 0, 92, 58); SYM(0, 50, 5, 52, 13, 92, 0, 92, 74); for (int i = 0; i < 4; i++) ell(&s, 200, 58, 7 - i * 1.6f, 6 - i * 1.4f, m->pal[24 + i * 8]);
  for (int i = 0; i < 6; i++) ell(&s, 200, 91, 15 - i * 1.4f, 15 - i * 1.5f, m->pal[78 + i * 12]);
  box(&s, 189, 89, 22, 6, 0, m->pal[206]); box(&s, 191, 90.5f, 18, 3, 0, m->pal[236]); for (int j = -1; j <= 1; j += 2) { box(&s, 200 + j * 33 - 8, 101, 16, 7, 0, m->pal[48]); box(&s, 200 + j * 33 - 6, 102.5f, 12, 4, 0, m->pal[98]); }
  for (int i = 0; i < 7; i++) SYM(0, 103 + i, 19 - i * 1.8f, 104 + i, 13 - i * 1.4f, 190, 0, 196 - i * 2, 62 + i * 13);
  arc(&s, 200, 100, 21, 3.2f, 0.52f, 0.98f, 16, m->pal[68]); box(&s, 198.6f, 78, 2.8f, 24, 0, m->pal[60]);
  for (int i = 0; i < 4; i++) { f32 y = 196 + i * 6; SYM(0, y, 40, y + 1, 78, y + 5 + i, 0, y + 0.5f, 40); SYM(0, y, 40, y, 78, y + 5, 78, y + 8.5f, 84 - i * 10); SYM(0, y, 40, y, 40, y + 3.4f, 0, y + 3.4f, 84 - i * 10); }
  for (int d = 0; d < 2; d++) { m->base[d] = 0.4f; for (int r = 0; r < TR; r++) for (int w = 0; w < TW2; w++) m->hist[d][r][w] = (u8)(110 + 40 * hf((u32)(r / 5 * 7 + w * 31))); } }
static void tyr_step(vctx *c) { ME(tyr_t); m->spin += c->dt * (46 + 50 * c->energy); int n = (int)m->spin; m->spin -= n; while (n-- > 0) { m->top = (m->top + TR - 1) % TR; for (int d = 0; d < 2; d++) { f32 lv = c->v->d[d].loaded ? 0.35f + 0.65f * c->v->d[d].level : 0.5f; for (int w = 0; w < TW2; w++) { int u = d ? w : TW2 - 1 - w; f32 e = bnd(c, u / (TW2 - 1.0f)); e = 72 + 40 * m->base[d] + 105 * e * lv + 60 * c->kick + 34 * mx_randf(&c->rng); m->hist[d][m->top][w] = (u8)mx_clamp(m->hist[d][(m->top + 1) % TR][w] * 0.74f + e * 0.26f, 0, 255); } } }
  for (int d = 0; d < 2; d++) m->base[d] = app(c, m->base[d], 0.25f + 0.75f * c->energy + 0.2f * mx_sin(c->t * 0.02f + d * 0.5f), 0.4f);
  m->brk = fmx(m->brk * mx_exp2(-c->dt * 1.6f), c->kick * 0.95f);
  const u8 (*o)[102] = m->fire[c->frame & 1]; u8 (*f)[102] = m->fire[~c->frame & 1]; for (int x = 0; x < 102; x++) { f32 q = (x < 50 ? x - 16.5f : x - 83.5f) * (1 / 14.5f), w = 1 - q * q; if (w > 0) { f32 lick = 0.5f + 0.5f * mx_sin(x * 0.043f + c->t * 0.31f) * mx_sin(x * 0.071f - c->t * 0.23f); w *= 70 + 150 * m->base[x > 50] * lick + 70 * lick * c->kick + 40 * mx_randf(&c->rng); } f[62][x] = f[63][x] = (u8)mx_clamp(w, 0, 255); }
  for (int y = 0; y < 62; y++) for (int x = 1; x < 101; x++) { int v = (o[y + 1][x - 1] + o[y + 1][x] * 2 + o[y + 1][x + 1] + o[y + 2 > 63 ? 63 : y + 2][x] * 2 + o[y][x] * 2) >> 3; v -= 1 + (int)((x * 7 + y * 3 + (int)c->frame) & 1); f[y][x] = (u8)(v < 0 ? 0 : v); }
  for (int y = 0; y < 62; y++) { f[y][0] = f[y][1]; f[y][101] = f[y][100]; } }
static void tyr_draw(vctx *c, surf_t *s) { ME(tyr_t); blit(s, m->cv, vz_px(c, -0.4f)); const u8 (*f)[102] = m->fire[~c->frame & 1]; int bg = vz_px(c, -0.9f);
  for (int x = 0; x < W; x++) { int sx = mx_iclamp(x - bg, 0, W - 1), a = (sx >> 2) + 1, w1 = sx & 3; if (sx > 150 && sx < 250) continue; u16 *p = &PXY(s, x, 0); int v0 = 0, v1 = (f[0][a - 1] * (4 - w1) + f[0][a] * w1); for (int r = 0; r < 34; r++) { v0 = v1; v1 = f[r * 62 / 34 + 1][a - 1] * (4 - w1) + f[r * 62 / 34 + 1][a] * w1; if (v0 + v1 < 24) { p -= 2; continue; } for (int q = 0; q < 2; q++, p--) { int v = (v0 * (2 - q) + v1 * q) >> 3; v = v * 9 / 10 + 14 + (bay[x & 3][(r * 2 + q) & 3] >> 1); if (v > 20) *p = m->pal[v > 255 ? 255 : v]; } } }
  for (int d = 0; d < 2; d++) { int x0 = (d ? 274 : 6) + vz_px(c, 0.7f), cy = 142; f32 bx = d ? 262 : 138; bx += vz_px(c, 0.3f); u16 hot = m->pal[(int)(70 + 180 * m->brk)]; ell(s, bx, cy, 7, 46, m->pal[60]); ell(s, bx, cy, 5, 42, hot); glow(s, bx, cy, 58, H(0xFF7A28), m->brk * 0.65f); ell(s, bx, cy, 2.2f, 34, mixf(hot, 0xFFFF, m->brk * 0.8f)); box(s, bx - 7, cy - 20, 14, 26, 0, m->pal[(int)(50 + 70 * m->brk)]);
    for (int i = 0; i < 120; i++) { int x = x0 + i; if ((unsigned)x >= W) continue; f32 u = i / 120.0f, e = fab(u - 0.5f) * 2, rd = e > 0.86f ? 1 - (e - 0.86f) * (e - 0.86f) * 7 : 1; int hh = (int)(85 * rd), wf = (int)(u * (TW2 - 1) * 32), wi = wf >> 5, wt = wf & 31; int gr = (i % 30 == 14 || i % 30 == 15 || i % 30 == 16) ? 60 : 0, lat = (int)(e * e * 26); u16 *p = &PXY(s, x, cy - hh); int stag = i % 30 - 15; stag = (stag < 0 ? -stag : stag) / 2 + (i / 30 & 1) * 12; const u8 (*h)[TW2] = m->hist[d]; 
      for (int y = -hh; y <= hh; y++, p--) { int r16 = 47 * 16 - m->row[y + 85], r = 47 - (r16 >> 4), rf = r16 & 15, id = m->top + (r16 >> 4); if (id >= TR) id -= TR; int i2 = id + 1 == TR ? 0 : id + 1; int v = ((h[id][wi] * (32 - wt) + h[id][wi + 1] * wt) * (16 - rf) + (h[i2][wi] * (32 - wt) + h[i2][wi + 1] * wt) * rf) >> 9; int ay = y < 0 ? -y : y; v -= (ay * ay >> 7) + lat + gr; if ((id + stag) % 24 < 2) v -= 30; v += (bay[x & 3][y & 3] >> 1) + (r * 34 >> 6) - 12; *p = m->pal[v < 18 ? 18 : v > 255 ? 255 : v]; } } }
  char t[8]; for (int d = 0; d < 2; d++) { sx_int(t, 78 + (int)(38 * m->base[d] + 8 * c->bass)); vtc(s, 200 + (d ? 26 : -26), 226, 9, 1.4f, 0.1f, t, m->pal[238]); } for (int i = 0; i < 100; i++) { int x = 150 + i; g_vline(s, x, 10, 14, m->pal[i * 255 / 99]); } f32 mk = 150 + 99 * (0.35f + 0.6f * c->level); quad(s, mk, 16, mk + 4, 21, mk, 21, mk - 4, 21, 0xFFFF); }

// ================================================================ 11. Supergraphic: seventies racing stripes
typedef struct { p2 n[128], d[128]; f32 l[128], w[128][5], len, hist[128]; int cnt, id, th; f32 pop, hd, tl, s1, s2; } str_t;
static const u32 st_c[4][7] = { {0xF3E4C4, 0x2B1A17, 0x7A1F1A, 0xC8341F, 0xEA6A24, 0xF4A02C, 0xF7CC62}, {0xF4EFE2, 0x14213A, 0x14306A, 0x2466A8, 0xE8EEF0, 0xD8302A, 0x8C1C24}, {0x23392F, 0xF1E6C8, 0xF1E6C8, 0xF0B63A, 0xE27A2C, 0xB8402A, 0x6E1F2A}, {0xE9A23A, 0x2C1620, 0x4A1C38, 0x9C2A4C, 0xE2503A, 0xF6E3BC, 0x2F7F86} };
static const struct { i16 x, y; i8 h8; i16 s[8]; i16 nx, ny; const char *w; } st_l[7] = { // start, heading in 1/8 turns, then straight length and turn in 1/32 turns by turns; roundel; caption
  {-40, 62, 0, {216, 8, 6, -8, 260, 0, 0, 0}, 92, 158, "ESSES"}, {440, 188, 4, {250, 16, 330, 0, 0, 0, 0, 0}, 266, 126, "HAIRPIN"}, {76, 290, 6, {120, 8, 118, 8, 60, 8, 14, 0}, 206, 142, "FLAT OUT"},
  {-60, 262, 7, {212, 4, 330, 0, 0, 0, 0, 0}, 296, 158, "BANKING"}, {330, -40, 2, {104, 8, 90, 8, 30, 8, 330, 0}, 72, 62, "LAST LAP"}, {-40, 176, 0, {90, -8, 20, 8, 60, 8, 20, -8}, 318, 72, "CHICANE"}, {-34, -40, 1, {250, -8, 340, 0, 0, 0, 0, 0}, 194, 58, "THE DIP"} };
static void str_make(str_t *m) { f32 x = st_l[m->id].x, y = st_l[m->id].y, h = st_l[m->id].h8 * 0.125f, l = 0; int n = 0;
#define ND_() do { if (n < 128) { m->n[n] = (p2){x, y}; m->d[n] = (p2){mx_cos(h), mx_sin(h)}; m->l[n++] = l; } } while (0)
  ND_(); for (int i = 0; i < 8; i += 2) { f32 L = st_l[m->id].s[i]; int a = st_l[m->id].s[i + 1], q = (int)(L / 24); for (int j = 0; j < q; j++) { x += mx_cos(h) * L / q; y += mx_sin(h) * L / q; l += L / q; ND_(); } if (!a) { if (i + 2 < 8 && st_l[m->id].s[i + 2] == 0) break; continue; } int k = a < 0 ? -a : a; f32 sg = a < 0 ? -1.0f : 1.0f; for (int j = 0; j < k * 2; j++) { f32 st = 66 * 2 * 3.14159f / 64; h += sg / 128; x += mx_cos(h) * st; y += mx_sin(h) * st; h += sg / 128; l += st; ND_(); } }
  if (st_l[m->id].s[7]) for (int j = 0; j < 12; j++) { x += mx_cos(h) * 24; y += mx_sin(h) * 24; l += 24; ND_(); }
  m->cnt = n; m->len = l; }
static void str_step(vctx *c) { ME(str_t); int ph = bars(c) >> 3, id = ph % 7, th = ph & 3; if (c->t < 0.02f || id != m->id || !m->cnt) { m->id = id; m->th = th; str_make(m); m->pop = 0; } f32 q = ((bars(c) & 7) + c->bar) * 0.125f; if (c->t < 0.05f && q > 0.2f) m->pop = 1; m->hd = (1 - (1 - fmn(1, q * 7)) * (1 - fmn(1, q * 7))) * (m->len + 60); m->tl = q > 0.945f ? (q - 0.945f) * 18.2f * (q - 0.945f) * 18.2f * (m->len + 60) : 0; m->pop = app(c, m->pop, q > 0.05f && q < 0.965f ? 1 : 0, 9);
  for (int i = 127; i > 0; i--) m->hist[i] = m->hist[i - 1];
  m->s1 = app(c, m->s1, c->playing ? 1.1f * c->kick + 0.2f * c->bass : 0.4f + 0.35f * mx_sin(c->t * 0.31f), 9); m->s2 = app(c, m->s2, m->s1, 9); m->hist[0] = m->s2;
  for (int i = 0; i < m->cnt; i++) { f32 hx = fmn(m->l[i] * 0.075f, 125), e; int hi = (int)hx; e = lrp(m->hist[hi], m->hist[hi + 1], hx - hi); for (int k = 0; k < 5; k++) m->w[i][k] = 9.6f + 5.0f * e + 7.5f * (bnd(c, 0.05f + k * 0.17f) - 0.25f) * (0.65f + 0.35f * mx_sin(m->l[i] * 0.0022f - c->beat * 0.125f + k * 0.13f)); } }
static void str_draw(vctx *c, surf_t *s) { ME(str_t); const u32 *k = st_c[m->th]; u16 bg = H(k[0]), ink = H(k[1]); g_clear(s, bg); u16 dot = mix(bg, H(k[m->th == 1 ? 3 : 4]), m->th == 1 ? 9 : 12); int dd = vz_px(c, -0.8f), d1 = vz_px(c, 0.1f), d2 = vz_px(c, 0.7f); bool rt = st_l[m->id].nx < 200;
  for (int i = 0; i < 17; i++) for (int j = 0; j < 12; j++) { f32 x = (rt ? 392 - i * 10.5f : 8 + i * 10.5f), y = 232 - j * 10.0f - (i & 1) * 5, r = 4.6f - (i * 0.24f + j * 0.30f) + 2.4f * (c->band[(i * 2 + j) & 31] - 0.3f); if (r > 0.6f) ell(s, x + dd, y, r, r, dot); }
  for (int q = 0; q < 5; q++) { u16 cl = H(k[2 + q]); for (int i = 0; i + 1 < m->cnt; i++) { f32 l0 = m->l[i], l1 = m->l[i + 1], h = m->hd - q * 9.0f, t = m->tl - (4 - q) * 9.0f; if (l0 >= h || l1 <= t) continue; f32 oa = 0, ob = 0, ta = 0, tb = 0; for (int j = 0; j < 5; j++) { ta += m->w[i][j]; tb += m->w[i + 1][j]; if (j < q) { oa += m->w[i][j]; ob += m->w[i + 1][j]; } } oa -= ta * 0.5f; ob -= tb * 0.5f; f32 wa = m->w[i][q] - 1.6f, wb = m->w[i + 1][q] - 1.6f; p2 a = m->n[i], b = m->n[i + 1], da = m->d[i], db = m->d[i + 1];
      if (l1 > h) { f32 f = (h - l0) / (l1 - l0); b.x = lrp(a.x, b.x, f); b.y = lrp(a.y, b.y, f); } if (l0 < t) { f32 f = (t - l0) / (l1 - l0); a.x = lrp(a.x, b.x, f); a.y = lrp(a.y, b.y, f); } b.x += db.x * 1.4f; b.y += db.y * 1.4f;
      quad(s, a.x - da.y * oa + d1, a.y + da.x * oa, b.x - db.y * ob + d1, b.y + db.x * ob, b.x - db.y * (ob + wb) + d1, b.y + db.x * (ob + wb), a.x - da.y * (oa + wa) + d1, a.y + da.x * (oa + wa), cl); } }
  f32 r = 45 * m->pop * (1 + 0.05f * c->kick); if (r > 2) { f32 x = st_l[m->id].nx + d2, y = st_l[m->id].ny; ell(s, x, y, r + 4, r + 4, ink); ell(s, x, y, r, r, m->th == 2 ? H(0xF7F0DC) : H(0xFFFBF0)); char t[8]; pad(t, 7 + (m->id * 31 + m->th * 17) % 90, 2); if (r > 30) vtc(s, x, y - r * 0.5f, r, r * 0.21f, 0.0f, t, m->th == 2 ? bg : ink); }
  { f32 q = fra(c->beat * (1 / 32.0f)), x = q * 520 - 90 + d2, y = 223 - 0.8f * c->kick; u16 cr = H(k[3]); if (m->th == 2) ink = H(0x0B1410); // wedge sports car, side view, driving right
    ell(s, x + 42, 236, 46, 2.5f, mix(bg, ink, 14)); p2 bd[8] = {{x, y - 4}, {x + 4, y - 7}, {x + 30, y - 7}, {x + 60, y - 5}, {x + 82, y + 4}, {x + 85, y + 9}, {x + 82, y + 11}, {x + 1, y + 11}}; poly(s, bd, 8, cr); p2 cb[5] = {{x + 22, y - 6}, {x + 32, y - 14}, {x + 42, y - 15}, {x + 50, y - 12}, {x + 60, y - 4}}; poly(s, cb, 5, cr); quad(s, x + 40, y - 13, x + 48.5f, y - 11, x + 55, y - 5.5f, x + 39, y - 6, ink); quad(s, x + 29, y - 9.5f, x + 33, y - 12.5f, x + 37, y - 13, x + 36, y - 6.5f, ink);
    quad(s, x + 1, y + 1, x + 76, y + 2, x + 80, y + 4.5f, x + 1, y + 4.5f, H(k[6])); quad(s, x + 1, y - 13, x + 4, y - 13, x + 8, y - 5, x + 3, y - 5, ink); box(s, x - 5, y - 15, 15, 2.6f, 0, ink); for (int i = 0; i < 2; i++) { f32 wx = x + (i ? 67 : 17); ell(s, wx, y + 6, 8, 8, ink); ell(s, wx, y + 6, 4.4f, 4.4f, H(0xF7F0DC)); f32 a = c->beat * 1.7f; for (int j = 0; j < 3; j++) ln(s, wx - mx_cos(a + j / 6.0f) * 4, y + 6 - mx_sin(a + j / 6.0f) * 4, wx + mx_cos(a + j / 6.0f) * 4, y + 6 + mx_sin(a + j / 6.0f) * 4, 1.1f, ink); } } 
  ink = H(k[1]); const char *w = st_l[m->id].w; if (m->pop > 0.05f) { f32 x = rt && m->id != 4 ? 390 - vtw(w, 17, 4) : 10; vt(s, x + d1 + (rt ? 1 : -1) * (1 - m->pop) * 190, m->id == 4 ? 184 : m->id == 6 ? 190 : 12, 17, 4, 0, w, ink); } }

// ================================================================ 12. Dyno: headers at full load, heat haze
typedef struct { u16 bg[CV], cv[2][CV]; int cur, part; f32 tmp[6], pul[6], rpm, wheel, flame, pw[100], tq[100]; int at, run; u8 amp[HH]; } dyn_t;
static const u32 hot_c[8] = {0x2A2C33, 0x4A2A2A, 0x8A1E14, 0xD03010, 0xF86A14, 0xFFA830, 0xFFE07A, 0xFFFDEB};
static u16 hotc(f32 t) { int r, g, b; ramp(hot_c, 8, t, &r, &g, &b); return RGB(r, g, b); }
static p2 pipe(int i, f32 t) { f32 x = 40 + i * 41.0f, u = 1 - t; p2 a = {x, 84}, b = {x - 4, 150 + (5 - i) * 19}, d = {x + 80 - i * 6, 226 - i * 17}, e = {304, 188 - i * 4.4f}; f32 A = u * u * u, B = 3 * u * u * t, C = 3 * u * t * t, D = t * t * t; return (p2){a.x * A + b.x * B + d.x * C + e.x * D, a.y * A + b.y * B + d.y * C + e.y * D}; }
static void dyn_block(surf_t *s) { box(s, 8, 40, 262, 34, 6, H(0x1C222D)); box(s, 12, 43, 256, 9, 2, H(0x39434F)); for (int i = 0; i < 6; i++) { box(s, 24 + i * 41.0f, 52, 32, 20, 1, H(0x262E3A)); box(s, 27 + i * 41.0f, 54, 26, 3, 0.3f, H(0x3A4552)); f32 x = 40 + i * 41.0f; box(s, x - 14, 74, 28, 9, 0, H(0x4A5462)); box(s, x - 14, 74, 28, 2, 0, H(0x7C8896)); ell(s, x - 10.5f, 79, 1.6f, 1.6f, H(0x14181F)); ell(s, x + 10.5f, 79, 1.6f, 1.6f, H(0x14181F)); ell(s, x, 63, 4.5f, 4.5f, H(0x12161D)); } }
static void dyn_init(vctx *c) { ME(dyn_t); (void)c; tabs(); m->at = -1; static const u32 st[4] = {0x0B1018, 0x131B27, 0x0D131C, 0x06080D}; vgrad(m->bg, 0, HH, st, 4); surf_t s = {m->bg, W, HH}; for (int i = 0; i < 14; i++) ln(&s, i * 30.0f + 5, 0, i * 30.0f + 5, HH, 0.7f, H(0x1B2736)); for (int i = 0; i < 9; i++) ln(&s, 0, 8 + i * 28.0f, W, 8 + i * 28.0f, 0.7f, H(0x1B2736));
  for (int i = 0; i < 6; i++) for (int j = 0; j < 14; j++) { p2 a = pipe(i, j / 14.0f), b = pipe(i, (j + 1) / 14.0f); f32 w = 19 - 5 * j / 14.0f; tw(&s, a.x, a.y, b.x, b.y, w, w, 0.8f, H(0x05070B)); }
  dyn_block(&s);
  for (int y = 0; y < HH; y++) m->amp[y] = (u8)(y < 36 ? 4 : y < 84 ? 4 + (y - 36) / 4 : y < 186 ? 17 + (y - 84) / 12 : mx_iclamp(25 - (y - 186), 2, 25)); }
static void dyn_step(vctx *c) { ME(dyn_t); static const u8 ord[6] = {0, 4, 2, 5, 1, 3}; f32 st = c->beat * 3; int k = (int)st % 6; f32 run = fra(c->beat * (1 / 32.0f)); m->rpm = run < 0.86f ? 2200 + 7000 * smo(run / 0.86f) : 9200 - 7000 * smo((run - 0.86f) / 0.14f); f32 load = 0.35f + 0.65f * (m->rpm - 2200) / 7000; if (!c->playing) load *= 0.7f;
  for (int i = 0; i < 6; i++) { f32 e = c->playing ? (c->band[i * 5] + c->band[i * 5 + 2]) * 0.5f : 0.3f; m->tmp[i] = app(c, m->tmp[i], 0.26f + 0.40f * e + 0.28f * load, e > m->tmp[i] ? 6 : 1.2f); m->pul[i] = ord[k] == i ? fra(st) : 2; } m->wheel += c->dt * (0.6f + load * 2); m->flame = fmx(m->flame * mx_exp2(-c->dt * 7), c->kick * (0.35f + 0.65f * load));
  int at = (int)(run / 0.86f * 100); if (at < m->at) { m->at = -1; m->run++; } while (m->at < at && m->at < 99) { int i = ++m->at; f32 x = i / 99.0f, w = 0.05f * (c->level - 0.5f) * (c->playing ? 1 : 0) + 0.012f * mx_sin(i * 0.13f + m->run); m->tq[i] = 0.50f + 0.40f * mx_sin(0.06f + x * 0.42f) + w; m->pw[i] = m->tq[i] * (0.16f + x * 0.90f); }
  // the engine is painted into a second buffer in two halves, one per frame on the slow console; the haze in draw() moves every frame
  int todo = c->n3ds || !m->part ? 3 : m->part; m->part = m->part == 1 ? 2 : 1; surf_t s0 = {m->cv[m->cur ^ 1], W, HH}, *s = &s0; if (todo & 1) memcpy(s0.px, m->bg, CV * 2);
  if (todo & 1) for (int q = 0; q < 2; q++) { const f32 *v = q ? m->pw : m->tq; u16 cl = q ? H(0xFFB23A) : H(0x36B8D8); for (int i = 2; i <= m->at; i += 2) if (i * 3.9f > 276 || 206 - v[i] * 178 > 88 || 206 - v[i] * 178 < 36) tw(s, i * 3.9f - 0.8f, 206 - v[i - 2] * 178, i * 3.9f + 7, 206 - v[i] * 178, 2, 2, 0.3f, mixf(H(0x131B27), cl, 0.42f)); int e = m->at < 0 ? 0 : m->at; f32 gy = 206 - v[e] * 178; if (e * 3.9f > 276 || gy > 88) glow(s, e * 3.9f + 6, gy, 16 + 10 * c->kick, cl, 0.8f); }
  if (todo & 1) for (int i = 0; i < 6; i++) { p2 a = pipe(i, 0); glow(s, a.x + 4, a.y + 26, 30, H(0xFF4A10), mx_clamp(m->tmp[i] - 0.42f, 0, 0.6f)); }
  for (int i = todo & 1 ? 0 : 3, n = todo & 2 ? 6 : 3; i < n; i++) { p2 P[15]; for (int j = 0; j < 15; j++) P[j] = pipe(i, j / 14.0f); f32 T = m->tmp[i]; for (int l = 1; l < 4; l++) for (int j = 0; j < 14; j++) { f32 t = j / 14.0f, w = 16 - 5 * t, pu = m->pul[i] < 1.5f ? fmx(0, 1 - fab(m->pul[i] * 1.2f - t) * 4) : 0, h = T * (1.05f - 0.45f * t) + 0.26f * pu; p2 a = P[j], b = P[j + 1]; if (l == 1) tw(s, a.x, a.y, b.x, b.y, w, w, 0.8f, hotc(h * 0.72f)); else if (l == 2) tw(s, a.x + 1.2f, a.y - 0.8f, b.x + 1.2f, b.y - 0.8f, w * 0.62f, w * 0.62f, 0.8f, hotc(h)); else tw(s, a.x + 2.6f, a.y - 1.8f, b.x + 2.6f, b.y - 1.8f, w * 0.2f, w * 0.2f, 0.5f, hotc(h + 0.2f)); } }
  if (!(todo & 2)) return;
  m->cur ^= 1;
  for (int i = 0; i < 6; i++) { f32 e = m->pul[i] < 1.2f ? 1 - m->pul[i] * 0.8f : 0; ell(s, 40 + i * 41.0f, 63, 2.6f + e, 2.6f + e, mixf(H(0x3C4854), H(0xD8F0FF), e)); }
  f32 T = 0.2f; for (int i = 0; i < 6; i++) T += m->tmp[i] * 0.125f; // turbine housing and tail pipe
  box(s, 330, 150, 80, 27, 0, H(0x05070B)); box(s, 330, 152, 80, 23, 0, hotc(T * 0.62f)); box(s, 330, 154, 80, 10, 0, hotc(T * 0.8f)); box(s, 330, 156, 80, 3, 0, hotc(T)); glow(s, 330, 178, 66, H(0xFF5414), 0.25f + T * 0.4f); for (int i = 0; i < 7; i++) { static const f32 rr[7] = {39, 37, 31, 25, 22, 19, 17}, tt[7] = {-1, 0.72f, 0.9f, 1.04f, 0.55f, 0.35f, 0.2f}; ell(s, 330 - (i > 1 && i < 4 ? 2 : 0), 178 - (i > 1 && i < 4 ? 2 : 0), rr[i], rr[i], tt[i] < 0 ? H(0x05070B) : hotc(T * tt[i])); }
  for (int i = 0; i < 9; i++) { f32 a = m->wheel + i / 9.0f; tw(s, 330 + mx_cos(a) * 4, 178 + mx_sin(a) * 4, 330 + mx_cos(a + 0.05f) * 16, 178 + mx_sin(a + 0.05f) * 16, 1.5f, 4, 0, hotc(T * 0.85f + 0.15f * c->kick)); } ell(s, 330, 178, 5, 5, hotc(T + 0.2f));
  if (m->flame > 0.05f) { f32 L = 46 * m->flame; glow(s, 392, 163, 30 + 44 * m->flame, H(0x5C7CFF), m->flame * 0.9f); for (int i = 0; i < 4; i++) { f32 h = (12 - i * 2.8f) * (0.6f + 0.5f * m->flame), l = L * (1 - i * 0.18f), j = 2 * mx_sin(c->t * 9 + i * 0.2f); static const u32 fc[4] = {0x3A50D8, 0xE8642A, 0xFFB64A, 0xFFF6D8}; p2 fl[5] = {{400, 163 - h}, {400 - l * 0.35f, 163 - h * 0.9f}, {400 - l, 163 + j}, {400 - l * 0.35f, 163 + h * 0.9f}, {400, 163 + h}}; poly(s, fl, 5, H(fc[i])); } }
  char t[16]; pad(t, (int)(m->rpm / 10) * 10, 4); vtr(s, 388, 12, 20, 3.2f, 0.1f, t, H(0xF4F1EA)); vtr(s, 388, 37, 8, 1.1f, 0.1f, "RPM", H(0x8593A6)); vt(s, 12, 226, 8, 1.2f, 0.1f, "TORQUE", H(0x36B8D8)); vt(s, 64, 226, 8, 1.2f, 0.1f, "POWER", H(0xFFB23A)); pad(t, (int)(m->pw[m->at < 0 ? 0 : m->at] * 640), 3); vtr(s, 388, 218, 14, 2.2f, 0.1f, t, H(0xFFB23A)); }
static void dyn_draw(vctx *c, surf_t *s) { ME(dyn_t); const u16 *cv = m->cv[m->cur]; u32 t1 = (u32)(c->t * 210), t2 = (u32)(c->t * 131); int hz = (int)(150 + 300 * c->bass + 160 * c->kick), sh = vz_px(c, -0.2f); int A[HH]; for (int y = 0; y < HH; y++) A[y] = m->amp[y] * hz;
  for (int x = 0; x < W; x++) { u16 *d = s->px + x * HH; int sd = si8[(x * 3 + t2) & 255]; int side = x > 285 ? 5 : 8; for (int y = HH - 1; y > 0; y -= 2) { int q = si8[((u32)(y * 2) + t1 + (u32)(sd >> 2)) & 255] * side >> 3, w = si8[((u32)(y * 5 + x * 2) + t2) & 255]; int X = x - sh + ((q * A[y]) >> 18), Y = y + ((w * A[y]) >> 19); if ((unsigned)X >= W) X = X < 0 ? 0 : W - 1; if (Y < 1) Y = 1; if (Y >= HH) Y = HH - 1; const u16 *f = cv + X * HH + HH - 1 - Y; d[0] = f[0]; d[1] = f[1]; d += 2; } } }

// ================================================================ 13. Chequered flag, as an op art poster
typedef struct { u8 U[W + 64], V[HH]; i16 P[HH], Q[W + 64]; u8 su[W + 64], sv[HH]; u16 pal[3][16][32]; f32 r, r2, x, y, x2, y2, ph, ph2, k; int th; } chq_t;
static const u32 chq_c[4][6] = { {0x101014, 0xF4EFE2, 0xC81E1E, 0xFBE9D0, 0x101014, 0xF6B62C}, {0x14204A, 0xF2F0E8, 0xF06A28, 0xFFF2D8, 0x14204A, 0x58C4C0}, {0x0E2A22, 0xF3EBD0, 0xE8B22A, 0x14201C, 0xC8362A, 0xF3EBD0}, {0x2A0F2E, 0xFBE3E0, 0xE83A66, 0xFFF0EA, 0x2A0F2E, 0x7AD0E8} };
static void chq_pal(chq_t *m) { for (int p = 0; p < 3; p++) { rgbf a = rgb(chq_c[m->th][p * 2]), b = rgb(chq_c[m->th][p * 2 + 1]); for (int h = 0; h < 16; h++) for (int g = 0; g < 32; g++) { rgbf q = rmx(a, b, g / 31.0f); f32 l = 0.60f + h * 0.031f; q = h > 12 ? rmx(q, rgb(0xFFFFFF), (h - 12) * 0.05f) : rsc(q, l); if (h <= 12) q = rmx(q, rgb(chq_c[m->th][0]), (12 - h) * 0.018f); m->pal[p][h][g] = rpk(q, 3, 1.5f, 3); } } }
static void chq_init(vctx *c) { ME(chq_t); tabs(); m->th = bars(c) >> 4 & 3; chq_pal(m); }
static void chq_step(vctx *c) { ME(chq_t); int b = bars(c); if ((b >> 4 & 3) != m->th) { m->th = b >> 4 & 3; chq_pal(m); } m->ph -= c->dt * (0.16f + 0.24f * c->energy + 0.12f * c->bass); m->ph2 -= c->dt * 0.11f; f32 zt = 3.4f + 0.9f * mx_sin((b >> 2) * 0.17f + 0.1f); m->k = m->k < 0.1f ? zt : app(c, m->k, zt, 0.8f); f32 amp = 15 + 15 * c->bass + 4 * c->kick;
  f32 px = 0; for (int x = 0; x < W + 64; x++) { f32 u = x / 400.0f, g = 0.35f + 0.65f * u, q = amp * g * (mx_sin(u * 1.35f + m->ph) + 0.42f * mx_sin(u * 2.9f + m->ph2 * 2.3f)), e = bnd(c, u); q += 5 * e * mx_sin(u * 7 + m->ph * 3); f32 sl = x ? q - px : 0; px = q; m->Q[x] = (i16)(q * m->k); m->U[x] = (u8)(i32)((x - 32) * m->k + 24 * mx_sin(u * 1.35f + m->ph + 0.25f) * g + 1024); m->su[x] = (u8)mx_iclamp((int)((8.5f + sl * 9.0f) * 16), 0, 240); }
  for (int y = 0; y < HH; y++) { f32 v = y / 240.0f; m->V[y] = (u8)(i32)(y * m->k + 12 * mx_sin(v * 0.8f + m->ph2) + 512); m->P[y] = (i16)(m->k * (9 + 5 * c->mid) * mx_sin(v * 0.9f + m->ph * 0.7f)); m->sv[y] = (u8)(128 + 38 * mx_sin(v * 0.9f + m->ph * 0.7f + 0.2f)); }
  f32 a = c->beat * (1 / 64.0f); m->x = 200 + 70 * mx_sin(a); m->y = 120 + 22 * mx_sin(a * 1.7f + 0.2f); m->r = 74 + 9 * c->kick + 8 * c->energy; f32 a2 = -c->beat * (1 / 24.0f); m->x2 = m->x + mx_cos(a2) * (m->r + 30); m->y2 = m->y + mx_sin(a2) * (m->r * 0.72f + 18); m->r2 = 22 + 9 * c->high + 5 * c->mid; }
static void chq_draw(vctx *c, surf_t *s) { ME(chq_t); f32 cx = m->x + vz_px(c, 0.8f), cy = m->y, x2 = m->x2 + vz_px(c, 1), y2 = m->y2; 
  for (int x = 0; x < W; x++) { int xs = mx_iclamp(x + 32 - vz_px(c, (m->su[x + 32] - 140) * 0.006f), 0, W + 63); int U = m->U[xs], Q = m->Q[xs], su = m->su[xs]; f32 d = m->r * m->r - (x + 0.5f - cx) * (x + 0.5f - cx), e = m->r2 * m->r2 - (x + 0.5f - x2) * (x + 0.5f - x2); int a0 = 999, a1 = -1, b0 = 999, b1 = -1; if (d > 0) { d = mx_sqrt(d); a0 = (int)(cy - d); a1 = (int)(cy + d); } if (e > 0) { e = mx_sqrt(e); b0 = (int)(y2 - e); b1 = (int)(y2 + e); }
    const u8 *by = bay[x & 3]; u16 *p = &PXY(s, x, 0); su -= 128; for (int y = 0; y < HH;) { int in2 = y >= b0 && y <= b1, in1 = y >= a0 && y <= a1, e1 = HH; const u16 (*pl)[32] = m->pal[in2 ? 2 : in1];
      if (in2) e1 = b1 + 1; else { if (b0 > y && b0 < e1) e1 = b0; if (in1) { if (a1 + 1 < e1) e1 = a1 + 1; } else if (a0 > y && a0 < e1) e1 = a0; }
      if (e1 > HH) e1 = HH;
      for (; y < e1; y++, p--) { int q = si8[(U + m->P[y]) & 255] * si8[(m->V[y] + Q) & 255]; q = ((q * 75) >> 10) + 16; if (q & ~31) q = q < 0 ? 0 : 31; int h = (su + m->sv[y] + by[y & 3]) >> 4; if (h & ~15) h = h < 0 ? 0 : 15; *p = pl[h][q]; } } }
  arc(s, cx, cy, m->r, 3, 0, 1, 72, H(chq_c[m->th][3])); arc(s, x2, y2, m->r2, 2.4f, 0, 1, 40, H(chq_c[m->th][3])); }

_Static_assert(sizeof(rev_t) <= VMEM, "scratch memory");
_Static_assert(sizeof(lap_t) <= VMEM, "scratch memory");
_Static_assert(sizeof(trk_t) <= VMEM, "scratch memory");
_Static_assert(sizeof(lit_t) <= VMEM, "scratch memory");
_Static_assert(sizeof(rain_t) <= VMEM, "scratch memory");
_Static_assert(sizeof(tun_t) <= VMEM, "scratch memory");
_Static_assert(sizeof(cor_t) <= VMEM, "scratch memory");
_Static_assert(sizeof(twr_t) <= VMEM, "scratch memory");
_Static_assert(sizeof(pit_t) <= VMEM, "scratch memory");
_Static_assert(sizeof(tyr_t) <= VMEM, "scratch memory");
_Static_assert(sizeof(str_t) <= VMEM, "scratch memory");
_Static_assert(sizeof(dyn_t) <= VMEM, "scratch memory");
_Static_assert(sizeof(chq_t) <= VMEM, "scratch memory");
const viz_t viz_race[] = {
  {"Redline", "Motorsport", "", rev_init, rev_step, rev_draw},
  {"Corniche", "Motorsport", "", cor_init, cor_step, cor_draw},
  {"Tunnel Run", "Motorsport", "", tun_init, tun_step, tun_draw},
  {"One Circuit, Two Decks", "Motorsport", "", trk_init, trk_step, trk_draw},
  {"Lights Out", "Motorsport", "", lit_init, lit_step, lit_draw},
  {"Supergraphic", "Motorsport", "", NULL, str_step, str_draw},
  {"Laps", "Motorsport", "", lap_init, lap_step, lap_draw},
  {"Night Stint", "Motorsport", "", rain_init, rain_step, rain_draw},
  {"Tyre Temperature", "Motorsport", "", tyr_init, tyr_step, tyr_draw},
  {"Timing Tower", "Motorsport", "", twr_init, twr_step, twr_draw},
  {"Dyno", "Motorsport", "", dyn_init, dyn_step, dyn_draw},
  {"Pit Wall", "Motorsport", "", pit_init, pit_step, pit_draw},
  {"Chequered", "Motorsport", "", chq_init, chq_step, chq_draw},
  {0} };
