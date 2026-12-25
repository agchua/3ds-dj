// Stand-in for the engine: a generated house track plus a matching eng_view, so the visuals can be shown in a browser or a film without music files.
#include "demo.h"
#define RING (1 << 18)
static i16 ring[RING * 2]; static u32 made; static f32 dl[2][24576]; static u32 dp; static u32 rng = 77; 
#ifndef DEMO_SOUND_ONLY
static track_t trk[2]; static wave_pt wv[2][24000]; static f64 playhead;
#endif
static f32 BPM = 124.0f, SPB = SR * 60.0f / 124.0f; static int tr, var; // SPB = samples per beat
static f32 saw(f32 p) { return 2 * p - 1; }
static f32 bp(f32 *ph, f32 hz) { *ph += hz / SR; if (*ph >= 1) *ph -= 1; f32 d = hz / SR, p = *ph, y = saw(p); if (p < d) { p /= d; y -= p + p - p * p - 1; } else if (p > 1 - d) { p = (p - 1) / d; y -= p * p + p + p + 1; } return y; }
static const i8 CH[4][4] = { {57,60,64,71}, {53,57,60,64}, {50,57,60,65}, {52,55,62,67} };
static struct { f32 k, kp, cl, hh, oh, bph, bf, bz, pph[8], plp[2][2], aph, aenv, af, az, hl, side; i32 st; } S;
void demo_make(u32 upto) {
  while (made < upto) { u32 n = made; f32 beatf = (f32)((f64)n / (f64)SPB); i32 st = (i32)(beatf * 4), bar = st >> 4, s = st & 15, sec = (bar >> 3) % 6; f32 fr = beatf * 4 - st; const i8 *c = CH[(bar >> 1) & 3];
    bool kick = sec != 3 && sec != 0, hats = sec != 0 || (bar & 7) > 3, bass = sec != 3, arp = sec >= 2, clap = sec != 0 && sec != 3;
    if (st != S.st) { S.st = st; if ((kick || (sec == 0 && (bar & 7) > 3)) && (s & 3) == 0) { S.k = 1; S.kp = 0; S.side = 1; } if (clap && (s & 7) == 4) S.cl = 1; if (hats) { if ((s & 3) == 2) S.oh = 1; else S.hh = (s & 1) ? 0.45f : 0.8f; } S.aenv = arp && (((var == 1 ? 0x9249 : var == 2 ? 0x5B6D : 0xB6DB) >> s) & 1) ? 1 : S.aenv; if (sec == 3 && (bar & 7) == 7) S.cl = s > 7 ? 0.6f : S.cl; }
    f32 w = mx_randf(&rng); S.k *= 0.99982f; S.side *= 0.99985f; f32 kh = 46 + 190 * mx_exp2((S.k - 1) * 60); S.kp += kh / SR; if (S.kp > 1) S.kp -= 1; f32 kx = mx_sin(S.kp) * S.k * S.k * 0.9f;
    S.cl *= 0.9993f; S.hh *= 0.9975f; S.oh *= 0.99955f; S.hl += (w - S.hl) * 0.55f; f32 hx = (w - S.hl) * (S.hh * 0.16f + S.oh * 0.13f), cx = (w * 0.35f + S.hl * 0.3f) * S.cl * S.cl * 0.45f; f32 sc = 1 - 0.75f * S.side;
    f32 bn = c[0] - 24 + ((var == 1 ? s == 3 || s == 11 : var == 2 ? s == 6 || s == 9 || s == 15 : s == 7 || s == 14) ? 12 : 0), be = (s & 3) ? mx_exp2(-fr * 1.6f) : 0; f32 bs = bp(&S.bph, mx_note_hz(bn + tr)); f32 cf = 0.03f + 0.16f * be; S.bf += cf * (bs - S.bf + 0.6f * (S.bf - S.bz)); S.bz += cf * (S.bf - S.bz); f32 bx = bass ? S.bz * 0.42f * (0.25f + be) * sc : 0;
    f32 pl = 0, pr = 0; for (int i = 0; i < 4; i++) { f32 h = mx_note_hz((f32)(c[i] + tr)); pl += bp(&S.pph[i], h * 1.004f); pr += bp(&S.pph[i + 4], h * 0.996f); } f32 pc = 0.02f + 0.16f * (0.5f - 0.5f * mx_cos(beatf / 64)) + (sec == 3 ? 0.12f : 0); S.plp[0][0] += pc * (pl - S.plp[0][0]); S.plp[0][1] += pc * (S.plp[0][0] - S.plp[0][1]); S.plp[1][0] += pc * (pr - S.plp[1][0]); S.plp[1][1] += pc * (S.plp[1][0] - S.plp[1][1]);
    static const u8 seq[8] = {0,2,1,3,2,1,3,0}; S.aenv *= 0.9996f; f32 an = c[seq[(st + bar) & 7]] + ((st & 6) == 6 ? 24 : 12); f32 as = bp(&S.aph, mx_note_hz(an + tr)), ac = 0.04f + 0.3f * S.aenv; S.af += ac * (as - S.af); S.az += ac * (S.af - S.az); f32 ax = S.az * S.aenv * S.aenv * 0.24f;
    u32 d0 = (dp + 24576 - (u32)(SPB * 0.75f)) % 24576; f32 e0 = dl[0][d0], e1 = dl[1][d0]; dl[0][dp] = ax + e1 * 0.5f; dl[1][dp] = e0 * 0.55f; dp = (dp + 1) % 24576;
    f32 L = kx + bx + cx + hx * 0.8f + S.plp[0][1] * 0.085f * sc + (ax * 0.8f + e0 * 0.6f) * sc, R = kx + bx + cx + hx + S.plp[1][1] * 0.085f * sc + (ax * 0.6f + e1 * 0.6f) * sc;
    ring[(n % RING) * 2] = (i16)(mx_tanh(L) * 30000); ring[(n % RING) * 2 + 1] = (i16)(mx_tanh(R) * 30000); made++; } }
const i16 *demo_ring(void) { return ring; }
#ifdef DEMO_SOUND_ONLY
static struct { __typeof__(S) S; f32 dl[2][24576], b, spb; u32 dp, made, rng; int tr, var; } keep[3];   // songs read alternately keep their place
void demo_keep(int k) { keep[k].S = S; memcpy(keep[k].dl, dl, sizeof dl); keep[k].b = BPM; keep[k].spb = SPB; keep[k].dp = dp; keep[k].made = made; keep[k].rng = rng; keep[k].tr = tr; keep[k].var = var; }
void demo_back(int k) { S = keep[k].S; memcpy(dl, keep[k].dl, sizeof dl); BPM = keep[k].b; SPB = keep[k].spb; dp = keep[k].dp; made = keep[k].made; rng = keep[k].rng; tr = keep[k].tr; var = keep[k].var; }
#endif
// another tempo, key and beat pattern for the browser console's second and third track; starts again at frame 0
void demo_song(f32 b, int transpose, u32 seed) { memset(&S, 0, sizeof S); memset(dl, 0, sizeof dl); made = dp = 0; rng = seed; BPM = b; SPB = SR * 60.0f / b; tr = transpose; var = (int)(seed & 3); S.st = -1; }
#ifndef DEMO_SOUND_ONLY
void eng_tap(i16 *lr) { u32 e = (u32)playhead; if (e < TAP_N) e = TAP_N; for (u32 i = 0; i < TAP_N; i++) { u32 k = (e - TAP_N + i) % RING; lr[i * 2] = ring[k * 2]; lr[i * 2 + 1] = ring[k * 2 + 1]; } }
track_t *loader_track(int d) { return &trk[d]; }
void demo_init(void) { for (int d = 0; d < 2; d++) { trk[d] = (track_t){ .frames = 24000 * BLK, .blocks_ready = 24000, .cap_blocks = 24000, .wave = wv[d], .wave_ready = 24000, .bpm = BPM, .state = TRK_READY, .key = d ? 12 : 21, .energy = 7, .gain = 1, .generation = 1 }; for (int i = 0; i < 8; i++) trk[d].cue[i] = i < 4 ? (u32)(SPB * 64 * (i + (u32)d)) : NO_CUE;
    for (int i = 0; i < 24000; i++) { f32 b = i * (BLK / SPB) + d * 32, p = b - mx_floor(b); int sec = ((int)(b / 32)) % 6; f32 k = sec == 3 || (sec == 0 && d == 0) ? 0 : mx_exp2(-p * 5), o = p > 0.5f ? p - 0.5f : p + 0.5f, h = mx_exp2(-o * 7), m = 0.35f + 0.3f * mx_sin(b / 16); u32 r = (u32)i * 2654435761u; f32 j = 0.85f + 0.15f * mx_randf(&r); wv[d][i] = (wave_pt){ (u8)(255 * mx_clamp((0.3f + 0.65f * k) * j, 0, 1)), (u8)(245 * k), (u8)(230 * m * j), (u8)(200 * h * j) }; } }
  sx_copy(trk[0].title, "Low Tide", 64); sx_copy(trk[0].artist, "Demo track", 64); sx_copy(trk[1].title, "Night Shift", 64); sx_copy(trk[1].artist, "Demo track", 64); }
void demo_view(eng_view *v, f64 t) { playhead = t * SR; memset(v, 0, sizeof *v); f64 b = playhead / (f64)SPB; v->bpm = BPM; v->beat = b; v->bar = (u32)(b / 4); v->outmode = 0; f32 x = 0.5f + 0.5f * mx_sin((f32)(b - (f64)(i64)(b / 256) * 256) / 256); v->param[CH_MASTER][P_XFADE] = x; f32 lv = 0; for (int i = 0; i < 400; i++) { u32 k = ((u32)playhead + RING - 400 + (u32)i) % RING; f32 q = ring[k * 2] * (1 / 32768.0f); if (q < 0) q = -q; if (q > lv) lv = q; }
  for (int d = 0; d < 2; d++) { deck_view *w = &v->d[d]; f64 len = 24000.0 * BLK, p = playhead + d * 64 * (f64)SPB; while (p >= len) p -= len; w->pos = p; w->speed = 1; w->bpm = BPM; w->beat = (f32)(p / (f64)SPB); w->playing = w->loaded = w->synced = w->keylock = 1; w->is_master = d == (x > 0.5f); f32 g = d ? x : 1 - x; w->level = lv * (0.4f + 0.6f * g); w->peak = lv; w->cue_main = 0; for (int i = 0; i < 8; i++) w->hot[i] = trk[d].cue[i]; v->level[d] = w->level; v->param[d][P_VOL] = 1; v->param[d][P_SPEED] = 1; v->param[d][P_LOW] = v->param[d][P_MID] = v->param[d][P_HIGH] = v->param[d][P_FILTER] = v->param[d][P_GAIN] = 0.5f; }
  v->level[CH_MASTER] = v->peak_l = v->peak_r = lv; v->limiter_gain = 1; v->cpu = 0.3f; for (int i = 0; i < NPAD; i++) v->pad_mode[i] = 0; v->armed_pad = -1; }
#endif
