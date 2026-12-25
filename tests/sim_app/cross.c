// The same C code runs natively and in the interpreter (compiled for ARM and for Thumb); both must agree.
typedef unsigned u32; typedef unsigned long long u64; typedef int s32; typedef long long s64; typedef unsigned char u8; typedef short s16;
#ifndef FN
#define FN cross
#endif
static u32 rnd(u32 *s) { *s ^= *s << 13; *s ^= *s >> 17; *s ^= *s << 5; return *s; }
static u32 mix(u32 h, u32 v) { h ^= v; h *= 0x01000193u; return h ^ h >> 15; }
static u32 fb(float f) { union { float f; u32 u; } x; x.f = f; return x.u; }
static u32 db(double f) { union { double f; u64 u; } x; x.f = f; return (u32)x.u ^ (u32)(x.u >> 32); }
void FN(u32 *o) {
  u32 s = 12345, h = 0; static u8 buf[512]; static s16 w[256]; static float f[256];
  for (int i = 0; i < 2000; i++) { u32 a = rnd(&s), b = rnd(&s) >> (a & 31); h = mix(h, a / (b | 1)); h = mix(h, a % (b | 1)); h = mix(h, (u32)((s32)a / (s32)(b | 1))); } o[0] = h; h = 0; // division from libgcc
  for (int i = 0; i < 1000; i++) { u64 a = (u64)rnd(&s) << 32 | rnd(&s), b = (u64)rnd(&s) << 32 | rnd(&s); u32 n = rnd(&s) & 63; b >>= n; u64 q = a / (b | 1); h = mix(h, (u32)q); h = mix(h, (u32)(a * b >> 32)); h = mix(h, (u32)((s64)a >> n)); h = mix(h, (u32)(a << n >> 7)); h = mix(h, a > b); h = mix(h, (s64)a < (s64)b); h = mix(h, (u32)((s64)a % (s64)(b | 1))); } o[1] = h; h = 0;
  for (int i = 0; i < 512; i++) buf[i] = (u8)rnd(&s); for (int r = 0; r < 20; r++) for (int i = 0; i < 511; i++) if (buf[i] > buf[i + 1]) { u8 t = buf[i]; buf[i] = buf[i + 1]; buf[i + 1] = t; } for (int i = 0; i < 512; i++) h = mix(h, buf[i]); o[2] = h; h = 0;
  for (int i = 0; i < 256; i++) w[i] = (s16)rnd(&s); s32 acc = 0; s64 lacc = 0; for (int r = 0; r < 50; r++) for (int i = 1; i < 256; i++) { acc += w[i] * w[i - 1] >> 15; lacc += (s64)w[i] * acc; s32 t = w[i] + (acc >> 9); w[i] = (s16)(t > 32767 ? 32767 : t < -32768 ? -32768 : t); } o[3] = (u32)acc; o[4] = (u32)lacc ^ (u32)(lacc >> 32);
  float x = 0.1f, y = 0.0f; for (int i = 0; i < 256; i++) f[i] = (float)(s32)rnd(&s) * 4.656612873e-10f; for (int r = 0; r < 40; r++) for (int i = 0; i < 256; i++) { x += (f[i] - x) * 0.237f; y = y * 0.995f + x; f[i] = y * 0.05f - x / (1.5f + y * y); h = mix(h, fb(f[i])); } o[5] = h; h = 0; // no fused operations on either side
  double d = 1.0, e = 0.3; for (int i = 0; i < 3000; i++) { d = d * 1.0001 + e / (d + 2.0); e = e * 0.999 - (double)i * 1e-7; h = mix(h, db(d)); h = mix(h, (u32)(s32)(d * 1000.0)); h = mix(h, (u32)(d * 77.5)); h = mix(h, d < e * 50.0); } o[6] = h; h = 0;
  for (int i = 0; i < 2000; i++) { u32 a = rnd(&s); float g = (float)a; h = mix(h, fb(g)); h = mix(h, fb((float)(s32)a)); h = mix(h, (u32)(s32)(g * 1e-3f)); switch (a & 15) { case 0: h += 3; break; case 1: h ^= 77; break; case 5: h -= a; break; case 9: h = h << 3 | h >> 29; break; case 12: h *= 9; break; default: h++; } } o[7] = h; }
#ifdef HOST
#include <stdio.h>
int main(int c, char **v) { u32 o[8]; cross(o); FILE *f = fopen(v[c - 1], "wb"); fwrite(o, 4, 8, f); fclose(f); return 0; }
#endif
