// Demo film: raw 480x270 RGB frames to stdout, 30 per second. film.exe <seconds per piece> <index> <index> ...   The sound is written to out/film.raw. See tools/film.py
#include "../platform/demo/demo.h"
#include "viz.h"
#include <stdio.h>
#include <stdlib.h>
#ifdef _WIN32
#include <io.h>
#include <fcntl.h>
#endif
static u16 a[96000], capt[480 * 270]; static u8 rgb[480 * 270 * 3];
int main(int n, char **v) { static u8 mem[1 << 20]; arena_init(mem, sizeof mem); demo_init(); viz_init(); if (n > 1 && v[1][0] == 'l') { for (int i = 0; i < viz_total(); i++) { const char *s, *c, *t = viz_title(i, &s, &c); printf("%d|%s|%s|%s\n", i, s, t, c); } return 0; }
#ifdef _WIN32
  _setmode(_fileno(stdout), _O_BINARY);
#endif
  double per = atof(v[1]), t0 = 60 * 32 / 124.0 / 2; int pieces = n - 2, per_f = (int)(per * 30 + 0.5); static eng_view ev; surf_t L = { a, 400, 240 }, C = { capt, 480, 270 }; int total = pieces * per_f;
  for (int f = 0; f < total; f++) { double t = t0 + f / 30.0; demo_make((u32)(t * SR) + 16); demo_view(&ev, t); int p = f / per_f, k = f % per_f, id = atoi(v[2 + p]);
    if (k == 0) for (int w = 60; w > 0; w--) { double q = t - w / 30.0; demo_view(&ev, q); viz_draw(&L, NULL, &ev, id, 0, (u32)(f + 1000), (u64)(q * 1e6) + 5000000); demo_view(&ev, t); }
    viz_draw(&L, NULL, &ev, id, 0, (u32)(f + 1000), (u64)(t * 1e6) + 5000000);
    g_clear(&C, RGB(10, 9, 12)); const char *s, *c, *nm = viz_title(id, &s, &c); g_text(&C, 40, 251, nm, 0xFFFF, 1); const char *right = c[0] ? c : s; g_text(&C, 440 - g_textw(right, 1), 251, right, RGB(170, 160, 152), 1); int w = (int)(400.0 * (f + 1) / total); g_rect(&C, 40, 244, w, 1, RGB(255, 90, 54));
    for (int x = 0; x < 400; x++) for (int y = 0; y < 240; y++) capt[(x + 40) * 270 + 269 - y] = a[x * 240 + 239 - y];
    for (int y = 0; y < 270; y++) for (int x = 0; x < 480; x++) { u16 q = capt[x * 270 + 269 - y]; u8 *o = rgb + (y * 480 + x) * 3; o[0] = (u8)((q >> 11) * 255 / 31); o[1] = (u8)((q >> 5 & 63) * 255 / 63); o[2] = (u8)((q & 31) * 255 / 31); } if (fwrite(rgb, sizeof rgb, 1, stdout) != 1) return 2; }
  return 0; }
