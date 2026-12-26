// Bottom screen: input (touch, buttons, circle pad, tilt), page frame, settings file. Widgets are in ui_w.c, pages in ui_dj.c, ui_play.c, ui_sys.c.
#include "ui_int.h"
#define CFG_PATH "sdmc:/3ds/dj3/ui.cfg"
#define DEAD 0xFFFFFFFFu                       // a touch that belongs to nothing any more
static cfg_t cfg = { 0x55493333u, 1, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, { 0 }, 0, 1, 0, { 0 }, 1, 2, 0, 0, 0, { { 0, 107, 0 }, { 1, 50, 30 }, { 40, 50, 30 }, { 30, 50, 60 }, { 30, 50, 50 }, { 30, 50, 50 } }, { 0, 0, 35 }, { 100, 127 } };
ui_t U = { .g = &cfg };
typedef struct { u32 key, h[190]; const u16 *px; int used; } cache_t; // what is on each of the two frame buffers
static cache_t cache[2], *cc = cache; static int last_c;
static struct { int op, a, b; f32 f; } rel[17]; static struct { int ch, p, ttl; f32 v; } echo[8];
static struct { char t[54]; u64 end; } note; static u64 cfg_at, save_at[2]; static bool started, want_exit; static u32 gen[2], mgen;
static struct { char l1[50], l2[50], yes[16]; void (*fn)(int); int arg; } q;

char *sx_cat(char *e, const char *s) { while (*s) *e++ = *s++; *e = 0; return e; }
char *sx_time(char *d, i32 s) { if (s < 0) { *d++ = '-'; s = -s; } d = sx_int(d, s / 60); *d++ = ':'; *d++ = (char)('0' + s % 60 / 10); *d++ = (char)('0' + s % 10); *d = 0; return d; }
void cfg_dirty(void) { cfg_at = U.us + 2000000; }
void toast(const char *a, const char *b) { int n = sx_copy(note.t, a, sizeof note.t); if (b) sx_copy(note.t + n, b, (int)sizeof note.t - n); note.end = U.us + 3000000; }
bool toast_bar(int h) { bool on = U.us < note.end; if (fresh(0, 0, 320, h, on ? hs(1, note.t) : 9)) { g_rect(U.s, 0, 0, 320, h, on ? WHT : BG); if (on) g_text(U.s, 6, (h - 8) / 2, note.t, BG, 1); } return on; }
void cues_dirty(int d) { save_at[d] = U.us + 1000000; }
void cues_flush(int d) { if (!save_at[d]) return; save_at[d] = 0; if (U.v.d[d].loaded) loader_save_cues(d); }
void rel_set(int s, int op, int a, int b, f32 f) { rel_fire(s); rel[s].op = op; rel[s].a = a; rel[s].b = b; rel[s].f = f; }
void play_key(int d) { if (!U.v.d[d].loaded) toast(d ? "Deck B" : "Deck A", " is empty: load a track on the MUSIC page");
  else if (!U.v.d[d].playing) { // a track that starts unheard, or much too quiet, is looked for in the wrong place: say where it is turned down
    f32 x = pget(CH_MASTER, P_XFADE), f = mix_fader(d); bool xf = d ? x < 0.35f : x > 0.65f; if (f < 0.4f) toast(d ? "Deck B" : "Deck A", xf ? " is turned down by the crossfader" : " is turned down: its fader on the MIXER page"); }
  eng_cmd(C_PLAY, d, 2, 0); }
bool speed_held(int d) { const deck_view *v = &U.v.d[d]; if (!v->synced || !v->loaded || v->is_master || (U.v.master > 1 && clock_mode != -2 && !U.v.seq_run)) return false; toast("SYNC holds the tempo: switch SYNC off first", NULL); return true; }
void auto_dj(void) { bool on = !U.v.autodj; eng_cmd(C_AUTODJ, 0, on, 0); toast(on ? "Auto DJ is on: it loads and mixes by itself" : "Auto DJ is off", NULL); }
static bool rec_was, rec_end; void rec_key(void) { rec_end = U.v.recording; eng_cmd(C_REC, 0, !U.v.recording, 0); }
static void watch(void) { static u64 dj; bool none = U.v.autodj; for (int d = 0; d < 2; d++) { int s = loader_track(d)->state; none &= !U.v.d[d].playing && (s == TRK_EMPTY || s == TRK_ERROR); } // things that go wrong without a button being pressed
  if (!none) dj = 0; else if (!dj) dj = U.us + 6000000; else if (U.us > dj) { dj = U.us + 20000000; toast("Auto DJ finds no tracks in sdmc:/music", NULL); }
  if (rec_was && !U.v.recording) { toast(rec_end ? "Saved in sdmc:/3ds/dj3/rec" : "Recording stopped: SD card full or locked", NULL); rec_end = false; } rec_was = U.v.recording; }
static u8 holds[2]; void grab(int d, int who, bool on) { u8 o = holds[d]; holds[d] = (u8)(on ? o | who : o & ~who); if (!o != !holds[d]) eng_cmd(C_TOUCH, d, holds[d] != 0, 0); }
void rel_fire(int s) { int o = rel[s].op; rel[s].op = 0; if (o == C_TOUCH) grab(rel[s].a, 1, false); else if (o) eng_cmd(o, rel[s].a, rel[s].b, rel[s].f); }
// A value just sent is shown for some frames until the engine's view has it too, so that faders do not flicker back.
f32 pget(int ch, int p) { for (int i = 0; i < 8; i++) if (echo[i].ttl && echo[i].ch == ch && echo[i].p == p) return echo[i].v; return U.v.param[ch][p]; }
void pset(int ch, int p, f32 v) { int k = 0; for (int i = 0; i < 8; i++) { if (echo[i].ttl && echo[i].ch == ch && echo[i].p == p) { k = i; break; } if (echo[i].ttl < echo[k].ttl) k = i; } echo[k].ch = ch; echo[k].p = p; echo[k].v = v; echo[k].ttl = 8; eng_cmd(C_PARAM, ch, p, v); }

// ---- pages
static void (*const page_fn[PG_COUNT])(void) = { home_page, decks_page, mixer_page, loops_page, tricks_page, fx_page, music_page, keys_page, xy_page, sound_page, drums_page, sample_page, seq_page, punch_page, vis_page, apps_page, out_page, prefs_page, grid_page, clock_page, midi_page, help_page, power_page, chop_page, fm1_page };
static const char *const page_name[PG_COUNT] = { "", "DECKS", "MIXER", "LOOPS", "TRICKS", "FX", "MUSIC", "KEYS", "XY", "SOUND", "DRUMS", "SAMPLE", "SEQ", "PUNCH", "VISUAL", "APPS", "OUTPUT", "SETUP", "GRID", "CLOCK", "MIDI", "HELP", "POWER", "CHOP", "FM-1" };
static const u8 nav_dj[] = { PG_DECKS, PG_MIXER, PG_LOOPS, PG_TRICKS, PG_FX, PG_MUSIC }, nav_play[] = { PG_KEYS, PG_XY, PG_SOUND, PG_DRUMS, PG_SAMPLE, PG_SEQ, PG_PUNCH }, nav_set[] = { PG_OUT, PG_PREFS, PG_GRID, PG_CLOCK, PG_MIDI, PG_FM1, PG_HELP }, nav_misc[] = { PG_DECKS, PG_MIXER, PG_DRUMS, PG_VIS, PG_APPS, PG_POWER };
static void let_go(void) { rel_fire(0); if (U.act) U.act = DEAD; }
void go(int p) { let_go(); if (p == PG_HOME && U.page != PG_HOME) U.back = U.page; if (U.page == PG_CHOP && p != PG_CHOP) eng_cmd(C_AUDITION, 0, 0, 0); U.page = p; U.modal = NULL; }
void open_modal(void (*fn)(void)) { let_go(); U.modal = fn; mgen++; }
void lay(int var) { U.key = (u32)U.page | (u32)var << 5; if (U.draw && cc->key != U.key) { cc->key = U.key; memset(cc->h, 0, sizeof cc->h); g_clear(U.s, BG); U.npx += 76800; } }
static void header(void) { // 14 px status line: both decks, or a message
  if (toast_bar(14)) { for (int i = 0; i < 4; i++) fresh(0, 0, 1, 1, 0); return; }
  for (int d = 0; d < 2; d++) { const deck_view *v = &U.v.d[d]; const track_t *t = loader_track(d); char b[12]; int x = d * 160 + 1; b[0] = 0; i32 left = v->loaded ? (i32)((double)t->frames - v->pos) / SR : 0; if (v->loaded) sx_time(b, left); int lv = (int)(mx_clamp(v->level, 0, 1) * 154);
    if (fresh(x, 12, 158, 1, hi(3, (u32)lv))) { g_rect(U.s, x, 12, 158, 1, BG); g_rect(U.s, x, 12, lv, 1, DCOL(d)); }
    if (fresh(x, 0, 158, 12, hs(hs(hi(3, v->playing + 2u * v->loaded), v->loaded ? t->title : ""), b))) { g_rect(U.s, x, 0, 158, 12, BG); g_rect(U.s, x, 1, 11, 10, v->loaded ? DCOL(d) : PAN2); g_text(U.s, x + 3, 2, d ? "B" : "A", BG, 1); int w = g_textw(b, 1); if (v->playing) ic(IC_PLAY, x + 151 - w - 7, 6, DCOL(d), BG); g_text(U.s, x + 153 - w, 2, b, TXT, 1); tfit(x + 16, 2, 153 - 30 - w, v->loaded ? t->title : "no track", v->loaded ? TXT : SOFT, 0); } } }
static void nav(void) {
  const u8 *l = U.page <= PG_MUSIC ? nav_dj : U.page <= PG_PUNCH || U.page == PG_CHOP ? nav_play : (U.page >= PG_OUT && U.page <= PG_HELP) || U.page == PG_FM1 ? nav_set : nav_misc; int n = l == nav_play || l == nav_set ? 7 : 6, w = 276 / n;
  if (btni(1, 212, 42, 28, IC_HOME, NULL, WHT, 0) & EV_TAP) go(PG_HOME);
  for (int i = 0; i < n; i++) if (btn(45 + i * w, 212, w - 1, 28, page_name[l[i]], NULL, WHT, U.page == l[i] || (U.page == PG_CHOP && l[i] == PG_SAMPLE) ? ON : 0) & EV_TAP) { go(l[i]); return; } }
static void frame(void) { U.wi = 0; U.seen = false;
  if (U.modal) { U.key = 31u | (mgen & 127) << 5 | 1u << 13; if (U.draw && cc->key != U.key) { cc->key = U.key; memset(cc->h, 0, sizeof cc->h); u16 *p = U.s->px; for (int i = U.s->w * U.s->h; i--; p++) *p = (u16)(*p >> 2 & 0x39E7); U.npx += 76800; } U.modal(); return; }
  int p = U.page; page_fn[p](); if (U.page != p || U.modal) return; if (p != PG_DECKS && p != PG_HOME) header(); if (p != PG_HOME) nav(); }
static void ask_modal(void) { if (fresh(40, 62, 240, 116, 1)) { rr(40, 62, 240, 116, PAN2, PAN); rr(42, 64, 236, 112, BG, PAN2); g_textc(U.s, 160, 80, q.l1, TXT, 1); g_textc(U.s, 160, 96, q.l2, DIM, 1); }
  if (btn(52, 124, 104, 42, "CANCEL", NULL, WHT, 0) & EV_TAP) { open_modal(NULL); return; } if (btn(164, 124, 104, 42, q.yes, NULL, RED, ON) & EV_TAP) { open_modal(NULL); q.fn(q.arg); } }
void ask(const char *a, const char *b, const char *yes, void (*fn)(int), int arg) { sx_copy(q.l1, a, 38); sx_copy(q.l2, b, 38); sx_copy(q.yes, yes, sizeof q.yes); q.fn = fn; q.arg = arg; open_modal(ask_modal); }
bool fresh(int x, int y, int w, int h, u32 hash) { if (!U.draw) return false; int i = U.wi++; if (i >= 190) i = 189; hash = hi(hi(hash, (u32)(x | y << 10)), (u32)(w | h << 10)) | 1; if (cc->h[i] == hash) return false; cc->h[i] = hash; U.npx += (u32)(w * h); U.nw++; return true; }

// ---- start menu
void home_page(void) { lay(0);
  static const struct { const char *t; u8 icon, page; } T[8] = { { "DJ", IC_DISC, PG_DECKS }, { "SYNTH", IC_KEYS, PG_KEYS }, { "PADS", IC_PADS, PG_SAMPLE }, { "SEQUENCE", IC_SEQ, PG_SEQ }, { "VISUALS", IC_EYE, PG_VIS }, { "APPS", IC_GAME, PG_APPS }, { "SETTINGS", IC_GEAR, PG_OUT }, { "POWER", IC_POWER, PG_POWER } };
  static int bat = -1; static u64 at; if (U.us >= at) { bat = hal_battery(); at = U.us + 5000000; } char b[40], *e = b; int pc = bat >= 1000 ? bat - 1000 : bat;
  bool msg = toast_bar(22); if (msg) { fresh(0, 0, 1, 1, 0); fresh(0, 0, 1, 1, 0); } else lab(8, 4, 200, 16, "DJ3", TXT, -1, 2);
  if (bat >= 0) { e = sx_int(e, pc); e = sx_cat(e, "%"); if (bat >= 1000) sx_cat(e, " charging"); } else sx_cat(e, "battery ?");
  if (!msg && fresh(210, 4, 104, 16, hs(hi(2, (u32)bat), b))) { g_rect(U.s, 210, 4, 104, 16, BG); g_text(U.s, 284 - g_textw(b, 1), 8, b, DIM, 1); g_frame(U.s, 290, 7, 20, 10, DIM); g_rect(U.s, 310, 10, 2, 4, DIM); g_rect(U.s, 292, 9, mx_iclamp(pc, 0, 100) * 16 / 100, 6, pc >= 0 && pc < 15 ? RED : TXT); }
  for (int i = 0; i < 8; i++) { int x = 4 + i % 4 * 79, y = 26 + i / 4 * 88; if (btni(x, y, 75, 84, T[i].icon, T[i].t, WHT, 0) & EV_TAP) { go(T[i].page); return; } }
  for (int d = 0; d < 2; d++) { const deck_view *v = &U.v.d[d]; int x = 4 + d * 158; const char *t = v->loaded ? loader_track(d)->title : "no track"; char c[12]; c[0] = 0; if (v->loaded) sx_fix(c, v->bpm, 1);
    if (hit(x, 204, 154, 32) & EV_TAP) { go(PG_DECKS); return; } if (fresh(x, 204, 154, 32, hs(hs(hi(4, v->playing + 2u * (U.press && U.inside)), t), c))) { rr(x, 204, 154, 32, U.press ? PAN2 : PAN, BG); g_rect(U.s, x + 6, 209, 11, 11, DCOL(d)); g_text(U.s, x + 9, 211, d ? "B" : "A", BG, 1); tfit(x + 23, 211, 126, t, v->loaded ? TXT : SOFT, 0); g_text(U.s, x + 23, 223, v->playing ? "playing" : v->loaded ? "stopped" : "tap to open", DIM, 1); g_text(U.s, x + 148 - g_textw(c, 1), 223, c, TXT, 1); } } }

// ---- buttons, circle pad, tilt
static void deck_key(int d, int k, int slot, bool shift) { // k: 0 up 1 right 2 down 3 left. The same place does the same thing on both decks
  const deck_view *v = &U.v.d[d];
  if (!shift) switch (k) { case 0: eng_cmd(C_SYNC, d, 2, 0); break; case 1: eng_cmd(C_LOOP_BEATS, d, 0, v->looping ? 0 : 4); break; case 2: play_key(d); break; default: rel_set(slot, C_CUE, d, 0, 0); eng_cmd(C_CUE, d, 1, 0); }
  else switch (k) { case 0: eng_cmd(C_HOTCUE, d, 0, 0); break; case 2: rel_set(slot, C_ROLL, d, 0, 0); eng_cmd(C_ROLL, d, 0, 0.5f); break; default: rel_set(slot, C_BEND, d, 0, 0); eng_cmd(C_BEND, d, 0, k == 1 ? 0.03f : -0.03f); } }
void tap_tempo(void) { static u64 t[2]; static int n; u64 dt = U.us - t[1]; if (dt > 2000000) { n = 0; t[0] = U.us; } t[1] = U.us; if (n++ >= 2 && U.v.master < 2) toast(U.v.master ? "Deck B" : "Deck A", " leads the tempo. Clock page: OWN"); else if (n > 2) { f32 per = (f32)(u32)(U.us - t[0]) / (f32)(n - 1); eng_cmd(C_TEMPO, 0, 0, mx_clamp(60e6f / per, 40, 250)); } else toast("keep tapping in time", NULL); if (n > 16) { n = 1; t[0] = U.us; } }
static void keys(void) { static const u16 K[2][4] = { { K_UP, K_RIGHT, K_DOWN, K_LEFT }, { K_X, K_A, K_B, K_Y } }; u32 h = U.in.held, dn = U.kd; bool sh[2] = { (h & K_L) != 0, (h & K_R) != 0 };
  for (int i = 0; i < 16; i++) if (!(h >> i & 1)) rel_fire(1 + i);
  if (dn & K_START) go(U.page == PG_HOME ? U.back : PG_HOME);
  if (dn & K_SELECT) { if (sh[0] || sh[1]) { eng_cmd(C_TAP, !sh[0], 0, 0); cues_dirty(!sh[0]); } else tap_tempo(); }
  bool list = U.page == PG_MUSIC || U.page == PG_VIS || U.page == PG_APPS; // there the pads move through the list, and L / R + pad still works the deck
  for (int d = 0; d < 2; d++) for (int k = 0; k < 4; k++) if (dn & K[d][k]) { int slot = 1 + __builtin_ctz(K[d][k]); if (!list) deck_key(d, k, slot, sh[d]); else if (sh[d]) deck_key(d, k, slot, false); }
  for (int d = 0; d < 2; d++) if (dn & (d ? K_ZR : K_ZL)) { int slot = d ? 16 : 15; if (sh[d]) { rel_set(slot, C_CENSOR, d, 0, 0); eng_cmd(C_CENSOR, d, 1, 0); } else if (!U.v.fx_on[d]) { rel_set(slot, C_FX_ON, d, 0, 0); eng_cmd(C_FX_ON, d, 1, 0); } } }
static f32 bend(int c) { f32 x = (f32)c * (1 / 150.0f); x = mx_clamp(x, -1, 1); return x < 0 ? -x * x : x * x; }
static void circle(void) { static int axis, who; static f32 base[2], last, held; int cx = U.in.cx, cy = U.in.cy, ax = cx < 0 ? -cx : cx, ay = cy < 0 ? -cy : cy; bool l = U.in.held & K_L, r = U.in.held & K_R;
  if (!axis) { if (ax < 30 && ay < 30) return; axis = ax > ay ? 1 : 2; who = l && !r ? 1 : r && !l ? 2 : 3; last = 9; held = 0; for (int d = 0; d < 2; d++) base[d] = pget(d, P_FILTER); if (axis == 1 && who < 3) grab(who - 1, 2, true); } // one direction at a time, until the pad is back in the middle
  bool end = ax < 22 && ay < 22; f32 x = end ? 0 : bend(cx), y = end ? 0 : bend(cy);
  if (axis == 1 && who == 3) { held += U.dt; // the thumb brushes the pad on its way to the D-pad: the first 0.15 s do not count, and a crossfader left close to the middle goes back to it
    f32 v = pget(CH_MASTER, P_XFADE); if (end) { if (held > 0.15f && v != 0.5f && v > 0.44f && v < 0.56f) pset(CH_MASTER, P_XFADE, 0.5f); } else if (x != 0 && held > 0.15f) pset(CH_MASTER, P_XFADE, mx_clamp(pget(CH_MASTER, P_XFADE) + x * U.dt * 1.8f, 0, 1)); }
  else if (axis == 1) { if (x != last && !(holds[who - 1] & 1)) eng_cmd(C_SCRATCH, who - 1, 0, x * 3); if (end) grab(who - 1, 2, false); }
  else if (y != last) for (int d = 0; d < 2; d++) if (who >> d & 1) pset(d, P_FILTER, mx_clamp(base[d] + y * 0.5f, 0, 1));
  last = axis == 2 ? y : x; if (end) axis = 0; }
static void tilt(void) { static int on; static f32 zero, f, sent; if (!G.tilt || !(U.in.ax | U.in.ay | U.in.az)) { if (on) { for (int d = 0; d < 2; d++) if (on >> d & 1) pset(d, P_FILTER, 0.5f); on = 0; } return; }
  f32 a = (f32)U.in.ax * (1 / 512.0f); if (on != G.tilt) { for (int d = 0; d < 2; d++) if ((on & ~G.tilt) >> d & 1) pset(d, P_FILTER, 0.5f); on = G.tilt; zero = a; f = 0; sent = 0.5f; } f += (a - zero - f) * 0.2f; f32 t = f > 0.08f ? f - 0.08f : f < -0.08f ? f + 0.08f : 0, v = mx_clamp(0.5f + t * 0.8f, 0, 1), e = v - sent; if (e > 0.004f || e < -0.004f) { sent = v; for (int d = 0; d < 2; d++) if (on >> d & 1) pset(d, P_FILTER, v); } }

// ---- touch
int hit(int x, int y, int w, int h) { u32 id = (U.key << 18 | (u32)y << 9 | (u32)x) + 1; static u32 tap_id; static u64 tap_at;
  if (w < 28 || h < 28) U.tiny++;
  if (U.draw) { U.press = U.act == id && U.inside; return 0; }
  if (U.td && !U.act && U.x >= x && U.x < x + w && U.y >= y && U.y < y + h) { U.act = id; U.seen = U.inside = true; U.moved = U.longp = false; U.dbl = tap_id == id && U.us - tap_at < 400000; tap_id = 0; return EV_DOWN | EV_ON; }
  if (U.act != id || U.seen) return 0;
  U.seen = true; U.inside = U.x >= x - 6 && U.x < x + w + 6 && U.y >= y - 6 && U.y < y + h + 6;
  if (U.tu) { int e = EV_OFF | (U.inside ? EV_TAP : 0); rel_fire(0); U.act = 0; if (!U.moved && !U.longp) { tap_id = id; tap_at = U.us; } return e; }
  int e = EV_ON, dx = U.x - U.x0, dy = U.y - U.y0; if (!U.moved && dx * dx + dy * dy > 20) { U.moved = true; U.mx = U.x; U.my = U.y; }
  if (U.moved && (U.x != U.px || U.y != U.py)) e |= EV_MOVE; if (!U.longp && !U.moved && U.us - U.t0 > 500000) { U.longp = true; e |= EV_HOLD; } return e; }
static void start(void) { started = true; for (int d = 0; d < 2; d++) { eng_cmd(C_QUANT, d, G.quant, 0); eng_cmd(C_KEYLOCK, d, G.keylock, 0); gen[d] = loader_track(d)->generation; } eng_cmd(C_OUTMODE, 0, G.outmode, 0); if (G.outmode) { static const char *const M[OUT_COUNT] = { "", "Split cue", "Sync pulse", "MIDI" }; toast("Output as last time: ", M[G.outmode]); } eng_cmd(C_PARAM, CH_MASTER, P_XCURVE, G.curve); for (int i = 0; i < 4; i++) if (G.midi[i]) eng_cmd(C_MIDI, i, G.midi[i], 0); }
void ui_input(const input_t *in) { static u32 prev; static u64 rep; static int lost; static bool was;
  U.dt = U.us && in->us > U.us ? mx_clamp((f32)(u32)(in->us - U.us) * 1e-6f, 0.004f, 0.1f) : 1 / 60.0f; U.us = in->us; U.in = *in; eng_read(&U.v); if (!started) start(); U.draw = false;
  for (int i = 0; i < 8; i++) if (echo[i].ttl) echo[i].ttl--;
  static u32 hot[2][8], told[2]; static u64 calm[2]; static u8 ld[2];
  for (int d = 0; d < 2; d++) { const track_t *t = loader_track(d); const deck_view *v = &U.v.d[d]; u32 g = t->generation;
    if (g != gen[d]) { gen[d] = g; save_at[d] = 0; calm[d] = U.us + 400000; eng_cmd(C_KEYSHIFT, d, 0, 0); eng_cmd(C_KEYLOCK, d, G.keylock, 0); eng_cmd(C_QUANT, d, G.quant, 0); }
    if (v->loaded && !ld[d]) calm[d] = U.us + 400000; ld[d] = v->loaded; bool same = !memcmp(hot[d], v->hot, sizeof hot[d]); memcpy(hot[d], v->hot, sizeof hot[d]);
    if (!same && v->loaded && U.us > calm[d]) cues_dirty(d); else if (save_at[d] && U.us > save_at[d]) cues_flush(d); // changed hot cues go to the SD card, those that came with the track do not
    if (told[d] != g && t->error[0] && (t->state == TRK_ERROR || t->state == TRK_READY)) { told[d] = g; toast(d ? "B: " : "A: ", t->error); } }
  U.kd = U.kr = in->held & ~prev; U.kheld = in->held; if (U.kd) rep = U.us + 350000; else if (in->held && U.us > rep) { U.kr = in->held; rep = U.us + 55000; } prev = in->held;
  bool t = in->touch; if (t) lost = 0; else if (was && !lost++) t = true; // a resistive screen drops single samples: wait one frame before believing a release
  U.td = t && !was; U.tu = !t && was; was = t; U.px = U.x; U.py = U.y; if (in->touch) { U.x = mx_iclamp(in->tx, 0, 319); U.y = mx_iclamp(in->ty, 0, 239); } if (U.td) { U.x0 = U.px = U.x; U.y0 = U.py = U.y; U.t0 = U.us; if (U.act) let_go(); U.act = 0; }
  watch(); prep_watch(); keys(); circle(); tilt(); ui_vis_tick(); frame();
  if (U.act && (U.tu || (!U.seen && U.act != DEAD))) let_go(); if (U.tu) U.act = 0; // its widget has gone: end what it was holding
  if (cfg_at && U.us >= cfg_at) { cfg_at = 0; hal_mkdir("sdmc:/3ds"); hal_mkdir("sdmc:/3ds/dj3"); int fd = hal_open(CFG_PATH, 1); if (fd >= 0) { hal_write(fd, 0, &cfg, sizeof cfg); hal_close(fd); } } }
void ui_draw(surf_t *s) { cc = NULL; for (int i = 0; i < 2; i++) if (cache[i].px == s->px) { cc = &cache[i]; last_c = i; } if (!cc) { last_c ^= 1; cc = &cache[last_c]; cc->px = s->px; cc->key = DEAD; }
  U.draw = true; U.s = s; U.npx = U.nw = 0; frame(); for (int i = U.wi; i < cc->used; i++) cc->h[i] = 0; cc->used = U.wi < 190 ? U.wi : 190; U.draw = false; }
void ui_init(void) { cfg_t c = cfg; int fd = hal_open(CFG_PATH, 0); if (fd >= 0) { if (hal_read(fd, 0, &c, sizeof c) >= (i32)offsetof(cfg_t, fm_ch) && c.magic == cfg.magic) { cfg = c; if (cfg.outmode >= OUT_COUNT) cfg.outmode = 0; if (cfg.range > 3) cfg.range = 0; if (cfg.vauto > 3) cfg.vauto = 0; cfg.tilt &= 3; cfg.curve = cfg.curve >= 0 && cfg.curve <= 1 ? cfg.curve : 0; cfg.depth = cfg.depth >= 0 && cfg.depth <= 1 ? cfg.depth : 1;
      u8 *b[] = { &cfg.quant, &cfg.keylock, &cfg.jump, &cfg.jog, &cfg.shuffle, &cfg.favonly, &cfg.vel }; for (int i = 0; i < 7; i++) *b[i] = *b[i] != 0; cfg.latch = 0; if (cfg.viz < 0 || cfg.viz >= viz_total()) cfg.viz = 0; for (int i = 0; i < 4; i++) { int c = cfg.midi[i] & 31; cfg.midi[i] = c && c <= 16 ? cfg.midi[i] & 63 : 0; }
      if (cfg.fm_ch < 1 || cfg.fm_ch > 16) cfg.fm_ch = 1; if (cfg.fm_fx < 1 || cfg.fm_fx > 16) cfg.fm_fx = 2; cfg.fm_old = cfg.fm_old != 0; cfg.fm_prog &= 127; cfg.fm_on &= 63; for (int i = 0; i < 18; i++) if (cfg.fm_val[i / 3][i % 3] > fm_max(i / 3, i % 3)) cfg.fm_val[i / 3][i % 3] = 0;
      if (cfg.fm_tone[0] > 31) cfg.fm_tone[0] = 0; if (cfg.fm_tone[1] > 7) cfg.fm_tone[1] = 0; if (cfg.fm_tone[2] > 99) cfg.fm_tone[2] = 0; cfg.fm_play[0] &= 127; cfg.fm_play[1] &= 127; } hal_close(fd); }
  cache[0].px = cache[1].px = NULL; U.back = PG_DECKS; ui_dj_init(); ui_list_init(); ui_apps_init(); }
void ui_exit(void) { want_exit = true; }
bool ui_wants_exit(void) { return want_exit; }
f32 ui_depth(void) { return G.depth; }
