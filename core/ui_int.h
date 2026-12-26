// Private to ui*.c. Immediate mode: every page is ONE function, run twice per frame. In the input pass its widgets return touch events and
// the page turns them into eng_cmd; in the draw pass each widget hashes what it shows and repaints only when the hash changed (per frame buffer).
#pragma once
#include "dj.h"
#pragma GCC diagnostic ignored "-Wmisleading-indentation" // several short statements per line are this project's style
#define BG RGB(8,8,12)
#define PAN RGB(32,36,44)
#define PAN2 RGB(56,60,72)
#define LINE RGB(80,88,100)
#define TXT RGB(232,236,240)
#define DIM RGB(144,152,164)
#define FAINT RGB(88,96,108)
#define SOFT RGB(120,130,144) // text of buttons that have nothing to act on (WEAK): still readable on the console
#define ORA RGB(255,140,24)
#define CYA RGB(32,200,240)
#define WHT RGB(208,216,224)
#define RED RGB(248,56,48)
#define DCOL(d) ((d) ? CYA : ORA)
enum { PG_HOME, PG_DECKS, PG_MIXER, PG_LOOPS, PG_TRICKS, PG_FX, PG_MUSIC, PG_KEYS, PG_XY, PG_SOUND, PG_DRUMS, PG_SAMPLE, PG_SEQ, PG_PUNCH, PG_VIS, PG_APPS, PG_OUT, PG_PREFS, PG_GRID, PG_CLOCK, PG_MIDI, PG_HELP, PG_POWER, PG_CHOP, PG_FM1, PG_COUNT };
enum { EV_DOWN = 1, EV_MOVE = 2, EV_TAP = 4 /*released inside*/, EV_HOLD = 8 /*once, after half a second*/, EV_OFF = 16 /*released anywhere*/, EV_ON = 32 /*still held*/ };
enum { ON = 1, WEAK = 2, BIG = 4, TINT = 8 /*accent coloured text while off*/ };
enum { IC_PLAY = 1, IC_PAUSE, IC_HOME, IC_DISC, IC_KEYS, IC_PADS, IC_SEQ, IC_EYE, IC_GAME, IC_GEAR, IC_POWER, IC_STAR, IC_REC };
typedef struct { // saved to SD
  u32 magic; u8 quant, keylock, jump, jog, range, tilt, outmode, vauto, shuffle, favonly, vel, latch, midi[4]; f32 curve, depth; i32 viz; u8 fav[32];
  u8 fm_ch, fm_fx, fm_old, fm_prog, fm_on, fm_val[6][3], fm_tone[3], fm_play[2]; // outside synth M-VAVE FM-1. New fields only at the end: older files are shorter and leave them as they are
} cfg_t;
typedef struct {
  surf_t *s; bool draw; eng_view v; input_t in; cfg_t *g;
  int page, back, var; u32 key; void (*modal)(void);
  u32 act; bool inside, moved, longp, seen, dbl, press; int x, y, x0, y0, mx, my, px, py; f32 val0, dt; u64 us, t0; // one touch. dbl: second tap on the same widget
  bool td, tu; u32 kd, kr, kheld;             // touch down/up this frame; keys newly down, with repeat, held
  int wi; u16 ink; int part, sel_pad; u32 npx, nw, tiny;  // ink: text colour chosen by the last btn(); npx, nw: pixels and widgets repainted, tiny: touch areas below 28x28, for the test
} ui_t;
extern ui_t U;
#define G (*U.g)
// core
void prep_watch(void); void go(int page); void lay(int variant); void open_modal(void (*fn)(void)); void ask(const char *l1, const char *l2, const char *yes, void (*fn)(int), int arg); void toast(const char *a, const char *b);
bool toast_bar(int h); // status strip of height h at the top: shows the message (true) or an empty strip (false)
void play_key(int d); bool speed_held(int d); void auto_dj(void); void rec_key(void); // PLAY; true and a message while SYNC holds the tempo; AUTO DJ and RECORD on or off
void cues_dirty(int d); void cues_flush(int d); // hot cues or grid changed: write the cue file soon / now
void tap_tempo(void); void set_master(int a); extern int clock_mode; // clock_mode: last C_MASTER, -1 automatic
int fm_max(int e, int k); // highest value of setting k of effect e of the FM-1
void rel_set(int slot, int op, int a, int b, f32 f); void rel_fire(int slot);   // command to send when the touch (slot 0) or button (1 + bit) ends
f32 pget(int ch, int p); void pset(int ch, int p, f32 v); void cfg_dirty(void);
void grab(int d, int who /*1 finger, 2 circle pad*/, bool on); // platter held: C_TOUCH goes out for the first and after the last of the two
// widgets: input pass returns events (0 in the draw pass)
int hit(int x, int y, int w, int h); bool fresh(int x, int y, int w, int h, u32 hash);          // fresh: draw pass and it must be repainted
int btn(int x, int y, int w, int h, const char *t, const char *sub, u16 col, int st);
int btni(int x, int y, int w, int h, int icon, const char *t, u16 col, int st);
void ic(int kind, int x, int y, u16 c, u16 bg); void rr(int x, int y, int w, int h, u16 c, u16 bg);
void lab(int x, int y, int w, int h, const char *t, u16 c, int align /*-1 0 1*/, int size);     // plain text, repainted when it changes
void tb(int x, int y, const char *t, u16 c); int tbw(const char *t); void tfit(int x, int y, int w, const char *t, u16 c, bool bold);
bool slide(int x, int y, int w, int h, f32 *v, f32 range_px, bool vert, f32 def);
void knob(int x, int y, int w, int h, const char *t, int ch, int p, u16 col, f32 def);
void vfade(int x, int y, int w, int h, const char *t, int ch, int p, u16 col, f32 def); void meter(int x, int y, int w, int h, f32 v, u16 col);
bool hfade(int x, int y, int w, int h, const char *t, const char *val, f32 *v, u16 col, f32 def); void phfade(int x, int y, int w, int h, const char *t, int ch, int p, u16 col, f32 def);
int  xypad(int x, int y, int w, int h, f32 *fx, f32 *fy, u16 col, const char *lx, const char *ly);
typedef struct { int n, top, sel, gap; f32 acc, vel; } list_t; // gap: free pixels between rows and scroll bar
int  list_run(list_t *l, int x, int y, int w, int rows, int rh, void (*row)(int i, int x, int y, int w, int h, bool sel)); // tapped row or -1; scroll bar 28 px wide right of w; d-pad moves sel
bool lrow(int x, int y, int w, int h, const char *t, const char *sub, const char *right, u16 col, bool sel); // true: it was repainted
// helpers
static inline u32 hi(u32 h, u32 v) { h = (h ^ v) * 0x9E3779B1u; return h ^ h >> 15; }
static inline u32 hs(u32 h, const char *s) { while (s && *s) h = (h ^ (u8)*s++) * 16777619u; return hi(h, 7); }
static inline u32 hf(u32 h, f32 v) { return hi(h, (u32)(i32)(v * 512)); }
char *sx_cat(char *end, const char *s); char *sx_time(char *d, i32 sec);
void home_page(void); void decks_page(void); void mixer_page(void); void loops_page(void); void tricks_page(void); void fx_page(void); void music_page(void);
void keys_page(void); void xy_page(void); void sound_page(void); void drums_page(void); void sample_page(void); void seq_page(void); void punch_page(void); void chop_page(void);
void vis_page(void); void apps_page(void); void out_page(void); void prefs_page(void); void grid_page(void); void clock_page(void); void midi_page(void); void fm1_page(void); void help_page(void); void power_page(void);
void ui_dj_init(void); void ui_list_init(void); void ui_apps_init(void); void ui_vis_tick(void); void deck_zoom(int d, int x, int y, int w, int h); void ui_exit(void); void latch_clear(void);
f32 ui_depth(void); // 3D depth chosen in the settings, 0..1; multiply with the console's slider
