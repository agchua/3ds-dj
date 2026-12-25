// Browser build of the real visual code (wasm32-freestanding).
#include "../demo/demo.h"
#include "viz.h"
#define X(n) __attribute__((export_name(#n)))
static u8 mem[1 << 20]; static u16 fbL[96000], fbR[96000]; static u8 rgba[384000]; static eng_view v; static i16 out[32768 * 2]; static u32 fr;
X(init) void w_init(void) { arena_init(mem, sizeof mem); demo_init(); demo_make(SR / 2); viz_init(); }
X(count) int w_count(void) { return viz_total(); }
X(name) const char *w_name(int i) { return viz_title(i, NULL, NULL); }
X(set) const char *w_set(int i) { const char *s; viz_title(i, &s, NULL); return s; }
X(credit) const char *w_credit(int i) { const char *c; viz_title(i, NULL, &c); return c; }
X(audio) const i16 *w_audio(u32 from, u32 n) { demo_make(from + n); const i16 *r = demo_ring(); for (u32 i = 0; i < n; i++) { u32 k = (from + i) % (1 << 18); out[i * 2] = r[k * 2]; out[i * 2 + 1] = r[k * 2 + 1]; } return out; }
static void conv(const u16 *fb, int eye) { for (int x = 0; x < 400; x++) { const u16 *c = fb + x * 240 + 239; u8 *p = rgba + x * 4; for (int y = 0; y < 240; y++, p += 1600) { u16 q = *c--; u8 r = (u8)((q >> 11) * 255 / 31), g = (u8)((q >> 5 & 63) * 255 / 63), b = (u8)((q & 31) * 255 / 31); if (eye != 2) p[0] = r; if (eye != 1) { p[1] = g; p[2] = b; } p[3] = 255; } } }
X(frame) const u8 *w_frame(int mode, double t, int stereo) { demo_make((u32)(t * SR) + 16); demo_view(&v, t); surf_t L = { fbL, 400, 240 }, R = { fbR, 400, 240 }; viz_draw(&L, stereo ? &R : NULL, &v, mode, 1, fr++, (u64)(t * 1e6) + 1000000); if (stereo) { conv(fbL, 1); conv(fbR, 2); } else conv(fbL, 0); return rgba; } // red/cyan when stereo
