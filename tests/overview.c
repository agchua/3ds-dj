// One picture with a frame of every visual, 4 across: out/overview_<n>.png (12 per sheet). See tools/overview.py
#include "png.h"
#include "viz.h"
#include "../platform/demo/demo.h"
static u16 fb[96000];
int main(int n, char **a) { static u8 mem[1 << 20]; arena_init(mem, sizeof mem); demo_init(); viz_init(); static eng_view v; surf_t S = { fb, 400, 240 }; int N = viz_total(), sh = n > 2 ? atoi(a[2]) : 0, one = n > 2; setvbuf(stdout, NULL, _IONBF, 0); f32 secs = n > 1 ? (f32)atof(a[1]) : 7; u8 *im = malloc(1600 * 768 * 3);
  double t = 20; for (int k = sh * 12; k < N && !(one && k >= atoi(a[2]) * 12 + 12); k++) { if (k % 12 == 0) memset(im, 0, 1600 * 768 * 3); int F = (int)(secs * 30); for (int f = 0; f < F; f++) { t += 1 / 30.0; demo_make((u32)(t * SR) + 16); demo_view(&v, t); viz_draw(&S, NULL, &v, k, 0, (u32)f, (u64)(t * 1e6) + 9000000); }
    int cx = k % 12 % 4 * 400, cy = k % 12 / 4 * 256; png_blit(im, 1600, cx, cy, &S); g_clear(&S, 0); const char *s; const char *nm = viz_title(k, &s, NULL); char b[80]; snprintf(b, sizeof b, "%d %s / %s", k, s, nm); g_text(&S, 4, 1, b, 0xFFFF, 1); for (int x = 0; x < 400; x++) for (int y = 0; y < 16; y++) { u16 q = fb[x * 240 + 239 - y]; u8 *o = im + ((cy + 240 + y) * 1600 + cx + x) * 3; o[0] = o[1] = o[2] = (u8)((q >> 11) << 3); }
    if (k % 12 == 11 || k == N - 1) { char f[64]; snprintf(f, sizeof f, "out/overview_%d.png", sh++); png_rgb(f, im, 1600, 768); printf("%s\n", f); } } return 0; }
