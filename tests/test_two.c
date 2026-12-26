// Two decks at once, as a user plays them: one runs, the other is loaded, started, paused and started again. Nothing about the first may change, and the second has its right
// level from its first moment.   python tests/run_all.py two
#define main user_main
#include "test_user.c"
#undef main
#undef SD
#define SD "build/sd_two"
#define M "sdmc:/music/House/"
static void tone(const char *p, double hz, double e0, double e1) { // e0 for 12 s, then e1
  FILE *f = fopen(p, "wb"); u32 n = SR * 40, h[11] = { 0x46464952, n * 4 + 36, 0x45564157, 0x20746D66, 16, 1 | 2 << 16, SR, SR * 4, 4 | 16 << 16, 0x61746164, n * 4 }; if (!f) exit(1); fwrite(h, 1, 44, f);
  for (u32 i = 0; i < n; i++) { double t = i / (double)SR; i16 x = (i16)(32700 * (t < 12 ? e0 : e1) * sin(2 * M_PI * hz * t)), q[2] = { x, x }; fwrite(q, 4, 1, f); } fclose(f); }
static void put(int d, const char *p) { loader_request(d, p); fr(3); if (!ready(d)) check(false, p, 0); fr(5); }
static void now(int d) { eng_cmd(C_SYNC, d, 0, 0); eng_cmd(C_QUANT, d, 0, 0); eng_cmd(C_PLAY, d, 1, 0); } // on the beat would mean silence up to the next beat
static double db(double x) { return 20 * log10(x + 1e-9); }
static double run(double sec, int d, f32 *lo, f32 *hi) { // plays; range of the level of deck d, without the first 20 ms; returns the most the limiter took, dB
  f32 g = 1; *lo = 9; *hi = 0; for (int b = 0; b < (int)(sec * SR / BLK); b++) { eng_render(out, BLK); eng_read(&v); if (v.limiter_gain < g) g = v.limiter_gain; if (b >= 3) { f32 x = v.level[d]; if (x < *lo) *lo = x; if (x > *hi) *hi = x; } if (b % 2) { loader_poll(); eng_background(); } } return -db((double)g); }
int main(void) {
#ifdef _WIN32
  system("if exist build\\sd_two rmdir /s /q build\\sd_two");
#else
  if (system("rm -rf build/sd_two")) return 1;
#endif
  setvbuf(stdout, NULL, _IONBF, 0); host_init(SD, NULL); arena_init(malloc(60u << 20), 60u << 20); hal_mkdir("sdmc:/"); hal_mkdir("sdmc:/music"); hal_mkdir("sdmc:/music/House"); app_init(); fr(5);
  tone(SD "/music/House/mid.wav", 440, .45, .45); tone(SD "/music/House/loud.wav", 440, .95, .95); tone(SD "/music/House/late.wav", 440, .1, .95); tone(SD "/music/House/soft.wav", 440, .1, .1); tone(SD "/music/House/bass.wav", 60, .45, .45);
  wav(SD "/music/House/one.wav", &SONG[1], 60, 0); wav(SD "/music/House/two.wav", &SONG[2], 60, 0); f32 lo, hi;

  puts("a deck starts with its right level"); static const char *const T[3] = { "loud", "late", "soft" }; go(PG_DECKS); fr(2); put(0, M "mid.wav"); key(K_DOWN);
  for (int k = 0; k < 3; k++) { char p[64], w[96]; sprintf(p, M "%s.wav", T[k]); loader_eject(1); fr(10); put(1, p); eng_cmd(C_SEEK, 0, 0, 0);
    for (int n = 0; n < 3; n++) { now(1); run(.6, 1, &lo, &hi); sprintf(w, "%s: start %d steady, dB", T[k], n + 1); check(db(hi / lo) < .3, w, db(hi / lo)); eng_cmd(C_PLAY, 1, 0, 0); run(.3, 1, &lo, &hi); } }
  puts("a deck started while its track still loads"); static const double TOP[3] = { .95, .1, .1 }; // the first guess is a usual loud record
  for (int k = 0; k < 3; k++) { char p[64], w[96]; sprintf(p, M "%s.wav", T[k]); loader_eject(1); fr(10); eng_cmd(C_SEEK, 0, 0, 0); loader_request(1, p); for (u64 end = hal_us() + 10000000; hal_us() < end && !(loader_track(1)->blocks_ready && !strcmp(loader_track(1)->path, p));) loader_poll(); now(1); run(.3, 1, &lo, &hi);
    sprintf(w, "%s: not above the wanted level, dB", T[k]); check(db(hi / TOP[k]) < 9.5 && db(hi) < -8, w, db(hi)); f32 was = v.level[1]; double worst = 0; for (int i = 0; i < 50; i++) { run(.1, 1, &lo, &hi); if (i * .1 < 11) { double s = fabs(db(v.level[1] / was)); if (s > worst) worst = s; } was = v.level[1]; } sprintf(w, "%s: then it moves slowly, dB in 0.1 s", T[k]); check(worst < .6, w, worst); ready(1); eng_cmd(C_PLAY, 1, 0, 0); fr(20); }
  puts("bass counts less than what is heard"); put(1, M "bass.wav"); double gm = loader_track(0)->gain * loader_track(0)->even, gb = loader_track(1)->gain * loader_track(1)->even; check(db(gb / gm) > 4 && db(gb / gm) < 6.5, "a bass tone gets more than a 440 Hz tone, dB", db(gb / gm));

  puts("deck A while B is started and paused"); eng_cmd(C_QUANT, 1, 1, 0); eng_cmd(C_PLAY, 0, 0, 0); fr(20); put(0, M "one.wav"); put(1, M "two.wav");
  for (int m = 0; m < 16; m++) { int sa = m & 1, sb = m >> 1 & 1, kl = m >> 2 & 1, swap = m >> 3, a = swap, b = !swap; // the same with the decks changed over
    for (int d = 0; d < 2; d++) { eng_cmd(C_PLAY, d, 0, 0); eng_cmd(C_SEEK, d, 0, SR * 16.f + d * 5000.f); eng_cmd(C_SYNC, d, 0, 0); eng_cmd(C_KEYLOCK, d, kl, 0); pset(d, P_SPEED, 1); } fr(20); eng_cmd(C_PLAY, a, 1, 0); fr(20); eng_cmd(C_SYNC, a, sa, 0); eng_cmd(C_SYNC, b, sb, 0); fr(60);
    eng_view w = v; double worst = 0, lim = 0, gap = 0; f32 sp0 = v.d[a].speed; int moved = 0; for (int i = 0; i < 8; i++) { key(b ? K_B : K_DOWN); double p0 = v.d[a].pos, x; int n = 0; for (int k = 0; k < 40 + 7 * i; k++) { eng_render(out, BLK); n++; eng_read(&v); lim = fmax(lim, -db((double)v.limiter_gain)); worst = fmax(worst, fabs((double)(v.d[a].speed - sp0))); } x = fabs(v.d[a].pos - p0 - n * BLK * (double)sp0); gap = fmax(gap, x); }
    for (int c = 0; c < NCH; c++) for (int p = 0; p < P_COUNT; p++) moved += v.param[c][p] != w.param[c][p] && p != P_SPEED; char t[120]; sprintf(t, "%c plays%s, %c 8 times%s%s", 'A' + a, sa ? " (SYNC)" : "", 'A' + b, sb ? " (SYNC)" : "", kl ? ", key lock" : "");
    check(worst < .002 && gap < 40 && !moved && v.d[a].playing && lim < 1, t, gap); }

  puts("the crossfader and the circle pad"); for (int d = 0; d < 2; d++) { eng_cmd(C_PLAY, d, 0, 0); eng_cmd(C_SYNC, d, 0, 0); } fr(200);
  pset(CH_MASTER, P_XFADE, .5f); for (int i = 0; i < 4; i++) { in.cx = 150; fr(7); in.cx = 0; fr(8); } check(v.param[CH_MASTER][P_XFADE] == .5f, "a brush over the pad leaves the crossfader alone", v.param[CH_MASTER][P_XFADE]);
  in.cx = 150; fr(40); in.cx = 0; fr(5); check(v.param[CH_MASTER][P_XFADE] == 1, "a push moves it", v.param[CH_MASTER][P_XFADE]); in.cx = -75; for (int i = 0; i < 300 && pget(CH_MASTER, P_XFADE) > .54f; i++) fr(1); in.cx = 0; fr(5); check(v.param[CH_MASTER][P_XFADE] == .5f, "let go near the middle: exactly the middle", v.param[CH_MASTER][P_XFADE]);
  quiet(); check(!msg(), "no message", 0); key(K_B); check(!msg() && v.d[1].playing, "PLAY with the crossfader in the middle: no message", 0); key(K_B); fr(20); pset(CH_MASTER, P_XFADE, .1f); fr(5); key(K_B); check(msg() && v.d[1].playing, "PLAY on a deck that is turned down says so", 0); quiet(); key(K_B); check(!msg(), "pause says nothing", 0); fr(20);
  pset(CH_MASTER, P_XFADE, .5f); pset(1, P_VOL, .2f); fr(5); key(K_B); check(msg(), "its own fader down: says so too", 0); pset(1, P_VOL, 1); key(K_B); fr(20);
  check(host_files_open == 0, "files left open", host_files_open); printf("%s: %d checks passed, %d failed\n", fails ? "FAILED" : "all passed", passes, fails); return fails != 0; }
