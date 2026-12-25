// Sampler test: python tools/cc.py test_sampler.exe tests/test_sampler.c core/kits.c core/mathx.c -- [kit.wav]
#pragma clang diagnostic ignored "-Wdouble-promotion"
#include <stdio.h>
#include <stdlib.h>
#include <math.h>
#include <string.h>
#include <time.h>
#include "../core/sampler.c"
// ---------------------------------------------------------------- a file system in memory, and stubs
static struct { char name[256]; u8 *d; u32 n, cap; } fs[400]; static int nfs, fail_io;
static int fs_find(const char *p) { for (int i = 0; i < nfs; i++) if (!strcmp(fs[i].name, p)) return i; return -1; }
static int fs_put(const char *p, const void *d, u32 n) { int i = fs_find(p); if (i < 0) { i = nfs++; memset(&fs[i], 0, sizeof fs[i]); strcpy(fs[i].name, p); } free(fs[i].d); fs[i].d = malloc(n + 1); memcpy(fs[i].d, d, n); fs[i].n = fs[i].cap = n; return i; }
int hal_open(const char *p, int w) { if (fail_io == 1 && w) return -1; int i = fs_find(p); if (w == 1) return fs_put(p, "", 0); return i; }
i32 hal_read(int f, u32 o, void *b, u32 n) { if (o >= fs[f].n) return 0; if (n > fs[f].n - o) n = fs[f].n - o; memcpy(b, fs[f].d + o, n); return (i32)n; }
i32 hal_write(int f, u32 o, const void *b, u32 n) { if (fail_io && o) return 0; if (o + n > fs[f].cap) fs[f].d = realloc(fs[f].d, fs[f].cap = o + n); memcpy(fs[f].d + o, b, n); if (o + n > fs[f].n) fs[f].n = o + n; return (i32)n; }
u32 hal_size(int f) { return fs[f].n; } void hal_close(int f) { (void)f; } int hal_mkdir(const char *p) { (void)p; return 0; } void hal_dmb(void) {}
int hal_list(const char *dir, void (*cb)(void *, const char *, bool, u32), void *ctx) { size_t k = strlen(dir); for (int i = 0; i < nfs; i++) if (!strncmp(fs[i].name, dir, k) && !strchr(fs[i].name + k + 1, '/')) cb(ctx, fs[i].name + k + 1, false, fs[i].n); return 0; }
static u32 grab_n = 60000; static f32 grab_hz = 200;
void deck_grab(int d, f32 beats, i16 *m, int max, int *got) { (void)d; int n = (int)(beats * grab_n / 4); if (n > max) n = max; for (int i = 0; i < n; i++) m[i] = (i16)(20000 * sin(2 * M_PI * grab_hz * i / SR)); *got = n; }
// ---------------------------------------------------------------- helpers
static int bad; static f32 L[BLK], R[BLK]; static u32 rs = 5;
#define OK(c, ...) do { bool ok_ = (c); printf("%s ", ok_ ? "ok  " : "FAIL"); printf(__VA_ARGS__); printf("\n"); if (!ok_) bad++; } while (0)
static f32 out[400 * BLK], outr[400 * BLK];
static void run_blocks(int n) { for (int b = 0; b < n; b++) { smp_render(out + b * BLK, outr + b * BLK); } }
static int used(void) { int n = 0; for (int i = 0; i < NVOICE; i++) n += vs[i].buf >= 0; return n; }
static void settle(void) { for (int i = 0; i < 400; i++) { smp_render(L, R); smp_background(); } }
static void fresh(void) { smp_init(); nfs = 0; }
static f32 step_max(const f32 *x, int n) { f32 m = 0; for (int i = 1; i < n; i++) { f32 d = fabsf(x[i] - x[i - 1]); if (d > m) m = d; } return m; }
static void check_pool(void) { // no overlap, and every reference is accounted for
  int refs[NBUF] = {0};
  for (int i = 0; i < NPADS && has_was; i++) if (was[i].buf >= 0) refs[was[i].buf]++;
  for (int i = 0; i < NPADS; i++) if (pads[i].buf >= 0) { refs[pads[i].buf]++; if ((pads[i].start + pads[i].len) * pads[i].ch > bufs[pads[i].buf].len) { printf("FAIL pad %d outside its buffer\n", i); exit(1); } }
  for (int i = 0; i < NVOICE; i++) if (vs[i].buf >= 0) refs[vs[i].buf]++;
  for (int i = 0; i < 2; i++) if (rec[i].state) refs[rec[i].buf]++;
  if (job.state) refs[job.buf]++;
  if (save.state && save.buf >= 0) refs[save.buf]++; // -1: the empty file of an erased pad
  for (int i = 0; i < NBUF; i++) {
    if (refs[i] != bufs[i].refs) { printf("FAIL buffer %d refs %d, counted %d\n", i, bufs[i].refs, refs[i]); exit(1); }
    if (!refs[i]) continue;
    if (bufs[i].off + bufs[i].len > pool_n) { printf("FAIL buffer past the pool\n"); exit(1); }
    for (int j = 0; j < i; j++) if (refs[j] && bufs[i].off < bufs[j].off + bufs[j].len && bufs[j].off < bufs[i].off + bufs[i].len) { printf("FAIL buffers overlap\n"); exit(1); }
  }
}
static i16 *give(int pad, int n, int ch) { int b = buf_alloc(n * ch, n * ch); if (b < 0) exit(2); pad_set(pad, b, 0, n, ch); unref(b); return pool + bufs[b].off; }
static u32 mk_wav(u8 *o, int tag, int ch, int rate, int bits, const double *x, int n) { // same signal on every channel, inverted on odd ones
  int bpf = ch * bits / 8; memcpy(o, "RIFF", 4); put(o + 4, 48 + n * bpf, 4); memcpy(o + 8, "WAVEfmt ", 8); put(o + 16, 16, 4); put(o + 20, tag, 2); put(o + 22, ch, 2); put(o + 24, rate, 4); put(o + 28, rate * bpf, 4); put(o + 32, bpf, 2); put(o + 34, bits, 2);
  memcpy(o + 36, "LIST\3\0\0\0abc\0data", 16); put(o + 52, n * bpf, 4); u8 *p = o + 56; // a chunk of odd size in front of the data
  for (int i = 0; i < n; i++) for (int c = 0; c < ch; c++, p += bits / 8) { double v = c & 1 ? -x[i] : x[i]; if (tag == 3) { f32 f = (f32)v; memcpy(p, &f, 4); } else if (bits == 8) *p = (u8)(128 + lrint(v * 127)); else put(p, (u32)(i32)llrint(v * (double)((1u << (bits - 1)) - 1)), bits / 8); }
  return 56 + n * bpf;
}
static double tone(const i16 *x, int st, int n, double hz, double *rest) { double s = 0, c = 0, e = 0; for (int i = 0; i < n; i++) { double a = 2 * M_PI * hz * i / SR, v = x[i * st] / 32768.0; s += v * sin(a); c += v * cos(a); } s *= 2.0 / n; c *= 2.0 / n; for (int i = 0; i < n; i++) { double a = 2 * M_PI * hz * i / SR, d = x[i * st] / 32768.0 - s * sin(a) - c * cos(a); e += d * d; } *rest = sqrt(2 * e / n); return sqrt(s * s + c * c); }

static void t_kit(const char *file) {
  fresh(); clock_t t = clock(); int got = smp_load_dir("sdmc:/s"); double ms = 1000.0 * (clock() - t) / CLOCKS_PER_SEC; int full = 0; u32 total = 0; f32 edge = 0;
  for (int i = 0; i < NPAD; i++) {
    pad_t *p = &pads[i]; if (p->buf < 0) continue; full++; total += p->len; const i16 *x = pool + bufs[p->buf].off; int pk = 0; double e = 0, dc = 0;
    for (u32 k = 0; k < p->len; k++) { int v = abs(x[k]); if (v > pk) pk = v; e += (double)x[k] * x[k]; dc += x[k]; }
    if (abs(x[0]) > edge) edge = abs(x[0]);
    if (abs(x[p->len - 1]) > edge) edge = abs(x[p->len - 1]);
    printf("     kit %2d: %.2f s, peak %d, rms %.1f dBFS, dc %.0f\n", i + 1, (double)p->len / SR, pk, 20 * log10(sqrt(e / p->len) / 32768), dc / p->len);
    if (pk < 26000 || pk > 28000 || fabs(dc / p->len) > 400 || e / p->len < 250000) OK(false, "kit pad %d level", i + 1);
  }
  OK(got == 0 && full == 16 && edge < 200, "default kit: 16 pads, %.1f s, %u KB, made in %.0f ms on this PC, largest first/last sample %.0f", (double)total / SR, total * 2 / 1024, ms, edge);
  if (file) { FILE *f = fopen(file, "wb"); u8 h[44] = {0}; memcpy(h, "RIFF....WAVEfmt ", 16); put(h + 4, 36 + total * 2, 4); put(h + 16, 16, 4); put(h + 20, 1, 2); put(h + 22, 1, 2); put(h + 24, SR, 4); put(h + 28, SR * 2, 4); put(h + 32, 2, 2); put(h + 34, 16, 2); memcpy(h + 36, "data", 4); put(h + 40, total * 2, 4); fwrite(h, 1, 44, f); for (int i = 0; i < NPAD; i++) fwrite(pool + bufs[pads[i].buf].off, 2, pads[i].len, f); fclose(f); }
}
static u8 wavbuf[1 << 22]; static double sig[400000];
static void t_wav(void) {
  static const struct { int tag, ch, rate, bits; double hz, snr; } c[] = { { 1, 1, SR, 16, 1000, 85 }, { 1, 2, 44100, 16, 1000, 60 }, { 1, 2, 48000, 24, 9000, 55 }, { 3, 1, 96000, 32, 5000, 50 }, { 1, 1, 22050, 8, 440, 35 }, { 1, 1, 192000, 32, 1000, 45 } };
  for (int k = 0; k < 6; k++) {
    fresh(); int n = c[k].rate; for (int i = 0; i < n; i++) sig[i] = 0.5 * sin(2 * M_PI * c[k].hz * i / n);
    fs_put("sdmc:/s/03.WAV", wavbuf, mk_wav(wavbuf, c[k].tag, c[k].ch, c[k].rate, c[k].bits, sig, n)); int got = smp_load_dir("sdmc:/s");
    pad_t *p = &pads[2]; if (got != 1 || p->buf < 0) { OK(false, "wav %d did not load", k); continue; }
    const i16 *x = pool + bufs[p->buf].off; double rest, a = tone(x + 1000 * p->ch, p->ch, 4091 * 7 /* whole periods of any multiple of 8 Hz */, c[k].hz, &rest), inv = 0; if (p->ch == 2) for (int i = 0; i < SR; i++) inv = fmax(inv, abs(x[2 * i] + x[2 * i + 1]));
    OK(abs((int)p->len - SR) <= 1 && fabs(20 * log10(a / 0.5)) < 0.5 && 20 * log10(a / rest) > c[k].snr && inv <= 2, "wav %d Hz %d bit %d ch: length %u, level %+.2f dB, tone/rest %.1f dB", c[k].rate, c[k].bits, c[k].ch, p->len, 20 * log10(a / 0.5), 20 * log10(a / rest));
  }
  fresh(); for (int i = 0; i < 48000; i++) sig[i] = 0.5 * sin(2 * M_PI * 20000 * i / 48000.0);
  fs_put("sdmc:/s/a.wav", wavbuf, mk_wav(wavbuf, 1, 1, 48000, 16, sig, 48000)); smp_load_dir("sdmc:/s"); double e = 0; const i16 *x = pool + bufs[pads[0].buf].off; for (int i = 500; i < SR - 500; i++) e += x[i] * (double)x[i];
  double al = 20 * log10(sqrt(2 * e / (SR - 1000)) / 16384 + 1e-9); OK(al < -40, "20 kHz in a 48 kHz file folds back at %.1f dB", al);
  // names: numbered files on their pads, the rest in order in the gaps
  fresh(); static const char *nm[] = { "zz.wav", "02.wav", "B.wav", "._x.wav", "a.wav", "note.txt" };
  for (int k = 0; k < 6; k++) { char p[64]; sprintf(p, "sdmc:/s/%s", nm[k]); for (int i = 0; i < 1000 + 100 * k; i++) sig[i] = 0.1; fs_put(p, wavbuf, mk_wav(wavbuf, 1, 1, SR, 16, sig, 1000 + 100 * k)); }
  int got = smp_load_dir("sdmc:/s/"); OK(got == 4 && pads[0].len == 1400 && pads[1].len == 1100 && pads[2].len == 1200 && pads[3].len == 1000 && pads[4].buf < 0, "names: %d files on pads by number, then by alphabet", got);
  // 20 big files must not fill the pool completely
  fresh(); for (int i = 0; i < 400000; i++) sig[i] = 0.1 * sin(i * 0.05);
  u32 wn = mk_wav(wavbuf, 1, 2, SR, 16, sig, 400000); for (int k = 0; k < 20; k++) { char p[64]; sprintf(p, "sdmc:/s/f%02d.wav", k); fs_put(p, wavbuf, wn); }
  got = smp_load_dir("sdmc:/s"); check_pool(); OK(got >= 3 && pool_free() >= umin(RESERVE, pool_n / 4) - 2, "large folder: %d files fit, %u KB kept for recording", got, pool_free() / 512);
  // broken files
  int loaded = 0; for (int i = 0; i < 3000; i++) sig[i] = 0.3; wn = mk_wav(wavbuf, 1, 2, 44100, 16, sig, 3000);
  for (int k = 0; k < 3000; k++) {
    fresh(); static u8 z[20000]; memcpy(z, wavbuf, wn); int m = 1 + mx_rand(&rs) % 6; while (m--) z[mx_rand(&rs) % 60] = (u8)mx_rand(&rs);
    u32 len = k & 1 ? mx_rand(&rs) % wn : wn; fs_put("sdmc:/s/1.wav", z, len); int fd = hal_open("sdmc:/s/1.wav", 0); wav_t w; (void)fd; if (wav_open(fd, &w)) { loaded += wav_load("sdmc:/s/1.wav", 0, false); } check_pool();
  }
  OK(1, "3000 damaged files: no fault, %d still readable", loaded);
}
static void t_modes(void) {
  fresh(); i16 *x = give(0, 5000, 1); for (int i = 0; i < 5000; i++) x[i] = 16384;
  int worst = 0; for (int off = 0; off < BLK; off += 51) { smp_pad(0, 1, off); run_blocks(24); int first = 0, last = 0; for (int i = 0; i < 24 * BLK; i++) if (out[i] != 0) { if (!last) first = i; last = i; } int e = abs(first - off - 1) + abs(last - off - 4998); if (e > worst) worst = e; if (used()) worst = 999; }
  OK(worst <= 6, "one shot: start and end within %d frames of the asked offset", worst);
  smp_cmd(C_PAD_MODE, 0, GATE, 0); smp_pad(0, 1, 0); smp_render(L, R); smp_pad(0, 0, 100); run_blocks(3); int last = 0; for (int i = 0; i < 3 * BLK; i++) if (out[i] != 0) last = i;
  OK(last >= 250 && last <= 265, "gate: released at frame 100, silent after frame %d", last);
  for (int i = 0; i < 5000; i++) x[i] = (i16)(i * 6 - 15000);
  smp_cmd(C_PAD_MODE, 0, REVERSE, 0); smp_pad(0, 1, 0); run_blocks(24); f32 err = 0; for (int i = 40; i < 4800; i++) err = fmaxf(err, fabsf(out[i] * 32768 - x[4999 - i])); OK(err < 0.1f, "reverse: largest error %.3f of 32768", err);
  for (int i = 0; i < 5000; i++) x[i] = (i16)(10000 * sin(2 * M_PI * i / 50)); // whole periods: a perfect loop
  smp_cmd(C_PAD_MODE, 0, LOOP, 0); smp_pad(0, 1, 0); run_blocks(390); err = 0; for (int i = 40; i < 390 * BLK; i++) err = fmaxf(err, fabsf(out[i] * 32768 - x[i % 5000])); OK(err < 200, "loop: 99840 frames follow the exact period, largest error %.1f of 10000", err);
  smp_pad(0, 0, 0); smp_render(L, R); bool held = used() == 1; smp_pad(0, 1, 0); run_blocks(2); OK(held && !used(), "loop: release keeps it, second press stops it");
  smp_pad(0, 1, 0); run_blocks(4); smp_pad(0, 1, SMP_SEQ + 3); run_blocks(4); held = used() == 1; smp_pad(0, 1, 0); run_blocks(4); OK(held && !used(), "loop: a sequencer hit starts it again");
  give(1, 9000, 1); smp_cmd(C_PAD_MODE, 1, LOOP, 0); smp_pad(0, 1, 0); run_blocks(4); smp_pad(1, 1, 0); run_blocks(2); eng_view v = {0}; smp_view(&v); OK(v.pad_on == 2 && v.voices == 1 && v.pad_full == 3 && v.pad_mode[1] == LOOP, "choke: a new loop stops the other one");
  // pitch, level, pan
  fresh(); x = give(0, 60000, 1); for (int i = 0; i < 60000; i++) x[i] = (i16)(16384 * sin(2 * M_PI * 500.0 * i / SR));
  smp_cmd(C_PAD_MODE, 0, SMP_PITCH, 12); smp_cmd(C_PAD_MODE, 0, SMP_LEVEL, 0.5f); smp_cmd(C_PAD_MODE, 0, SMP_PAN, 0.5f); smp_pad(0, 1, 0); run_blocks(60);
  static i16 t[2][60 * BLK]; for (int i = 0; i < 60 * BLK; i++) t[0][i] = (i16)(out[i] * 32768), t[1][i] = (i16)(outr[i] * 32768);
  double rest, al = tone(t[0] + 512, 1, 4091 * 3, 1000, &rest), ar = tone(t[1] + 512, 1, 4091 * 3, 1000, &rest); OK(fabs(al - 0.125) < 0.002 && fabs(ar - 0.25) < 0.003 && 20 * log10(ar / rest) > 45, "pitch +12: 1000 Hz, left %.3f right %.3f, tone/rest %.1f dB", al, ar, 20 * log10(ar / rest));
}
static void t_click(void) { // a slow loud wave: any jump in the output shows up as a large step
  fresh(); f32 worst = 0; int hits = 0, most = 0;
  for (int p = 0; p < NPAD; p++) { int n = 3000 + 977 * p, ch = 1 + (p & 1); i16 *x = give(p, n, ch); for (int i = 0; i < n * ch; i++) x[i] = (i16)(30000 * cos(2 * M_PI * 40.0 * (i / ch) / SR + p)); smp_cmd(C_PAD_MODE, p, p & 3, 0); smp_cmd(C_PAD_MODE, p, SMP_CHOKE, 0); }
  // one pad at a time through every kind of change
  for (int k = 0; k < 6000; k++) {
    int p = mx_rand(&rs) % NPAD, op = mx_rand(&rs) % 8;
    if (op < 4) { smp_pad(p, 1, mx_rand(&rs) % BLK); hits++; } else if (op == 4) smp_pad(p, 0, mx_rand(&rs) % BLK); else if (op == 5) smp_cmd(C_PAD_MODE, p, SMP_LEVEL, 0.5f + 0.5f * mx_randf(&rs)); else if (op == 6) smp_cmd(C_PAD_MODE, p, SMP_PAN, mx_randf(&rs)); else smp_cmd(C_PAD_MODE, p, SMP_PITCH, 12 * mx_randf(&rs));
    static f32 pl; smp_render(L, R); f32 d = fmaxf(step_max(L, BLK), k ? fabsf(L[0] - pl) : 0); pl = L[BLK - 1]; if (d > worst) worst = d;
    int nl = 0; for (int j = 0; j < NVOICE; j++) nl += live(&vs[j]);
    if (nl > most) most = nl;
  }
  OK(worst < 0.25f, "click search: %d hits, up to %d voices at full level, largest step between frames %.3f (one hard cut would give up to 0.9)", hits, most, worst);
  // one mismatched loop at many speeds
  smp_cmd(C_PANIC, 0, 0, 0); run_blocks(3); smp_cmd(C_PAD_MODE, 1, SMP_LEVEL, 1); smp_cmd(C_PAD_MODE, 1, SMP_PAN, 0); smp_cmd(C_PAD_MODE, 1, LOOP, 0); smp_pad(1, 1, 0); f32 w = 0;
  for (int k = 0; k < 48; k++) { smp_cmd(C_PAD_MODE, 1, SMP_PITCH, k - 23.7f); run_blocks(60); w = fmaxf(w, fmaxf(step_max(out, 60 * BLK), step_max(outr, 60 * BLK))); }
  smp_pad(1, 1, 0); run_blocks(3); OK(w < 0.09f && !used(), "stereo loop with mismatched ends at 48 pitches: largest step %.4f", w);
  // the attack alone
  smp_cmd(C_PANIC, 0, 0, 0); run_blocks(3); smp_cmd(C_PAD_MODE, 0, SMP_LEVEL, 1); smp_cmd(C_PAD_MODE, 0, SMP_PAN, 0); smp_cmd(C_PAD_MODE, 0, SMP_PITCH, 0); smp_cmd(C_PAD_MODE, 0, LOOP, 0); smp_pad(0, 1, 7); run_blocks(200); f32 s = step_max(out, 200 * BLK); smp_pad(0, 1, 0); run_blocks(3); f32 e = step_max(out, 3 * BLK);
  OK(s < 0.09f && e < 0.02f && !used(), "one voice: largest step %.4f during start and mismatched loop ends, %.4f at the stop", s, e);
}
static void t_slice(void) {
  fresh(); int n = 4 * SR; i16 *x = give(3, n, 2); static const int at[8] = { 0, 13000, 25111, 40007, 60000, 71234, 90001, 110500 }; memset(x, 0, n * 4);
  for (int h = 0; h < 8; h++) for (int i = 0; i < 9000; i++) { f32 v = 20000 * expf(-i / 1500.0f) * (h & 1 ? mx_randf(&rs) : sinf(i * 0.05f + 1.57f)); x[2 * (at[h] + i)] = (i16)v; x[2 * (at[h] + i) + 1] = (i16)(v / 2); }
  for (int i = 0; i < n * 2; i++) x[i] = (i16)(x[i] + 60 * mx_randf(&rs));
  smp_cmd(C_PAD_SLICE, 3, 16, 0); bool ok = true; for (int i = 0; i < 16; i++) ok &= pads[i].start == (u32)((u64)n * i / 16) && pads[i].ch == 2; OK(ok, "equal slices: 16 pads at exact sixteenths of one buffer"); check_pool();
  smp_cmd(C_PAD_SLICE, 5, 8 | SMP_TRANSIENT, 0); settle(); int worst = 0; for (int i = 0; i < 8; i++) { int e = abs((int)pads[i].start - at[i]); if (e > worst) worst = e; } check_pool();
  OK(worst <= 48 && pads[7].start + pads[7].len == (u32)n, "transient slices: 8 of 8 hits, starts within %d frames (%.2f ms, 32 of them meant for the attack)", worst, worst * 1000.0 / SR);
}
static void t_record(void) {
  fresh(); smp_load_dir("sdmc:/s"); i16 m[2 * BLK];
  smp_cmd(C_MIC_REC, 4, 1, 0); for (int b = 0; b < 300; b++) { for (int i = 0; i < BLK; i++) { int t = b * BLK + i; m[i] = (i16)(300 + 10 * mx_randf(&rs) + (t >= 20000 && t < 50000 ? 3000 * sin(2 * M_PI * 440.0 * t / SR) : 0)); } smp_mic(m, BLK); smp_render(L, R); smp_background(); } eng_view v = {0}; smp_view(&v); bool on = v.mic_rec && v.armed_pad == 4;
  smp_cmd(C_MIC_REC, 4, 0, 0); settle(); const i16 *x = pool + bufs[pads[4].buf].off + pads[4].start; int pk = 0; double dc = 0; for (u32 i = 0; i < pads[4].len; i++) { if (abs(x[i]) > pk) pk = abs(x[i]); dc += x[i]; }
  OK(on && pads[4].len > 30000 && pads[4].len < 33000 && pk > 28000 && pk < 30000 && fabs(dc / pads[4].len) < 30, "microphone: 76800 frames trimmed to %u (sound is 30000), peak 3000 -> %d, dc 300 -> %.0f", pads[4].len, pk, dc / pads[4].len);
  u32 was = pads[4].len; smp_cmd(C_MIC_REC, 4, 1, 0); memset(m, 0, sizeof m); for (int b = 0; b < 50; b++) smp_mic(m, BLK); smp_cmd(C_MIC_REC, 4, 0, 0); settle(); OK(pads[4].len == was, "microphone: a silent take leaves the pad alone");
  smp_cmd(C_RESAMPLE, 5, 1, 0); for (int b = 0; b < 100; b++) { for (int i = 0; i < 2 * BLK; i++) m[i] = (i16)(b * 512 + i); smp_master(m, BLK); } smp_cmd(C_RESAMPLE, 5, 0, 0); x = pool + bufs[pads[5].buf].off; bool same = pads[5].ch == 2 && pads[5].len == 100 * BLK; for (int i = 0; same && i < 200 * BLK; i++) same = x[i] == (i16)i; OK(same, "resample: 25600 stereo frames bit exact");
  smp_cmd(C_PAD_GRAB, 6, 1, 4); OK(pads[6].len == 60000 && pads[6].ch == 1, "grab: 4 beats, %u frames", pads[6].len);
  smp_cmd(C_MIC_REC, 7, 1, 0); int k = 0; for (; k < 5000 && rec[0].state == 1; k++) { for (int i = 0; i < BLK; i++) m[i] = (i16)(9000 * mx_randf(&rs)); smp_mic(m, BLK); } settle(); OK(pads[7].len == 20 * SR, "recording stops by itself at %.1f s", (double)pads[7].len / SR);
  settle(); check_pool(); // save and load again
  static i16 keep[NPAD][200000]; u32 len[NPAD]; for (int p = 4; p < 7; p++) { len[p] = pads[p].len * pads[p].ch; memcpy(keep[p], pool + bufs[pads[p].buf].off + pads[p].start, len[p] * 2); }
  int files = nfs; smp_init(); int got = smp_load_dir("sdmc:/s"); bool ok = got == 4 && files == 4; for (int p = 4; p < 7; p++) ok &= pads[p].buf >= 0 && pads[p].len * pads[p].ch == len[p] && !memcmp(keep[p], pool + bufs[pads[p].buf].off, len[p] * 2);
  OK(ok && pads[0].buf >= 0, "saved %d recordings as WAV, loaded %d again bit exact, kit on the other pads", files, got);
  fail_io = 1; smp_cmd(C_PAD_GRAB, 6, 0, 1); settle(); bool idle = save.state == 0; fail_io = 2; smp_cmd(C_PAD_GRAB, 6, 0, 1); settle(); fail_io = 0; check_pool(); OK(idle && save.state == 0 && pads[6].len == 15000, "files that cannot be opened or written do not disturb the pad");
}
static void fill_pool(int from) { for (int p = from; p < NPADS; p++) { u32 g = pool_free(); if (g < 4 * MINLEN) break; if (g > 400000) g = 400000; int b = buf_alloc(g & ~1u, 2); if (b < 0) break; pad_set(p, b, 0, bufs[b].len, 1); unref(b); } }
static void t_review(void) { // faults found in review
  fresh(); give(0, 3000, 1); eng_view v; memset(&v, 0, sizeof v); smp_pad(0, 1, 0); int most = 0; // the engine passes the same view every block and adds the synth's voices behind smp_view
  for (int i = 0; i < 200; i++) { if (i % 20 == 0) smp_pad(0, 1, 0); smp_render(L, R); smp_view(&v); if (v.voices > most) most = v.voices; v.voices += 3; }
  OK(most <= 2, "view: voices do not add up from block to block, at most %d", most);
  fresh(); give(0, 20000, 1); for (int i = 0; i < 20000; i++) pool[bufs[pads[0].buf].off + i] = 16000; smp_cmd(C_PAD_MODE, 0, GATE, 0); f32 pk = 0;
  smp_pad(0, 1, 0); smp_pad(0, 0, 0); run_blocks(6); for (int i = 0; i < 6 * BLK; i++) pk = fmaxf(pk, out[i]); OK(pk > 0.4f && !used(), "gate: a tap shorter than one block still sounds, peak %.2f, and ends", pk);
  smp_cmd(C_PAD_MODE, 0, LOOP, 0); smp_pad(0, 1, 0); run_blocks(3); smp_pad(0, 1, 77); run_blocks(3); int on = 0; for (int i = 0; i < NVOICE; i++) on += live(&vs[i]); OK(on == 1, "loop: a hit inside the block can only come from the sequencer and starts it again");
  fresh(); give(2, 900, 1); smp_cmd(C_PAD_SLICE, 2, 16, 0); int full = 0; for (int i = 0; i < NPADS; i++) full += pads[i].buf >= 0; check_pool(); OK(full == 14 && pads[2].buf >= 0, "a sample of 900 frames gives %d slices instead of 16 empty pads", full);
  smp_cmd(C_PAD_SLICE, 2, 0, 0); OK(pads[1].start == 64, "slice count 0 does nothing");
  fresh(); i16 *x = give(0, 4 * SR, 2); memset(x, 0, 4 * SR * 4); for (int h = 1; h < 4; h++) for (int i = 0; i < 6000; i++) x[2 * (h * 30000 + i) + 1] = (i16)(15000 * expf(-i / 1500.0f) * mx_randf(&rs));
  smp_cmd(C_PAD_SLICE, 0, 4 | SMP_TRANSIENT, 0); settle(); OK(pads[3].buf >= 0 && abs((int)pads[1].start - 30000) < 60 && abs((int)pads[3].start - 90000) < 60, "transients on the right channel alone are found");
  // full pool: the pad's own sound makes room even while it plays; if that cannot help, it stays
  fresh(); give(0, 60000, 1); smp_cmd(C_PAD_MODE, 0, LOOP, 0); fill_pool(1); smp_pad(0, 1, 0); run_blocks(3); smp_cmd(C_PAD_GRAB, 0, 0, 2); run_blocks(9); check_pool(); OK(pads[0].len == 30000, "grab onto a sounding pad with a full pool: %u frames", pads[0].len);
  fresh(); give(0, 60000, 1); fill_pool(1); smp_pad(0, 1, 0); run_blocks(3); smp_cmd(C_MIC_REC, 0, 1, 0); smp_cmd(C_MIC_REC, 0, 0, 0); run_blocks(9); OK(!rec[0].state && !rec[1].state && pads[0].len == 60000, "a recording stopped before its memory was free does not start late");
  fresh(); give(0, 100, 1); fill_pool(1); smp_cmd(C_PAD_GRAB, 0, 0, 4); run_blocks(9); check_pool(); OK(pads[0].len == 100, "grab without any room: the pad keeps its sound");
  fresh(); smp_load_dir("sdmc:/s"); static i16 m[2 * BLK]; for (int i = 0; i < 2 * BLK; i++) m[i] = 1000;
  smp_cmd(C_RESAMPLE, 5, 1, 0); int k = 0; for (; k < 9000 && rec[1].state == 1; k++) smp_master(m, BLK); OK(pads[5].len == 32 * SR && pads[5].ch == 2, "master take: up to %.1f s in stereo", (double)pads[5].len / SR); settle(); check_pool();
  fresh(); give(0, 5000, 1); smp_cmd(C_PAD_MODE, 0, SMP_PITCH, 3); smp_cmd(C_PAD_MODE, 0, SMP_PITCH, NAN); smp_cmd(C_PAD_MODE, 0, SMP_PAN, NAN); smp_cmd(C_PAD_MODE, 0, SMP_LEVEL, NAN); OK(pads[0].pitch == 3 && pads[0].pan == 0 && pads[0].level == 1, "NaN leaves pitch, pan and level alone");
  fresh(); for (int i = 0; i < 2000; i++) sig[i] = i == 500 ? NAN : 0; fs_put("sdmc:/s/1.wav", wavbuf, mk_wav(wavbuf, 3, 1, SR, 32, sig, 2000)); smp_load_dir("sdmc:/s"); int big = 0; for (u32 i = 0; i < pads[0].len; i++) big = abs(pool[bufs[pads[0].buf].off + i]) > big ? abs(pool[bufs[pads[0].buf].off + i]) : big; OK(pads[0].len == 2000 && big == 0, "NaN in a float WAV is silence, not a full scale click");
  // loop wrap at extreme speed right after a pitch change, and a pool that is smaller than wanted
  static u8 small[5 << 20]; i16 *op = pool; u32 on_ = pool_n; pool = NULL; arena_init(small, sizeof small); smp_init(); u32 got = pool_n * 2, rest = arena_left(); int kitn = smp_load_dir("sdmc:/none"); full = 0; for (int i = 0; i < NPAD; i++) full += pads[i].buf >= 0; check_pool();
  OK(got > (3u << 20) && rest >= 600 * 1024 && !kitn && full == 16, "5 MB arena: pool %u KB, %u KB left for the user interface", got / 1024, rest / 1024); pool = op; pool_n = on_; smp_init();
}
static void t_stress(void) {
  fresh(); smp_load_dir("sdmc:/s"); static i16 m[2 * BLK]; f32 top = 0; int live_max = 0, i, fin = 1; u32 low = pool_n; 
  for (i = 0; i < 60000; i++) {
    int k = mx_rand(&rs) % 3; if (i % 4000 < 2000) for (int j = 0; j < 2; j++) { int a = mx_rand(&rs) % NPAD; smp_cmd(C_PAD_MODE, a, SMP_CHOKE, 0); smp_pad(a, 1, (mx_rand(&rs) & 1) * SMP_SEQ + 5); } // dense half: many voices
    while (k--) {
      static const u16 ops[] = { C_PAD, C_PAD, C_PAD, C_PAD_MODE, C_PAD_MODE, C_PAD_SLICE, C_PAD_GRAB, C_PAD_CLEAR, C_MIC_REC, C_RESAMPLE, C_PANIC, C_ALLOFF, C_NONE, C_KIT, C_RECALL, C_CHOP, C_CHOP_GO, C_AUDITION, C_PAD_UNDO, C_BANK };
      int op = ops[mx_rand(&rs) % 20], a = mx_rand(&rs) % 130 - 1, b = mx_rand(&rs) % 28; f32 f = 3 * mx_randf(&rs);
      if (op >= C_PANIC && mx_rand(&rs) % 20) continue;
      if (op == C_PAD_CLEAR && mx_rand(&rs) % 4) continue;
      if (op == C_PAD_SLICE && (mx_rand(&rs) & 1)) b |= SMP_TRANSIENT;
      if (op == C_PAD_GRAB || op == C_MIC_REC || op == C_RESAMPLE) b &= 1, f *= 4;
      if (mx_rand(&rs) % 200 == 0) f = NAN; else if (mx_rand(&rs) % 200 == 0) f = INFINITY; else if (mx_rand(&rs) % 200 == 0) b = (int)mx_rand(&rs);
      if (op == C_CHOP) a &= 63, b = (int)(mx_rand(&rs) % 100000); if (op == C_CHOP_GO) b |= (int)(mx_rand(&rs) % 140) << 8; if (op == C_AUDITION) f *= 9999; if ((op == C_KIT || op == C_BANK)) { a &= 7; if (mx_rand(&rs) % 30) continue; }
      if (op == C_RECALL) { smp_recall(a, mx_rand(&rs) % 90000, mx_rand(&rs) % 200000, (f32)(b % 5)); continue; } smp_tempo(60 + mx_rand(&rs) % 120);
      if (op == C_PAD) smp_pad(a, f, (int)(b * 13u)); else smp_cmd(op, a, b, f);
    }
    for (int j = 0; j < 2 * BLK; j++) m[j] = (i16)(mx_rand(&rs) >> 17);
    smp_mic(m, BLK); smp_master(m, BLK); smp_render(L, R); if (mx_rand(&rs) & 1) smp_background();
    int nl = 0; for (int j = 0; j < NVOICE; j++) nl += live(&vs[j]);
    if (nl > live_max) live_max = nl;
    for (int j = 0; j < BLK; j++) { if (!isfinite(L[j]) || !isfinite(R[j])) fin = 0; f32 a = fmaxf(fabsf(L[j]), fabsf(R[j])); if (a > top) top = a; }
    check_pool(); if (pool_free() < low) low = pool_free();
    if (!fin) break;
  }
  smp_cmd(C_PANIC, 0, 0, 0); for (int p = 0; p < NPADS; p++) smp_cmd(C_PAD_CLEAR, p, 0, 0); smp_cmd(C_PAD_CLEAR, 0, 0, 0); settle(); settle(); u32 left = pool_free(); f32 q = 0; run_blocks(4); for (int j = 0; j < 4 * BLK; j++) q += fabsf(out[j]);
  OK(fin && live_max <= LIVE && left == pool_n && q == 0, "stress: %d blocks of random commands, peak %.1f, up to %d voices, least free %u KB, all memory back at the end", i, top, live_max, low / 512);
}
static double amp(const f32 *x, int n, double f) { double a = 0, b = 0; for (int i = 0; i < n; i++) { a += x[i] * cos(2 * M_PI * f * i / SR); b += x[i] * sin(2 * M_PI * f * i / SR); } return 2 * sqrt(a * a + b * b) / n; }
static void t_shape(void) { // trim, filter, scale, settings
  fresh(); i16 *x = give(0, 40000, 1); for (int i = 0; i < 40000; i++) x[i] = (i16)(i / 2); smp_cmd(C_PAD_MODE, 0, SMP_START, 0.5f); smp_cmd(C_PAD_MODE, 0, SMP_END, 0.75f); smp_pad(0, 1, 0); run_blocks(60); int last = 0; for (int i = 0; i < 60 * BLK; i++) if (out[i] != 0) last = i;
  OK(fabsf(out[100] * 32768 - 10050) < 2 && last > 9900 && last < 10000, "trim: starts at %.0f, %d frames long", out[100] * 32768 * 2, last); smp_cmd(C_PAD_MODE, 0, SMP_START, 0.9f); OK(pads[0].t0 < pads[0].t1, "start stays before the end");
  smp_hit(0, 1, 0, 21u << 8); run_blocks(110); OK(fabsf(out[100] * 32768 - 2050) < 2, "a locked start: %.0f", out[100] * 32768 * 2); smp_cmd(C_PAD_MODE, 0, REVERSE, 0); smp_cmd(C_PAD_MODE, 0, SMP_START, 0.5f); smp_pad(0, 1, 0); run_blocks(60); OK(fabsf(out[100] * 32768 - 14950) < 2, "reverse from the trimmed end: %.0f", out[100] * 32768 * 2);
  fresh(); x = give(1, 40000, 1); for (int i = 0; i < 40000; i++) x[i] = (i16)(8000 * sin(2 * M_PI * 200 * i / SR) + 8000 * sin(2 * M_PI * 5000 * i / SR)); smp_pad(1, 1, 0); run_blocks(80); double lo = amp(out + 8192, 8192, 200), hi = amp(out + 8192, 8192, 5000);
  smp_cmd(C_PAD_MODE, 1, SMP_FILTER, 0.2f); smp_pad(1, 1, 0); run_blocks(80); double l2 = amp(out + 8192, 8192, 200), h2 = amp(out + 8192, 8192, 5000); smp_cmd(C_PAD_MODE, 1, SMP_FILTER, 0.8f); smp_pad(1, 1, 0); run_blocks(80); double l3 = amp(out + 8192, 8192, 200), h3 = amp(out + 8192, 8192, 5000);
  OK(l2 > 0.8 * lo && h2 < 0.1 * hi && l3 < 0.15 * lo && h3 > 0.7 * hi, "filter: low pass keeps %.2f of 200 Hz, %.3f of 5 kHz; high pass %.3f and %.2f", l2 / lo, h2 / hi, l3 / lo, h3 / hi);
  smp_cmd(C_PAD_MODE, 1, SMP_FILTER, 0.5f); smp_hit(1, 1, 0, 41u << 16); run_blocks(80); OK(fabs(amp(out + 8192, 8192, 5000) - h2) < 0.02 * hi, "a locked filter equals the pad's"); smp_hit(1, 1, 0, 64 + 12); run_blocks(40); OK(amp(out + 4096, 4096, 400) > 0.9 * lo, "played an octave up");
  // sweeps, resonance and stops leave no clicks: 200 Hz only, so every jump would show
  fresh(); x = give(2, 200000, 1); for (int i = 0; i < 200000; i++) x[i] = (i16)(12000 * sin(2 * M_PI * 200 * i / SR)); smp_cmd(C_PAD_MODE, 2, LOOP, 0); smp_cmd(C_PAD_MODE, 2, SMP_RESO, 0.4f); f32 w = 0, pk = 0, prev = 0; srand(9);
  for (int k = 0; k < 1500; k++) { int r = rand() % 12; if (k % 9 == 0) smp_hit(2, 1, rand() % 200, r < 4 ? (u32)(1 + rand() % 201) << 16 : 0); else if (r == 0) smp_cmd(C_PAD_MODE, 2, SMP_FILTER, (f32)(rand() % 101) * 0.01f); else if (r == 1) smp_cmd(C_ALLOFF, 0, 0, 0); smp_render(L, R); f32 s = fmaxf(step_max(L, BLK), fabsf(L[0] - prev)); prev = L[BLK - 1]; if (s > w) w = s; for (int i = 0; i < BLK; i++) pk = fmaxf(pk, fabsf(L[i])); }
  OK(w < 0.09f && pk < 2.5f, "filter sweeps, locks and stops: largest step %.3f, peak %.2f", w, pk);
  fresh(); give(3, 9000, 1); smp_cmd(C_PAD_MODE, 3, LOOP, 0); smp_hit(3, 1, 0, 70); run_blocks(4); smp_hit(3, 1, 0, 72); run_blocks(4); int a = used(); smp_hit(3, 0, 0, 72); run_blocks(4); OK(a == 1 && !used(), "a loop played as a scale sounds while held");
  u8 s0[SMP_NPSET], s1[SMP_NPSET]; bool same = true; for (int i = 0; i < 500; i++) { for (int j = 0; j < SMP_NPSET; j++) s0[j] = (u8)(rand() % 201); s0[0] &= 3; s0[1] = (u8)(40 + rand() % 49); s0[4] %= 16; s0[9] = (u8)((1 + s0[9] % 8) | (s0[10] & 1) << 7); s0[7] = (u8)(rand() % 100); s0[8] = (u8)(110 + rand() % 91); smp_put_set(3, s0); smp_get_set(3, s1); if (memcmp(s0, s1, SMP_NPSET)) same = false; } OK(same, "pad settings survive the song file"); u8 junk[SMP_NPSET]; memset(junk, 255, sizeof junk); smp_put_set(3, junk); smp_pad(3, 1, 0); run_blocks(9); OK(isfinite(out[5]), "damaged settings do no harm");
}
static void t_banks(void) {
  fresh(); smp_load_dir("sdmc:/s"); i16 *x = give(37, 9000, 1); for (int i = 0; i < 9000; i++) x[i] = 9000; eng_view v = {0}; smp_view(&v); bool a = v.bank == 0 && v.pad_full == 0xFFFF && v.bank_full == 5 && v.bank_kit[0] == 1;
  smp_pad(37, 1, 0); run_blocks(3); smp_view(&v); a &= v.pad_on == 32 && v.pad_lit == 0; smp_cmd(C_BANK, 2, 0, 0); smp_view(&v); OK(a && v.bank == 2 && v.pad_full == 32 && v.pad_lit == 32 && v.last_pad == 37 && v.last_pos == 3 * BLK, "banks: pad 6 of bank C, shown when the bank is chosen, position %d", v.last_pos);
  smp_cmd(C_PANIC, 0, 0, 0); run_blocks(4); give(5, 9000, 1); smp_cmd(C_PAD_MODE, 5, SMP_CHOKE, 3); smp_cmd(C_PAD_MODE, 37, SMP_CHOKE, 3); smp_pad(5, 1, 0); smp_pad(37, 1, 0); run_blocks(3); OK(used() == 2, "choke groups stay inside their bank");
  smp_cmd(C_PAD_GRAB, 121, 0, 4); settle(); int f = fs_find("sdmc:/s/rec/122.wav"); smp_init(); smp_load_dir("sdmc:/s"); OK(f >= 0 && pads[121].buf >= 0 && pads[121].len == 60000 && pads[121].from == OWN, "a take on the last bank is saved and comes back");
  // undo: everything as before, and once more = redo; the file on the card follows
  u32 len = pads[121].len; smp_cmd(C_PAD_CLEAR, 121, 0, 0); settle(); bool gone = pads[121].buf < 0; printf("     erased: %d bytes\n", (int)fs[f].n); smp_cmd(C_PAD_UNDO, 0, 0, 0); settle(); bool back = pads[121].len == len && fs[f].n > len; smp_cmd(C_PAD_UNDO, 0, 0, 0); settle(); OK(gone && back && pads[121].buf < 0, "undo brings an erased pad and its file back, undo again removes it"); check_pool();
  // attack and release
  fresh(); x = give(0, 200000, 1); for (int i = 0; i < 200000; i++) x[i] = 16384; smp_cmd(C_PAD_MODE, 0, GATE, 0); smp_cmd(C_PAD_MODE, 0, SMP_ATTACK, 0.5f); smp_cmd(C_PAD_MODE, 0, SMP_RELEASE, 0.5f); smp_pad(0, 1, 0); run_blocks(60); f32 mid = out[SR / 8], top = out[59 * BLK]; smp_pad(0, 0, 0); run_blocks(100); f32 r1 = out[SR / 4]; int last = 0; for (int i = 0; i < 100 * BLK; i++) if (out[i] != 0) last = i;
  OK(fabsf(mid - 0.25f) < 0.01f && top == 0.5f && fabsf(r1 - 0.25f) < 0.01f && abs(last - SR / 2) < 400, "attack 0.25 s: %.3f half way, release 0.5 s: %.3f half way, silent after %.2f s", mid, r1, (double)last / SR);
  f32 w = 0, pl = 0; for (int k = 0; k < 900; k++) { if (k % 7 == 0) smp_pad(0, k % 14 ? 0 : 1, 0); smp_render(L, R); w = fmaxf(w, fmaxf(step_max(L, BLK), fabsf(L[0] - pl))); pl = L[BLK - 1]; } OK(w < 0.02f && used() <= 4, "hits into long releases: largest step %.4f, %d voices", w, used());
}
static void t_warp(void) {
  static const f32 bpm[5] = { 120, 90, 100, 140, 174 }; double worst_len = 0, worst_hz = 0, worst_lv = 0; f32 w = 0;
  for (int k = 0; k < 5; k++) { // 4 beats recorded at 120: 440 Hz stays 440 Hz, the length follows
    fresh(); int n = 2 * SR; i16 *x = give(0, n, 1); for (int i = 0; i < n; i++) x[i] = (i16)(12000 * sin(2 * M_PI * 440 * i / SR)); smp_tempo(120); smp_cmd(C_PAD_MODE, 0, SMP_WARP, 1); if (pads[0].beats != 5) OK(false, "4 beats expected, code %d", pads[0].beats);
    smp_tempo(bpm[k]); smp_pad(0, 1, 0); run_blocks(390); int last = 0; for (int i = 0; i < 390 * BLK; i++) if (fabsf(out[i]) > 1e-4f) last = i; double want = 4 * 60.0 * SR / bpm[k], e = fabs(last - want); if (e > worst_len) worst_len = e;
    double best = 0, hz = 0; for (double q = 425; q < 455; q += 0.5) { double a = amp(out + 3000, 30000, q); if (a > best) best = a, hz = q; } if (fabs(hz - 440) > worst_hz) worst_hz = fabs(hz - 440); double lv = fabs(20 * log10(best / (12000.0 / 32768))); if (lv > worst_lv) worst_lv = lv; w = fmaxf(w, step_max(out, 390 * BLK));
  }
  OK(worst_len < 8 && worst_hz <= 1 && worst_lv < 1 && w < 0.04f, "warp at 5 tempos: length within %.0f frames, pitch within %.1f Hz, level within %.2f dB, largest step %.4f", worst_len, worst_hz, worst_lv, w);
  // a drum loop: hits keep their place on the beat for a minute, also while the tempo changes
  fresh(); int n = 2 * SR; i16 *x = give(0, n, 2); memset(x, 0, (size_t)n * 4); for (int h = 0; h < 8; h++) for (int i = 0; i < 3000; i++) { int at = h * n / 8 + i; x[at * 2] = x[at * 2 + 1] = (i16)(24000 * exp(-i / 500.0) * cos(i * (h & 1 ? 0.9 : 0.02))); }
  smp_tempo(120); smp_cmd(C_PAD_MODE, 0, LOOP, 0); smp_cmd(C_PAD_MODE, 0, SMP_WARP, 1); smp_tempo(97); smp_pad(0, 1, 0); double beat = 0, werr = 0, nerr = 0; int found = 0, missed = 0, next = 1; f32 env = 0; i64 t = 0; double quiet = 0;
  for (int b = 0; b < 60 * SR / BLK; b++) { f32 bp = 97 + (b > 3000 ? 30 * sinf((b - 3000) * 0.002f) : 0); smp_tempo(bp); smp_render(L, R); for (int i = 0; i < BLK; i++, t++) { double now = beat + i * bp / 60.0 / SR; f32 a = fabsf(L[i]); quiet = a < 0.03f ? quiet + 1 : 0; static double q0; if (a > 0.2f && q0 > 500) { double k = rint(now * 2), e = (now - k * 0.5) * 60 / bp * 1000; found++; nerr = fmax(nerr, fabs(e)); if (((int)k & 7) == 0) werr = fmax(werr, fabs(e)); if ((int)k > next) missed += (int)k - next; next = (int)k + 1; } q0 = a < 0.03f ? q0 + 1 : a > 0.2f ? 0 : q0; env = a; } beat += bp / 60.0 * BLK / SR; }
  OK(werr < 1.5 && nerr < 2.5 && missed == 0 && found > 170, "warped drum loop, 60 s with changing tempo: %d hits, %d missed, first beat within %.2f ms, others within %.2f ms", found, missed, werr, nerr); (void)env;
  smp_pad(0, 1, 0); run_blocks(3); OK(!used(), "a warped loop stops with the second press");
  // storm: random tempos, pitches, trims, modes
  w = 0; f32 pl = 0; fresh(); x = give(0, 50000, 1); for (int i = 0; i < 50000; i++) x[i] = (i16)(12000 * sin(2 * M_PI * 110 * i / SR)); smp_cmd(C_PAD_MODE, 0, SMP_WARP, 1);
  for (int k = 0; k < 20000; k++) { u32 q = mx_rand(&rs) % 60; if (q == 0) smp_pad(0, 1, (int)(mx_rand(&rs) % BLK)); else if (q == 1) smp_tempo(60 + mx_rand(&rs) % 140); else if (q == 2) smp_cmd(C_PAD_MODE, 0, SMP_PITCH, (f32)(mx_rand(&rs) % 25) - 12); else if (q == 3) smp_cmd(C_PAD_MODE, 0, (int)(mx_rand(&rs) & 3), 0); else if (q == 4) smp_cmd(C_PAD_MODE, 0, SMP_BEATS, (f32)(1 + mx_rand(&rs) % 8)); else if (q == 5) smp_cmd(C_PAD_MODE, 0, SMP_START, (f32)(mx_rand(&rs) % 90) * 0.01f);
    smp_render(L, R); w = fmaxf(w, fmaxf(step_max(L, BLK), fabsf(L[0] - pl))); pl = L[BLK - 1]; } check_pool(); OK(w < 0.06f, "warp storm: largest step %.4f", w);
}
static void t_chop(void) {
  fresh(); int n = 3 * SR; i16 *x = give(2, n, 1); static const int at[4] = { 0, 20000, 47000, 80000 }; memset(x, 0, (size_t)n * 2); for (int h = 0; h < 4; h++) for (int i = 0; i < 9000; i++) x[at[h] + i] = (i16)(20000 * exp(-i / 1500.0) * mx_randf(&rs));
  u32 c[SMP_MAXCUT]; int k = smp_hits(2, 4, c), e = 0; for (int i = 0; i < k; i++) e = mx_iclamp(abs((int)c[i] - at[i]), e, 1 << 20); OK(k == 4 && e <= 48 && smp_len(2) == (u32)n, "hits for the chop page: %d, within %d frames", k, e);
  int s1 = (int)smp_snap(2, 21500, 2000), s2 = (int)smp_snap(2, 46000, 2000); OK(abs(s1 - 20000) < 80 && abs(s2 - 47000) < 80, "a cut set by finger moves to the hit: %d and %d", s1 - 20000, s2 - 47000);
  smp_cmd(C_CHOP, 0, 0, 0); smp_cmd(C_CHOP, 1, 20000, 0); smp_cmd(C_CHOP, 2, 20010, 0); smp_cmd(C_CHOP, 3, 47000, 0); smp_cmd(C_CHOP_GO, 2, 4 | 16 << 8, 0); settle(); OK(pads[16].len == 20000 && pads[17].start == 20000 && pads[17].len == 27000 && pads[18].len == (u32)n - 47000 && pads[19].buf < 0 && pads[2].len == (u32)n, "cuts by hand go to the next bank, one that is too short is left out"); check_pool();
  smp_cmd(C_CHOP, 1, 13500, 0); smp_cmd(C_CHOP_GO, 17, 2 | 32 << 8, 0); OK(pads[32].start == 20000 && pads[33].start == 33500 && pads[33].start + pads[33].len == 47000, "a slice can be cut again");
  smp_cmd(C_AUDITION, 2, 20000, 5000); run_blocks(30); int last = 0; for (int i = 0; i < 30 * BLK; i++) if (out[i] != 0) last = i; OK(fabsf(out[200] - x[20200] / 32768.0f * 0.9f) < 1e-4f && abs(last - 5000) < 8, "one slice alone: %d frames", last);
  i8 lo[320], hi[320]; smp_wave(2, 0, (u32)n, 318, lo, hi); OK(hi[0] > 40 && lo[0] < -40 && hi[50] < 3 && hi[(int)(47200.0 * 318 / n)] > 30, "picture of the recording: %d %d, quiet %d", lo[0], hi[0], hi[50]);
  smp_cmd(C_PAD_SLICE, 2, 32, 0); bool ok = true; for (int i = 0; i < 32; i++) ok &= pads[i].buf >= 0 && pads[i].start == (u32)((u64)n * i / 32); OK(ok, "32 equal slices go over two banks"); check_pool();
}
static void t_recall(void) {
  fresh(); static i16 m[2 * BLK]; i32 t = 0; for (int b = 0; b < 1200; b++) { for (int i = 0; i < BLK; i++, t++) { m[2 * i] = (i16)(t & 0x3FFF); m[2 * i + 1] = (i16)(t >> 7 & 0x7FFF); } smp_master(m, BLK); smp_render(L, R); }
  eng_view v = {0}; smp_view(&v); int secs = v.recall_s; smp_recall(7, 5000, 90000, 4); for (int b = 0; b < 12; b++) { for (int i = 0; i < BLK; i++, t++) { m[2 * i] = (i16)(t & 0x3FFF); m[2 * i + 1] = (i16)(t >> 7 & 0x7FFF); } smp_master(m, BLK); smp_render(L, R); if (b == 6) while (smp_background()) { } }
  const i16 *x = pool + bufs[pads[7].buf].off; bool ok = pads[7].ch == 2 && pads[7].len == 90000 && pads[7].beats == 5; i32 t0 = 1200 * BLK - 95000 - BLK * 0; int off = 0; if (ok) { i32 a = x[2 * 100] | 0; off = a - ((t0 + 100) & 0x3FFF); for (int i = 64; ok && i < 90000 - 64; i++) ok = x[2 * i] == ((t0 + i) & 0x3FFF) && x[2 * i + 1] == ((t0 + i) >> 7 & 0x7FFF); }
  settle(); check_pool(); OK(ok && fs_find("sdmc:/s/rec/08.wav") < 0, "recall: 90000 frames that ended 5000 frames ago, exact (%d), up to %d s", off, secs);
  smp_recall(8, 0, 1u << 30, 0); settle(); OK(pads[8].len == rcl_n - MARGIN, "recall of everything: %.1f s", (double)pads[8].len / SR); smp_recall(9, 0, 1u << 30, 4); settle(); OK(pads[9].buf < 0, "recall of more beats than there are does nothing");
}
static void t_kits(void) {
  fresh(); smp_load_dir("sdmc:/none"); smp_cmd(C_PAD_GRAB, 35, 0, 4); settle(); int ok = 0; for (int k = 0; k < NKIT; k++) { smp_cmd(C_KIT, 1, k, 0); for (int i = 0; i < 40; i++) { smp_render(L, R); smp_background(); } int full = 0; for (int i = 16; i < 32; i++) full += pads[i].buf >= 0 && pads[i].from == KIT; ok += full == 16 && bank_kit[1] == k + 1; check_pool(); } OK(ok == NKIT, "%d of %d kits fill bank B", ok, NKIT);
  smp_cmd(C_KIT, 2, 1, 1); settle(); OK(pads[35].from == OWN && pads[35].len == 60000 && pads[34].from == KIT, "a kit that comes with a song leaves own pads alone"); u32 n = pads[20].len; smp_cmd(C_KIT, 1, 2, 0); settle(); smp_cmd(C_PAD_UNDO, 0, 0, 0); settle(); OK(pads[20].len == n && bank_kit[1] == NKIT, "undo brings the old kit back"); check_pool();
}
static void t_speed(void) { // host time only, as a warning against accidents
  fresh(); for (int p = 0; p < 12; p++) { give(p, 100000, 2); smp_cmd(C_PAD_MODE, p, LOOP, 0); smp_cmd(C_PAD_MODE, p, SMP_CHOKE, 0); smp_cmd(C_PAD_MODE, p, SMP_PITCH, 3); smp_pad(p, 1, 0); }
  clock_t t = clock(); for (int i = 0; i < 20000; i++) smp_render(L, R); double ns = 1e9 * (clock() - t) / CLOCKS_PER_SEC / 20000 / BLK; int n = 0; for (int i = 0; i < NVOICE; i++) n += live(&vs[i]); OK(n == 12 && ns < 1000, "12 stereo loops with pitch: %.0f ns per frame on this PC", ns);
}
int main(int c, char **v) {
  static u8 mem[9 * 1024 * 1024]; arena_init(mem, sizeof mem);
  t_kit(c > 1 ? v[1] : NULL); t_wav(); t_modes(); t_click(); t_slice(); t_record(); t_review(); t_stress(); t_shape(); t_banks(); t_warp(); t_chop(); t_recall(); t_kits(); t_speed();
  printf(bad ? "%d FAILED\n" : "all passed\n", bad); return bad != 0;
}
