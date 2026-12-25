// Five track step sequencer, arpeggiator, scales, chords, live recording. Audio thread, except seq_save/seq_load/seq_pattern.
// Time: steps are placed on the beat clock (counter `next` = first step not played yet, so none plays twice or gets lost);
// ends of notes and ratchets are counted in frames, so notes end even when the clock stops, jumps or runs backwards.
#include "seq.h"
#include "sampler.h"
enum { NTRK = 5, L_DRUM = 3, L_PAD = 19, NLANE = 35, NCELL = 3 * NPAT * NSTEP + 2 * NPAT * NSTEP * 16, NHELD = 12 };
#define NEVER 1e18
#define JUMP 0.2          // beats: a larger change of the clock between two blocks is a jump
#define LATE 0.02         // beats: after a jump a step this late still plays
#define SLOW (20.0 / 60 / SR) // beats per frame: below 20 bpm the clock counts as creeping to a stop. Lengths in frames then stay finite
#define GAP 0.09          // beats: after a jump two steps are at least this far apart
typedef struct { seq_cell c[NCELL]; u8 len[NTRK][NPAT], fx[NPAT][NSTEP] /*effects, go with the PADS patterns*/, ch[NCHAIN][6] /*patterns, bars*/; int nch; } song_t;
typedef struct { double hit, off, iv, gate, df; f32 vel; i32 skip, rk; u8 left, on, wait, nn, note[4], rh, rkey; u32 lock; } lane_t; // hit, off: frames from the start of the block
typedef struct { u8 key, note, n, sent[4]; f32 vel; } held_t;
typedef struct { u8 mode, rate, oct, on, cur, now; i32 m; int idx, last; double off, age; } arp_t;

const char *const seq_scale_name[8] = { "Chromatic", "Major", "Minor", "Dorian", "Mixolydian", "Phrygian", "Pentatonic", "Blues" };
#define BITS7(a,b,c,d,e,f,g) (1<<a|1<<b|1<<c|1<<d|1<<e|1<<f|1<<g)
static const u16 scale_mask[8] = { 0xFFF, BITS7(0,2,4,5,7,9,11), BITS7(0,2,3,5,7,8,10), BITS7(0,2,3,5,7,9,10), BITS7(0,2,4,5,7,9,10), BITS7(0,1,3,5,7,8,10), BITS7(0,3,5,7,10,10,10), BITS7(0,3,5,6,7,10,10) };
static const double arp_rate[7] = { 0.25, 0.5, 1 / 3.0, 0.25, 1 / 6.0, 0.125, 1 };

static song_t *volatile S; static song_t *spare;
static lane_t La[NLANE]; static held_t held[3][NHELD]; static u8 nheld[3]; static u8 cnt[3][128]; static arp_t ar[3];
static u8 cur[NTRK], want[NTRK], waited[NTRK]; static i32 org[NTRK];
static bool chain, six; static int cp, cl; static i32 cbar;                          // chain: entry that plays, bars left of it, bar counted last. six: 6/8, changes only on a beat
static u8 live_fx, now_fx; static i32 sorg[NTRK];                                    // effect under the finger, effect that sounds; org before a retrigger
static u8 padset[NPAD][SMP_NPSET]; static volatile bool padset_new;                  // from a loaded song, for the audio thread
static u16 loops; static bool moving; static bool run, rec, seat_req; static u8 scale, root; static f32 sw_want; static double sw;
static i32 next, bar; static double last_end, since, vend, vbpf; static u32 rng;

static i32 fl(double x) { i32 i = (i32)x; return i > x ? i - 1 : i; }
static int md(i32 a, int m) { int r = a % m; return r < 0 ? r + m : r; }
static int frame(double f) { if (f <= 0) return 0; i32 i = (i32)f; i += f - i > 1e-3; return i < BLK ? i : BLK - 1; } // first frame at or after the event
static double st(i32 k) { if (six) { int j = k & 3; return (k >> 2) + (j < 3 ? j * (1 / 3.0) : 0.96); } // 6/8: three of four steps, spread over the beat; the fourth is silent
  return (k + (k & 1 ? sw : 0)) * 0.25; }
static int lane(int part, int v) { return part < 3 ? part : (part == 3 ? L_DRUM : L_PAD) + v; }
static int voices(int part) { return part < 3 ? 1 : 16; }
static seq_cell *cell(song_t *s, int part, int pat, int step, int v) { return &s->c[part < 3 ? (part * NPAT + pat) * NSTEP + step : 3 * NPAT * NSTEP + (((part - 3) * NPAT + pat) * NSTEP + step) * 16 + v]; }
static int plen(int part) { return S->len[part][cur[part]]; }

// ---------------------------------------------------------------- notes out
static void out(int part, int note, f32 vel, int o) { midi_note(part, part == 3 ? note & 15 : note, vel, o); if (vel <= 0 || midi_local(part)) syn_note(part, note, vel, o); }
static void send_on(int p, int n, f32 vel, int o) { if (cnt[p][n]) out(p, n, 0, o); if (cnt[p][n] < 255) cnt[p][n]++; out(p, n, vel, o); }
static void send_off(int p, int n, int o) { if (cnt[p][n] && !--cnt[p][n]) out(p, n, 0, o); } // the last owner ends the note
static int snap(int n) {
  if (!scale) return n;
  for (int d = 0; d < 7; d++) { if (n >= d && scale_mask[scale] >> md(n - d - root, 12) & 1) return n - d; if (n + d < 128 && scale_mask[scale] >> md(n + d - root, 12) & 1) return n + d; }
  return n;
}
static int chord(int n, int type, u8 *t) { // 0 single note
  static const u8 shape[4][4] = { {0,0,0,0}, {0,3,7,10}, {0,3,7,10}, {0,4,7,11} };
  int want_n = type == 0 ? 1 : type == 1 ? 3 : 4, k = 0; u32 m = scale_mask[scale > 5 ? 2 : scale]; // pentatonic and blues take their chords from minor
  for (int i = 0; i < want_n; i++) {
    int x = scale ? n : n + shape[type & 3][i]; if (x < 128) t[k++] = x;
    if (scale) for (int j = 0; j < 2; j++) do n++; while (!(m >> md(n - root, 12) & 1));
  }
  return k;
}
static void release(int li, int o) {
  lane_t *l = &La[li]; if (!l->on) return;
  l->on = l->wait = 0;
  if (li < 3) for (int i = 0; i < l->nn; i++) send_off(li, l->note[i], o);
  else if (li < L_PAD) midi_note(3, li - L_DRUM, 0, o); // the internal drums end by themselves
  else smp_pad(li - L_PAD, 0, o);
}
static void strike(int li, f32 vel, int o) { // plays l->note
  lane_t *l = &La[li]; l->on = 1; l->wait = 0;
  if (li < 3) for (int i = 0; i < l->nn; i++) send_on(li, l->note[i], vel, o);
  else if (li < L_PAD) out(3, (li - L_DRUM) | (int)(l->lock & 127) << 8, vel, o); else { loops |= 1u << (li - L_PAD); smp_hit(li - L_PAD, vel, o + SMP_SEQ, l->lock); }
}
static void loops_off(u32 mask) { // looped pads ignore a release; a second press stops one that sounds
  static eng_view v; smp_view(&v); loops &= ~mask;
  for (int i = 0; i < NPAD; i++) if ((mask & v.pad_on) >> i & 1 && v.pad_mode[i] == 2) smp_pad(i, 1, 0);
}
static void lanes_off(int part, int o) { for (int v = 0; v < voices(part); v++) { lane_t *l = &La[lane(part, v)]; l->left = 0; l->rh = 0; release(lane(part, v), o); } }
static void live_off(int p, int i) { held_t h = held[p][i]; for (int j = i + 1; j < nheld[p]; j++) held[p][j - 1] = held[p][j]; nheld[p]--; for (int j = 0; j < h.n; j++) send_off(p, h.sent[j], 0); }
static void arp_off(int p, int o) { if (ar[p].on) { ar[p].on = 0; send_off(p, ar[p].cur, o); } }
static void part_off(int part) { lanes_off(part, 0); if (part < 4) syn_lock(part, -1); if (part < 3) { while (nheld[part]) live_off(part, 0); arp_off(part, 0); } else if (part == 4) loops_off(0xFFFF); }

// ---------------------------------------------------------------- cells
static seq_cell mk(int part, int note, f32 vel, int hits, int chance, bool acc, bool link, int chd) {
  seq_cell c = { 1 | acc << 1 | (hits - 1) << 2 | chance << 4, 0, 0, 0 };
  if (part < 4) { if (vel > 0) c.start = 1 + (int)(mx_clamp(vel, 0.01f, 1) * 200 + 0.5f); if (part < 3) { c.pitch = note; if (chd) c.filter = 128 + chd; } }
  else { if (vel >= 0.9f) c.trig |= 2; else if (vel > 0 && vel < 0.6f) link = true; }
  c.trig |= link << 7; return c;
}
static f32 cell_vel(int part, seq_cell c) {
  if (part == 4) return c.trig & 2 ? 1 : c.trig & 128 ? 0.45f : 0.75f;
  f32 v = c.start ? (c.start - 1) * 0.005f : part < 3 ? 0.6f : 0.75f; if (c.trig & 2) v += 0.25f;
  return mx_clamp(v, 0.02f, 1);
}
static void write_in(int part, int pat, int s, int v, seq_cell c) { // also cuts what is left of a longer note that was there
  *cell(S, part, pat, s, v) = c;
  while (++s < S->len[part][pat]) { seq_cell *h = cell(S, part, pat, s, v); if ((h->trig & 129) != 128) break; *h = (seq_cell){0}; }
}
static void write_cell(int part, int s, int v, seq_cell c) { write_in(part, cur[part], s, v, c); }
static void clear_pat(int part, int pat) { memset(cell(S, part, pat, 0, 0), 0, (u32)(NSTEP * voices(part)) * sizeof(seq_cell)); if (part == 4) memset(S->fx[pat], 0, NSTEP); }

// ---------------------------------------------------------------- live recording
static bool turns(int part, i32 k) { return want[part] != cur[part] && (!(k & 15) || k >> 4 != bar || (waited[part] >= 32 && !(k & 3))); } // new bar, or a loop that never reaches one
static void rec_stop(int part) { for (int v = 0; v < voices(part); v++) La[lane(part, v)].rh = 0; }
static void rec_note(int part, int v, int note, f32 vel, int chd, double b, int key) { // pads: note = semitones + 64 or 0; key < 0: length is not recorded
  if (!run || !rec || seat_req) return;
  i32 k = fl(b * 4); while (st(k) > b) k--; while (st(k + 1) <= b) k++;
  if (st(k + 1) - b < b - st(k)) k++;
  lane_t *l = &La[lane(part, v)]; seq_cell c = mk(part, note, vel, 1, 7, false, false, chd); if (part == 4) c.pitch = note;
  bool t = k >= next && turns(part, k); int pat = t ? want[part] : cur[part]; // a little early for the first step of the next pattern
  write_in(part, pat, md(k - (t ? k & ~15 : org[part]), S->len[part][pat]), v, c);
  if (k >= next) l->skip = k; // it sounds now, so not again when the step comes
  l->rk = k; l->rh = key >= 0; l->rkey = key;
}
static void rec_hold(int part, int v, i32 k) { // the key was still down during step k
  lane_t *l = &La[lane(part, v)]; if (k <= l->rk || k - l->rk >= plen(part)) return;
  seq_cell *c = cell(S, part, cur[part], md(k - org[part], plen(part)), v); if (!(c->trig & 1)) *c = (seq_cell){ .trig = 128 };
}
static void rec_end(int part, int v, int key) {
  lane_t *l = &La[lane(part, v)]; if (!l->rh || l->rkey != key) return;
  if (run && rec && last_end - st(next - 1) > 0.125) rec_hold(part, v, next - 1);
  l->rh = 0;
}

// ---------------------------------------------------------------- arpeggiator
static double at(const arp_t *a, i32 m) { double r = arp_rate[a->rate]; return m * r + (r == 0.25 && m & 1 ? sw * 0.25 : 0); }
static void arp_seat(arp_t *a, double b, double early) { a->m = fl(b / arp_rate[a->rate]) - 2; while (at(a, a->m) < b - early) a->m++; }
static void arp_tick(int p, double f, double b) {
  arp_t *a = &ar[p]; int h = nheld[p], o = frame(f), oct = a->oct ? a->oct : 2, L = h * oct, i; held_t *q[NHELD];
  for (i = 0; i < h; i++) { int j = i; while (j && q[j - 1]->note > held[p][i].note) { q[j] = q[j - 1]; j--; } q[j] = &held[p][i]; }
  int x = a->idx++;
  switch (a->mode) { case 2: x = L - 1 - x % L; break; case 3: x = L > 1 ? x % (2 * L - 2) : 0; if (x >= L) x = 2 * L - 2 - x; break;
    case 4: x = (mx_rand(&rng) >> 8) % L; if (L > 1 && x == a->last) x = (x + 1) % L; break; default: x %= L; }
  a->last = x; int n = q[x % h]->note + 12 * (x / h); while (n > 127) n -= 12;
  arp_off(p, o); a->cur = n; a->on = 1; send_on(p, n, q[x % h]->vel, o);
  a->off = f + 0.6 * arp_rate[a->rate] / vbpf; a->age = 0; if (moving) rec_note(p, 0, n, q[x % h]->vel, 0, b, -1);
}

void seq_live(int part, int note, f32 vel) {
  int semi = 0; if (part == 4 && note > 0) { semi = note >> 8 & 127; note &= 255; } // C_PAD: pad | (semitones + 64) << 8
  if (!S || part < 0 || part >= NTRK || note < 0 || note > 127) return;
  if (!(vel > 0)) vel = 0; else if (vel > 1) vel = 1;
  if (part >= 3) {
    note &= 15; int li = lane(part, note);
    if (vel > 0) { release(li, 0); La[li].left = 0; if (part == 4) loops &= ~(1u << note); }
    if (part == 3) { if (vel > 0) out(3, note, vel, 0); else midi_note(3, note, 0, 0); } else smp_hit(note, vel > 0 ? vel : 0, 0, (u32)semi);
    if (vel > 0) rec_note(part, note, semi, vel, 0, last_end, part == 4 ? note : -1); else rec_end(part, note, note);
    return;
  }
  arp_t *a = &ar[part];
  for (int i = 0; i < nheld[part]; i++) if (held[part][i].key == note) { live_off(part, i); rec_end(part, 0, note); break; }
  if (vel <= 0) { if (!nheld[part]) arp_off(part, 0); return; }
  if (nheld[part] == NHELD) live_off(part, 0);
  held_t h = { note, snap(note), 0, {0}, vel }; bool arping = a->mode >= 1 && a->mode <= 4;
  if (arping) { if (!nheld[part]) { // first key: at once when just behind the grid, else on the grid
      a->idx = 0; a->last = -1; arp_seat(a, vend, 0); double late = vend - at(a, a->m - 1);
      a->now = late < 0.3 * arp_rate[a->rate] && a->age > 0.4 * arp_rate[a->rate]; if (a->now) a->m--; }
  } else { int chd = a->mode == 5; h.n = chord(h.note, chd, h.sent); for (int i = 0; i < h.n; i++) send_on(part, h.sent[i], vel, 0); rec_note(part, 0, h.note, vel, chd, last_end, note); }
  held[part][nheld[part]++] = h;
}

// ---------------------------------------------------------------- steps
static seq_cell cell_at(int part, int v, i32 k) { bool t = turns(part, k); int p = t ? want[part] : cur[part]; return *cell(S, part, p, md(k - (t ? k & ~15 : org[part]), S->len[part][p]), v); }
static bool struck[NTRK]; static f32 cutl[NTRK];                                      // parts that played in this step, their filter lock or -1
static void step_lane(int part, int v, i32 k, double f, double df) { // df = frames until the next step
  int li = lane(part, v), o = frame(f); lane_t *l = &La[li]; seq_cell c = *cell(S, part, cur[part], md(k - org[part], plen(part)), v);
  if (!c.trig && !l->wait) return;
  f32 gate = part < 3 ? 0.6f : 0.9f; int ch = c.trig >> 4 & 7;
  bool on = c.trig & 1 && l->skip != k && !(six && (k & 3) == 3) && (part > 2 || c.pitch) && (ch == 7 || (int)(mx_rand(&rng) >> 29) <= ch);
  if (!on) { if (l->wait) { l->wait = 0; if ((c.trig & 129) == 128) { l->off = f + (double)gate * df; l->df = df; } else release(li, o); } return; }
  int hits = 1 + (c.trig >> 2 & 3); lane_t old = *l; l->lock = part < 3 ? 0 : c.pitch | (part == 4 ? (u32)c.start << 8 : 0) | (u32)c.filter << 16;
  struck[part] = true; if (part < 3 && c.filter & 128 && c.filter >> 2 & 31) cutl[part] = (f32)((c.filter >> 2 & 31) - 1) * (1 / 30.0f); else if (part == 3 && c.filter) cutl[3] = (f32)(c.filter - 1) * 0.005f;
  l->vel = cell_vel(part, c); l->df = df; l->iv = df / hits; l->gate = (double)gate * l->iv; l->off = f + l->gate; l->hit = f + l->iv; l->left = hits - 1;
  if (part < 3) {
    bool link = c.trig & 128 && old.on; int n = snap(c.pitch & 127);
    int ct = c.filter & 128 ? c.filter & 3 : 0; l->nn = chord(n, ct ? ct : ar[part].mode == 5, l->note);
    if (link && old.nn == l->nn && old.note[0] == l->note[0]) { l->wait = 0; l->left = 0; l->off = f + (double)gate * df; return; } // tie
    if (link) { strike(li, l->vel, o); for (int i = 0; i < old.nn; i++) send_off(part, old.note[i], o); return; } // slide: the new note starts before the old one ends
    if (old.on) for (int i = 0; i < old.nn; i++) send_off(part, old.note[i], o);
  } else release(li, o);
  strike(li, l->vel, o);
}
// ---------------------------------------------------------------- effects and the chain
static u8 *fx_cell(i32 k) { return &S->fx[cur[4]][md(k - (now_fx == PU_RETRIG ? sorg : org)[4], plen(4))]; }
static void fx_now(int n, int o, i32 k) { // o: frame of the block, k: step from which a retrigger counts
  if (n == now_fx) return;
  if (now_fx == PU_RETRIG) memcpy(org, sorg, sizeof org);
  if (n == PU_RETRIG) { memcpy(sorg, org, sizeof org); for (int p = 0; p < NTRK; p++) org[p] = k; }
  now_fx = n; punch_set(n == PU_SIX || n == PU_RETRIG ? 0 : n, o);
}
static void fx_step(i32 k, int o) { u8 *c = fx_cell(k); if (rec && live_fx) *c = live_fx == PU_CLEAR ? 0 : live_fx; fx_now(live_fx == PU_CLEAR ? 0 : live_fx ? live_fx : *c, o, k); }
static bool stepwise(int n) { return n == PU_SIX || n == PU_RETRIG; }
static void punch(int n) {
  live_fx = n; int v = n == PU_CLEAR ? 0 : n;
  if (!run || seat_req) { fx_now(stepwise(v) ? 0 : v, 0, next); return; }
  if (rec && n && last_end - st(next - 1) < 0.125) *fx_cell(next - 1) = v;            // a little late still counts for this step
  if (!stepwise(v) && !stepwise(now_fx)) fx_now(n || rec ? v : *fx_cell(next - 1), 0, next); // the others change with the next step
}
static void chain_want(int e) { if (S->nch) for (int p = 0; p < NTRK; p++) { u8 w = S->ch[e % S->nch][p]; if (w != want[p]) { want[p] = w; waited[p] = 0; } } }
static void chain_step(i32 k) { // after the step has played: the next patterns wait for the bar line like any others
  if (!chain || !S->nch) return;
  if (cp >= S->nch) cp = 0;
  if (cbar == INT32_MIN) cbar = k >> 4; else if (k >> 4 != cbar) { cbar = k >> 4; if (--cl <= 0) { cp = (cp + 1) % S->nch; cl = S->ch[cp][5]; } } else return;
  if (cl <= 1) chain_want(cp + 1);
}
static void chain_cmd(int a, int b) {
  int n = S->nch;
  switch (a) {
    case CHAIN_ON: { bool on = b == 2 ? !chain : b != 0; if (on == chain) break; chain = on; if (!on) { if (run) for (int p = 0; p < NTRK; p++) want[p] = cur[p]; } else if (run) { cp = n - 1; cl = 1; cbar = bar; chain_want(0); } } break;
    case CHAIN_ADD: if (n < NCHAIN) { int m = 1; for (int p = 0; p < NTRK; p++) { S->ch[n][p] = cur[p]; if (plen(p) > 16) m = 2; } S->ch[n][5] = b ? mx_iclamp(b, 1, 8) : m; hal_dmb(); S->nch = n + 1; } break;
    case CHAIN_DEL: if (b >= 0 && b < n) { memmove(S->ch[b], S->ch[b + 1], (u32)(n - 1 - b) * 6); S->nch = n - 1; if (b < cp || cp >= n - 1) cp = cp > 0 ? cp - 1 : 0; } break;
    case CHAIN_CLEAR: S->nch = 0; chain = false; cp = 0; break;
    case CHAIN_BARS: { int e = b & 255; if (e < n) S->ch[e][5] = mx_iclamp(b >> 8, 1, 8); } break;
    case CHAIN_JUMP: if (b >= 0 && b < n && chain && run) { cp = b ? b - 1 : n - 1; cl = 1; cbar = bar; chain_want(b); } break;
  }
}
static void step_all(i32 k, double f, double bpf) {
  if (!(k & 3)) six = now_fx == PU_SIX;
  if (!(k & 1)) sw = (double)sw_want; // swing changes only between pairs of steps
  double df = (six ? st(k + 1) - st(k) : (1 + (k & 1 ? -sw : sw)) * 0.25) / (bpf > SLOW ? bpf : SLOW); int o = frame(f);
  for (int p = 0; p < NTRK; p++) {
    if (rec) for (int v = 0; v < voices(p); v++) if (La[lane(p, v)].rh) rec_hold(p, v, k - 1);
    if (turns(p, k)) { cur[p] = want[p]; org[p] = sorg[p] = k & ~15; for (int v = 0; v < voices(p); v++) if (La[lane(p, v)].rk != k) La[lane(p, v)].rh = 0; }
    if (want[p] == cur[p]) waited[p] = 0; else if (waited[p] < 255) waited[p]++;
    if (p == NTRK - 1) fx_step(k, o);
  }
  for (int p = 0; p < NTRK; p++) { struck[p] = false; cutl[p] = -1; for (int v = 0; v < voices(p); v++) step_lane(p, v, k, f, df); if (struck[p] && p < 4) syn_lock(p, cutl[p]); }
  bar = k >> 4; next = k + 1; chain_step(k);
}
static void seat(double b, double late) { // find the next step after a jump
  sw = (double)sw_want; next = fl(b * 4) - 2; while (st(next) < b - late) next++;
  while (st(next) - b + since < GAP) next++;
  for (int i = 0; i < NLANE; i++) { La[i].skip = INT32_MIN; La[i].rh = 0; }
}

void seq_run(double b0, double bpf, int n) {
  if (!S) return;
  if (padset_new) { hal_dmb(); for (int i = 0; i < NPAD; i++) smp_put_set(i, padset[i]); padset_new = false; }
  if (!(bpf > -0.01 && bpf < 0.01) || !(b0 > -1e8 && b0 < 1e8)) { bpf = 0; b0 = last_end; }
  bool fwd = bpf > 1e-9; double d = b0 - last_end;
  if (run) {
    if (seat_req || d > JUMP || d < -JUMP || b0 - st(next) > 0.26) { seat(b0, LATE); if (seat_req) bar = next >> 4; seat_req = false; }
    else if (st(next - 1) - b0 > 0.25) seat(b0, 0); // ran backwards for more than a step: play it again on the way forward
  }
  moving = bpf > SLOW; double ab = moving ? b0 : vend; if (moving) vbpf = bpf; d = ab - vend; // the arpeggiator goes on at the last tempo when the clock stands
  if (d > 0.02 || d < -0.02) for (int p = 0; p < 3; p++) { arp_t *a = &ar[p]; arp_seat(a, ab, LATE); if (at(a, a->m) - ab + a->age < 0.4 * arp_rate[a->rate]) a->m++; }
  for (int p = 0; p < 3; p++) if (nheld[p]) { arp_t *a = &ar[p]; double w = at(a, a->m) - ab; if (w < -0.2 - 0.5 * arp_rate[a->rate] || w > 2.5) arp_seat(a, ab, LATE); } // the rate has changed under it (song loaded)
  for (;;) { // all events of this block in order; at the same time ends come first
    double t = n - 1 + 1e-3, x; int kind = 0, who = 0;
    #define EV(k, w, time) if ((x = (time)) <= t && (!kind || x < t)) { t = x; kind = k; who = w; }
    for (int i = 0; i < NLANE; i++) if (La[i].on) EV(1, i, La[i].off)
    for (int p = 0; p < 3; p++) if (ar[p].on) EV(2, p, ar[p].off)
    for (int i = 0; i < NLANE; i++) if (La[i].left) EV(3, i, La[i].hit)
    for (int p = 0; p < 3; p++) if (nheld[p] && ar[p].mode >= 1 && ar[p].mode <= 4) EV(4, p, ar[p].now ? 0 : (at(&ar[p], ar[p].m) - ab) / vbpf)
    if (run && fwd) EV(5, 0, (st(next) - b0) / bpf)
    if (!kind) break;
    lane_t *l = &La[who];
    if (kind == 1) {
      int part = who < 3 ? who : who < L_PAD ? 3 : 4, v = who < 3 ? 0 : (who - 3) & 15; seq_cell c = { 0 };
      if (run && !l->left && !l->wait && part != 3) c = cell_at(part, v, next);
      if (c.trig & 128 && (part < 3 || !(c.trig & 1))) { l->wait = 1; l->off = t + 2.2 * l->df; } // the next step decides; if it never comes, the note ends anyway
      else release(who, frame(t));
    } else if (kind == 2) arp_off(who, frame(t));
    else if (kind == 3) { release(who, frame(t)); strike(who, l->vel * 0.9f, frame(t)); l->off = t + l->gate; l->hit = t + l->iv; l->left--; }
    else if (kind == 4) { ar[who].now = 0; ar[who].m++; if (t < -1) t = 0; arp_tick(who, t, ab + t * vbpf); ar[who].age = -t * vbpf; }
    else { if (t < -1) t = 0; since = -t * bpf; step_all(next, t, bpf); }
  }
  for (int i = 0; i < NLANE; i++) { La[i].off -= n; La[i].hit -= n; }
  for (int p = 0; p < 3; p++) { ar[p].off -= n; ar[p].age += vbpf * n; }
  since += (bpf < 0 ? -bpf : bpf) * n; last_end = b0 + bpf * n; vend = ab + vbpf * n;
}

// ---------------------------------------------------------------- pattern makers
enum { KK, SN, RS, CP, CH, OH, LT, MT, HT, CR, RD, CB, CL, SH, CG, ZP }; // drum voices in the order of synth.c
static f32 rnd01(u32 *r) { return (mx_rand(r) >> 8) * (1 / 16777216.0f); }
static void euclid(int part, int v, int note, int hits, int rot) {
  int len = plen(part); hits = mx_iclamp(hits, 0, len); if (!note) note = 60;
  for (int s = 0; s < NSTEP; s++) *cell(S, part, cur[part], s, v) = s < len && ((s + rot) * hits) % len < hits ? mk(part, note, s ? 0.7f : 0.85f, 1, 7, false, false, 0) : (seq_cell){ 0 };
}
static void rput(int part, int s, int v, int note, f32 vel, int hits, int chance, bool acc, bool link, int chd) { if (s < plen(part)) *cell(S, part, cur[part], s, v) = mk(part, note, vel, hits, chance, acc, link, chd); }
static void random_pat(int part, u32 seed, f32 dens) {
  u32 r = seed ? seed * 2654435761u : mx_rand(&rng); mx_rand(&r); if (dens <= 0) dens = 0.5f;
  clear_pat(part, cur[part]);
  if (part == 3) {
    static const u16 kicks[6] = { 0x1111, 0x1111, 0x0401, 0x0481, 0x0449, 0x0C05 }; u32 kick = kicks[mx_rand(&r) % 6]; bool four = kick == 0x1111; // bit = step
    int back = mx_rand(&r) & 1 ? CP : SN, perc[6] = { RS, CB, CL, SH, CG, HT }, pv = perc[mx_rand(&r) % 6], ph = 3 + mx_rand(&r) % 3, pr = mx_rand(&r) & 15, hat = mx_rand(&r) % 3;
    for (int s = 0; s < NSTEP; s++) {
      int q = s & 15; bool last = q > 13 && (s > 15 || plen(3) <= 16);
      if (kick >> q & 1) rput(3, s, KK, 0, 0.9f, 1, 7, false, false, 0); else if (last && rnd01(&r) < dens * 0.5f) rput(3, s, KK, 0, 0.6f, 1, 4, false, false, 0);
      if ((q & 7) == 4) rput(3, s, back, 0, 0.85f, 1, 7, false, false, 0); else if (!four && (q == 7 || q == 9 || q == 15) && rnd01(&r) < dens) rput(3, s, SN, 0, 0.3f, 1, 4, false, false, 0);
      if ((q & 3) == 2 && four) rput(3, s, OH, 0, 0.6f, 1, 7, false, false, 0);
      else if (hat == 0 || !(q & 1) || rnd01(&r) < dens * 0.5f) rput(3, s, CH, 0, q & 3 ? q & 1 ? 0.3f : 0.55f : 0.65f, last && rnd01(&r) < dens * 0.6f ? 2 + mx_rand(&r) % 2 : 1, q & 1 ? 5 : 7, false, false, 0);
      if (((q + pr) * ph) % 16 < ph && rnd01(&r) < 0.4f + dens) rput(3, s, pv, 0, 0.45f, 1, 6, false, false, 0);
    }
  } else if (part == 4) {
    int a = mx_rand(&r) & 15, b = mx_rand(&r) & 15;
    for (int s = 0; s < NSTEP; s++) if (s == 0 || rnd01(&r) < dens * (s & 1 ? 0.15f : 0.35f)) rput(4, s, rnd01(&r) < 0.65f ? a : b, 0, s & 3 ? 0.7f : 0.95f, 1, s ? 6 : 7, false, false, 0);
  } else {
    static const u8 deg[12] = { 0, 0, 0, 0, 7, 7, 3, 10, 5, 12, 12, 15 }; bool bass = part == 2; int base = (bass ? 33 : part ? 69 : 57) + md(root - 9, 12); if (base > (bass ? 39 : part ? 75 : 63)) base -= 12;
    if (!scale && !root) base = bass ? 33 : part ? 69 : 57; // no key chosen: A, like the factory patterns
    seq_cell m[8];
    for (int s = 0; s < 8; s++) {
      f32 p = bass ? (s & 1 ? 0.45f : 0.8f) : part ? (s & 1 ? 0.4f : 0.7f) : (s % 3 ? 0.15f : 0.9f); bool on = (s == 0 && part != 1) || rnd01(&r) < p * (0.4f + dens);
      m[s] = on ? mk(part, base + deg[s ? mx_rand(&r) % 12 : 0], s & 3 ? 0.6f : 0.75f, 1, 7, rnd01(&r) < 0.2f, bass && s && rnd01(&r) < 0.25f, part ? 0 : 2) : (seq_cell){ 0 };
    }
    for (int s = 0; s < plen(part); s++) { // question and answer: every second half ends differently
      seq_cell c = m[s & 7]; if ((s & 15) > 11 && rnd01(&r) < 0.6f) c = c.trig ? (seq_cell){ 0 } : mk(part, base + deg[mx_rand(&r) % 12], 0.6f, 1, 6, false, false, part ? 0 : 2);
      *cell(S, part, cur[part], s, 0) = c;
    }
  }
}
// Factory patterns, all around A minor so that parts of different patterns fit together.
// Drums: one character per step: x normal, X accent, o soft, 2 3 4 fast repeats, ? half of the time. Notes: letter (small = sharp), octave, then
// . plain  ^ accent  ~ slide  ! accent and slide  M major seventh; ~~~ holds the note. Short lines are repeated.
const char *const seq_factory_name[12] = { "House", "Deep House", "Techno", "Acid", "Electro", "Breakbeat", "Hip Hop", "Half Time", "2-Step", "Drum & Bass", "Dub Techno", "Disco" };
typedef struct { u8 pat, voice; const char *s; } drum_line; typedef struct { u8 pat, part, chord; const char *s; } note_line;
static const drum_line fdrum[] = {
  {0,KK,"X---x---x---x---"}, {0,CP,"----x-------x---"}, {0,OH,"--x---x---x---x-"}, {0,CH,"x-oox-oox-oox-o2"}, {0,SH,"oxoooxoooxooox?o"},
  {1,KK,"x---x---x---x--o"}, {1,RS,"----x--o----x-o-"}, {1,CH,"--x-o-x---x-o-xo"}, {1,SH,"o-ooo-ooo-ooo-oo"}, {1,CG,"---o--x----o-?--"}, {1,OH,"--------------o-"},
  {2,KK,"X---X---X---X---"}, {2,CH,"ooxoooxoooxoooxo"}, {2,OH,"--x---x---x---x-"}, {2,RS,"---x--x----x--?-"}, {2,CP,"------------o---"}, {2,RD,"----------------x-x-x-x-x-x-x-x-"},
  {3,KK,"X---x---X---x---"}, {3,CP,"----x-------x---"}, {3,CH,"x-x-x-x-x-x-x-x2"}, {3,OH,"--x---x---x---x-"}, {3,LT,"-------------?-o"},
  {4,KK,"X-----x---x-----X--x--x---x-----"}, {4,SN,"----X-------X---"}, {4,CH,"x-xxx-xxx-xxx-x2"}, {4,CB,"--o--o----o--o--"}, {4,CP,"----x-------x--o"}, {4,ZP,"--------------?-"},
  {5,KK,"X-x-------xx----X-x-------x---x-"}, {5,SN,"----X--o-o--X--o----X--o-o-o--X-"}, {5,CH,"x-x-x-x-x-x-x-x-"}, {5,RD,"o---o---o---o---"}, {5,OH,"--------------------------x-----"},
  {6,KK,"X------x--x-----X--o---x--x--?--"}, {6,SN,"----X-------X--o"}, {6,CH,"x-o-x-o-x-ox-xo-"}, {6,OH,"----------------------x---------"}, {6,RS,"-------?--o-----"},
  {7,KK,"X------x-----x--X--x------x-----"}, {7,SN,"--------X-------"}, {7,CP,"--------x-------"}, {7,CH,"x-x-x-2-x-x-x3x-x-x-x-x-2-x-4-x-"}, {7,OH,"--------------------------x-----"}, {7,RS,"-----?----------"},
  {8,KK,"X---------x-----X------?--x-----"}, {8,SN,"----X--o----X---"}, {8,CH,"o-xoo-x-o-xo--xo"}, {8,OH,"------x-------x-"}, {8,RS,"---o-----o-----?"}, {8,SH,"x-ox-ox-x-ox-ox-"},
  {9,KK,"X-x-------x-----X-x-------x--x--"}, {9,SN,"----X--o-o--X-------X--o-o--X-o-"}, {9,CH,"x-x-x-x-x-x-x-xo"}, {9,RD,"x---x---x---x---"},
  {10,KK,"X---x---x---x---"}, {10,CH,"--o---o---o---oo"}, {10,RS,"-------o------?-"}, {10,SH,"oooxoooxoooxooox"}, {10,CP,"----o-------o--?"}, {10,OH,"--o---o---o---o-"},
  {11,KK,"X---x---x---x---"}, {11,SN,"----X-------X---"}, {11,CP,"----x-------x---"}, {11,OH,"--x---x---x---x-"}, {11,CH,"x-oox-oox-oox-oo"}, {11,CB,"-----------o--o-"}, {11,HT,"----------------------------x-x-"}, {11,MT,"-----------------------------x-x"},
};
static const note_line fnote[] = {
  {0,0,2,"A3. ... ... A3^ ... ... A3. ... ... ... D4. ... ... D4^ ... ... "}, {0,1,0,"... ... E5. ... ... ... ... ... ... ... D5. ... ... C5. ... ... ... ... E5. ... ... ... G5. ... ... ... D5. ... ... ... ... ... "},
  {0,2,0,"A1. ... A2. ... ... A1. ... G1. A1. ... A2. ... ... C2. D2. E2. "},
  {1,0,2,"A3. ~~~ ~~~ ... ... ... A3^ ... ... ... ... ... ... ... ... ... F3M ~~~ ~~~ ... ... ... E3^ ... ... ... E3. ... ... ... ... ... "}, {1,1,0,"... ... ... ... ... ... ... A4. ... C5. ... ... E5. ... ... ... ... ... ... ... ... ... ... G4. ... A4. ... ... ... ... ... ... "},
  {1,2,0,"A1. ~~~ ... ... ... ... A2. ... ... G1. A1. ... ... ... E1. ... F1. ~~~ ... ... ... ... F2. ... ... E1. E1. ... ... ... G1. ... "},
  {2,0,1,"... ... ... A3^ ... ... ... ... ... ... A3. ... ... ... ... ... "}, {2,1,0,"A4. ... ... E4. ... ... G4. ... ... A4. ... ... E4. ... D4. ... "}, {2,2,0,"... A1. A1. A1^ ... A1. A1. A1^ ... A1. A1. A1^ ... A1. C2. A1. "},
  {3,0,1,"... ... ... ... ... ... ... ... ... ... ... ... ... ... A3^ ... "}, {3,1,0,"... ... ... ... ... ... E5. ... ... ... ... ... ... ... ... ... "}, {3,2,0,"A1^ A1. A2! G1. A1. ... A1^ C2~ D2~ A1. A2^ ... G1. A1~ E2! D2~ A1^ A1. A2! A1. ... C2. A1^ d2~ E2~ G2. A1^ ... A2. G2~ C2! A1~ "},
  {4,0,1,"A3^ ... ... ... ... ... ... ... ... ... ... ... ... ... ... ... F3M ... ... ... ... ... G3M ... ... ... ... ... ... ... ... ... "}, {4,1,0,"A4. ... A4. C5. ... ... E5. ... ... D5. ... C5. ... ... G4. ... "}, {4,2,0,"A1^ ... A1. A2. ... A1. ... A2. A1^ ... G1. ... G2. ... E1. G1. "},
  {5,0,2,"A3. ... ... ... ... ... ... ... ... ... D3^ ... ... ... ... ... "}, {5,1,0,"... ... ... ... E5. ~~~ ... ... ... ... ... ... D5. ~~~ C5. ... "}, {5,2,0,"A1^ ~~~ ... ... ... ... A1. ... ... C2. D2. ... ... ... G1. ... A1^ ~~~ ... ... ... ... E2. ... ... D2. C2. ... G1. ~~~ ... ... "},
  {6,0,2,"A3. ~~~ ~~~ ~~~ ~~~ ... ... ... ... ... ... D3. ~~~ ~~~ ... ... F3M ~~~ ~~~ ~~~ ~~~ ... ... ... ... ... ... E3. ~~~ ~~~ ... ... "}, {6,1,0,"... ... ... ... ... ... C5. ... E5. ... ... ... ... ... D5. ... ... ... ... ... ... ... ... ... A4. ... C5. ... ... ... ... ... "},
  {6,2,0,"A1. ~~~ ~~~ ... ... ... ... E1. ... ... D2. ~~~ ... ... ... ... F1. ~~~ ~~~ ... ... ... ... F1. ... ... E1. ~~~ ... G1. ... ... "},
  {7,0,1,"A3. ~~~ ~~~ ~~~ ~~~ ~~~ ~~~ ~~~ ... ... ... ... ... ... ... ... F3M ~~~ ~~~ ~~~ ~~~ ~~~ ~~~ ~~~ ... ... ... ... ... ... ... ... "}, {7,1,0,"E5. ... ... A5. ... ... C5. ... ... ... E5. ... D5. ... ... ... "}, {7,2,0,"A1^ ~~~ ~~~ ~~~ ... ... ... A1. ~~~ ~~~ ... ... ... C2. A1~ ~~~ F1^ ~~~ ~~~ F2~ ~~~ ... ... ... ... ... G1. ~~~ ~~~ ~~~ ... ... "},
  {8,0,2,"... ... ... A3^ ... ... A3. ... ... ... ... ... ... F3M ... ... ... ... ... F3M ... ... E3. ... ... ... ... ... ... E3^ ... ... "}, {8,1,0,"E5. ... ... ... ... ... D5. ... ... C5. ... ... ... ... ... ... "}, {8,2,0,"A1^ ~~~ ... A2. ... ... G1. ... ... ... A1. ~~~ ... C2. ... ... F1^ ~~~ ... F2. ... ... E1. ... ... ... E1. ~~~ ... G1. A1~ ... "},
  {9,0,1,"A3. ~~~ ~~~ ~~~ ~~~ ~~~ ~~~ ~~~ ~~~ ~~~ ... ... ... ... ... ... ... ... ... ... ... ... ... ... ... ... ... ... ... ... G4. ... "}, {9,1,0,"... ... ... ... ... ... E5. ... ... ... D5. ... ... ... ... ... "}, {9,2,0,"A1^ ~~~ ~~~ ~~~ ~~~ ~~~ ... ... ... ... C2. ~~~ A1~ ~~~ ... ... G1^ ~~~ ~~~ ~~~ ~~~ ~~~ ... ... ... ... E1. ~~~ G1~ ~~~ ... ... "},
  {10,0,2,"... ... ... A3. ... ... ... ... ... ... A3^ ... ... ... ... ... ... ... ... A3. ... ... D4. ... ... ... ... ... ... ... ... ... "}, {10,1,0,"... ... ... ... ... ... ... ... ... ... ... ... E4. ... ... ... "}, {10,2,0,"A1. ... ... A1. ... ... A1. ~~~ ... ... A1. ... ... G1. ... ... "},
  {11,0,2,"... ... A3. ... ... ... A3^ ... ... ... A3. A3. ... ... A3^ ... ... ... F3M ... ... ... F3M ... ... ... G3. G3. ... ... G3^ ... "}, {11,1,0,"A4. ... C5. ... E5. ~~~ ... D5. ... C5. ... ... A4. ... G4. ... "}, {11,2,0,"A1. ... A2. ... A1. ... A2. A1. A1. ... A2. ... G1. ... G2. ... F1. ... F2. ... F1. ... F2. F1. G1. ... G2. ... G1. ... a1. B1. "},
};
static void factory(int part, int src, int dst) { // src 0..11 -> pattern dst of the same part
  if (src < 0 || src > 11 || part > 3) return; // pads have none: nobody knows what is on them
  clear_pat(part, dst); S->len[part][dst] = 16;
  if (part == 3) {
    const int nd = sizeof fdrum / sizeof *fdrum;
    for (int i = 0; i < nd; i++) if (fdrum[i].pat == src && strlen(fdrum[i].s) == 32) S->len[3][dst] = 32;
    for (int i = 0; i < nd; i++) if (fdrum[i].pat == src) for (int s = 0, n = (int)strlen(fdrum[i].s); s < S->len[3][dst]; s++) {
      char c = fdrum[i].s[s % n]; if (c == '-') continue;
      *cell(S, 3, dst, s, fdrum[i].voice) = mk(3, 0, c == 'o' ? 0.35f : c == '?' ? 0.5f : 0.75f, c >= '2' && c <= '4' ? c - '0' : 1, c == '?' ? 3 : 7, c == 'X', false, 0);
    }
  } else if (part < 3) for (u32 i = 0; i < sizeof fnote / sizeof *fnote; i++) if (fnote[i].pat == src && fnote[i].part == part) {
    static const u8 semi[7] = { 9, 11, 0, 2, 4, 5, 7 }; int n = (int)strlen(fnote[i].s) / 4; S->len[part][dst] = n;
    for (int s = 0; s < n; s++) {
      const char *t = fnote[i].s + s * 4; char m = t[2]; seq_cell *c = cell(S, part, dst, s, 0); if (t[0] == '.') continue;
      if (t[0] == '~') { c->trig = 128; continue; }
      int sharp = t[0] >= 'a', note = 12 * (t[1] - '0' + 1) + semi[t[0] - (sharp ? 'a' : 'A')] + sharp;
      *c = mk(part, note, 0, 1, 7, m == '^' || m == '!', m == '~' || m == '!', m == 'M' ? 3 : fnote[i].chord);
    }
  }
}

// ---------------------------------------------------------------- commands
void seq_init(void) {
  if (!S) { S = arena_alloc(sizeof(song_t), 8); spare = arena_alloc(sizeof(song_t), 8); if (!S || !spare) { S = NULL; return; } }
  memset(S, 0, sizeof *S); memset(La, 0, sizeof La); memset(cnt, 0, sizeof cnt); memset(nheld, 0, sizeof nheld); memset(ar, 0, sizeof ar); memset(waited, 0, sizeof waited);
  for (int i = 0; i < NLANE; i++) La[i].skip = INT32_MIN;
  for (int p = 0; p < NTRK; p++) { cur[p] = want[p] = 0; org[p] = 0; for (int i = 0; i < NPAT; i++) { S->len[p][i] = 16; if (i < 12) factory(p, i, i); } }
  loops = 0; moving = false; run = rec = false; seat_req = true; scale = root = 0; sw = 0; sw_want = 0; next = bar = 0; last_end = vend = 0; since = 100; vbpf = 2.0 / SR; rng = 0x1234567;
  for (int p = 0; p < 3; p++) ar[p].age = 100;
  chain = six = padset_new = false; cp = cl = 0; cbar = 0; live_fx = now_fx = 0; punch_set(0, 0);
}
void seq_cmd(int op, int a, int b, f32 f) {
  if (!S) return;
  bool part = a >= 0 && a < NTRK; int s = b & 255;
  switch (op) {
    case C_NOTE: seq_live(a, b, f); break;
    case C_PAD: if (a >= 0 && a < NPAD) seq_live(4, a | (b & 127) << 8, f); break;
    case C_CHAIN: chain_cmd(a, b); break;
    case C_PUNCH: if (b >= 0 && b <= PU_CLEAR) punch(b); break;
    case C_SEQ_LOCK: if (part && s < NSTEP && f == f) { seq_cell *c = cell(S, a, cur[a], s, a < 3 ? 0 : b >> 8 & 15); int w = b >> 16 & 7; bool own = b >> 19 & 1; u8 h = own ? 0 : 1 + (int)(mx_clamp(f, 0, 1) * 200 + 0.5f);
        if (w == 0 && a > 2) c->pitch = own ? 0 : 64 + (int)mx_floor(mx_clamp(f, -24, 24) + 0.5f); else if (w == 1 && a == 4) c->start = h;
        else if (w == 2 && a > 2) c->filter = h; else if (w == 2) { int t = own ? 0 : 1 + (int)(mx_clamp(f, 0, 1) * 30 + 0.5f), ct = c->filter & 128 ? c->filter & 3 : 0; c->filter = t || ct ? 128 | t << 2 | ct : 0; } } break;
    case C_ALLOFF: if (part) part_off(a); break;
    case C_PANIC: live_fx = 0; fx_now(0, 0, next); for (int p = 0; p < NTRK; p++) part_off(p); break;
    case C_ARP: if (part && a < 3) { arp_t *q = &ar[a]; bool was = q->mode >= 1 && q->mode <= 4, now = s >= 1 && s <= 4;
        if (now != was) { arp_off(a, 0); while (nheld[a]) live_off(a, 0); } // keys that are still down do not change sides
        q->mode = s > 5 ? 0 : s; q->rate = mx_iclamp(b >> 8 & 255, 0, 6); q->oct = b >> 16 & 3; arp_seat(q, vend, 0); q->now = 0; } break;
    case C_SCALE: root = md(a, 12); scale = b & 7; break;
    case C_SEQ_RUN: { bool r = b == 2 ? !run : b != 0; if (r == run) break; run = r; if (r) { six = false; cp = 0; cbar = INT32_MIN; if (chain && S->nch) { cl = S->ch[0][5]; chain_want(0); } seat_req = true; since = 100; for (int p = 0; p < NTRK; p++) { cur[p] = want[p]; org[p] = 0; } } else { fx_now(live_fx == PU_CLEAR || stepwise(live_fx) ? 0 : live_fx, 0, next); six = false; for (int p = 0; p < NTRK; p++) { lanes_off(p, 0); if (p < 4) syn_lock(p, -1); if (chain) want[p] = cur[p]; cur[p] = want[p]; } loops_off(loops); } } break;
    case C_SEQ_REC: rec = b == 2 ? !rec : b != 0; if (!rec) for (int i = 0; i < NLANE; i++) La[i].rh = 0; break;
    case C_SEQ_PAT: if (part && b >= 0 && b < NPAT) { want[a] = b; waited[a] = 0; if (!run) cur[a] = b; } break;
    case C_SEQ_LEN: if (part) S->len[a][cur[a]] = mx_iclamp(b, 1, NSTEP); break;
    case C_SWING: sw_want = f > 0 ? mx_clamp(f, 0, 0.6f) : 0; if (!run) sw = (double)sw_want; break;
    case C_SEQ_STEP: if (part && s < NSTEP) {
        int n = b >> 8 & 127, v = a < 3 ? 0 : n & 15; seq_cell *c = cell(S, a, cur[a], s, v), o = *c;
        if (!(b >> 16 & 1)) { write_cell(a, s, v, (seq_cell){ 0 }); break; }
        seq_cell m = mk(a, n ? n : 60, f, 1, 7, false, false, a < 3 && ar[a].mode == 5);
        if (o.trig & ~128) { m.trig |= o.trig & (a == 4 ? 12 : 14 | (o.trig & 1 ? 128 : 0)); m.trig = (m.trig & ~112) | (o.trig & 112); if (!m.filter) m.filter = o.filter; else if (a < 3 && o.filter & 128) m.filter |= o.filter & 124; if (a > 2) m.pitch = o.pitch; if (a == 4) m.start = o.start; } // keep the details of the step
        *c = m; } break;
    case C_SEQ_CELL: if (part && s < NSTEP) { seq_cell *c = cell(S, a, cur[a], s, a < 3 ? 0 : b >> 8 & 15); int h = mx_iclamp(b >> 16 & 15, 1, 4);
        c->trig = (c->trig & 1) | (b >> 24 & 1) << 1 | (h - 1) << 2 | (b >> 20 & 7) << 4 | (b >> 25 & 1) << 7; } break;
    case C_SEQ_CLEAR: if (part) { rec_stop(a); int x = b >> 8 & 255, v = b >> 16 & 127;
        if (s == 0) clear_pat(a, cur[a]); else if (s == 1) euclid(a, a < 3 ? 0 : v & 15, v, x, b >> 24 & 31); else if (s == 2) random_pat(a, (u32)b >> 8 & 0xFFFF, f);
        else if (s == 3) factory(a, x, cur[a]); else if (s == 4 && x < NPAT && x != cur[a]) { memcpy(cell(S, a, cur[a], 0, 0), cell(S, a, x, 0, 0), (u32)(NSTEP * voices(a)) * sizeof(seq_cell)); S->len[a][cur[a]] = S->len[a][x]; if (a == 4) memcpy(S->fx[cur[4]], S->fx[x], NSTEP); } } break;
  }
}
void seq_view(eng_view *v) {
  v->seq_run = run; v->seq_rec = rec; v->swing = sw_want; v->scale = scale; v->root = root; v->punch = live_fx ? live_fx : now_fx; if (!S) return;
  v->chain_on = chain; v->chain_n = S->nch; v->chain_pos = cp;
  for (int p = 0; p < NTRK; p++) { v->pattern[p] = cur[p]; v->pat_len[p] = plen(p); v->step[p] = run && !seat_req ? md(next - 1 - org[p], plen(p)) : 0; }
  for (int p = 0; p < NPART; p++) v->arp[p] = p < 3 ? ar[p].mode : 0;
}
u32 seq_cell_get(int part, int step, int v) { if (!S || part < 0 || part >= NTRK || step < 0 || step >= NSTEP) return 0; seq_cell c = *cell(S, part, cur[part], step, part < 3 ? 0 : v & 15); return c.trig | c.pitch << 8 | c.start << 16 | (u32)c.filter << 24; }
int seq_chain_get(int i, u8 e[6]) { if (!S) return 0; int n = S->nch; if (i >= 0 && i < n) memcpy(e, S->ch[i], 6); return n; }
int seq_punch_get(int k) { return S && k >= 0 && k < NSTEP ? S->fx[cur[4]][k] : 0; }
int seq_pending(int part) { return part >= 0 && part < NTRK ? want[part] : 0; }
u32 seq_pattern(int part, int step) {
  if (!S || part < 0 || part >= NTRK || step < 0 || step >= NSTEP) return 0;
  seq_cell *c = cell(S, part, cur[part], step, 0);
  if (part < 3) return c->trig & 1 ? c->pitch | 256 | (u32)(cell_vel(part, *c) * 127 + 0.5f) << 16 : 0;
  u32 m = 0; for (int v = 0; v < 16; v++) m |= (u32)(c[v].trig & 1) << v; return m;
}

// ---------------------------------------------------------------- song file, little endian: header, settings, pattern lengths, cells with runs of empty ones packed
typedef struct { u32 magic; u16 version, cells; u32 bytes, crc; } song_head;
enum { SONG_MAGIC = 0x51534A44 /* "DJSQ" */, SONG_VERSION = 2 /*1: without chain, effects and pad settings*/ };
typedef struct { int fd; u32 off, crc, size; int n, bad; u8 b[512]; } stream;
static u32 crc_add(u32 c, const u8 *p, int n) { while (n--) { c ^= *p++; for (int i = 0; i < 8; i++) c = c >> 1 ^ (0xEDB88320u & (0u - (c & 1))); } return c; }
static void flush(stream *s) { if (s->n) { s->crc = crc_add(s->crc, s->b, s->n); if (hal_write(s->fd, sizeof(song_head) + s->off, s->b, s->n) != s->n) s->bad = 1; s->off += s->n; s->n = 0; } }
static void put(stream *s, u8 v) { s->b[s->n++] = v; if (s->n == sizeof s->b) flush(s); }
static int get(stream *s) { // reads ahead; off = next byte, n = valid bytes in b
  if (s->bad || s->off >= s->size) { s->bad = 1; return 0; }
  u32 i = s->off % sizeof s->b; if (!i) { u32 n = s->size - s->off; if (n > sizeof s->b) n = sizeof s->b; if (hal_read(s->fd, sizeof(song_head) + s->off, s->b, n) != (i32)n) { s->bad = 1; return 0; } s->crc = crc_add(s->crc, s->b, n); }
  s->off++; return s->b[i];
}
static bool empty(const seq_cell *c) { return !(c->trig | c->pitch | c->start | c->filter); }
int seq_save(const char *path) {
  if (!S) return -1;
  int fd = hal_open(path, 1); if (fd < 0) return -1;
  song_head h = { 0 }; stream s = { .fd = fd, .crc = ~0u }; song_t *g = S; if (hal_write(fd, 0, &h, sizeof h) != sizeof h) s.bad = 1; // the real header comes last, so half a file is never valid
  put(&s, (int)(sw_want * 200 + 0.5f)); put(&s, scale); put(&s, root);
  for (int p = 0; p < NTRK; p++) put(&s, want[p]);
  for (int p = 0; p < 3; p++) { put(&s, ar[p].mode); put(&s, ar[p].rate); put(&s, ar[p].oct); }
  for (int p = 0; p < NTRK; p++) for (int i = 0; i < NPAT; i++) put(&s, g->len[p][i]);
  int nch = g->nch; put(&s, nch); for (int i = 0; i < nch; i++) for (int j = 0; j < 6; j++) put(&s, g->ch[i][j]);
  for (int p = 0; p < NPAT; p++) for (int i = 0; i < NSTEP; i++) put(&s, g->fx[p][i]);
  for (int i = 0; i < NPAD; i++) { u8 b[SMP_NPSET]; smp_get_set(i, b); for (int j = 0; j < SMP_NPSET; j++) put(&s, b[j]); }
  for (int i = 0; i < NCELL;) {
    int n = 0; while (n < 128 && i + n < NCELL && empty(&g->c[i + n])) n++;
    if (n) { put(&s, n - 1); i += n; continue; }
    seq_cell t[128]; while (n < 128 && i + n < NCELL && !empty(&g->c[i + n])) { t[n] = g->c[i + n]; n++; }
    if (!n) continue; // changed by the audio thread in between
    put(&s, 127 + n); for (int j = 0; j < n; j++) { put(&s, t[j].trig); put(&s, t[j].pitch); put(&s, t[j].start); put(&s, t[j].filter); }
    i += n;
  }
  flush(&s); h = (song_head){ SONG_MAGIC, SONG_VERSION, NCELL, s.off, ~s.crc };
  if (!s.bad && hal_write(fd, 0, &h, sizeof h) != sizeof h) s.bad = 1;
  hal_close(fd); return s.bad ? -1 : 0;
}
int seq_load(const char *path) {
  if (!S) return -1;
  int fd = hal_open(path, 0); if (fd < 0) return -1;
  song_head h; stream s = { .fd = fd, .crc = ~0u }; song_t *g = spare; u8 set[17]; bool ok = hal_read(fd, 0, &h, sizeof h) == sizeof h;
  if (!ok || h.magic != SONG_MAGIC || h.version < 1 || h.version > SONG_VERSION || h.cells != NCELL || h.bytes > sizeof(song_t) * 2 || hal_size(fd) != h.bytes + sizeof h) { hal_close(fd); return -2; }
  s.size = h.bytes; memset(g, 0, sizeof *g);
  for (int i = 0; i < 17; i++) set[i] = get(&s);
  for (int p = 0; p < NTRK; p++) for (int i = 0; i < NPAT; i++) { int n = get(&s); if (n < 1 || n > NSTEP) s.bad = 1; g->len[p][i] = n; }
  static u8 ps[NPAD][SMP_NPSET];
  if (h.version > 1) {
    int n = get(&s); if (n > NCHAIN) s.bad = 1, n = 0; g->nch = n; for (int i = 0; i < n; i++) for (int j = 0; j < 6; j++) { int x = g->ch[i][j] = get(&s); if (j < 5 ? x >= NPAT : x < 1 || x > 8) s.bad = 1; }
    for (int p = 0; p < NPAT; p++) for (int i = 0; i < NSTEP; i++) if ((g->fx[p][i] = get(&s)) >= PU_CLEAR) s.bad = 1;
    for (int i = 0; i < NPAD; i++) for (int j = 0; j < SMP_NPSET; j++) ps[i][j] = get(&s);
  }
  for (int i = 0; i < NCELL && !s.bad;) {
    int n = get(&s); if (n < 128) { i += n + 1; if (i > NCELL) s.bad = 1; continue; }
    n -= 127; if (i + n > NCELL) { s.bad = 1; break; }
    while (n--) { seq_cell *c = &g->c[i++]; c->trig = get(&s); c->pitch = get(&s); c->start = get(&s); c->filter = get(&s); }
  }
  hal_close(fd);
  if (s.bad || s.off != s.size || ~s.crc != h.crc || set[0] > 120 || set[1] > 7 || set[2] > 11) return -2;
  for (int i = 0; i < NTRK; i++) if (set[3 + i] >= NPAT) return -2;
  for (int i = 0; i < 9; i += 3) if (set[8 + i] > 5 || set[9 + i] > 6 || set[10 + i] > 3) return -2;
  for (int i = 0; i < NLANE; i++) La[i].rh = 0;
  if (h.version > 1 && !padset_new) { memcpy(padset, ps, sizeof ps); hal_dmb(); padset_new = true; }
  cp = 0; cl = 1; spare = S; hal_dmb(); S = g; // the audio thread sees either the old song or the new one, complete
  sw_want = set[0] * 0.005f; scale = set[1]; root = set[2];
  for (int p = 0; p < NTRK; p++) { want[p] = set[3 + p]; if (!run) cur[p] = want[p]; }
  for (int p = 0; p < 3; p++) { ar[p].mode = set[8 + p * 3]; ar[p].rate = set[9 + p * 3]; ar[p].oct = set[10 + p * 3]; }
  return 0;
}
