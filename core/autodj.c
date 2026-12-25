// Auto DJ. Audio thread: watches the live deck, prepares the other one, mixes 32 beats. Loader thread: finds the outro, chooses the next track.
#include "eng_int.h"
#define MIX 32                 // beats of blend
#define HIST 32                // tracks remembered as recently played
#define SEEN 64                // tempo and key of files without a .djt header, learned when they were loaded
#define SPAN 128               // phrases of 32 beats looked at
enum { WATCH, LOAD, ARMED, BLEND };
typedef struct { u32 hash; f32 bpm; u8 key, energy; } seen_t;
static struct { // audio thread
  bool on; int st, live, next, cool; f32 at, len, prog, xf0, vol, low; u32 gen; bool synced, bare;
  int gdeck; f32 gfrom, gprog, gset;
} A;
static struct { u32 id, gen; int deck, live, n, i, best; f32 c; } S; // the running search
static struct { volatile u32 req, done; volatile u8 ok; int deck, live; f32 bpm; u8 key, energy; volatile u32 gen; } Q; // one request at a time
static volatile u8 active; static volatile f32 outro[NDECK]; static volatile u32 outro_gen[NDECK]; // outro: beat; gen + 1, 0 = none yet
static u32 hist[HIST], hist_n, played[NDECK], same[NDECK]; static seen_t seen[SEEN]; static u32 seen_n, bad[8], bad_n, last_pick; // same: generation + 1 of the block before
static lib_entry *ent; static int ent_max; static u8 lvl[SPAN];

static u32 hash(const char *s) { u32 h = 2166136261u; while (*s) h = (h ^ (u8)*s++) * 16777619u; return h | 1; }
static f32 tbpm(const track_t *t) { f32 b = t->bpm; return b > 20 ? b : 120; }         // no known tempo: count in half seconds
static f32 beat_of(const track_t *t, double pos) { return (f32)((pos - (double)t->beat0) * (double)(tbpm(t) * (1.0f / (60.0f * SR)))); }
static f32 fold(f32 r) { return r > 1.5f ? r * 0.5f : r < 0.7f ? r * 2 : r; }         // the decks also sync at half and double tempo
static f32 lerp(f32 a, f32 b, f32 t) { return a + (b - a) * mx_clamp(t, 0, 1); }
static void par(int ch, int p, f32 v) { eng_do(C_PARAM, ch, p, v); }
static void neutral(int d) { par(d, P_LOW, 0.5f); par(d, P_HIGH, 0.5f); par(d, P_FILTER, 0.5f); }

// ------------------------------------------------------------------ audio thread
void adj_init(void) {
  memset(&A, 0, sizeof A); memset(&Q, 0, sizeof Q); memset(&S, 0, sizeof S); memset(same, 0, sizeof same); memset(hist, 0, sizeof hist); memset(played, 0, sizeof played); memset(seen, 0, sizeof seen); memset(bad, 0, sizeof bad);
  active = 0; hist_n = seen_n = bad_n = last_pick = 0; A.live = -1; A.gdeck = -1; for (int d = 0; d < NDECK; d++) outro_gen[d] = 0;
  ent = NULL; for (ent_max = 512; ent_max >= 64 && !(ent = arena_alloc((u32)ent_max * sizeof *ent, 8)); ent_max /= 2) { }
}
static void cancel(void) { if (Q.done != Q.req) { Q.deck = -1; hal_dmb(); Q.req++; } }  // the search must not load a deck that the user has taken meanwhile
static void release(void) { // hand everything back in a normal state
  if (A.st >= ARMED) { neutral(A.next); par(A.next, P_VOL, A.vol); if (A.st == BLEND) neutral(A.live); }
  A.st = WATCH; A.live = -1;
}
void adj_enable(bool on) {
  if (on == A.on) return;
  if (!on) release();
  cancel(); A.on = on; A.st = WATCH; A.live = -1; A.cool = 0; A.gdeck = -1; active = on;
}
static void request(int deck, int live, f32 bpm) {
  const track_t *t = loader_track(live); Q.deck = deck; Q.live = live; Q.bpm = bpm; Q.key = t->key; Q.energy = t->energy; Q.gen = loader_track(deck)->generation; hal_dmb(); Q.req++; A.next = deck; A.st = LOAD;
}
static f32 first_beat(const track_t *t) { f32 bar = 4 * 60.0f * SR / tbpm(t), b = (f32)t->beat0; if (t->bpm <= 20) return 0; b -= mx_floor(b / bar) * bar; return b; } // first downbeat inside the file
static void arm(const eng_view *v, f32 lb, f32 end) { // the next deck is loaded: silent, bass closed, waiting for the outro
  const track_t *t = loader_track(A.next), *l = loader_track(A.live); f32 lv = v->d[A.live].bpm > 20 ? v->d[A.live].bpm : 0, r = lv > 0 && t->bpm > 20 && l->bpm > 20 ? fold(lv / t->bpm) : 0;
  A.bare = !v->d[A.live].playing; A.gen = t->generation; A.synced = !A.bare && r > 0.88f && r < 1.14f; A.vol = v->param[A.live][P_VOL]; if (A.vol < 0.3f) A.vol = 0.8f;
  A.low = v->param[A.live][P_LOW]; A.xf0 = v->param[CH_MASTER][P_XFADE]; A.gdeck = -1;
  A.at = outro[A.live]; while (A.at < lb + 1) A.at += 4;                              // late: next bar
  A.len = A.synced ? MIX : 8; while (A.len > 4 && A.at + A.len > end) A.len *= 0.5f;
  par(A.next, P_SPEED, 1); eng_do(C_KEYLOCK, A.next, A.synced, 0); eng_do(C_SYNC, A.next, A.synced, 0); eng_do(C_SEEK, A.next, 0, first_beat(t));
  neutral(A.next); par(A.next, P_MID, 0.5f); if (!A.bare) { par(A.next, P_VOL, 0); par(A.next, P_LOW, 0); }
  A.st = ARMED;
}
static void moves(f32 u, f32 beats) { // u 0..1 over the blend
  int n = A.next, l = A.live; f32 h = A.len * 0.5f, sw = mx_clamp(beats - h, 0, 1), far = n ? 1 : 0;       // bass changes hands within one beat, at the middle phrase boundary
  par(CH_MASTER, P_XFADE, u < 0.5f ? lerp(A.xf0, 0.5f, u * 2) : lerp(0.5f, far, u * 2 - 1));
  par(n, P_VOL, A.vol * mx_clamp(u * 4, 0, 1)); par(n, P_LOW, 0.5f * sw); par(l, P_LOW, A.low * (1 - sw));
  par(n, P_FILTER, lerp(0.7f, 0.5f, u * 2)); par(l, P_FILTER, lerp(0.5f, 0.75f, u * 2 - 1));
  par(n, P_HIGH, lerp(0.3f, 0.5f, u * 2)); par(l, P_HIGH, lerp(0.5f, 0.25f, u * 2 - 1));
}
static void finish(const eng_view *v) {
  int n = A.next, l = A.live; const track_t *t = loader_track(n);
  par(CH_MASTER, P_XFADE, n ? 1 : 0); par(n, P_VOL, A.vol); neutral(n); eng_do(C_PLAY, l, 0, 0); neutral(l);
  if (A.synced) { f32 r = v->d[n].bpm / tbpm(t); eng_do(C_SYNC, n, 0, 0); par(n, P_SPEED, r); A.gdeck = n; A.gfrom = A.gset = r; A.gprog = 0; } // then back to the track's own tempo within 64 beats
  A.st = WATCH; A.live = n;
}
void adj_block(const eng_view *v) {
  const deck_view *d = v->d;
  for (int i = 0; i < NDECK; i++) { const track_t *t = loader_track(i); u32 g = t->generation + 1; // twice the same: a deck that was playing when a new track arrives still looks so for one block
    if (d[i].playing && same[i] == g && played[i] != g) { played[i] = g; hist[hist_n++ % HIST] = hash(t->path); } same[i] = g; }
  if (!A.on) return;
  f32 bb = v->bpm * (BLK / (60.0f * SR));                                              // beats in this block
  if (A.gdeck >= 0) {
    f32 now = v->param[A.gdeck][P_SPEED], e = now - A.gset; A.gprog += bb;
    if (e > 1e-4f || e < -1e-4f || !d[A.gdeck].playing) A.gdeck = -1;                  // somebody moved the pitch fader
    else { A.gset = lerp(A.gfrom, 1, A.gprog * (1 / 64.0f)); par(A.gdeck, P_SPEED, A.gset); if (A.gprog >= 64) A.gdeck = -1; }
  }
  if (A.cool > 0) A.cool--;
  if (A.st == WATCH) {
    if (Q.done != Q.req) return;                                                       // a cancelled search has to end first
    if (d[0].playing && d[1].playing) { if (A.live < 0) A.live = mix_fader(1) * d[1].level > mix_fader(0) * d[0].level; return; } // the user mixes: wait
    if (!d[0].playing && !d[1].playing) {                                              // silence: start what is loaded, else load something
      for (int k = 0; k < NDECK; k++) { int i = k ^ (v->param[CH_MASTER][P_XFADE] > 0.5f); const track_t *t = loader_track(i);
        if (t->state == TRK_READY && played[i] != t->generation + 1) { A.live = !i; A.next = i; arm(v, 0, 0); return; } }
      if (loader_track(0)->state == TRK_LOADING || loader_track(1)->state == TRK_LOADING) return; // somebody has chosen already
      if (!A.cool) { int i = A.live >= 0 ? !A.live : 0; request(i, !i, 0); A.live = !i; }
      return;
    }
    A.live = d[1].playing; int n = !A.live; const track_t *t = loader_track(A.live), *o = loader_track(n);
    if (outro_gen[A.live] != t->generation + 1 || A.cool) return;
    hal_dmb();
    f32 left = outro[A.live] - beat_of(t, d[A.live].pos), lead = sx_ends(t->path, ".djt") ? 32 : 128; // an MP3 has to be decoded and analysed first: ask earlier
    if (left > lead) return;
    if (o->state == TRK_READY && played[n] != o->generation + 1) { A.next = n; Q.gen = o->generation - 1; Q.ok = 1; A.st = LOAD; } // the user has put a fresh track there: take it
    else request(n, A.live, d[A.live].bpm);
    return;
  }
  const track_t *l = loader_track(A.live), *t = loader_track(A.next); f32 lb = beat_of(l, d[A.live].pos), end = beat_of(l, (double)l->frames);
  if (A.st == LOAD) {
    if (d[A.next].playing) { cancel(); release(); return; }                            // the user took the deck
    if (Q.done != Q.req) return;
    hal_dmb();
    if (!Q.ok) { A.st = WATCH; A.cool = 5 * SR / BLK; return; }
    if (t->generation == Q.gen) return;
    if (t->state == TRK_ERROR || t->state == TRK_EMPTY) { A.st = WATCH; A.cool = SR / BLK; return; } // unreadable, or ejected by the user
    if (d[A.live].playing && outro_gen[A.live] != l->generation + 1) return;            // the playing track is new too: its outro is not known yet
    if (t->state == TRK_READY) { hal_dmb(); arm(v, lb, end); }
    return;
  }
  if (t->generation != A.gen) { release(); return; } // the user loaded something else
  if (A.st == ARMED) {
    if (d[A.next].playing) { release(); return; }                                      // the user started it himself
    f32 step = d[A.live].bpm * (BLK / (60.0f * SR)); if (step <= 0) step = bb;
    if (!d[A.live].playing) { A.bare = true; A.len = 4; A.xf0 = v->param[CH_MASTER][P_XFADE]; }
    else if (lb > A.at + 1) { arm(v, lb, end); return; }                               // the user jumped past the point
    else if (lb + step <= A.at) return;
    // the deck starts at this block's first frame, so its cue point is moved by the part of the block before the mix point
    f32 per = 60.0f * SR / tbpm(t); eng_do(C_SEEK, A.next, 0, first_beat(t) + (A.bare ? 0 : (lb - A.at) * per)); eng_do(C_PLAY, A.next, 1, 0);
    A.prog = A.bare ? 0 : lb - A.at; A.st = BLEND;
  }
  if (!d[A.next].playing && A.prog > 1) { release(); return; } // stopped by hand
  if (A.bare) { par(A.next, P_VOL, A.vol); par(A.next, P_LOW, 0.5f); par(CH_MASTER, P_XFADE, lerp(A.xf0, A.next ? 1 : 0, A.prog)); }
  else moves(A.prog / A.len, A.prog);
  A.prog += bb; if (A.prog >= (A.bare ? 1.1f : A.len)) finish(v);
}

// ------------------------------------------------------------------ loader thread
// The outro begins after the last loud phrase of 32 beats, but never less than 32 beats before the end.
static f32 find_outro(const track_t *t) {
  f32 bpb = tbpm(t) * (BLK / (60.0f * SR)), total = beat_of(t, (double)t->frames), b0 = beat_of(t, 0), late = mx_floor((total - MIX) * (1 / 16.0f)) * 16;
  if (total < 2 * MIX) return late < 0 ? 0 : late;
  u32 n = t->wave_ready, i = 0; int np = (int)(total / 32); if (np > SPAN) np = SPAN;
  f32 mean = 0, loud = 0; int nl = 0; f32 pos = b0;
  for (int p = 0; p < np; p++) { u32 s = 0, c = 0; for (; i < n && pos < (f32)(p + 1) * 32; i++, pos += bpb) if (pos >= 0) { s += t->wave[i].peak + 2 * t->wave[i].low; c++; } s = c ? s / c / 3 : 0; lvl[p] = (u8)s; mean += (f32)s / (f32)np; }
  for (int p = 0; p < np; p++) if (lvl[p] >= mean) loud += lvl[p], nl++;
  if (nl) loud /= (f32)nl;
  int last = np - 1; while (last > 0 && lvl[last] < loud * 0.6f) last--;
  f32 o = (f32)(last + 1) * 32; return o > late || o < total * 0.5f ? late : o;
}
static f32 key_cost(int a, int b) { // steps on the Camelot wheel: same 0, neighbour or relative 1, diagonal 4, else 8
  if (a > 23 || b > 23) return 4;
  int na = (7 * (a > 11 ? a - 9 : a) + 7) % 12, nb = (7 * (b > 11 ? b - 9 : b) + 7) % 12, d = na > nb ? na - nb : nb - na, m = (a > 11) != (b > 11); if (d > 6) d = 12 - d;
  return d + m == 0 ? 0 : d + m == 1 ? 1 : d == 1 ? 4 : 8;
}
static f32 cost(u32 h, f32 bpm, int key, int energy) {
  for (int i = 0; i < 8; i++) if (bad[i] == h) return 1e9f;
  f32 c = key_cost(Q.key, key), p = 25; int e = energy - Q.energy;
  if (Q.bpm > 20 && bpm > 20) { f32 r = bpm / Q.bpm, q = fold(r); p = 100 * (q - 1); if (p < 0) p = -p; if (p > 6) p = 6 + (p - 6) * 4; if (q != r) p += 8; } // more than 6 % of pitch is audible
  c += p + (f32)(e < 0 ? -e : e) * (1 / 64.0f);
  for (u32 k = 0; k < HIST && k < hist_n; k++) if (hist[(hist_n - 1 - k) % HIST] == h) return c + 10000 - 200 * (f32)k; // played already: only when nothing else is left, oldest first
  return c;
}
static int scan_dir(const char *dir) { int n = lib_scan(dir, ent, ent_max), files = 0; for (int e = 0; e < n; e++) files += !ent[e].is_dir; return files ? n : 0; }
static int scan_music(const char *root) { // a folder, or the first of its folders that holds tracks (djprep keeps the folders of the PC)
  int n = scan_dir(root);
  for (int want = 0; !n && want < 32; want++) {
    char sub[256]; int m = lib_scan(root, ent, ent_max), k = 0; sub[0] = 0;
    for (int e = 0; e < m && !sub[0]; e++) if (ent[e].is_dir && ent[e].name[0] != '.' && k++ == want) sx_copy(sub, ent[e].path, sizeof sub);
    if (!sub[0]) break;
    n = scan_dir(sub);
  }
  return n;
}
static bool search(void) {
  if (Q.done == Q.req) return false;
  hal_dmb();
  if (S.id != Q.req || !S.n) {
    S.id = Q.req; hal_dmb(); S.deck = Q.deck; S.live = Q.live; S.i = 0; S.best = -1; S.c = 1e8f; S.n = 0;
    if (S.deck < 0) { Q.ok = 0; hal_dmb(); Q.done = S.id; return true; }                // cancelled
    track_t *t = loader_track(S.deck); S.gen = Q.gen; if (t->state == TRK_ERROR && last_pick) bad[bad_n++ % 8] = last_pick;
    char dir[256]; int k = sx_copy(dir, loader_track(S.live)->path, sizeof dir); if (!k) k = sx_copy(dir, t->path, sizeof dir);
    while (k && dir[k - 1] != '/') k--;
    if (k > 1 && dir[k - 2] != ':') k--;                                                // "sdmc:/" keeps its slash
    dir[k] = 0;
    const char *try[] = { dir, "sdmc:/3ds/dj3/music", "sdmc:/music" };
    for (int j = 0; j < 3 && ent && S.n <= 0; j++) if (try[j][0]) S.n = scan_music(try[j]);
    if (S.n <= 0) { S.n = 0; Q.ok = 0; hal_dmb(); Q.done = S.id; }
    return true;
  }
  for (int k = 0; k < 8 && S.i < S.n; k++, S.i++) {
    const lib_entry *e = &ent[S.i]; if (e->is_dir) continue;
    u32 h = hash(e->path); f32 bpm = 0; int key = 255, en = 128;
    if (sx_ends(e->path, ".djt")) { djt_header x; int fd = hal_open(e->path, 0); if (fd < 0) continue; bool ok = hal_read(fd, 0, &x, sizeof x) == sizeof x && x.magic == DJT_MAGIC; hal_close(fd); if (!ok) continue; bpm = x.bpm; key = x.key; en = x.energy; }
    else for (int s = 0; s < SEEN; s++) if (seen[s].hash == h) { bpm = seen[s].bpm; key = seen[s].key; en = seen[s].energy; }
    f32 c = cost(h, bpm, key, en); if (c < S.c) { S.c = c; S.best = S.i; }
  }
  if (S.i < S.n) return true;
  S.n = 0; hal_dmb(); if (Q.req != S.id) return true;                                   // cancelled or asked anew meanwhile
  bool own = loader_track(S.deck)->generation != S.gen;                                  // the user has loaded this deck during the search: his choice counts
  Q.ok = own || S.best >= 0;
  if (!own && Q.ok) { last_pick = hash(ent[S.best].path); loader_request(S.deck, ent[S.best].path); }
  hal_dmb(); Q.done = S.id; return true;
}
bool adj_background(void) {
  if (!active) return false;
  for (int d = 0; d < NDECK; d++) {
    const track_t *t = loader_track(d); u32 g = t->generation; if (t->state != TRK_READY || outro_gen[d] == g + 1) continue;
    hal_dmb(); outro[d] = find_outro(t); hal_dmb(); outro_gen[d] = g + 1;
    u32 h = hash(t->path); int s = 0; while (s < SEEN && seen[s].hash != h) s++; if (s == SEEN) s = seen_n++ % SEEN; seen[s] = (seen_t){ h, t->bpm, t->key, t->energy };
    return true;
  }
  return search();
}
