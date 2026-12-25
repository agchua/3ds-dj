// Contact sheet for ONE visual set, with made-up music. Build: python tools/cc.py vz_zobel.exe tests/viz_sheet.c core/viz_zobel.c core/viz.c core/gfx.c core/mathx.c -DONESET=viz_zobel -- out/viz_zobel
// Writes <prefix>_<n>.png per visual: 6 moments (3 columns x 2 rows). Prints the cost per frame on this PC and checks that nothing is drawn outside the surface.
#include "png.h"
#include "viz.h"
#include <time.h>
extern const viz_t ONESET[];
#define V2(x) extern const viz_t x[];
static double song; static track_t trk[2]; static wave_pt wv[2][40000];
static f32 synth(double s) { double b = s * 2.1; double p = b - (double)(i64)b; f32 k = mx_sin((f32)(52 * s - (double)(i64)(52 * s))) * mx_exp2((f32)(-p * 9)); u32 r = (u32)(s * SR) * 2654435761u; f32 h = mx_randf(&r) * mx_exp2((f32)(-(b * 2 - (double)(i64)(b * 2)) * 14)) * 0.25f; double q = 220 * s * (1 + ((int)(b / 4) % 4) * 0.19); f32 m = mx_sin((f32)(q - (double)(i64)q)) * 0.25f * (0.5f + 0.5f * mx_sin((f32)(b / 8))); return (k * 0.7f + h + m) * 0.8f; }
void eng_tap(i16 *lr) { for (int i = 0; i < TAP_N; i++) { double s = song - (TAP_N - i) / (double)SR; if (s < 0) s = 0; f32 x = synth(s); lr[i * 2] = (i16)(x * 30000); lr[i * 2 + 1] = (i16)(x * 27000); } }
track_t *loader_track(int d) { return &trk[d]; }
int main(int argc, char **argv) { const char *pre = argc > 1 ? argv[1] : "out/viz"; static u8 mem[4 << 20]; arena_init(mem, sizeof mem); viz_init();
  for (int d = 0; d < 2; d++) { trk[d] = (track_t){ .frames = 40000 * BLK, .blocks_ready = 40000, .cap_blocks = 40000, .wave = wv[d], .wave_ready = 40000, .bpm = 126, .state = TRK_READY, .key = 21, .energy = 7, .gain = 1 }; sx_copy(trk[d].title, d ? "Second Track" : "First Track", 64); sx_copy(trk[d].artist, "Test Artist", 64); for (int i = 0; i < 40000; i++) { double b = i * (double)BLK / SR * 2.1; f32 p = (f32)(b - (double)(i64)b); wv[d][i] = (wave_pt){ (u8)(60 + 190 * mx_exp2(-p * 5)), (u8)(230 * mx_exp2(-p * 6)), (u8)(90 + 60 * mx_sin((f32)(b / 16 - (double)(i64)(b / 16)))), (u8)(120 * mx_exp2(-(p > 0.5f ? p - 0.5f : p + 0.5f) * 8)) }; } }
  int G = 64; u16 *bufL = malloc((400 * 240 + 2 * G * 240) * 2u), *bufR = malloc((400 * 240 + 2 * G * 240) * 2u); surf_t L = { bufL + G * 240, 400, 240 }, R = { bufR + G * 240, 400, 240 }; u8 *sheet = malloc(1200 * 480 * 3); int bad = 0;
  int first = 0; for (int i = 0; viz_get(i) != &ONESET[0]; i++) { first = i + 1; if (i > 999) { printf("set not registered\n"); return 1; } }
  for (int k = 0; ONESET[k].name; k++) { song = 20; eng_view v; memset(&v, 0, sizeof v); int shot = 0; clock_t t0 = clock(); int fr = 0; static const int at[6] = { 20, 95, 180, 300, 437, 599 }; for (int i = 0; i < 2 * G * 240 + 96000; i++) bufL[i] = bufR[i] = 0xA55A;
    for (; fr < 600; fr++) { song += 1 / 30.0; v.bpm = 126; v.beat = song * 2.1; v.bar = (u32)(v.beat / 4); for (int d = 0; d < 2; d++) { v.d[d].playing = 1; v.d[d].loaded = 1; v.d[d].speed = 1; v.d[d].bpm = 126; v.d[d].pos = song * SR; v.d[d].beat = (f32)(song * 2.1); v.d[d].level = 0.7f; v.d[d].peak = 0.9f; } v.peak_l = v.peak_r = 0.8f; v.param[CH_MASTER][P_XFADE] = 0.5f; bool st = fr % 4 == 0; viz_draw(&L, st ? &R : NULL, &v, first + k, st ? 1.0f : 0, (u32)fr, (u64)(1000000 + fr * 33333)); if (shot < 6 && fr == at[shot]) { png_blit(sheet, 1200, shot % 3 * 400, shot / 3 * 240, &L); shot++; } }
    for (int i = 0; i < G * 240; i++) if (bufL[i] != 0xA55A || bufL[G * 240 + 96000 + i] != 0xA55A || bufR[i] != 0xA55A || bufR[G * 240 + 96000 + i] != 0xA55A) { bad = 1; printf("%s DREW OUTSIDE\n", ONESET[k].name); break; }
    char n[256]; snprintf(n, sizeof n, "%s_%d.png", pre, k); png_rgb(n, sheet, 1200, 480); printf("%-28s %.3f ms per frame on this PC -> %s\n", ONESET[k].name, (double)(clock() - t0) * 1000 / CLOCKS_PER_SEC / fr, n); }
  return bad; }
