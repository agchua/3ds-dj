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
  if (yb > HH) yb = HH; if (sa > HH) sa = HH;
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
    if (b.x - a.x < 0.005f || b.x < 0 || a.x > W) continue; f32 k = (b.y - a.y) / (b.x - a.x); int i0 = a.x <= 0 ? 0 : (int)(a.x + 0.9999f), i1 = b.x >= W ? W : (int)b.x; f32 y = a.y + (i0 - a.x) * k; for (int j = i0; j <= i1; j++) { o[j] = y; y += k; } }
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
  if (fr < 2 || amp < 0.02f || fx < -400 || fx > 800 || fy < -400 || fy > 700) return; if (amp > 1) amp = 1; tabs(); int cx = (int)fx, cy = (int)fy, r = (int)fr, am = (int)(amp * 256), rr = r * r; u32 tab[34], e = ex(col), inv = (255u << 16) / (u32)(rr + 1); for (int i = 0; i < 34; i++) tab[i] = ((e * (u32)(i > 31 ? 31 : i)) >> 5) & MASK;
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
typedef struct { u16 cv[CV]; f32 rpm, vel, punch, spd, tr[8]; int gear, prev, pal; } rev_t;
static const u8 rev_g[17] = {1,2,3,4,5,6,7,8,6,4,5,6,7,5,3,2,1};
static const u32 rev_c[4][5] = { // needle, figures, low LED, back centre, back edge
  {0xFF3B1F, 0xF4EDE0, 0x2FE07A, 0x2A2B31, 0x08080B}, {0xFFB000, 0xFFE3B0, 0xE8E2D0, 0x33241A, 0x0B0705}, {0x3FE0FF, 0xE6F6FF, 0x5B8CFF, 0x152A3C, 0x03070D}, {0xE8FF3A, 0xEFF5DD, 0x35D0A0, 0x1D3029, 0x040907} };
#define RCX 200.0f
#define RCY 214.0f
static p2 rpt(f32 f, f32 r) { f32 a = 0.514f + f * 0.472f; return (p2){RCX + mx_cos(a) * r, RCY + mx_sin(a) * r}; }
static u16 rcol(int pal, f32 f) { return f < 0.62f ? H(rev_c[pal][2]) : f < 0.82f ? H(0xFFC21A) : H(0xFF2A1A); }
static void rseg(surf_t *s, int i, f32 r0, f32 r1, u16 c, int dx) { p2 a = rpt(i / 56.0f, r0), b = rpt(i / 56.0f, r1), d = rpt((i + 0.76f) / 56.0f, r1), e = rpt((i + 0.76f) / 56.0f, r0); quad(s, a.x + dx, a.y, b.x + dx, b.y, d.x + dx, d.y, e.x + dx, e.y, c); }
static void rev_dial(rev_t *m) { surf_t s = {m->cv, W, HH}; const u32 *k = rev_c[m->pal]; u32 st[3] = {k[3], 0, k[4]}; st[1] = ((k[3] >> 1) & 0x7F7F7F) + ((k[4] >> 1) & 0x7F7F7F);
  for (int x = 0; x < W; x++) for (int y = 0; y < HH; y++) { f32 dx = x - RCX, dy = y - RCY, d = mx_sqrt(dx * dx + dy * dy); int r, g, b; ramp(st, 3, d < 116 ? 1 - d * 0.0035f : (d - 116) * 0.011f, &r, &g, &b); if (d < 116) { r >>= 1; g >>= 1; b >>= 1; } else { int q = ((x + y) >> 2 & 1) ^ ((x - y + 400) >> 3 & 1); r += q * 5; g += q * 5; b += q * 6; } PXY(&s, x, y) = dit(r, g, b, x, y); }
  arc(&s, RCX, RCY, 116, 1.6f, 0.5f, 1, 70, mix(H(k[1]), H(k[4]), 20)); arc(&s, RCX, RCY, 171, 4, 0.514f + 0.83f * 0.472f, 0.986f, 14, H(0xB01810));
  for (int i = 0; i < 56; i++) rseg(&s, i, 178, 198, mix(H(k[4]), rcol(m->pal, i / 56.0f), 6), 0);
  for (int i = 0; i <= 50; i++) { p2 a = rpt(i / 50.0f, i % 5 ? 165 : 158), b = rpt(i / 50.0f, 173); ln(&s, a.x, a.y, b.x, b.y, i % 5 ? 1 : 2.2f, i % 5 ? mix(H(k[1]), H(k[4]), 16) : H(k[1])); }
  for (int i = 0; i <= 10; i++) { char t[4]; sx_int(t, i); p2 a = rpt(i / 10.0f, 144); vtc(&s, a.x, a.y - 6, 13, 1.8f, 0.08f, t, i > 8 ? H(0xFF4A36) : H(k[1])); } }
static void rev_init(vctx *c) { ME(rev_t); tabs(); m->pal = 0; rev_dial(m); m->gear = rev_g[bars(c) & 15]; m->rpm = 0.5f; }
static void rev_step(vctx *c) { ME(rev_t); int b = bars(c), g = rev_g[b & 15], nx = rev_g[(b & 15) + 1]; if ((b >> 5 & 3) != m->pal) { m->pal = b >> 5 & 3; rev_dial(m); }
  if (g != m->gear) { m->prev = m->gear; m->gear = g; m->punch = 1; if (g > m->prev) m->vel = -2.2f; }
  f32 t = c->bar, up = 0.60f + 0.385f * (1 - (1 - t) * (1 - t)), dn = 0.88f - 0.36f * t + 0.16f * mx_exp2(-c->phase * 7), tgt = (nx > g ? up : dn) + 0.025f * c->kick + 0.012f * mx_sin(c->t * 7) * c->mid; if (!c->playing) tgt = tgt * 0.55f - 0.12f;
  m->vel += ((tgt - m->rpm) * 210 - m->vel * 21) * fmn(c->dt, 0.034f); m->rpm = mx_clamp(m->rpm + m->vel * fmn(c->dt, 0.034f), 0.04f, 1); m->punch *= mx_exp2(-c->dt * 6); for (int i = 7; i; i--) m->tr[i] = m->tr[i - 1]; m->tr[0] = m->rpm; m->spd = app(c, m->spd, m->rpm * (38 + 40 * g), 5); }
static void rev_draw(vctx *c, surf_t *s) { ME(rev_t); const u32 *k = rev_c[m->pal]; blit(s, m->cv, vz_px(c, -0.5f)); int d1 = vz_px(c, 0.1f), d2 = vz_px(c, 0.7f), d3 = vz_px(c, 0.4f); u16 ac = H(k[0]), fg = H(k[1]);
  bool sh = m->rpm > 0.93f; bool fl = sh && ((int)(c->phase * 8) & 1); int n = (int)(m->rpm * 56);
  for (int i = 0; i < 56; i++) if (i <= n) { u16 q = sh ? fl ? H(0x7FB8FF) : H(0x1C4CFF) : rcol(m->pal, i / 56.0f); f32 r1 = 198 + (i == n || sh ? 3 : 0) + 4 * c->kick * (i > n - 6); rseg(s, i, 178, r1, i == n ? H(0xFFFFFF) : q, d1); }
  for (int i = 0; i < 80; i++) { f32 f = (i + 0.5f) / 80, q = fab(f - 0.5f) * 2, e = bnd(c, 1 - q); p2 a = rpt(f, 119), b = rpt(f, 121 + 15 * e); ln(s, a.x + d1, a.y, b.x + d1, b.y, 2, mixf(H(k[4]), ac, 0.25f + e * 0.75f)); }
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
  if (lap != m->lap) { for (; m->at < LN - 1;) { m->at++; m->v[m->head][m->at] = m->v[m->head][m->at - 1]; } m->lap = lap; m->head = (m->head + 13) % 14; m->at = -1; memset(m->v[m->head], 0, LN); memset(m->th, 0, LN); memset(m->br, 0, LN); }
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
typedef struct { u16 cv[CV]; p2 a[TN], b[TN], cur[TN]; f32 sx[TN], sy[TN], sb[TN], sp[TN], morph, pulse; u8 ord[TN]; int id; f32 pos[2]; } trk_t;
static const i8 cir[5][14][2] = { {{-44,10},{-40,-14},{-22,-24},{-4,-14},{8,-26},{28,-28},{44,-14},{36,2},{18,0},{10,10},{24,20},{8,28},{-12,18},{-28,26}}, {{-46,22},{-20,25},{10,25},{36,23},{46,10},{34,2},{42,-10},{30,-22},{12,-13},{0,-24},{-16,-20},{-14,-4},{-30,0},{-46,8}}, {{-40,-20},{-20,-28},{0,-21},{20,-28},{42,-20},{46,0},{30,8},{14,-4},{2,4},{10,20},{-8,28},{-24,14},{-40,20},{-48,0}}, {{-30,-28},{-10,-19},{6,-28},{30,-26},{46,-8},{28,-3},{40,12},{34,26},{14,22},{0,10},{-14,24},{-36,26},{-46,8},{-28,-6}}, {{-46,26},{-26,17},{-6,26},{16,18},{40,26},{46,10},{24,4},{6,6},{14,-12},{4,-28},{-10,-24},{-8,-4},{-24,2},{-44,8}} };
static const char *const cir_n[5] = {"CALDERA RING", "NORTH QUAY", "SALTMARSH", "MONTE VESPER", "TWIN PINES"};
static const u32 cir_c[5][4] = { {0x0C2A2C, 0x1E5450, 0xF2E8D0, 0x2B7F78}, {0x141B38, 0x2B3A6C, 0xF0EDE6, 0x4058B0}, {0x2B1A22, 0x5C3340, 0xFFE9D2, 0xA04858}, {0x1D1430, 0x44306C, 0xF4E6FF, 0x7A50B8}, {0x142416, 0x2F5630, 0xF3F0D8, 0x4F8A48} };
static void cir_make(int id, p2 *o) { p2 f[225]; f32 len[225]; const i8 (*k)[2] = cir[id]; for (int i = 0; i <= 224; i++) { int g = (i >> 4) % 14; f32 t = (i & 15) / 16.0f, t2 = t * t, t3 = t2 * t, w0 = -0.5f * t3 + t2 - 0.5f * t, w1 = 1.5f * t3 - 2.5f * t2 + 1, w2 = -1.5f * t3 + 2 * t2 + 0.5f * t, w3 = 0.5f * t3 - 0.5f * t2; const i8 *a = k[(g + 13) % 14], *b = k[g], *d = k[(g + 1) % 14], *e = k[(g + 2) % 14]; f[i] = (p2){a[0] * w0 + b[0] * w1 + d[0] * w2 + e[0] * w3, a[1] * w0 + b[1] * w1 + d[1] * w2 + e[1] * w3}; len[i] = 0; if (i) { f32 dx = f[i].x - f[i - 1].x, dy = f[i].y - f[i - 1].y; len[i] = len[i - 1] + mx_sqrt(dx * dx + dy * dy); } }
  int j = 0; for (int i = 0; i < TN; i++) { f32 l = len[224] * i / TN; while (j < 223 && len[j + 1] < l) j++; f32 t = (l - len[j]) / (len[j + 1] - len[j] + 1e-6f); o[i] = (p2){lrp(f[j].x, f[j + 1].x, t), lrp(f[j].y, f[j + 1].y, t)}; } }
static void cir_map(trk_t *m) { const u32 *k = cir_c[m->id]; f32 q = m->id * 0.37f; f32 *row = m->sx; for (int y = 0; y < HH; y++) (void)row; u16 bg = H(k[0]), li = H(k[1]); // contour map
  for (int x = 0; x < W; x++) { f32 a = mx_sin(x * 0.0031f + q), b = x * 0.0024f, e = mx_sin(x * 0.0062f - q); for (int y = 0; y < HH; y++) { f32 v = 2.6f * mx_sin(a * 0.35f + y * 0.0029f + q) + 1.8f * mx_sin(b - y * 0.0043f + q * 3) + 0.9f * mx_sin(y * 0.0071f + e * 0.3f) + 1.1f * e, f = fra(v * 2.1f), dd = fab(f - 0.5f) * 2; int lv = (int)(mx_floor(v * 2.1f)) & 3; int t = dd > 0.86f ? (int)((dd - 0.86f) * 200) : 0; u16 base = mix(bg, 0, 3 + lv * 2 + (bay[x & 3][y & 3] >> 3)); m->cv[x * HH + HH - 1 - y] = mix(base, li, lv == 0 ? t : t >> 1); } }
  surf_t s = {m->cv, W, HH}; vt(&s, 14, 216, 12, 1.7f, 0.1f, cir_n[m->id], H(k[2])); }
static void trk_init(vctx *c) { ME(trk_t); m->id = (bars(c) >> 4) % 5; cir_make(m->id, m->a); memcpy(m->b, m->a, sizeof m->a); m->morph = 1; cir_map(m); }
static void trk_step(vctx *c) { ME(trk_t); int id = (bars(c) >> 4) % 5; if (id != m->id) { m->id = id; memcpy(m->a, m->cur, sizeof m->a); cir_make(id, m->b); m->morph = 0; cir_map(m); } m->morph = fmn(1, m->morph + c->dt * 0.55f); f32 q = smo(m->morph), an = c->t * 0.011f + 0.02f * mx_sin(c->t * 0.05f), ca = mx_cos(an), sa = mx_sin(an); m->pulse = c->kick; f32 y0 = 1e9f, y1 = -1e9f, xm = 0; for (int i = 0; i < TN; i++) { f32 X = m->cur[i].x * ca - m->cur[i].y * sa, Y = m->cur[i].x * sa + m->cur[i].y * ca; y0 = fmn(y0, Y); y1 = fmx(y1, Y); xm = fmx(xm, fab(X)); } f32 yc = (y0 + y1) * 0.5f, sc = fmn(3.7f, fmn(172 / (xm + 1), 150 / ((y1 - y0) * 0.63f + 1)));
  for (int i = 0; i < TN; i++) { m->cur[i] = (p2){lrp(m->a[i].x, m->b[i].x, q), lrp(m->a[i].y, m->b[i].y, q)}; f32 X = m->cur[i].x * ca - m->cur[i].y * sa, Y = m->cur[i].x * sa + m->cur[i].y * ca, p, f = i / (f32)TN; Y -= yc; p = 1 / (1 - Y * 0.0045f); f32 h = 14 + 7 * mx_sin(f * 2 + 0.1f) + 5 * mx_sin(f * 3 + 0.4f), e = bnd(c, fab(f - 0.5f) * 2); h += e * 24; m->sp[i] = p; m->sx[i] = 200 + X * sc * p; f32 g = 126 + Y * sc * 0.63f * p; m->sb[i] = g + 12; m->sy[i] = g - h * p; }
  int cnt[65] = {0}; u8 key[TN]; for (int i = 0; i < TN; i++) { key[i] = (u8)mx_iclamp((int)((m->sb[i] + m->sb[(i + 1) % TN]) * 0.13f), 0, 63); cnt[key[i] + 1]++; } for (int i = 0; i < 64; i++) cnt[i + 1] += cnt[i]; for (int i = 0; i < TN; i++) m->ord[cnt[key[i]]++] = (u8)i;
  for (int d = 0; d < 2; d++) { const deck_view *v = &c->v->d[d]; f32 b = v->loaded ? v->beat : c->beat * (d ? 0.94f : 1) + d * 2; m->pos[d] = fra(b * (1 / 32.0f) + 64); } }
static p2 trk_at(const trk_t *m, f32 f, f32 side, f32 *pp, p2 *dir) { f = fra(f) * TN; int i = (int)f; if (i >= TN) i = 0; int j = (i + 1) % TN; f32 t = f - i, dx = m->sx[j] - m->sx[i], dy = m->sy[j] - m->sy[i], l = dx * dx + dy * dy; l = l > 0.01f ? 1 / mx_sqrt(l) : 0; dx *= l; dy *= l; f32 p = lrp(m->sp[i], m->sp[j], t); if (pp) *pp = p; if (dir) *dir = (p2){dx, dy}; return (p2){lrp(m->sx[i], m->sx[j], t) - dy * side * p, lrp(m->sy[i], m->sy[j], t) + dx * side * p}; }
static void trk_draw(vctx *c, surf_t *s) { ME(trk_t); const u32 *k = cir_c[m->id]; static const u32 cc[2] = {0xFF6A1F, 0x3FD2FF}; blit(s, m->cv, vz_px(c, -0.8f)); u16 bone = H(k[2]), wl = H(k[3]), bg = H(k[0]);
  for (int o = 0; o < TN; o++) { int i = m->ord[o], j = (i + 1) % TN; f32 p = m->sp[i], dx0 = (f32)vz_px(c, (p - 0.95f) * 3); f32 x0 = m->sx[i] + dx0, x1 = m->sx[j] + dx0, y0 = m->sy[i], y1 = m->sy[j], e = bnd(c, fab(i / (f32)TN - 0.5f) * 2); 
    f32 sh = x1 > x0 ? 0.42f : 0.2f; if (fab(x1 - x0) > 0.05f) quad(s, x0, y0, x1, y1, x1, m->sb[j], x0, m->sb[i], mixf(mix(bg, 0, 10), wl, sh + 0.75f * e)); 
    f32 dx = x1 - x0, dy = y1 - y0, l = dx * dx + dy * dy; if (l < 0.02f) continue; l = 4.1f * p / mx_sqrt(l); f32 nx = -dy * l, ny = dx * l; tw(s, x0, y0, x1, y1, 8.2f * p, 8.2f * p, 0.25f, H(0x1C1D22)); bool kb = ((i & 1) && (i % 16 < 5)); u16 ed = kb ? H(0xE03A28) : bone; tw(s, x0 + nx, y0 + ny, x1 + nx, y1 + ny, 1.7f, 1.7f, 1, ed); tw(s, x0 - nx, y0 - ny, x1 - nx, y1 - ny, 1.7f, 1.7f, 1, ed); }
  { p2 d; f32 p; p2 a = trk_at(m, 0.001f, 0, &p, &d); int q = vz_px(c, 0.4f); for (int i = -2; i < 2; i++) ln(s, a.x + q - d.y * (i + 0.05f) * 2 * p, a.y + d.x * i * 2 * p, a.x + q - d.y * (i + 0.95f) * 2 * p, a.y + d.x * (i + 1) * 2 * p, 3.5f, i & 1 ? H(0xFFFFFF) : 0); }
  for (int d = 0; d < 2; d++) { f32 pw = c->v->d[d].loaded ? 0.45f + 0.55f * c->v->d[d].level : 0.7f; u16 cl = H(cc[d]); f32 sd = d ? 1.9f : -1.9f, p = 1; p2 q = {0, 0}, dir = {1, 0}; for (int i = 26; i >= 0; i--) { p2 r = trk_at(m, m->pos[d] - i * 0.0042f, sd, &p, &dir); f32 dx = (f32)vz_px(c, (p - 0.95f) * 3); r.x += dx; if (i < 26) tw(s, q.x, q.y, r.x, r.y, 3 * p, 3 * p, 0.5f, mixf(H(0x1C1D22), i < 5 ? mix(cl, 0xFFFF, 14 - i * 2) : cl, (1 - i / 27.0f) * (0.6f + 0.4f * pw))); q = r; }
    glow(s, q.x, q.y, (15 + 15 * c->kick * pw) * p, cl, 0.55f + 0.4f * c->kick); f32 nx = -dir.y * 2.6f * p, ny = dir.x * 2.6f * p, fx = dir.x * 7 * p, fy = dir.y * 7 * p; p2 bd[5] = {{q.x + fx, q.y + fy}, {q.x + nx, q.y + ny}, {q.x + nx - fx * 0.7f, q.y + ny - fy * 0.7f}, {q.x - nx - fx * 0.7f, q.y - ny - fy * 0.7f}, {q.x - nx, q.y - ny}}; poly(s, bd, 5, H(0xFFFFFF)); poly(s, (p2[3]){{q.x + fx * 0.6f, q.y + fy * 0.6f}, {q.x + nx * 0.5f - fx * 0.5f, q.y + ny * 0.5f - fy * 0.5f}, {q.x - nx * 0.5f - fx * 0.5f, q.y - ny * 0.5f - fy * 0.5f}}, 3, cl); }
  int dx = vz_px(c, 0.3f); f32 gap = m->pos[0] - m->pos[1]; gap -= mx_floor(gap + 0.5f); int ld = gap >= 0 ? 0 : 1; char t[16]; for (int i = 0; i < 2; i++) { int d = i ? !ld : ld; f32 y = 12 + i * 16; box(s, 330 + dx, y, 3, 10, 1, H(cc[d])); vt(s, 340 + dx, y, 10, 1.5f, 0.1f, d ? "B" : "A", bone); if (i) { t[0] = '+'; sx_fix(t + 1, fab(gap) * 32, 1); vtr(s, 388 + dx, y, 10, 1.4f, 0.1f, t, bone); } else vtr(s, 388 + dx, y, 10, 1.4f, 0.1f, "P1", bone); } }

// ================================================================ 4. Lights out
typedef struct { u16 bg[CV], off[CV], on[CV]; f32 b0, dist, quiet, k, cy, fl; int n; } lit_t;
#define LHZ 172
static void gantry(surf_t *s, f32 k, int dx, int lit) { // k = size, 1 = standing at the line
#define GX(x) (200 + ((x) - 200) * k + dx)
#define GY(y) (LHZ + ((y) - LHZ) * k)
  u16 st = H(0x15161C), hi = H(0x3A3B48), bk = H(0x07070A); f32 w = 2.2f * k; ln(s, GX(-60), GY(16), GX(460), GY(16), w, hi); ln(s, GX(-60), GY(33), GX(460), GY(33), w, hi); for (int i = 0; i < 26; i++) { f32 x = -60 + i * 20.0f; ln(s, GX(x), GY(i & 1 ? 16 : 33), GX(x + 20), GY(i & 1 ? 33 : 16), w * 0.7f, H(0x272833)); }
  for (int i = 0; i < 5; i++) { f32 x = 48 + i * 76.0f; box(s, GX(x - 5), GY(30), 10 * k, 12 * k, 0, st); f32 a = GX(x - 30), b = GY(38), e = GX(x + 30), f = GY(142), r = 7 * k; p2 p[8] = {{a + r, b}, {e - r, b}, {e, b + r}, {e, f - r}, {e - r, f}, {a + r, f}, {a, f - r}, {a, b + r}}; poly(s, p, 8, hi); for (int j = 0; j < 8; j++) { p[j].x = GX(x) + (p[j].x - GX(x)) * 0.94f; p[j].y = GY(90) + (p[j].y - GY(90)) * 0.965f; } poly(s, p, 8, bk);
    for (int j = 0; j < 2; j++) { f32 y = 65 + j * 50.0f; ell(s, GX(x), GY(y), 23 * k, 23 * k, H(0x1D1D25)); if (i < lit) { ell(s, GX(x), GY(y), 21 * k, 21 * k, H(0xE01010)); ell(s, GX(x), GY(y), 16 * k, 16 * k, H(0xFF3A22)); ell(s, GX(x), GY(y), 9 * k, 9 * k, H(0xFF9070)); } else { ell(s, GX(x), GY(y), 21 * k, 21 * k, H(0x240709)); ell(s, GX(x), GY(y) + 2 * k, 17 * k, 17 * k, H(0x1A0507)); if (k > 0.4f) arc(s, GX(x), GY(y), 16 * k, 1.6f * k, 0.6f, 0.78f, 7, H(0x5A2A30)); } } } }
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
    if (cy < 9) for (int i = 0; i < 7; i++) { f32 z = 0.55f + i * 0.42f + cy * cy * (0.05f + 0.012f * i), a = 1 / z, x = 200 + (i & 1 ? 34 : -34) * a, y = LHZ + 24 * a; int dx = vz_px(c, 0.7f - z * 0.25f); f32 q = 15 * a; if (z > 7) continue; box(s, x - q * 1.2f + dx, y - q * 0.75f, q * 2.4f, q * 0.75f, 0, H(0x0A0A10)); for (int j = -1; j <= 1; j += 2) { glow(s, x + j * q + dx, y - q * 0.45f, 8 + 22 * a * (0.7f + 0.5f * c->kick), H(0xFF1C10), 0.9f); box(s, x + j * q - q * 0.24f + dx, y - q * 0.55f, q * 0.48f, q * 0.22f, 0, H(0xFFB0A0)); } }
    if (m->k > 0.02f && m->k < 12) gantry(s, m->k, gd, 0); }
  if (m->fl > 0.05f) for (int i = 0; i < 44; i++) { f32 a = hf((u32)i * 7 + 3), r0 = 40 + 160 * hf((u32)i * 13) + 160 * (1 - m->fl), r1 = r0 + 40 + 90 * m->fl, x = mx_cos(a), y = mx_sin(a); tw(s, 200 + x * r0, LHZ + y * r0, 200 + x * r1, LHZ + y * r1, 0.5f, 2.6f * m->fl, 0, H(0xFFF2E0)); } }

// ================================================================ 5. Night stint: rain on the screen, wiper on the bar
#define ND 190
typedef struct { u16 cv[CV]; struct { f32 x, y, r, v; } d[ND]; f32 dist, bend, flash, wip, lastw; int nx; f32 gap[2]; } rain_t;
static void rain_init(vctx *c) { ME(rain_t); tabs(); static const u32 sk[4] = {0x020409, 0x050B18, 0x0C1A30, 0x1C2C40}, rd[4] = {0x141C28, 0x0C121C, 0x070A12, 0x04060A}; vgrad(m->cv, 0, 118, sk, 4); vgrad(m->cv, 118, HH, rd, 4); surf_t s = {m->cv, W, HH};
  for (int x = 0; x < W; x++) { int h = (int)(9 + 7 * mx_sin(x * 0.0041f) + 5 * mx_sin(x * 0.017f) + 2 * hf((u32)x / 3)); g_vline(&s, x, 118 - h, 118, H(0x05080F)); }
  for (int x = 0; x < W; x++) for (int y = 119; y < HH; y++) { f32 v = (y - 118) / 122.0f, u = (x - 200) / (30 + 230 * v), q = 1 - u * u; if (q <= 0) continue; f32 l = q * q * (0.25f + 0.75f * v) * (1.15f - v * 0.7f) * (0.72f + 0.28f * hf((u32)(y / 2 * 911 + x / 9))); int k = (int)(l * 17 + bay[x & 3][y & 3] * 0.05f); u16 *p = &PXY(&s, x, y); *p = add(*p, ((ex(H(0xFFF0C8)) * (u32)k) >> 5) & MASK); }
  for (int i = 0; i < ND; i++) { m->d[i].x = hf((u32)i) * W; m->d[i].y = hf((u32)i * 3 + 1) * HH; m->d[i].r = 1 + 2.6f * hf((u32)i * 5) * hf((u32)i * 9); m->d[i].v = 0; } m->gap[0] = 5; m->gap[1] = 7; }
static void rain_step(vctx *c) { ME(rain_t); m->dist += c->dt * (1.5f + 1.4f * c->energy); m->bend = app(c, m->bend, mx_sin(c->beat * (1 / 64.0f)) * 26 + 14 * mx_sin(c->beat * (1 / 23.0f)) + (c->playing ? (c->band[14] - c->band[8]) * 30 : 0), 1.5f); m->flash *= mx_exp2(-c->dt * 5); if (c->on_bar && (hsh((u32)bars(c)) & 7) == 3) m->flash = 1;
  f32 q = fra(c->beat * 0.125f) * 8, a; q = q < 4 ? q : q; a = q < 1.5f ? smo(q / 1.5f) : q < 3 ? 1 - smo((q - 1.5f) / 1.5f) : 0; m->lastw = m->wip; m->wip = a; f32 lo = fmn(m->lastw, a), hi = fmx(m->lastw, a);
  for (int i = 0; i < ND; i++) { f32 X = m->d[i].x - 200, Y = 300 - m->d[i].y, w = 0.5f - mx_atan2(Y, X) * 2; w = 0.5f + (w - 0.5f + 0.0f); f32 f = (0.5f - mx_atan2(Y, X) * 1.0f - 0.10f) / 0.30f; (void)w; if (hi - lo > 1e-4f && f > lo - 0.02f && f < hi + 0.02f) m->d[i].r = 0;
    if (m->d[i].r > 0) { if (m->d[i].r > 2.5f && c->kick > 0.8f) m->d[i].v = 60 * m->d[i].r; m->d[i].v *= mx_exp2(-c->dt * 3); m->d[i].y += m->d[i].v * c->dt; if (m->d[i].y > HH + 4) m->d[i].r = 0; } }
  int nw = 1 + (int)(c->high * 4 + c->level * 2); while (nw--) { int i = m->nx; m->nx = (i + 1) % ND; if (m->d[i].r > 0 && (mx_rand(&c->rng) & 3)) continue; m->d[i].x = (f32)(mx_rand(&c->rng) % W); m->d[i].y = (f32)(mx_rand(&c->rng) % HH); f32 z = fab(mx_randf(&c->rng)); m->d[i].r = 0.9f + 2.8f * z * z; m->d[i].v = 0; }
  for (int d = 0; d < 2; d++) m->gap[d] = app(c, m->gap[d], (d ? 7.5f : 4.2f) + 1.6f * mx_sin(c->beat * (d ? 0.021f : 0.033f) + d * 0.4f) - 1.5f * c->v->d[d].level * (c->v->d[d].loaded ? 1 : 0), 1); }
static void rain_draw(vctx *c, surf_t *s) { ME(rain_t); blit(s, m->cv, vz_px(c, -1)); 
#define RX(z, x) (200 + (x) / (z) + m->bend * (1 - 1 / ((z) * 0.35f + 1)) * 3.2f)
  if (m->flash > 0.05f) glow(s, 120, 40, 190, H(0x8AA8E8), m->flash * 0.8f);
  for (int i = 15; i >= 0; i--) { f32 z = (i + 1 - fra(m->dist)) * 0.55f + 0.16f, a = 1 / z, z2 = z + 0.2f, b = 1 / z2; int dx = vz_px(c, 1 - z * 0.25f), id = (int)mx_floor(m->dist) + i; f32 fd = mx_clamp(1.1f - z * 0.11f, 0, 1); quad(s, RX(z2, -1.6f) + dx, 118 + 44 * b, RX(z2, 1.6f) + dx, 118 + 44 * b, RX(z, 1.6f) + dx, 118 + 44 * a, RX(z, -1.6f) + dx, 118 + 44 * a, mixf(H(0x0C121C), H(0xD8D4C0), fd * 0.8f));
    for (int sd = -1; sd <= 1; sd += 2) { f32 px = RX(z, sd * 74) + dx, e = c->band[(id * 7 + (sd > 0) * 3) & 31]; if (px < -60 || px > 460) continue; int k = (id * 3 + (sd > 0)) % 5; u16 q = k == 0 ? H(0x38C8D8) : k == 1 ? H(0xFF6A3A) : k == 2 ? H(0xFFE0A8) : H(0xFFA838); f32 r = 3 + 11 * a; if (r > 34) r = 34; f32 hh = 118 - (30 + 14 * (id & 1)) * a, g = fd * (0.30f + 0.45f * e); glow(s, px, hh, r * 1.7f, q, g); 
      u16 rim = q; u32 fl = ((ex(rim) * (u32)(g * 15)) >> 5) & MASK; int ir = (int)r; for (int X = (int)px - ir; X <= (int)px + ir; X++) if ((unsigned)X < W) { int o = (int)mx_sqrt((f32)(ir * ir - (X - (int)px) * (X - (int)px))); int y0 = mx_iclamp((int)hh - o, 0, HH - 1), y1 = mx_iclamp((int)hh + o, 0, HH); u16 *p = &PXY(s, X, y0); for (int y = y0; y < y1; y++, p--) *p = add(*p, fl); }
      box(s, px - 1.2f * a, 118 + 6 * a, 2.4f * a, 13 * a, 0, mixf(H(0x141C28), H(0xFFFFFF), fd * 0.8f)); box(s, px - 1.2f * a, 118 + 9 * a, 2.4f * a, 4 * a, 0, mixf(H(0x141C28), H(0xFF3020), fd)); } }
  for (int d = 1; d >= 0; d--) { f32 z = m->gap[d] * 0.42f, a = 1 / z, x = RX(z, (d ? 26 : -20) + 5 * mx_sin(c->beat * 0.04f + d)), y = 118 + 40 * a; int dx = vz_px(c, 0.8f - z * 0.25f); f32 lv = 0.6f + 0.4f * c->kick; box(s, x - 24 * a + dx, y - 21 * a, 48 * a, 21 * a, 0, H(0x06080D)); box(s, x - 17 * a + dx, y - 32 * a, 34 * a, 12 * a, 0, H(0x0A0E16));
    for (int j = -1; j <= 1; j += 2) { f32 lx = x + j * 18 * a + dx; u16 rd = H(0xFF2018); glow(s, lx, y - 13 * a, 34 * a * lv + 6, rd, 0.9f); box(s, lx - 5 * a, y - 15 * a, 10 * a, 4 * a, 0, H(0xFFC0A8)); for (int X = (int)(lx - 7 * a); X <= (int)(lx + 7 * a); X++) if ((unsigned)X < W) { int y0 = mx_iclamp((int)y + 2, 0, HH), y1 = mx_iclamp((int)(y + 62 * a), 0, HH); u16 *p = s->px + X * HH + HH - 1 - y0; for (int yy = y0; yy < y1; yy++, p--) { int k = (int)(((y1 - yy) * 15) / (y1 - y0 + 1) * (0.4f + 0.6f * hf((u32)(yy / 2 * 31 + X / 4 + (int)(c->beat * 6) * 7)))); *p = add(*p, ((ex(rd) * (u32)k) >> 5) & MASK); } } } }
  for (int i = 0; i < 46; i++) { f32 t = fra(hf((u32)i * 3) + c->t * (1.3f + hf((u32)i * 11))), an = hf((u32)i * 17), z = 1.15f - t, r = 24 / z, r2 = 24 / (z + 0.05f); if (r > 330) r = 330; f32 X = mx_cos(an), Y = mx_sin(an) * 0.8f; ln(s, 200 + m->bend + X * r2, 112 + Y * r2, 200 + m->bend + X * r, 112 + Y * r, 0.7f + t * 0.5f, mixf(H(0x16243A), H(0xB8CCE0), t * (0.35f + 0.5f * c->high))); }
  int gl = vz_px(c, 1); for (int i = 0; i < ND; i++) { f32 r = m->d[i].r; if (r <= 0) continue; f32 x = m->d[i].x + gl, y = m->d[i].y; int sx = mx_iclamp((int)(x + (x - 200) * 0.05f), 0, W - 1), sy = mx_iclamp((int)(236 - y), 0, HH - 1); u16 un = PXY(s, sx, sy); if (r > 1.6f) { if (m->d[i].v > 8) tw(s, x, y - m->d[i].v * 0.16f, x, y, 0.8f, r * 1.6f, 0, mix(un, H(0x9FB4C8), 10)); ell(s, x, y, r, r * 1.12f, mix(un, H(0x02040A), 12)); ell(s, x, y + r * 0.35f, r * 0.72f, r * 0.55f, mix(un, H(0xC8DCF0), 14)); ell(s, x - r * 0.3f, y - r * 0.4f, 0.7f, 0.7f, H(0xFFFFFF)); } else ell(s, x, y, r, r, mix(un, H(0xB8CCE0), 14)); }
  if (m->wip > 0.003f || c->beat < 0) { f32 an = 0.5f + 0.10f + m->wip * 0.30f; f32 X = mx_cos(an), Y = mx_sin(an); tw(s, 200 + gl + X * 40, 300 + Y * 40, 200 + gl + X * 292, 300 + Y * 292, 9, 5, 0, H(0x020305)); tw(s, 197 + gl + X * 40, 300 + Y * 40, 197 + gl + X * 292, 300 + Y * 292, 1.5f, 1, 0, H(0x3A4658)); }
  for (int x = 0; x < W; x++) { f32 u = (x - 200) / 200.0f; g_vline(s, x, 229 + (int)(9 * u * u), HH - 1, H(0x020306)); } }

// ================================================================ 6. Tunnel run
#define TLW 262
#define TLH 280
typedef struct { u16 lut[TLW * TLH]; u16 col[8][256]; i16 bend[256]; f32 tr, cur, cur2, ex, glowv; } tun_t;
static const u32 tun_c[4][4] = { {0xFFA63A, 0x6B3A1E, 0x2A1712, 0xFFF0C8}, {0x3CF0E0, 0x1B4A5C, 0x0C1C28, 0xE8FFFF}, {0xFF4E8A, 0x5A1E58, 0x1C0E2C, 0xFFE0F0}, {0xDDF25A, 0x2F5038, 0x0F1E1A, 0xFAFFE0} }; // lamp, wall, road, strip
static void tun_init(vctx *c) { ME(tun_t); tabs(); (void)c; for (int x = 0; x < TLW; x++) for (int y = 0; y < TLH; y++) { f32 X = (x + 0.5f) / 172, Y = (y - 140 + 0.5f) / 112, r, X2 = X * X, Y2 = Y * Y; int q = 1; f32 fl = Y > 0 ? Y / 0.62f : 0, w = mx_sqrt(mx_sqrt(X2 * X2 + Y2 * Y2)); if (Y <= 0) w = mx_sqrt(mx_sqrt(X2 * X2 * 1.05f + Y2 * Y2 * 1.25f)); r = fl > w ? fl : w; f32 px = X / (r + 1e-4f), py = Y / (r + 1e-4f);
    if (fl > w) q = px < 0.022f ? 5 : px > 0.80f && px < 0.835f ? 5 : px > 0.93f ? 6 : 0; else if (py > 0.36f) q = 6; else if (py > 0.02f && py < 0.075f) q = 2; else if (py < -0.62f) q = px > 0.40f && px < 0.60f ? 4 : 3; else q = 1; int ri = (int)(r * 170); m->lut[x * TLH + y] = (u16)(mx_iclamp(ri, 0, 255) | q << 8); } }
static void tun_step(vctx *c) { ME(tun_t); m->tr = fra(c->beat * (1 / 64.0f)) * 128; int bk = bars(c); const u32 *k = tun_c[bk >> 4 & 3]; f32 out = (bk & 15) == 15 ? c->bar : 0, in = (bk & 15) == 0 ? 1 - smo(c->bar * 3) : 0; m->ex = out * out; 
  f32 mel = 0, ws = 0.05f; for (int i = 6; i < 22; i++) { mel += c->band[i] * (i - 14); ws += c->band[i]; } m->cur = app(c, m->cur, mx_sin(c->beat * (1 / 37.0f)) * 1.1f + mel / ws * (c->playing ? 0.35f : 0), 1.2f); m->cur2 = app(c, m->cur2, m->cur, 0.8f); m->glowv = 0.55f + 0.25f * c->bass + 0.35f * c->kick;
  static const f32 amb[7] = {0.25f, 0.42f, 1, 0.30f, 0.12f, 0.75f, 0.6f};
  for (int i = 0; i < 256; i++) { f32 z = 74.0f / (i + 1.5f), v = z + m->tr, f = fra(v), fog = 1 / (1 + z * z * 0.028f), d = fab(f - 0.5f) * 2; m->bend[i] = (i16)mx_clamp(m->cur * z * z * 0.42f + (m->cur2 - m->cur) * z * 3, -230, 230); int id = (int)mx_floor(v); f32 e = c->band[(id * 5) & 31];
    f32 lamp = d < 0.42f ? 1 : 0, wash = (1 - d) * (1 - d) * (0.45f + 0.55f * e) * m->glowv * 1.3f; f32 ds = i < 14 ? 1 : 0; int ea = (int)(m->ex * 240); f32 day = in > 0 ? in : 0; if (ea && i < ea) day = fmx(day, 1 - (f32)i / ea * 0.55f); if (ds > 0 && m->ex > 0) day = 1;
    for (int q = 0; q < 7; q++) { u32 base = q == 0 || q == 5 ? k[2] : k[1]; f32 a = amb[q], w = wash; u16 o; if (q == 4) o = lamp > 0 ? mixf(H(k[0]), H(0xFFFFFF), 0.35f + 0.5f * e * m->glowv) : mix(0, H(k[2]), 16); else if (q == 2) o = mixf(H(k[0]), H(k[3]), 0.4f + 0.6f * c->kick * (f < 0.5f ? 1 : 0.3f)); else { if (q == 1 && fra(v * 4) < 0.07f) a *= 0.55f; o = mixf(0, H(base), a + 0.5f * w); o = mixf(o, H(k[0]), w * (q == 0 ? 0.5f : q == 3 ? 0.55f : 0.62f)); if (q == 5) o = f < 0.55f ? mixf(o, H(k[3]), 0.65f) : o; if (q == 6) o = fra(v * 2) < 0.5f ? mixf(o, H(k[3]), 0.4f) : mixf(o, 0, 0.4f); }
      o = mixf(mixf(H(k[2]), H(k[0]), 0.22f + 0.2f * c->energy), o, fog * 1.15f); if (day > 0) o = mixf(o, H(0xFFFAEE), day); m->col[q][i] = o; } } }
static void tun_draw(vctx *c, surf_t *s) { ME(tun_t); int off = (int)(m->cur * 9); u16 *d = s->px; i16 bd[256]; for (int i = 0; i < 256; i++) bd[i] = (i16)(m->bend[i] + off + (c->depth > 0 ? vz_px(c, i < 60 ? -0.9f : (i - 100) * 0.007f) : 0));
  for (int x = 0; x < W; x++) { for (int y = HH - 1; y >= 0; y--) { int X = x - 200, yy = y + 22, a = X < 0 ? -X : X; int ri = m->lut[a * TLH + yy] & 255; a = X - bd[ri]; if (a < 0) a = -a; if (a >= TLW) a = TLW - 1; ri = m->lut[a * TLH + yy] & 255; a = X - bd[ri]; if (a < 0) a = -a; if (a >= TLW) a = TLW - 1; u16 v = m->lut[a * TLH + yy]; *d++ = m->col[v >> 8][v & 255]; } }
  { const u32 *k = tun_c[bars(c) >> 4 & 3]; f32 z = 0.98f, bx = 200 + bd[80] + 16 * mx_sin(c->beat * 0.031f) + vz_px(c, 0.7f), y = 194 + 1.5f * mx_sin(c->beat * 0.5f), a = 1 / z; u16 bl0 = H(0x07070B), bd2 = mixf(H(0x14141C), H(k[0]), 0.10f + 0.25f * (1 - fab(fra(m->tr) - 0.5f) * 2)); // car ahead, seen from behind
    for (int j = -1; j <= 1; j += 2) box(s, bx + j * 25 * a - 6, y - 10, 12, 13, 0, bl0); ell(s, bx, y + 3, 38, 3, bl0); p2 b0[6] = {{bx - 32, y - 12}, {bx - 27, y - 18}, {bx + 27, y - 18}, {bx + 32, y - 12}, {bx + 30, y - 2}, {bx - 30, y - 2}}; poly(s, b0, 6, bd2); quad(s, bx - 13, y - 28, bx + 13, y - 28, bx + 21, y - 17, bx - 21, y - 17, bl0); quad(s, bx - 10, y - 26, bx + 10, y - 26, bx + 14, y - 19, bx - 14, y - 19, mixf(bl0, H(k[0]), 0.35f)); box(s, bx - 35, y - 27, 70, 3, 0, bl0); box(s, bx - 35, y - 28, 2.5f, 10, 0, bl0); box(s, bx + 32.5f, y - 28, 2.5f, 10, 0, bl0);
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
static void cor_draw(vctx *c, surf_t *s) { ME(cor_t); const u16 *k = m->pal; const u16 cream = H(0xF3E7CC); int far = vz_px(c, -1), mid = vz_px(c, -0.7f); f32 sx = 262 - m->head * 0.05f, sy = 66; while (sx < 20) sx += 460; sx += far; f32 sr = 27 + 3 * c->kick;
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
  for (int i = 0; i < 26; i++) { f32 yy = CHZ + 3 + hf((u32)i * 3) * 34, x = 392 - hf((u32)i * 7) * 150 * (1 - (yy - CHZ) * 0.012f), w = 5 + 26 * bnd(c, i / 26.0f); int y = (int)yy; if (y > 207 || (int)(x * 256) - m->cx[y] < m->hw[y] * 5 / 4 + 900) continue; for (int X = (int)(x - w * 0.5f); X < x + w * 0.5f; X++) if (X < W - 8 && X >= 8) PXY(s, X, y) = k[8]; }
  { f32 x = 200 + m->lat * 34 + vz_px(c, 0.6f), y = 192 + 1.2f * mx_sin(c->beat * 0.5f) - 1.2f * c->kick, ro = m->crv * 2.2f; u16 ink = k[14], bod = k[13]; ell(s, x, y + 9, 47, 4, mix(k[11], ink, 20)); // cigar shaped racer from behind
    ln(s, x - 34, y - 4, x + 34, y - 4, 2.2f, ink); ln(s, x - 32, y + 2, x + 32, y - 8, 1.6f, ink); ln(s, x - 32, y - 8, x + 32, y + 2, 1.6f, ink);
    for (int j = -1; j <= 1; j += 2) { box(s, x + j * 27 - 4, y - 21, 8, 15, 0, mix(ink, k[12], 6)); f32 wx = x + j * 36; p2 w8[8] = {{wx - 9, y - 15}, {wx - 6, y - 19}, {wx + 6, y - 19}, {wx + 9, y - 15}, {wx + 9, y + 6}, {wx + 6, y + 10}, {wx - 6, y + 10}, {wx - 9, y + 6}}; poly(s, w8, 8, ink); box(s, wx - 5.5f, y - 16, 2, 23, 0, mix(ink, kw, 6)); }
    ell(s, x + ro, y - 21, 6.5f, 7.5f, kw); ell(s, x + ro, y - 18, 6.6f, 3.2f, ink); ell(s, x, y - 7, 15, 12, bod); ell(s, x, y - 5, 10.5f, 8.2f, mix(bod, ink, 12)); ell(s, x, y - 14.5f, 10, 3, mix(bod, kw, 8)); for (int j = -1; j <= 1; j += 2) { ell(s, x + j * 5, y - 2, 2.8f, 2.8f, ink); if (c->kick > 0.5f) ell(s, x + j * 5, y - 2, 1.8f, 1.8f, H(0xFFB040)); } ell(s, x, y - 8, 4.2f, 4.2f, kw); }
  g_rect(s, 0, 208, W, 32, cream); g_rect(s, 0, 0, W, 8, cream); g_rect(s, 0, 0, 8, HH, cream); g_rect(s, W - 8, 0, 8, HH, cream); vt(s, 10, 215, 16, 3.1f, 0, "CORNICHE", H(0x2A1A28)); char t[20] = "ROUND "; pad(t + 6, bars(c) / 8 % 24 + 1, 2); vtr(s, 390, 215, 16, 3.1f, 0, t, kr);
  for (int i = 0; i < 4; i++) box(s, 166 + i * 18.0f, 220, 12, 6, 4, i == ((int)c->beat & 3) ? kr : mix(cream, H(0x2A1A28), 7)); }
const viz_t viz_race[] = {
  {"Redline", "Motorsport", "", rev_init, rev_step, rev_draw}, {"Laps", "Motorsport", "", lap_init, lap_step, lap_draw}, {"One Circuit, Two Decks", "Motorsport", "", trk_init, trk_step, trk_draw}, {"Lights Out", "Motorsport", "", lit_init, lit_step, lit_draw}, 
  {"Night Stint", "Motorsport", "", rain_init, rain_step, rain_draw}, {"Tunnel Run", "Motorsport", "", tun_init, tun_step, tun_draw}, {"Corniche", "Motorsport", "", cor_init, cor_step, cor_draw}, {0} };
