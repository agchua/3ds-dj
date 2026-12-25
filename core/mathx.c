#include "dj.h"
typedef union { f32 f; u32 u; i32 i; } fu;
static f32 g_sin[1025]; static bool ready;
static f32 poly_sin(f32 x) { f32 y = x * 6.283185307f, y2 = y * y; return y * (1 + y2 * (-1.6666654611e-1f + y2 * (8.3321608736e-3f + y2 * -1.9515295891e-4f))); } // |x| <= 1/8 .. 1/4 good
static void tab(void) { for (int i = 0; i <= 1024; i++) { f32 x = i / 1024.0f; if (x > 0.75f) x -= 1; else if (x > 0.25f) x = 0.5f - x; g_sin[i] = poly_sin(x); } ready = true; }
f32 mx_floor(f32 x) { i32 i = (i32)x; f32 r = (f32)i; return r > x ? r - 1 : r; }
f32 mx_sin(f32 t) { if (!ready) tab(); t -= mx_floor(t); f32 p = t * 1024; int i = (int)p; if (i > 1023) i = 1023; f32 f = p - i; return g_sin[i] + (g_sin[i + 1] - g_sin[i]) * f; }
f32 mx_cos(f32 t) { return mx_sin(t + 0.25f); }
f32 mx_exp2(f32 x) { if (x < -126) return 0; if (x > 127) x = 127; f32 fl = mx_floor(x), f = x - fl; fu a; a.i = ((i32)fl + 127) << 23; return a.f * (1 + f * (0.6931472f + f * (0.2402265f + f * (0.0555041f + f * (0.0096181f + f * 0.0013334f))))); }
f32 mx_log2(f32 x) { if (x <= 0) return -126; fu a = { .f = x }; i32 e = ((a.i >> 23) & 255) - 127; a.i = (a.i & 0x7FFFFF) | (127 << 23); f32 m = a.f; if (m > 1.41421356f) { m *= 0.5f; e++; } f32 s = (m - 1) / (m + 1), s2 = s * s; return e + s * (2.8853904f + s2 * (0.9617966f + s2 * (0.5958f + s2 * 0.4121986f))); }
f32 mx_pow(f32 a, f32 b) { return a <= 0 ? 0 : mx_exp2(b * mx_log2(a)); }
f32 mx_sqrt(f32 x) { return x <= 0 ? 0 : __builtin_sqrtf(x); }
f32 mx_atan2(f32 y, f32 x) { f32 ax = x < 0 ? -x : x, ay = y < 0 ? -y : y; if (ax == 0 && ay == 0) return 0; f32 a = ax > ay ? ay / ax : ax / ay, s = a * a, r = ((-0.0464964749f * s + 0.15931422f) * s - 0.327622764f) * s * a + a; r *= 0.15915494f; if (ay > ax) r = 0.25f - r; if (x < 0) r = 0.5f - r; return y < 0 ? -r : r; }
f32 mx_tanh(f32 x) { if (x > 4) return 1; if (x < -4) return -1; f32 a = mx_exp2(x * 2.8853900f); return (a - 1) / (a + 1); }
f32 mx_db(f32 db) { return mx_exp2(db * 0.16609640f); }
f32 mx_note_hz(f32 m) { return 440 * mx_exp2((m - 69) * (1 / 12.0f)); }
u32 mx_rand(u32 *s) { u32 x = *s ? *s : 0x9E3779B9u; x ^= x << 13; x ^= x >> 17; x ^= x << 5; return *s = x; }
f32 mx_randf(u32 *s) { return (i32)mx_rand(s) * (1 / 2147483648.0f); }
int sx_copy(char *d, const char *s, int cap) { int n = 0; if (cap <= 0) return 0; while (s && s[n] && n < cap - 1) { d[n] = s[n]; n++; } d[n] = 0; return n; }
static int low(int c) { return c >= 'A' && c <= 'Z' ? c + 32 : c; }
int sx_cmp_nocase(const char *a, const char *b) { while (*a && low((u8)*a) == low((u8)*b)) a++, b++; return low((u8)*a) - low((u8)*b); }
bool sx_ends(const char *s, const char *x) { int n = 0, m = 0; while (s[n]) n++; while (x[m]) m++; return n >= m && !sx_cmp_nocase(s + n - m, x); }
char *sx_int(char *d, i32 v) { char t[12]; int n = 0; u32 u = v < 0 ? 0u - (u32)v : (u32)v; if (v < 0) *d++ = '-'; do t[n++] = '0' + u % 10; while (u /= 10); while (n) *d++ = t[--n]; *d = 0; return d; }
char *sx_fix(char *d, f32 v, int k) { if (v < 0) { *d++ = '-'; v = -v; } i32 p = 1; for (int i = 0; i < k; i++) p *= 10; u32 u = (u32)(v * p + 0.5f); d = sx_int(d, (i32)(u / p)); if (k) { *d++ = '.'; u %= p; for (int i = k; i--;) { p /= 10; *d++ = '0' + u / p % 10; } *d = 0; } return d; }
static u8 *am; static u32 an, ap;
void arena_init(void *m, u32 n) { am = m; an = n; ap = 0; if (!ready) tab(); }
u32 arena_left(void) { return an - ap; }
void *arena_alloc(u32 n, u32 al) { if (al < 8) al = 8; uintptr_t a = ((uintptr_t)am + ap + al - 1) & ~(uintptr_t)(al - 1); u32 o = (u32)(a - (uintptr_t)am); if (o > an || n > an - o) return NULL; ap = o + n; memset((void *)a, 0, n); return (void *)a; }
