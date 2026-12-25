// Photosensitivity check of every visual: at most 3 general flashes a second (a pair of opposite luminance changes of 10 % or more, darker one below 0.8), over the whole picture and in any eighth of it (4 x 2 tiles). Also times each one.
#include "../platform/demo/demo.h"
#include "viz.h"
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
static u16 fb[96000];
int main(int n, char **a) { static u8 mem[1 << 20]; arena_init(mem, sizeof mem); demo_init(); viz_init(); static eng_view v; surf_t S = { fb, 400, 240 }; static f32 lut[65536]; for (int c = 0; c < 65536; c++) { f32 r = (c >> 11) / 31.0f, g = (c >> 5 & 63) / 63.0f, b = (c & 31) / 31.0f; lut[c] = 0.2126f * mx_pow(r, 2.2f) + 0.7152f * mx_pow(g, 2.2f) + 0.0722f * mx_pow(b, 2.2f); } int bad = 0, only = n > 1 ? atoi(a[1]) : -1, of = n > 2 ? atoi(a[2]) : 0; setvbuf(stdout, NULL, _IONBF, 0); /* flash <k>: one visual; flash <i> <n>: every n-th from i */ double t0 = 0;
  for (int k = 0; k < viz_total(); k++) { if (only >= 0 && (of ? k % of != only : k != only)) continue; fprintf(stderr, "%d %s\n", k, viz_title(k, NULL, NULL)); f32 ext[9], dir[9]; int fl[9], worst = 0; static int hist[9][64]; int hn[9]; for (int i = 0; i < 9; i++) { ext[i] = -1; dir[i] = 0; fl[i] = 0; hn[i] = 0; } clock_t c0 = clock(); int F = 30 * 24; double wt = 0;
    for (int f = 0; f < F; f++) { double t = t0 + 20 + f / 30.0; demo_make((u32)(t * SR) + 16); demo_view(&v, t); viz_draw(&S, NULL, &v, k, 0, (u32)f, (u64)(t * 1e6) + 9000000); f32 L[9] = {0}; for (int x = 0; x < 400; x += 4) for (int y = 0; y < 240; y += 4) { f32 q = lut[fb[x * 240 + y]]; L[x / 100 + (y / 120) * 4] += q; L[8] += q; } for (int i = 0; i < 8; i++) L[i] /= 750; L[8] /= 6000;
      if (f < 5) { for (int i = 0; i < 9; i++) ext[i] = L[i]; continue; }
      for (int i = 0; i < 9; i++) { f32 d = L[i] - ext[i]; if (dir[i] >= 0 && L[i] > ext[i]) ext[i] = L[i]; else if (dir[i] <= 0 && L[i] < ext[i] && dir[i] < 0) ext[i] = L[i]; else if (dir[i] == 0 && d < -0.1f) { dir[i] = -1; ext[i] = L[i]; } else if (dir[i] > 0 && ext[i] - L[i] >= 0.1f && L[i] < 0.8f) { dir[i] = -1; ext[i] = L[i]; hist[i][hn[i]++ & 63] = f; } else if (dir[i] < 0 && L[i] - ext[i] >= 0.1f && ext[i] < 0.8f) { dir[i] = 1; ext[i] = L[i]; hist[i][hn[i]++ & 63] = f; } if (dir[i] == 0 && d > 0.1f) dir[i] = 1;
        int c = 0; for (int h = 0; h < hn[i] && h < 64; h++) if (f - hist[i][h] < 30) c++; if (c / 2 > fl[i]) fl[i] = c / 2; if (fl[i] > worst) worst = fl[i]; } }
    wt = (double)(clock() - c0) * 1000 / CLOCKS_PER_SEC / F; const char *s; const char *nm = viz_title(k, &s, NULL); printf("%3d %-22s %-26s flashes/s %d (whole %d) %.2f ms%s\n", k, s, nm, worst, fl[8], wt, worst > 3 ? "  <-- TOO MANY" : ""); if (worst > 3) bad++; }
  printf("%d over the limit\n", bad); return bad ? 1 : 0; }
