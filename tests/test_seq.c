// Sequencer test: python tools/cc.py test_seq.exe tests/test_seq.c core/seq.c core/mathx.c --
#include <stdio.h>
#include <math.h>
#include "seq.h"
#include "sampler.h"
static int fails; static double worst;
#define CHECK(c, ...) do { if (!(c)) { fails++; if (fails < 40) { printf("FAIL line %d: ", __LINE__); printf(__VA_ARGS__); printf("\n"); } } } while (0)
// ---- stubs: every note is logged with its absolute frame
typedef struct { i64 t; int part, note; f32 vel; } ev; static ev lg[400000]; static int nl; static i64 now; static int blk_n = BLK, last_off, bad_off, bad_order, bad_note;
static int on_cnt[5][128]; static i64 on_t[5][128]; static int midi_on[4][128]; static u8 local_[4] = {1,1,1,1};
static void note(int part, int n, f32 vel, int o) {
  if (o < 0 || o >= blk_n) bad_off++;
  if (o < last_off) bad_order++;
  last_off = o;
  if (n < 0 || n > 127 || !(vel >= 0 && vel <= 1)) { bad_note++; return; }
  if (nl < 400000) lg[nl++] = (ev){ now + o, part, n, vel };
  if (vel > 0) { on_cnt[part][n]++; on_t[part][n] = now + o; } else on_cnt[part][n] = 0;
}
static int last_drum; void syn_note(int p, int n, f32 v, int o) { if (p == 3) last_drum = n; note(p, n, v, o); }
static u32 loop_pads, loop_live, unmarked; // a little model of the sampler: pads in loop mode toggle on a live press and restart on a sequenced hit
void smp_pad(int p, f32 v, int o) { bool sq = o >= SMP_SEQ; if (sq) o -= SMP_SEQ; note(4, p, v, o); if (v > 0) { u32 k = p < 32 ? 1u << p : 0; if (!sq) unmarked |= k; if (loop_pads & k) loop_live = !sq && loop_live & k ? loop_live & ~k : loop_live | k; } }
static u32 locks[4096]; static int nlock; static f32 cutoff[4] = { -1, -1, -1, -1 }; static int fx_log[256], nfx; static i64 fx_at[256]; static u8 psets[NPADS][SMP_NPSET]; static int put_n;
void smp_hit(int p, f32 v, int o, u32 k) { if (v > 0 && nlock < 4096) locks[nlock++] = k; smp_pad(p, v, o); }
void smp_get_set(int i, u8 *b) { memcpy(b, psets[i], SMP_NPSET); } void smp_put_set(int i, const u8 *b) { memcpy(psets[i], b, SMP_NPSET); put_n++; }
void syn_lock(int p, f32 v) { cutoff[p] = v; } void punch_set(int fx, int o) { if (nfx < 256) fx_log[nfx] = fx, fx_at[nfx++] = now + o; }
void smp_view(eng_view *v) { v->pad_on = loop_live; for (int i = 0; i < 16; i++) v->pad_mode[i] = loop_pads >> i & 1 ? 2 : 0; }
bool smp_looping(int p) { return p < 32 && loop_live >> p & 1; } static u8 kits[NBANK]; static int kit_n; int smp_kit(int b) { return kits[b]; } void smp_cmd(int op, int a, int b, f32 f) { if (op == C_KIT && f == 1) kits[a] = (u8)(b + 1), kit_n++; }
static f32 pv[NCH][P_COUNT]; static int autos; void eng_auto(int c, int p, f32 v) { pv[c][p] = v; autos++; } f32 eng_param(int c, int p) { return pv[c][p]; } static void turn(int c, int p, f32 v) { seq_knob(c, p, v); pv[c][p] = v; }
void midi_note(int p, int n, f32 v, int o) { (void)o; midi_on[p][n] = v > 0; }
bool midi_local(int p) { return local_[p]; }
static u8 file[500000]; static u32 fsize; static bool fail_write; static u32 fail_read_at = ~0u;
int hal_open(const char *p, int w) { (void)p; if (w == 1) fsize = 0; else if (!fsize) return -1; return 3; }
i32 hal_read(int fd, u32 o, void *b, u32 n) { (void)fd; if (o >= fail_read_at) return -1; if (o >= fsize) return 0; if (n > fsize - o) n = fsize - o; memcpy(b, file + o, n); return n; }
i32 hal_write(int fd, u32 o, const void *b, u32 n) { (void)fd; if (fail_write) return -1; memcpy(file + o, b, n); if (o + n > fsize) fsize = o + n; return n; }
u32 hal_size(int fd) { (void)fd; return fsize; } void hal_close(int fd) { (void)fd; } void hal_dmb(void) {}
// ---- clock
static double beat; static void blk(double bpf) { last_off = 0; seq_run(beat, bpf, BLK); beat += bpf * BLK; now += BLK; last_off = 0; }
static double B(double bpm) { return bpm / 60 / SR; }
static void go(double bpm, double beats) { double e = beat + beats; while (beat < e - 1e-9) blk(B(bpm)); }
static void fresh(double b) { seq_init(); for (int p = 0; p < 5; p++) { seq_cmd(C_SEQ_CLEAR, p, 0, 0); seq_cmd(C_SEQ_LEN, p, 16, 0); } memset(on_cnt, 0, sizeof on_cnt); memset(midi_on, 0, sizeof midi_on); nl = 0; now = 0; beat = b; last_off = 0; }
static void step(int p, int s, int n, f32 v) { seq_cmd(C_SEQ_STEP, p, s | n << 8 | 1 << 16, v); }
static void cell(int p, int s, int v, int hits, int ch, int acc, int link) { seq_cmd(C_SEQ_CELL, p, s | v << 8 | hits << 16 | ch << 20 | acc << 24 | (link ? SEQ_LINK : 0), 0); }
static int sounding(void) { int n = 0; for (int p = 0; p < 5; p++) if (p != 3) for (int i = 0; i < 128; i++) n += on_cnt[p][i] != 0; for (int p = 0; p < 4; p++) for (int i = 0; i < 128; i++) n += midi_on[p][i]; return n; }
static int ons(int part) { int n = 0; for (int i = 0; i < nl; i++) n += lg[i].part == part && lg[i].vel > 0; return n; }
static void S_fx(void) { seq_cmd(C_SEQ_RUN, 0, 1, 0); seq_cmd(C_SEQ_REC, 0, 1, 0); go(120, 0.4); seq_cmd(C_PUNCH, 0, PU_OCTUP, 0); go(120, 0.4); seq_cmd(C_PUNCH, 0, 0, 0); seq_cmd(C_SEQ_REC, 0, 0, 0); seq_cmd(C_SEQ_RUN, 0, 0, 0); }
static u32 rs = 77; static int R(int n) { return (mx_rand(&rs) >> 8) % n; }

static void t_timing(void) {
  const double bpms[4] = { 60, 123.456, 174, 97.3 }; const f32 sws[4] = { 0, 0.33f, 0.6f, 0.17f }; int total = 0;
  for (int c = 0; c < 4; c++) {
    fresh(0); seq_cmd(C_SWING, 0, 0, sws[c]); for (int s = 0; s < 16; s++) step(3, s, 0, 0.8f); cell(3, 5, 0, 3, 7, 0, 0); cell(3, 8, 0, 4, 7, 0, 0); cell(3, 15, 0, 2, 7, 1, 0);
    seq_cmd(C_SEQ_RUN, 0, 1, 0); double bpf = B(bpms[c]); i64 nb = 0; for (; nb < 40000; nb++) { beat = nb * BLK * bpf; last_off = 0; seq_run(beat, bpf, BLK); now += BLK; } // 5.2 minutes
    double sw = (double)sws[c]; int i = 0;
    for (int k = 0;; k++) { int s = k & 15, h = s == 5 ? 3 : s == 8 ? 4 : s == 15 ? 2 : 1; double b = (k + (k & 1 ? sw : 0)) / 4, len = (k & 1 ? 1 - sw : 1 + sw) / 4; if (b / bpf > nb * (double)BLK - 9000) break;
      for (int j = 0; j < h; j++, i++) { double want = (b + len * j / h) / bpf, e = i < nl ? lg[i].t - want : 1e9; if (e < 0) e = -e > 0.002 ? 1 - e : 0; if (e > worst) worst = e; CHECK(e < 1.002, "step %d hit %d is %.2f frames off", k, j, e); if (fails > 5) return; } }
    total += i;
  }
  printf("timing: %d hits at 4 tempos and swings, first frame at or after the exact time, largest distance %.3f frames\n", total, worst);
}
static void once(const char *name, int first) { // steps carry their number as velocity; each must follow the one before
  int bad = 0, prev = first; double mingap = 1e9; i64 pt = -1; for (int i = 0; i < nl; i++) { int s = lg[i].note; if (s != (prev & 15)) bad++; prev = s + 1; if (pt >= 0 && lg[i].t - pt < mingap) mingap = lg[i].t - pt; pt = lg[i].t; }
  printf("%s: %d steps, %d out of order, smallest distance %.0f frames\n", name, nl, bad, mingap); CHECK(!bad, "%s", name);
}
static void ladder(void) { fresh(0); for (int s = 0; s < 16; s++) step(3, s, s, 0.8f); seq_cmd(C_SEQ_RUN, 0, 1, 0); } // step s plays drum s
static void t_clock(void) {
  ladder(); for (int i = 0; i < 20000; i++) { double bpm = 120 + 70 * sin(i * 0.003), save = beat; beat += R(100) * 1e-4 - 0.005; double e = beat; blk(B(bpm)); (void)e; beat = save + B(bpm) * BLK; if (i % 50 == 0) seq_cmd(C_SWING, 0, 0, R(60) * 0.01f); }
  int want = (int)floor(beat * 4); CHECK(abs(nl - want) <= 1, "%d steps, %d expected", nl, want); once("tempo sweep 50-190, jitter 0.005 beats, swing changes", 0);
  ladder(); double top = 0; for (int i = 0; i < 20000; i++) { int ph = i % 60; double bpf = ph < 40 ? B(128) : ph < 46 ? -B(128) * 0.6 : ph < 54 ? 0 : B(40); blk(bpf); if (beat > top) top = beat; } // small reverses, stops
  want = (int)floor(top * 4) + 1; CHECK(abs(nl - want) <= 1, "%d steps, %d expected", nl, want); once("small reverse, stop and slow start", 0);
  ladder(); { int laps = 0; for (int i = 0; i < 40000; i++) { blk(B(126)); if (beat >= 12) { beat -= 4; laps++; } } want = laps * 16; int fr = (int)floor(beat * 4) + 1; printf("loop of 4 beats: %d laps, ", laps); CHECK(abs(nl - (want + fr)) <= 1, "%d steps, %d expected", nl, want + fr); once("steps", 0); }
  ladder(); go(128, 9.6); beat += 64; go(128, 7); beat -= 48.0; go(128, 9.1); once("jumps of whole bars", 0);
  ladder(); go(120, 8.1); int a = nl; for (int i = 0; i < 100; i++) blk(-B(120)); int b = nl; go(120, 3); printf("long reverse: %d steps while backwards, %d after it\n", b - a, nl - b); CHECK(a == b && nl - b >= 11 && nl - b <= 13, "reverse");
  ladder(); go(120, 2); beat = (double)NAN; blk((double)NAN); beat = 2; blk(1e30); beat = 2.02; go(120, 4); CHECK(nl > 20 && nl < 27, "bad clock values: %d", nl); CHECK(sounding() <= 16, "x");
}
static bool seq_is(const char *what, int n, const int *part_note_on) { bool ok = nl == n; for (int i = 0; ok && i < n; i++) ok = lg[i].note == part_note_on[i * 2] && (lg[i].vel > 0) == part_note_on[i * 2 + 1]; if (!ok) { printf("%s got:", what); for (int i = 0; i < nl && i < 30; i++) printf(" %d%c@%d", lg[i].note, lg[i].vel > 0 ? '+' : '-', (int)lg[i].t); printf("\n"); } return ok; }
static void t_notes(void) {
  const double F = 0.25 / B(120); // frames per step
  fresh(0); step(2, 0, 40, 0.7f); step(2, 1, 40, 0.7f); cell(2, 1, 0, 1, 7, 0, 1); cell(2, 2, 0, 1, 7, 0, 1); step(2, 3, 45, 0.7f); cell(2, 3, 0, 1, 7, 1, 1); step(2, 6, 45, 0.7f);
  seq_cmd(C_SEQ_RUN, 0, 1, 0); go(120, 3.9); const int x[] = { 40,1, 45,1, 40,0, 45,0, 45,1, 45,0 };
  CHECK(seq_is("tie, hold, slide", 6, x), "slide order"); CHECK(fabs((double)lg[1].t - 3 * F) < 1.01 && lg[1].t == lg[2].t && lg[1].vel > lg[0].vel, "slide time"); CHECK(fabs((double)lg[3].t - 3.6 * F) < 2, "gate"); CHECK(!sounding(), "hangs");
  fresh(0); step(2, 0, 40, 0.7f); cell(2, 1, 0, 1, 7, 0, 1); seq_cmd(C_SEQ_RUN, 0, 1, 0); go(120, 0.2); for (int i = 0; i < 200; i++) blk(0); CHECK(!sounding(), "clock stops during a held note"); printf("clock stopped while a note is held: note ended after %.0f ms\n", lg[nl - 1].t * 1000.0 / SR);
  fresh(0); step(2, 0, 40, 0.7f); cell(2, 1, 0, 1, 7, 0, 1); seq_cmd(C_SEQ_RUN, 0, 1, 0); go(120, 0.2); seq_cmd(C_SEQ_RUN, 0, 0, 0); CHECK(!sounding(), "stop ends notes");
  fresh(0); step(4, 0, 3, 1); cell(4, 1, 3, 1, 7, 0, 1); step(4, 4, 3, 0.4f); seq_cmd(C_SEQ_RUN, 0, 1, 0); go(120, 3); const int y[] = { 3,1, 3,0, 3,1, 3,0 }; CHECK(seq_is("pad hold", 4, y), "pads"); CHECK(lg[0].vel == 1 && lg[2].vel < 0.5f && lg[1].t > 1.8 * F && lg[1].t < 2 * F, "pad velocity and hold");
  fresh(0); for (int s = 0; s < 8; s++) { step(3, s, s, 0.8f); cell(3, s, s, 1, s, 0, 0); } seq_cmd(C_SEQ_RUN, 0, 1, 0); go(240, 16000); int c[8] = { 0 }; for (int i = 0; i < nl; i++) c[lg[i].note]++; printf("chance 0..7:"); for (int s = 0; s < 8; s++) { double q = c[s] / 4000.0; printf(" %.3f", q); CHECK(fabs(q - (s + 1) / 8.0) < 0.03, "chance %d", s); } printf("\n");
  // routing: external only = internal silent, notes still end
  fresh(0); local_[2] = 0; step(2, 0, 40, 0.7f); seq_cmd(C_SEQ_RUN, 0, 1, 0); blk(B(120)); CHECK(midi_on[2][40] && !ons(2), "external only"); local_[2] = 1; go(120, 1); CHECK(!sounding(), "external note ends");
  // pattern change at the bar, 32 steps start at their first step
  fresh(0); step(3, 0, 1, 0.8f); seq_cmd(C_SEQ_PAT, 3, 13, 0); seq_cmd(C_SEQ_LEN, 3, 32, 0); step(3, 0, 2, 0.8f); step(3, 16, 5, 0.8f); seq_cmd(C_SEQ_PAT, 3, 0, 0); seq_cmd(C_SEQ_RUN, 0, 1, 0); go(120, 1.45); seq_cmd(C_SEQ_PAT, 3, 13, 0); eng_view v = { 0 }; seq_view(&v); CHECK(v.pattern[3] == 0 && seq_pending(3) == 13 && v.step[3] == 5, "waits for the bar (step %d)", v.step[3]); go(120, 14); const int z[] = { 1,1, 2,1, 5,1, 2,1 }; CHECK(seq_is("pattern change", 4, z), "pattern change"); CHECK(fabs((double)lg[1].t - 16 * F) < 1.01, "change time"); seq_view(&v); CHECK(v.pattern[3] == 13 && v.pat_len[3] == 32, "view");
  fresh(0); seq_cmd(C_SEQ_RUN, 0, 1, 0); beat = 1; seq_cmd(C_SEQ_PAT, 3, 13, 0); for (int i = 0; i < 3000; i++) { blk(B(120)); if (beat >= 2) beat -= 1; } seq_view(&v); CHECK(v.pattern[3] == 13, "pattern change while the deck loops inside a bar");
}
static void t_live(void) {
  // record: a hit a little early is moved to the step, sounds once now, then once per round
  fresh(0); seq_cmd(C_SEQ_RUN, 0, 1, 0); seq_cmd(C_SEQ_REC, 0, 1, 0); go(120, 0.94); int n0 = nl; seq_live(3, 7, 0.9f); go(120, 3); CHECK(nl - n0 == 1, "early hit plays once, got %d", nl - n0); CHECK(seq_pattern(3, 4) == 1u << 7, "early hit on step 4");
  go(120, 0.08 + 4 - beat + 1); seq_live(3, 2, 0.9f); CHECK(seq_pattern(3, 4) == (1u << 7 | 1u << 2), "late hit, overdub: %x", seq_pattern(3, 4)); go(120, 4); CHECK(ons(3) == 5, "%d hits", ons(3));
  // synth note held for three steps comes back as long
  fresh(0); seq_cmd(C_SEQ_RUN, 0, 1, 0); seq_cmd(C_SEQ_REC, 0, 1, 0); go(120, 0.5); seq_live(1, 60, 0.6f); go(120, 0.72); seq_live(1, 60, 0); CHECK(!sounding(), "live off"); nl = 0; go(120, 4.5); CHECK(ons(1) == 1 && nl == 2, "one note"); double len = nl == 2 ? (lg[1].t - lg[0].t) * B(120) : 0; printf("recorded length 0.72 beats, played back %.2f\n", len); CHECK(len > 0.55 && len < 0.75, "length"); CHECK((seq_pattern(1, 2) & 0x1FF) == (60 | 256), "note stored"); CHECK(abs((int)(seq_pattern(1, 2) >> 16) - 76) < 2, "velocity stored");
  // scales and chords
  fresh(0); seq_cmd(C_SCALE, 0, 1, 0); seq_live(1, 61, 0.5f); CHECK(lg[0].note == 60, "snap to C major"); seq_live(1, 61, 0); CHECK(!sounding(), "snapped note ends"); seq_live(1, 61, 0.5f); seq_cmd(C_SCALE, 5, 2, 0); seq_live(1, 61, 0); CHECK(!sounding(), "scale changed while held");
  fresh(0); seq_cmd(C_SCALE, 9, 2, 0); seq_cmd(C_ARP, 0, 5, 0); seq_live(0, 57, 0.8f); const int x[] = { 57,1, 60,1, 64,1 }; CHECK(seq_is("chord", 3, x), "A minor chord"); seq_live(0, 60, 0.8f); nl = 0; seq_live(0, 57, 0); const int y[] = { 57,0 }; CHECK(seq_is("shared", 1, y), "shared notes go on"); seq_live(0, 60, 0); CHECK(!sounding(), "chords end");
  // arpeggiator
  static const int up[] = { 60,64,67,72,76,79,60 }, down[] = { 79,76,72,67,64,60,79 }, ud[] = { 60,64,67,72,76,79,76 }; const int *ex[4] = { 0, up, down, ud };
  for (int m = 1; m < 4; m++) { fresh(100); go(120, 1); seq_cmd(C_ARP, 0, m, 0); nl = 0; seq_live(0, 67, 0.8f); seq_live(0, 60, 0.8f); seq_live(0, 64, 0.8f); double b0 = beat; i64 t0 = now; go(120, 2.2); int k = 0; for (int i = 0; i < nl && k < 7; i++) if (lg[i].vel > 0) { CHECK(lg[i].note == ex[m][k], "arp mode %d note %d is %d", m, k, lg[i].note); double b = b0 + (lg[i].t - t0) * B(120), g = b * 4 - floor(b * 4 + 0.5); if (k) CHECK(fabs(g) < 4 * B(120) * 1.01, "arp off grid %f", g); k++; }
    CHECK(k == 7, "arp notes %d", k); for (int i = 0; i < 100; i++) blk(0); CHECK(nl > 30, "arp goes on while the clock stands: %d", nl); seq_live(0, 60, 0); seq_live(0, 64, 0); seq_live(0, 67, 0); CHECK(!sounding(), "arp ends"); nl = 0; go(120, 1); CHECK(!nl, "arp silent"); }
  static const double rate[7] = { .25, .5, 1 / 3.0, .25, 1 / 6.0, .125, 1 }; printf("arp notes in 8 beats per rate:"); for (int r = 0; r < 7; r++) { fresh(0); seq_cmd(C_ARP, 1, SEQ_ARP(4, r, 1), 0); go(120, 0.01); seq_live(1, 50, 0.7f); seq_live(1, 55, 0.7f); go(120, 8 - beat - 0.03); printf(" %d", ons(1)); CHECK(ons(1) == (int)(8 / rate[r] + 0.5), "rate %d", r); seq_cmd(C_ALLOFF, 1, 0, 0); CHECK(!sounding(), "all off"); } printf("\n");
}
static int count(int part) { int n = 0; for (int s = 0; s < 32; s++) n += __builtin_popcount(part < 3 ? seq_pattern(part, s) >> 8 & 1 : seq_pattern(part, s)); return n; }
static void t_make(void) {
  fresh(0); seq_cmd(C_SEQ_LEN, 3, 8, 0); seq_cmd(C_SEQ_CLEAR, 3, SEQ_EUCLID(3, 0, 8), 0); u32 m = 0; for (int s = 0; s < 8; s++) m |= (seq_pattern(3, s) >> 8 & 1) << s; CHECK(m == 0x49, "euclid 3 of 8: %x", m); // x--x--x-
  for (int len = 1; len <= 32; len++) for (int h = 0; h <= len; h++) { seq_cmd(C_SEQ_LEN, 3, len, 0); seq_cmd(C_SEQ_CLEAR, 3, SEQ_EUCLID(h, len & 7, 8), 0); CHECK(count(3) == h, "euclid %d of %d gives %d", h, len, count(3)); }
  seq_cmd(C_SEQ_LEN, 3, 16, 0); int lo[5], hi[5]; for (int p = 0; p < 5; p++) { lo[p] = 999; hi[p] = 0; for (int i = 1; i < 200; i++) { seq_cmd(C_SEQ_CLEAR, p, SEQ_RANDOM(i), 0.5f); int c = count(p); if (c < lo[p]) lo[p] = c; if (c > hi[p]) hi[p] = c; } CHECK(hi[p] > 0 && lo[p] > 0, "random part %d %d..%d", p, lo[p], hi[p]); }
  printf("random patterns, notes per pattern:"); for (int p = 0; p < 5; p++) printf(" %d-%d", lo[p], hi[p]); printf("\n");
  seq_init(); int notes = 0; eng_view v = { 0 }; for (int i = 0; i < 12; i++) for (int p = 0; p < 4; p++) { seq_cmd(C_SEQ_PAT, p, i, 0); seq_view(&v); int c = count(p); notes += c; CHECK(c > 0, "factory pattern %d part %d is empty", i, p); CHECK(v.pat_len[p] == 16 || v.pat_len[p] == 32, "factory length %d", v.pat_len[p]);
      for (int s = 0; p < 3 && s < 32; s++) { u32 q = seq_pattern(p, s); int lo2 = p == 2 ? 26 : 50; if (q) CHECK((int)(q & 127) >= lo2 && (q & 127) <= (p == 2 ? 50 : 84), "factory %d part %d note %d", i, p, q & 127); if (q || (seq_cell_get(p, s, 0) & 128)) CHECK(s < v.pat_len[p], "beyond the end"); } }
  printf("factory: 12 patterns x 4 parts, %d notes\n", notes);
}
static void t_storm(void) { // everything at once, with a clock that does what it wants
  int total = 0; bool down[5][128];
  for (int round = 0; round < 60; round++) {
    seq_init(); memset(on_cnt, 0, sizeof on_cnt); memset(midi_on, 0, sizeof midi_on); memset(down, 0, sizeof down); nl = 0; beat = R(4000) * 0.01 - 20; seq_cmd(C_SEQ_RUN, 0, 1, 0); double bpf = B(120);
    for (int i = 0; i < 4000; i++) {
      if (!R(20)) switch (R(14)) {
        case 0: bpf = B(60 + R(140)); break; case 1: bpf = 0; break; case 2: bpf = -B(R(200)); break; case 3: beat += R(1000) * 0.03 - 15; break; case 4: beat += R(100) * 0.004 - 0.2; break;
        case 5: seq_cmd(C_SEQ_PAT, R(5), R(16), 0); break; case 6: seq_cmd(C_ARP, R(3), R(6) | R(7) << 8 | R(4) << 16, 0); break; case 7: seq_cmd(C_SCALE, R(12), R(8), 0); break; case 8: seq_cmd(C_SEQ_REC, 0, 2, 0); break;
        case 9: if (!R(4)) seq_cmd(C_SEQ_RUN, 0, 2, 0); break; case 10: seq_cmd(C_SEQ_CLEAR, R(5), R(10) | R(65536) << 8 , 0.7f); break; case 11: seq_cmd(C_SWING, 0, 0, R(100) * 0.01f); break; case 12: seq_cmd(C_SEQ_LEN, R(5), R(40), 0); break;
        case 13: { int p = R(5), s = R(32); cell(p, s, R(16), R(5), R(8), R(2), R(2)); if (R(2)) seq_cmd(C_SEQ_STEP, p, s | R(128) << 8 | R(2) << 16, R(10) * 0.1f); } break; }
      if (!R(6)) { int p = R(5), n = p > 2 ? R(16) : 40 + R(40); if (down[p][n]) seq_live(p, n, 0); else seq_live(p, n, 0.1f + R(9) * 0.1f); down[p][n] = !down[p][n]; }
      blk(bpf);
    }
    for (int p = 0; p < 5; p++) for (int n = 0; n < 128; n++) if (down[p][n]) seq_live(p, n, 0);
    if (round & 1) seq_cmd(C_SEQ_RUN, 0, 0, 0); else for (int i = 0; i < 300; i++) blk(0); // either stop the sequencer, or only the clock (2.3 s)
    int s = sounding(); CHECK(!s, "round %d: %d notes hang", round, s); total += nl;
  }
  printf("storm: 60 rounds of 31 s, %d events, no hanging note allowed; offsets outside the block %d, out of order %d, bad values %d\n", total, bad_off, bad_order, bad_note);
}
static u32 sum(void) { u32 h = 5381; eng_view v = { 0 }; for (int i = 0; i < 16; i++) { for (int p = 0; p < 5; p++) seq_cmd(C_SEQ_PAT, p, i, 0); seq_view(&v); for (int p = 0; p < 5; p++) { h = h * 33 + v.pat_len[p]; for (int s = 0; s < 32; s++) for (int c = 0; c < 16; c++) h = h * 33 ^ seq_cell_get(p, s, c); } } return h; }
static void t_file(void) {
  seq_init(); u32 fac = sum(); CHECK(seq_save("x") == 0, "save"); u32 small = fsize; for (int p = 0; p < 5; p++) { seq_cmd(C_SEQ_PAT, p, 12 + R(4), 0); seq_cmd(C_SEQ_CLEAR, p, SEQ_RANDOM(9), 0.8f); seq_cmd(C_SEQ_LEN, p, 7 + p, 0); } seq_cmd(C_SWING, 0, 0, 0.25f); seq_cmd(C_SCALE, 9, 3, 0); seq_cmd(C_ARP, 1, SEQ_ARP(3, 4, 2), 0);
  u32 a = sum(); seq_cmd(C_SEQ_PAT, 2, 6, 0); CHECK(a != fac && seq_save("x") == 0, "save"); u32 size = fsize; seq_init(); CHECK(sum() == fac, "init"); CHECK(seq_load("x") == 0, "load"); eng_view v = { 0 }; seq_view(&v);
  CHECK(v.pattern[2] == 6 && fabsf(v.swing - 0.25f) < 0.003f && v.scale == 3 && v.root == 9 && v.arp[1] == 3, "settings come back"); CHECK(sum() == a, "cells come back");
  static u8 good[300000]; memcpy(good, file, size); int bad = 0, tried = 0; seq_init();
  for (u32 i = 0; i < size; i += 1 + i / 40) for (int b = 0; b < 8; b += 3) { file[i] ^= 1 << b; tried++; if (seq_load("x") != -2) bad++; file[i] = good[i]; }
  for (u32 n = 0; n < size; n += 1 + n / 20) { fsize = n; tried++; if (seq_load("x") >= 0) bad++; } fsize = size + 1; if (seq_load("x") != -2) bad++; fsize = size; fail_read_at = size / 2; if (seq_load("x") != -2) bad++; fail_read_at = ~0u;
  CHECK(!bad, "%d damaged files accepted", bad); CHECK(sum() == fac, "song touched by a damaged file"); fail_write = true; CHECK(seq_save("x") < 0, "write error reported"); fail_write = false; memcpy(file, good, size); fsize = size; CHECK(seq_load("x") == 0 && sum() == a, "good file after all that");
  // load while playing
  seq_cmd(C_SEQ_RUN, 0, 1, 0); go(120, 3.3); CHECK(seq_load("x") == 0, "load while playing"); go(120, 9); seq_cmd(C_SEQ_RUN, 0, 0, 0); CHECK(!sounding(), "load while playing hangs");
  printf("song file: factory %u bytes, with 5 more patterns %u; %d damaged files refused\n", small, size, tried + 2);
}
static void t_review(void) { // defects found by the second reader
  // looped pads: a sequenced hit restarts the loop (no toggle), stop ends it; a loop that the player started goes on
  fresh(0); loop_pads = 1 << 3 | 1 << 5; loop_live = unmarked = 0; for (int s = 0; s < 16; s += 4) step(4, s, 3, 0.7f);
  seq_cmd(C_SEQ_RUN, 0, 1, 0); for (int i = 0; i < 4; i++) { go(120, i ? 1 : 0.1); CHECK(loop_live >> 3 & 1, "sequenced loop pad toggled off by hit %d", i); } CHECK(!unmarked, "sequenced hits are not marked for the sampler");
  seq_live(4, 5, 1); CHECK(unmarked == 1 << 5, "live hit marked as sequenced"); seq_live(4, 5, 0); seq_cmd(C_SEQ_RUN, 0, 0, 0); CHECK(loop_live == 1 << 5, "loops after stop: %x", loop_live); seq_cmd(C_ALLOFF, 4, 0, 0); CHECK(!loop_live, "all off leaves a loop"); loop_pads = 0;
  // a step played while the clock is almost still
  fresh(4 - 1e-7); step(2, 0, 40, 0.7f); step(3, 0, 1, 0.7f); cell(3, 0, 1, 4, 7, 0, 0); seq_cmd(C_SEQ_RUN, 0, 1, 0); for (int i = 0; i < 4; i++) blk(1e-8); CHECK(ons(2) == 1, "slow step"); for (int i = 0; i < 400; i++) blk(0); CHECK(!sounding(), "note hangs after the clock crept to a stop");
  fresh(0); go(120, 1); seq_cmd(C_ARP, 0, 1, 0); seq_live(0, 60, 0.7f); go(120, 1); for (int i = 0; i < 20; i++) blk(1e-8); nl = 0; for (int i = 0; i < 640; i++) blk(0); CHECK(ons(0) > 20, "arpeggio stuck after the clock crept to a stop: %d", ons(0)); seq_live(0, 60, 0); CHECK(!sounding(), "arp off");
  // the arpeggiator free-runs while the clock stands: nothing may be recorded then
  fresh(0); seq_cmd(C_ARP, 1, 1, 0); seq_cmd(C_SEQ_RUN, 0, 1, 0); go(120, 0.3); seq_cmd(C_SEQ_REC, 0, 1, 0); for (int i = 0; i < 3; i++) blk(0); seq_live(1, 60, 0.7f); for (int i = 0; i < 400; i++) blk(0); { int c = 0; for (int s = 0; s < 16; s++) c += seq_pattern(1, s) != 0; CHECK(c <= 1, "arp recorded %d steps while the clock stood", c); } seq_live(1, 60, 0);
  // loading a song with another arpeggiator rate while a key is held
  fresh(0); seq_cmd(C_ARP, 0, SEQ_ARP(1, 5, 1), 0); CHECK(!seq_save("x"), "save"); seq_cmd(C_ARP, 0, SEQ_ARP(1, 6, 1), 0); beat = 1000; go(120, 1); seq_live(0, 60, 0.7f); go(120, 1); CHECK(!seq_load("x"), "load"); nl = 0; blk(B(120)); CHECK(nl <= 4, "%d events in one block after a load", nl); nl = 0; go(120, 4); CHECK(abs(ons(0) - 32) <= 1, "arp rate after load: %d", ons(0)); seq_live(0, 60, 0); CHECK(!sounding(), "arp off");
  // a hit just before the bar on which the pattern changes belongs to the new pattern
  fresh(0); seq_cmd(C_SEQ_RUN, 0, 1, 0); seq_cmd(C_SEQ_REC, 0, 1, 0); go(120, 2); seq_cmd(C_SEQ_PAT, 3, 13, 0); seq_cmd(C_SEQ_PAT, 1, 13, 0); go(120, 3.95 - beat); nl = 0; seq_live(3, 7, 0.9f); seq_live(1, 60, 0.7f); go(120, 0.7); seq_live(1, 60, 0);
  CHECK(seq_pattern(3, 0) == 1 << 7 && (seq_pattern(1, 0) & 0x1FF) == (60 | 256) && seq_cell_get(1, 1, 0) == 128 && seq_cell_get(1, 2, 0) == 128, "hit before the pattern change: %x %x %x", seq_pattern(3, 0), seq_pattern(1, 0), seq_cell_get(1, 1, 0)); CHECK(ons(3) == 1, "plays once");
  seq_cmd(C_SEQ_RUN, 0, 0, 0); seq_cmd(C_SEQ_PAT, 3, 0, 0); CHECK(!seq_pattern(3, 0), "recorded into the old pattern");
  // a pattern still waiting when the sequencer stops is there at once
  fresh(0); seq_cmd(C_SEQ_RUN, 0, 1, 0); go(120, 1); seq_cmd(C_SEQ_PAT, 0, 5, 0); seq_cmd(C_SEQ_RUN, 0, 0, 0); eng_view v = { 0 }; seq_view(&v); CHECK(v.pattern[0] == 5, "waiting pattern after stop");
  // pads have no factory patterns: asking for one must not wipe the pattern. A fill without a note must sound
  fresh(0); step(4, 0, 3, 0.7f); seq_cmd(C_SEQ_CLEAR, 4, SEQ_FACTORY(2), 0); CHECK(seq_pattern(4, 0) == 8, "pads wiped"); seq_cmd(C_SEQ_CLEAR, 2, SEQ_EUCLID(4, 0, 0), 0); CHECK((seq_pattern(2, 0) & 127) > 0, "fill without a note");
  // held keys do not write into a pattern that has just been cleared
  fresh(0); seq_cmd(C_SEQ_RUN, 0, 1, 0); seq_cmd(C_SEQ_REC, 0, 1, 0); go(120, 0.1); seq_live(1, 60, 0.7f); go(120, 0.5); seq_cmd(C_SEQ_CLEAR, 1, 0, 0); go(120, 1); { u32 any = 0; for (int s = 0; s < 32; s++) any |= seq_cell_get(1, s, 0); CHECK(!any, "cleared pattern has cells"); } seq_live(1, 60, 0);
  // details that nothing above would notice if they broke
  const double F = 0.25 / B(120);
  fresh(0); step(1, 0, 60, 0.8f); cell(1, 0, 0, 4, 7, 0, 0); seq_cmd(C_SEQ_RUN, 0, 1, 0); go(120, 1); { const int x[] = { 60,1, 60,0, 60,1, 60,0, 60,1, 60,0, 60,1, 60,0 }; CHECK(seq_is("synth ratchet", 8, x), "synth ratchet"); for (int i = 1; i < 4; i++) CHECK(fabs((double)(lg[i * 2].t - lg[0].t) - i * F / 4) < 1.01 && lg[i * 2].vel < lg[0].vel * 0.95f, "ratchet %d", i); }
  fresh(0); step(1, 0, 60, 0.8f); seq_live(1, 60, 0.8f); nl = 0; seq_cmd(C_SEQ_RUN, 0, 1, 0); go(120, 1); { const int x[] = { 60,0, 60,1 }; CHECK(seq_is("same note live and sequenced", 2, x), "struck again, and the key keeps it"); } seq_live(1, 60, 0); CHECK(!sounding(), "shared note ends");
  fresh(0); seq_cmd(C_ARP, 1, SEQ_ARP(1, 1, 1), 0); go(120, 0.01); seq_live(1, 60, 0.8f); go(120, 1.9); { int n = 0; for (int i = 0; i + 1 < nl; i++) if (lg[i].vel > 0) { double g = (lg[i + 1].t - lg[i].t) * B(120); CHECK(g > 0.28 && g < 0.32 && !(lg[i + 1].vel > 0), "arp note length %f", g); n++; } CHECK(n >= 3, "arp notes"); } seq_live(1, 60, 0);
  fresh(0); seq_cmd(C_SCALE, 9, 6, 0); seq_cmd(C_ARP, 0, 5, 0); seq_live(0, 57, 0.8f); { const int x[] = { 57,1, 60,1, 64,1 }; CHECK(seq_is("pentatonic chord", 3, x), "chord in the pentatonic scale"); } seq_live(0, 57, 0);
  // a note held into the first step of the next pattern; both steps 0 differ
  fresh(0); step(2, 15, 40, 0.7f); seq_cmd(C_SEQ_PAT, 2, 13, 0); seq_cmd(C_SEQ_LEN, 2, 12, 0); cell(2, 0, 0, 1, 7, 0, 1); seq_cmd(C_SEQ_PAT, 2, 0, 0); seq_cmd(C_SEQ_LEN, 2, 16, 0); seq_cmd(C_SEQ_RUN, 0, 1, 0); go(120, 14); nl = 0; seq_cmd(C_SEQ_PAT, 2, 13, 0); go(120, 2.9); { const int x[] = { 40,1, 40,0 }; CHECK(seq_is("hold across the change", 2, x) && fabs((double)(lg[1].t - lg[0].t) - 1.6 * F) < 2, "hold across the change"); }
  // the deck loops inside a bar: the new pattern joins at the same place in the bar
  fresh(0); seq_cmd(C_SEQ_PAT, 3, 13, 0); for (int s = 0; s < 16; s++) step(3, s, s, 0.8f); seq_cmd(C_SEQ_PAT, 3, 0, 0); seq_cmd(C_SEQ_RUN, 0, 1, 0); beat = 1; seq_cmd(C_SEQ_PAT, 3, 13, 0); for (int i = 0; i < 3000; i++) { double b = beat; int n = nl; blk(B(120)); if (nl > n) CHECK(lg[n].note == (int)ceil(b * 4 - 1e-9), "step %d at beat %f", lg[n].note, b); if (beat >= 2) beat -= 1; } CHECK(nl > 50, "joined");
  // swing moved between the two steps of a pair: the pair keeps its old length
  ladder(); seq_cmd(C_SWING, 0, 0, 0.5f); blk(B(120)); seq_cmd(C_SWING, 0, 0, 0); go(120, 0.7); CHECK(nl == 3 && lg[1].t - lg[0].t > 1.2 * F && fabs((double)lg[2].t - 2 * F) < 1.01, "swing inside a pair: %d %d", (int)lg[1].t, (int)lg[2].t);
  // velocities that are not numbers or too large
  fresh(0); { f32 bad[] = { NAN, INFINITY, 7 }; for (int i = 0; i < 3; i++) for (int p = 0; p < 5; p++) { seq_live(p, 5, bad[i]); seq_live(p, 5, 0); } } CHECK(!sounding(), "bad velocity hangs");
}
static void t_groove(void) { // step locks, chain, recorded effects, 6/8, retrigger, song file
  fresh(0); nlock = 0; step(4, 0, 2, 0.8f); step(4, 4, 2, 0.8f); seq_cmd(C_SEQ_LOCK, 4, 4 | 2 << 8, 7); seq_cmd(C_SEQ_LOCK, 4, 4 | 2 << 8 | 1 << 16, 0.25f); seq_cmd(C_SEQ_LOCK, 4, 4 | 2 << 8 | 2 << 16, 1); step(4, 8, 2, 0.8f); seq_cmd(C_SEQ_LOCK, 4, 8 | 2 << 8, -5); seq_cmd(C_SEQ_LOCK, 4, 8 | 2 << 8 | 8 << 16, 0);
  seq_cmd(C_SEQ_RUN, 0, 1, 0); go(120, 3.5); CHECK(nlock == 3 && !locks[0] && locks[1] == (71 | 51 << 8 | 201u << 16) && !locks[2], "pad locks: %d %x %x %x", nlock, locks[0], locks[1], locks[2]);
  step(4, 4, 2, 0.8f); CHECK(seq_cell_get(4, 4, 2) >> 8 == (71 | 51 << 8 | 201u << 16), "a loudness change keeps the locks");
  fresh(0); step(0, 0, 60, 0.8f); step(0, 4, 62, 0.8f); seq_cmd(C_SEQ_LOCK, 0, 4 | 2 << 16, 0.5f); step(0, 8, 64, 0.8f); seq_cmd(C_SEQ_RUN, 0, 1, 0); go(120, 0.5); CHECK(cutoff[0] < 0, "no lock"); go(120, 1); CHECK(cutoff[0] == 0.5f && ons(0) == 2, "synth lock %.2f, %d notes", (double)cutoff[0], ons(0)); go(120, 1); CHECK(cutoff[0] < 0 && ons(0) == 3, "the next note has its own filter again");
  seq_cmd(C_ARP, 0, 5, 0); fresh(0); seq_cmd(C_ARP, 0, 5, 0); step(0, 0, 60, 0.8f); seq_cmd(C_SEQ_LOCK, 0, 2 << 16, 0.5f); seq_cmd(C_SEQ_RUN, 0, 1, 0); go(120, 0.5); CHECK(ons(0) == 3 && cutoff[0] == 0.5f, "chord with a lock: %d notes", ons(0));
  fresh(0); step(3, 0, 5, 0.8f); seq_cmd(C_SEQ_LOCK, 3, 5 << 8, 12); seq_cmd(C_SEQ_LOCK, 3, 5 << 8 | 2 << 16, 0.3f); seq_cmd(C_SEQ_RUN, 0, 1, 0); memset(on_cnt, 0, sizeof on_cnt); int bn = bad_note; go(120, 0.5); CHECK(bad_note == bn + 1 && last_drum == (5 | 76 << 8) && cutoff[3] > 0.29f, "drum lock: note %x", last_drum); bad_note = bn;
  // pads played as a scale are recorded with their pitch
  fresh(0); nlock = 0; seq_cmd(C_SEQ_RUN, 0, 1, 0); seq_cmd(C_SEQ_REC, 0, 1, 0); go(120, 1.01); seq_cmd(C_PAD, 6, 64 + 5, 0.8f); go(120, 0.2); seq_cmd(C_PAD, 6, 64 + 5, 0); CHECK(nlock == 1 && locks[0] == 69 && (seq_cell_get(4, 4, 6) >> 8 & 255) == 69, "scale note %x cell %x", locks[0], seq_cell_get(4, 4, 6)); seq_cmd(C_SEQ_REC, 0, 0, 0); go(120, 4); CHECK(nlock == 2 && locks[1] == 69, "and played back: %d", nlock);
  // chain: A for one bar, B for two bars, A again and round
  fresh(0); for (int p = 0; p < 3; p++) { seq_cmd(C_SEQ_PAT, 3, 12 + p, 0); seq_cmd(C_SEQ_CLEAR, 3, 0, 0); seq_cmd(C_SEQ_LEN, 3, 16, 0); step(3, 0, p, 0.8f); }
  seq_cmd(C_SEQ_PAT, 3, 12, 0); seq_cmd(C_CHAIN, CHAIN_ADD, 0, 0); seq_cmd(C_SEQ_PAT, 3, 13, 0); seq_cmd(C_CHAIN, CHAIN_ADD, 2, 0); seq_cmd(C_SEQ_PAT, 3, 14, 0); seq_cmd(C_CHAIN, CHAIN_ADD, 1, 0); seq_cmd(C_CHAIN, CHAIN_ON, 1, 0); seq_cmd(C_SEQ_RUN, 0, 1, 0); nl = 0; go(120, 8 * 4 - 1);
  { static const int W[8] = { 0, 1, 1, 2, 0, 1, 1, 2 }; bool ok = nl == 8; for (int i = 0; ok && i < 8; i++) ok = lg[i].note == W[i] && fabs((double)lg[i].t - i * 4 * 60 / 120.0 * SR) <= 1; CHECK(ok, "chain order (%d hits)", nl); }
  seq_cmd(C_CHAIN, CHAIN_DEL, 1, 0); nl = 0; go(120, 16); CHECK(nl == 4 && lg[0].note != 1 && lg[1].note != 1 && lg[2].note != 1 && lg[0].note != lg[1].note, "an entry deleted while it plays"); seq_cmd(C_CHAIN, CHAIN_CLEAR, 0, 0); go(120, 8); { u8 e[6]; CHECK(seq_chain_get(0, e) == 0, "cleared"); } seq_cmd(C_SEQ_RUN, 0, 0, 0);
  for (int i = 0; i < 200; i++) seq_cmd(C_CHAIN, CHAIN_ADD, 0, 0); { u8 e[6]; CHECK(seq_chain_get(127, e) == 128 && e[5] == 1, "128 entries at most"); } seq_cmd(C_CHAIN, CHAIN_CLEAR, 0, 0);
  // effects: recorded while held, played back at the same steps
  fresh(0); seq_cmd(C_SEQ_RUN, 0, 1, 0); seq_cmd(C_SEQ_REC, 0, 1, 0); go(120, 1.01); nfx = 0; seq_cmd(C_PUNCH, 0, PU_REVERSE, 0); go(120, 0.5); seq_cmd(C_PUNCH, 0, 0, 0); CHECK(nfx == 2 && fx_log[0] == PU_REVERSE && !fx_log[1], "live effect %d", nfx); seq_cmd(C_SEQ_REC, 0, 0, 0);
  CHECK(!seq_punch_get(3) && seq_punch_get(4) == PU_REVERSE && seq_punch_get(5) == PU_REVERSE && seq_punch_get(6) == PU_REVERSE && !seq_punch_get(7), "recorded steps"); nfx = 0; i64 t0 = now; double b0 = beat; go(120, 5 - b0 + 1); CHECK(nfx == 2 && fx_log[0] == PU_REVERSE && fabs((double)(fx_at[0] - t0) - (5 - b0) * SR / 2) < 1.1 && !fx_log[1], "played back: %d changes", nfx);
  seq_cmd(C_SEQ_REC, 0, 1, 0); seq_cmd(C_PUNCH, 0, PU_CLEAR, 0); go(120, 4); seq_cmd(C_PUNCH, 0, 0, 0); { int n = 0; for (int i = 0; i < 16; i++) n += seq_punch_get(i); CHECK(!n, "erased"); }
  // 6/8: three of four steps, spread evenly
  ladder(); seq_cmd(C_PUNCH, 0, PU_SIX, 0); nl = 0; seq_cmd(C_SEQ_RUN, 0, 0, 0); beat = 0; now = 0; seq_cmd(C_SEQ_RUN, 0, 1, 0); nl = 0; go(120, 6.9); { int bad = 0; for (int i = 6; i < nl; i++) { double x = (double)lg[i].t / (SR / 2.0) * 3; if (fabs(x - floor(x + .5)) > 0.01 || (lg[i].note & 3) == 3) bad++; } CHECK(!bad && nl >= 20 && nl <= 22, "6/8: %d notes, %d off", nl, bad); } seq_cmd(C_PUNCH, 0, 0, 0); go(120, 2.1); nl = 0; double q = floor(beat) + 1; go(120, q - beat); nl = 0; go(120, 4); CHECK(nl == 16, "and back to 16 steps a bar: %d", nl);
  // retrigger: the pattern starts again while held, and is where it would have been afterwards
  ladder(); go(120, 1.4); nl = 0; seq_cmd(C_PUNCH, 0, PU_RETRIG, 0); go(120, 1); CHECK(nl == 4 && lg[0].note == 0 && lg[3].note == 3, "retrigger %d", lg[0].note); seq_cmd(C_PUNCH, 0, 0, 0); nl = 0; go(120, 0.5); CHECK(lg[0].note == 10, "afterwards step %d", lg[0].note);
  // song file: everything back, files of version 1 still load
  fresh(0); step(4, 3, 9, 0.8f); seq_cmd(C_SEQ_LOCK, 4, 3 | 9 << 8 | 2 << 16, 0.7f); seq_cmd(C_CHAIN, CHAIN_ADD, 3, 0); S_fx(); for (int i = 0; i < 16; i++) for (int j = 0; j < SMP_NPSET; j++) psets[i][j] = (u8)(i * 7 + j); u32 cell0 = seq_cell_get(4, 3, 9); CHECK(!seq_save("x"), "save");
  memset(psets, 0, sizeof psets); put_n = 0; seq_init(); CHECK(!seq_load("x"), "load"); blk(0); { u8 e[6] = { 0 }; CHECK(put_n == NPADS && psets[5][3] == 38 && seq_cell_get(4, 3, 9) == cell0 && seq_chain_get(0, e) == 1 && e[5] == 3 && seq_punch_get(2) == PU_OCTUP, "song: pads %d cell %x", put_n, seq_cell_get(4, 3, 9)); }
}
static void t_mpc(void) {
  const double one = 0.25 / B(120);
  // pads of all banks: 16 different ones fit, the 17th is reported
  fresh(0); eng_view v = { 0 }; for (int i = 0; i < 17; i++) step(4, i, i * 7, 0.8f); seq_view(&v); int found = 0; for (int i = 0; i < 17; i++) found += (seq_cell_get(4, i, i * 7) & 1); CHECK(found == 16 && v.seq_lost == 1, "%d pads, %d lost", found, v.seq_lost);
  seq_cmd(C_SEQ_LEN, 4, 128, 0); seq_cmd(C_SEQ_RUN, 0, 1, 0); go(120, 4.1); int ok = 0; for (int i = 0; i < nl; i++) if (lg[i].vel > 0) ok += lg[i].part == 4 && lg[i].note == ok * 7; CHECK(ok == 16, "%d in order", ok); seq_cmd(C_BANK, 1, 0, 0); CHECK(seq_pattern(4, 3) == 1u << 5 && !seq_pattern(4, 1), "bank view %x %x", seq_pattern(4, 3), seq_pattern(4, 1));
  // a pad held in bank C is recorded with its length and released as itself
  fresh(0); seq_cmd(C_SEQ_RUN, 0, 1, 0); seq_cmd(C_SEQ_REC, 0, 1, 0); go(120, 0.01); seq_cmd(C_PAD, 35, 0, 0.8f); go(120, 1); seq_cmd(C_PAD, 35, 0, 0); go(120, 0.3); seq_cmd(C_SEQ_REC, 0, 0, 0); CHECK(seq_cell_get(4, 0, 35) & 1 && (seq_cell_get(4, 2, 35) & 129) == 128, "held pad"); nl = 0; go(120, 4); int on = 0, off = 0; for (int i = 0; i < nl; i++) if (lg[i].note == 35) { if (lg[i].vel > 0) on++; else off++; } CHECK(on == 1 && off >= 1, "%d on %d off", on, off);
  // 8 bars
  fresh(0); seq_cmd(C_SEQ_LEN, 3, 128, 0); step(3, 127, 2, 0.8f); step(3, 0, 1, 0.8f); seq_cmd(C_SEQ_RUN, 0, 1, 0); go(120, 31.9); CHECK(ons(3) == 2 && fabs(lg[nl - 1].t - 127 * one) < 2, "last step of 8 bars");
  fresh(0); step(2, 3, 40, 0.5f); seq_cmd(C_SEQ_CLEAR, 2, SEQ_DOUBLE, 0); seq_view(&v); CHECK(v.pat_len[2] == 32 && seq_cell_get(2, 19, 0) == seq_cell_get(2, 3, 0), "double");
  // loose timing: notes played beside the grid come back where they were played, scaled by the amount
  double err[3] = { 0 }; int cntn[3] = { 0 };
  for (int q = 0; q < 3; q++) { f32 am = q * 0.5f; fresh(0); seq_cmd(C_LOOSE, 0, 0, am); seq_cmd(C_SEQ_RUN, 0, 1, 0); seq_cmd(C_SEQ_REC, 0, 1, 0); static double want[8]; double play[8]; int nw = 0; i64 t0 = 0; (void)t0;
    for (int b = 0; b < 250; b++) { for (int k = 0; k < 8; k++) { play[k] = k * 0.5 + (k & 1 ? 0.07 : k ? -0.06 : 0.02); if (beat <= play[k] && beat + B(120) * BLK > play[k]) { double g = k * 0.5; want[nw++] = g + (beat - g) * (double)am; seq_live(3, k, 0.8f); } } blk(B(120)); }
    seq_cmd(C_SEQ_REC, 0, 0, 0); while (beat < 3.9) blk(B(120)); nl = 0; i64 n0 = now; double b0 = beat; while (beat < 7.8) blk(B(120));
    for (int i = 0; i < nl; i++) if (lg[i].vel > 0) { double at = b0 + (lg[i].t - n0) * B(120) - 4; int k = lg[i].note; double e = fabs(at - want[k]) / B(120); if (e > err[q]) err[q] = e; cntn[q]++; } }
  printf("timing as played: %d %d %d hits, off by %.0f, %.0f and %.0f frames at 0, 50 and 100 %%\n", cntn[0], cntn[1], cntn[2], err[0], err[1], err[2]); for (int q = 0; q < 3; q++) CHECK(cntn[q] == 8 && err[q] < 40, "loose %d", q);
  // note repeat: on the grid at every rate, stops with the key, recorded so that it plays back the same
  static const double rr[9] = { 1, 1, .5, 1 / 3., .25, 1 / 6., .125, 1 / 12., .0625 };
  for (int q = 1; q <= 8; q++) { fresh(0); seq_cmd(C_REPEAT, 0, q, 0); seq_cmd(C_SEQ_RUN, 0, 1, 0); seq_cmd(C_SEQ_REC, 0, 1, 0); blk(B(120)); seq_live(3, 5, 0.8f); seq_live(4, 70, 0.8f); go(120, 1.95); seq_live(3, 5, 0); seq_live(4, 70, 0); seq_cmd(C_REPEAT, 0, 0, 0); seq_cmd(C_SEQ_REC, 0, 0, 0);
    int a = 0, b = 0, late = 0; double e = 0; for (int i = 0; i < nl; i++) if (lg[i].vel > 0) { if (lg[i].part == 3) a++; else b++; double x = lg[i].t * B(120) / rr[q], d = fabs(x - rint(x)) * rr[q] / B(120); if (i > 1 && d > e) e = d; if (d > 2) late++; }
    int wantn = (int)(2 / rr[q] + 0.01); go(120, 1.99); nl = 0; i64 t0 = now; double bb = beat; go(120, 2.03); int c = 0; double e2 = 0; for (int i = 0; i < nl; i++) if (lg[i].vel > 0 && lg[i].part == 3) { c++; double x = (bb + (lg[i].t - t0) * B(120)) / rr[q], d = fabs(x - rint(x)) * rr[q] / B(120); if (d > e2) e2 = d; }
    CHECK(a == wantn && b == wantn && late <= 2 && abs(c - wantn) <= 1 && e2 < 60, "repeat %d: %d %d of %d, off by %.1f, played back %d off by %.0f", q, a, b, wantn, e, c, e2); }
  printf("note repeat: 8 rates on the grid, recorded and played back\n");
  // knobs: recorded, played back, untouched after stop
  fresh(0); pv[CH_PADS][P_FILTER] = 0.5f; seq_cmd(C_SEQ_RUN, 0, 1, 0); seq_cmd(C_SEQ_REC, 0, 1, 0); blk(B(120)); while (beat < 3.95) { turn(CH_PADS, P_FILTER, (f32)(beat / 4)); blk(B(120)); } seq_cmd(C_SEQ_REC, 0, 0, 0); while (beat < 5) blk(B(120)); double ke = 0; while (beat < 7.6) { blk(B(120)); double d = fabs((double)pv[CH_PADS][P_FILTER] - (beat - 4) / 4); if (d > ke) ke = d; }
  seq_view(&v); int kn = v.knobs; autos = 0; seq_cmd(C_SEQ_RUN, 0, 0, 0); blk(B(120)); CHECK(kn == 1 && ke < 0.08 && pv[CH_PADS][P_FILTER] == 0.5f, "knob: %d lanes, off by %.3f, back to %.2f", kn, ke, (double)pv[CH_PADS][P_FILTER]); printf("knob recording: off by %.3f at most, back to its place at the stop\n", ke);
  seq_cmd(C_SEQ_RUN, 0, 1, 0); go(120, 1); turn(CH_PADS, P_FILTER, 0.9f); blk(B(120)); CHECK(pv[CH_PADS][P_FILTER] == 0.9f, "the finger wins"); seq_cmd(C_SEQ_CLEAR, 0, SEQ_KNOBS, 0); blk(B(120)); seq_view(&v); CHECK(!v.knobs && pv[CH_PADS][P_FILTER] == 0.9f, "knobs cleared");
  // whole patterns: used, delete, copy, delete all; with and without the others
  fresh(0); seq_cmd(C_SEQ_CLEAR, 0, SEQ_DEL_ALL(1), 0); { int u = 0; for (int p = 0; p < 5; p++) for (int i = 0; i < NPAT; i++) u += seq_used(p, i); CHECK(!u, "%d patterns left after delete all", u); }
  step(1, 5, 60, 0.8f); step(3, 0, 2, 0.8f); step(4, 1, 50, 0.8f); seq_cmd(C_SEQ_LEN, 3, 32, 0); CHECK(seq_used(1, 0) && seq_used(3, 0) && seq_used(4, 0) && !seq_used(0, 0) && !seq_used(3, 1) && !seq_used(5, 0) && !seq_used(0, 16), "used");
  seq_cmd(C_SEQ_CLEAR, 3, SEQ_DUP(6, 1), 0); for (int p = 0; p < 5; p++) seq_cmd(C_SEQ_PAT, p, 6, 0); seq_view(&v); CHECK(seq_used(1, 6) && seq_used(3, 6) && seq_cell_get(4, 1, 50) & 1 && v.pat_len[3] == 32 && !seq_used(0, 6) && seq_used(3, 0), "copy of all parts");
  seq_cmd(C_SEQ_CLEAR, 3, SEQ_DEL(6, 0), 0); seq_view(&v); CHECK(!seq_used(3, 6) && v.pat_len[3] == 16 && seq_used(1, 6), "delete in one part"); seq_cmd(C_SEQ_UNDO, 0, 0, 0); seq_view(&v); CHECK(seq_used(3, 6) && v.pat_len[3] == 32, "and back");
  seq_cmd(C_SEQ_CLEAR, 2, SEQ_DEL(0, 1), 0); CHECK(!seq_used(1, 0) && !seq_used(3, 0) && !seq_used(4, 0) && seq_used(3, 6), "delete a pattern that is not the current one"); seq_cmd(C_SEQ_UNDO, 0, 0, 0); CHECK(seq_used(1, 0) && seq_used(3, 0) && seq_used(4, 0) && seq_used(3, 6), "and back");
  seq_cmd(C_SEQ_CLEAR, 3, SEQ_DEL_ALL(0), 0); CHECK(!seq_used(3, 0) && !seq_used(3, 6) && seq_used(1, 6), "all of one part");
  // undo
  fresh(0); step(3, 0, 1, 0.8f); step(4, 2, 50, 0.8f); seq_cmd(C_SEQ_CLEAR, 4, 0, 0); CHECK(!(seq_cell_get(4, 2, 50) & 1), "clear"); seq_cmd(C_SEQ_UNDO, 0, 0, 0); CHECK(seq_cell_get(4, 2, 50) & 1 && seq_cell_get(3, 0, 1) & 1, "undo"); seq_cmd(C_SEQ_UNDO, 0, 0, 0); CHECK(!(seq_cell_get(4, 2, 50) & 1), "redo");
  // recall: played without recording
  for (int running = 0; running < 2; running++) { fresh(0); go(120, 0.37); if (running) { seq_cmd(C_SEQ_RUN, 0, 1, 0); go(120, 4 - beat + 0.001); } double b0 = beat; for (int k = 0; k < 6; k++) { while (beat < b0 + k * 0.5) blk(B(120)); seq_live(3, k, 0.8f); seq_live(4, 40 + k, 0.7f); if (k == 1) seq_live(0, 60, 0.7f); if (k == 3) seq_live(0, 60, 0); } seq_cmd(C_SEQ_RECALL, 0, 0, 0); int good = 0; for (int k = 0; k < 6; k++) good += (seq_cell_get(3, k * 2, k) & 1) + (seq_cell_get(4, k * 2, 40 + k) & 1); CHECK(good == 12 && seq_cell_get(0, 2, 0) & 1 && seq_cell_get(0, 4, 0) & 128, "recall %d: %d of 12", running, good); }
  // storm
  fresh(0); seq_cmd(C_LOOSE, 0, 0, 1); for (int i = 0; i < 60000; i++) { int q = R(40), p = R(5), k = p == 4 ? R(128) : p == 3 ? R(16) : 30 + R(50); if (q < 8) seq_live(p, k, q & 1 ? 0 : 0.8f); else if (q == 9) seq_cmd(C_REPEAT, 0, R(9), 0); else if (q == 10) seq_cmd(C_SEQ_REC, 0, 2, 0); else if (q == 11 && !R(8)) seq_cmd(C_SEQ_RUN, 0, 2, 0); else if (q == 12) seq_cmd(C_SEQ_UNDO, 0, R(2), 0); else if (q == 13 && !R(6)) seq_cmd(C_SEQ_RECALL, 0, 0, 0); else if (q == 14) turn(R(NCH), R(P_COUNT), R(100) * 0.01f); else if (q == 15) seq_cmd(C_SEQ_PAT, p, R(16), 0); else if (q == 16) seq_cmd(C_SEQ_LEN, p, 1 + R(128), 0); else if (q == 17 && !R(4)) seq_cmd(C_SEQ_CLEAR, p, R(7) | R(1 << 20) << 8, 0.5f); else if (q == 18) seq_cmd(C_LOOSE, 0, 0, R(3) * 0.5f); else if (q == 19 && !R(9)) seq_cmd(C_ALLOFF, p, 0, 0); else if (q == 20) beat += R(20) ? 0 : R(9) - 4; if (nl > 300000) nl = 0; blk(B(80 + R(90))); }
  for (int p = 0; p < 5; p++) for (int i = 0; i < 128; i++) if (p != 3) seq_live(p, i, 0); seq_cmd(C_SEQ_RUN, 0, 0, 0); seq_cmd(C_PANIC, 0, 0, 0); blk(B(120)); blk(B(120)); int left = 0; for (int p = 0; p < 3; p++) for (int i = 0; i < 128; i++) left += on_cnt[p][i]; CHECK(!left, "%d notes hang after the storm", left);
}
static void t_old(void) { // a real file of the version before, written by that version
  FILE *f = fopen("tests/song_v2.dat", "rb"), *t = fopen("tests/song_v2.txt", "r"); CHECK(f && t, "the old song is missing"); if (!f || !t) return; fresh(0); fsize = (u32)fread(file, 1, sizeof file, f); int e = seq_load("x"); blk(B(120)); int bad = 0; unsigned w; for (int p = 0; p < 5; p++) for (int s = 0; s < 32; s++) for (int q = 0; q < 16; q++) { if (fscanf(t, "%u", &w) != 1 || w != seq_cell_get(p, s, q)) bad++; } fclose(f); fclose(t);
  eng_view v = { 0 }; seq_view(&v); u8 c[6]; CHECK(!e && !bad && v.pattern[4] == 3 && v.pattern[0] == 5 && v.pat_len[4] == 32 && v.chain_n == 2 && seq_chain_get(1, c) == 2 && c[5] == 3 && psets[7][3] == 66 && psets[7][9] == 0, "old song: %d, %d cells differ", e, bad); printf("a song of the version before: all 2560 cells the same\n");
  u32 cell0 = seq_cell_get(4, 3, 9);
  { u32 n = 1 + 6 * file[113] + 16 * 32 + 16 * SMP_NPSET1; memmove(file + 113, file + 113 + n, fsize - 113 - n); fsize -= n; u32 by = fsize - 16, c = ~0u; for (u32 i = 16; i < fsize; i++) { c ^= file[i]; for (int k = 0; k < 8; k++) c = c >> 1 ^ (0xEDB88320u & (0u - (c & 1))); } c = ~c; file[4] = 1; memcpy(file + 8, &by, 4); memcpy(file + 12, &c, 4); // the same song as version 1 wrote it
    put_n = 0; seq_init(); int r = seq_load("x"); blk(0); u8 e[6]; CHECK(!r && !put_n && seq_cell_get(4, 3, 9) == cell0 && !seq_chain_get(0, e), "version 1: %d", r); }
  // and the new format with everything in it
  seq_cmd(C_SEQ_CLEAR, 4, 0, 0);
  seq_cmd(C_LOOSE, 0, 0, 0.5f); kits[2] = 4; seq_cmd(C_SEQ_LEN, 4, 128, 0); step(4, 100, 90, 0.8f); seq_cmd(C_SEQ_RUN, 0, 1, 0); seq_cmd(C_SEQ_REC, 0, 1, 0); go(120, 0.3); turn(CH_FX1, P_WET, 0.7f); seq_live(3, 7, 0.8f); go(120, 0.3); seq_cmd(C_SEQ_RUN, 0, 0, 0); u32 c1 = seq_cell_get(4, 100, 90); CHECK(!seq_save("x"), "save"); printf("song file: %u bytes\n", fsize); fresh(0); kits[2] = 0; CHECK(!seq_load("x"), "load"); blk(0); seq_view(&v); CHECK(c1 & 1 && seq_cell_get(4, 100, 90) == c1 && v.knobs == 1 && v.loose == 0.5f && kits[2] == 4 && v.pat_len[4] == 128, "new song file");
}
int main(void) {
  static u64 mem[110000]; arena_init(mem, sizeof mem); u32 a = arena_left(); seq_init(); printf("arena used: %u bytes\n", a - arena_left());
  t_timing(); t_clock(); t_notes(); t_live(); t_make(); t_storm(); t_file(); t_review(); t_groove(); t_mpc(); t_old();
  CHECK(!bad_off && !bad_order && !bad_note, "offsets %d order %d values %d", bad_off, bad_order, bad_note);
  printf(fails ? "%d FAILED\n" : "seq: all passed\n", fails); return fails != 0;
}
