// Life cycle: start, HOME button, lid, exit, starting other titles. One session at a time, always under the lock (docs/facts-app.md section 6).
#include "rt.h"
#define ME 0x300u
extern const u32 prm_services, prm_flags;
volatile bool apt_busy; static u32 lock, ev[2], woke; static const char *port; static u8 param[0x1000] __attribute__((aligned(8))); static thread_t th; static u8 stack[8192] __attribute__((aligned(8)));
static volatile bool quit, active, home, do_sleep, sleeping, closing, refused;
static i32 apt(u32 header, const u32 *w, u32 n, u32 *rep) {
  static const char *const names[] = { "APT:S", "APT:A", "APT:U" }; u32 h = 0; i32 r = -1; if (lock) svc_wait(lock, 0, FOREVER);
  if (port) r = srv_get(&h, port); else for (int i = 0; i < 3 && r < 0; i++) if ((r = srv_get(&h, names[i])) >= 0) port = names[i];
  if (r >= 0) { r = ipc_call(h, header, w, n, rep); svc_close(h); }
  if (lock) svc_release_mutex(lock); return r; }
#define APT0(h, rep) ({ _Static_assert(IPC_WORDS(h) == 0, "words"); apt(h, NULL, 0, rep); })
#define APT(h, rep, ...) ({ const u32 w_[] = { __VA_ARGS__ }; _Static_assert(sizeof w_ / 4 == IPC_WORDS(h), "words"); apt(h, w_, sizeof w_ / 4, rep); })
static void receive_into(void *p, u32 n) { u32 *cb = (u32 *)(tls() + 0x80); cb[0x40] = D_STATIC(n, 0); cb[0x41] = P(p); }
static void utility(u32 id, const void *in, u32 n) { u8 out[4]; receive_into(out, 1); APT(0x004B00C2, NULL, id, n, 1, D_STATIC(n, 1), P(in)); }
static void sleep_if_closed(void) { u32 z = 0; utility(4, &z, 1); }
static void unlock(u32 t) { utility(7, &t, 4); }
bool apt_homebrew(void) { return prm_services != 0; }
bool apt_is_n3ds(void) { u32 rep[16]; return APT0(0x01020000, rep) >= 0 && (rep[2] & 0xFF); }
i32 apt_cpu_limit(u32 percent) { return APT(0x004F0080, NULL, 1, percent); }
static u32 menu_id(void) { u32 rep[16]; return APT(0x00050040, rep, 0xFFFFFFFFu) >= 0 ? rep[4] : 0; }
static bool registered(u32 id) { u32 rep[16]; return id && APT(0x00090040, rep, id) >= 0 && (rep[2] & 0xFF); }
bool apt_menu_there(void) { return registered(menu_id()); }

static void signals(void *arg) { (void)arg; u32 rep[16];
  while (!quit) {
    if (svc_wait(ev[0], 0, FOREVER) < 0) { svc_sleep(MS(10)); continue; } if (quit) break; svc_clear_event(ev[0]);
    if (APT(0x000B0040, rep, ME) < 0) continue;
    switch (rep[2]) {
      case 1: case 2: case 8: if (active) home = true; break;                                     // HOME, power button
      case 3: { bool no = closing || (active && apt_busy); if (no && !closing) refused = true; APT(0x003E0080, NULL, ME, no ? 0 : 1); break; } // may we sleep?
      case 4: if (active) do_sleep = false; break;
      case 5: if (active) do_sleep = true; else APT(0x003F0040, NULL, ME); break;
      case 6: if (active) { if (sleeping) svc_signal_event(woke); else do_sleep = false; } break;
      case 7: case 11: closing = true; break;
      case 10: APT(0x00420080, NULL, 0, 0x40); break; } } }

static bool take(u32 *cmd, i64 wait) { // one parameter out of the mail box; false = none
  u32 rep[16], h; svc_wait(ev[1], 0, wait); svc_clear_event(ev[1]); receive_into(param, sizeof param);
  if (APT(0x000E0080, rep, ME, sizeof param) < 0) return false;                                    // glance first: an empty box is no error
  receive_into(param, sizeof param); if (APT(0x000D0080, rep, ME, sizeof param) < 0) return false;
  *cmd = rep[3]; h = rep[6]; if (h) svc_close(h); return true; }
static u32 wait_wake(bool first) {
  u32 cmd = 0; APT(0x00430040, NULL, ME); active = false; if (!first) sleep_if_closed();
  for (int idle = 0;;) { if (take(&cmd, MS(100))) { if (cmd == 1 || (cmd >= 10 && cmd <= 15) || cmd == 17) break; } else if (closing && ++idle > 30) { cmd = 12; break; } }
  active = true; if (cmd == 10 || cmd == 12) closing = true;                                          // 12: closed from the HOME menu, the screen is not given back
  if (cmd != 12 && !(first && cmd == 1)) { CALL(gsp_handle, 0x00160042, NULL, 0, 0, CUR_PROCESS); CALL0(gsp_handle, 0x001A0000, NULL); }
  if (cmd != 15) { unlock(0x10); sleep_if_closed(); } else { const u32 t[2] = { 1, 1 }; home = true; utility(5, t, 8); }
  if (!first && cmd != 15) { unlock(1); sleep_if_closed(); }
  return cmd; }
i32 apt_init(void) {
  u32 rep[16]; i32 r = APT(0x00010040, rep, 0); if (r < 0) return r; lock = rep[5];
  r = APT(0x00020080, rep, ME, 0); if (r < 0) return r; ev[0] = rep[3]; ev[1] = rep[4];
  if ((r = svc_create_event(&woke, 0)) < 0) return r; r = thread_start(&th, signals, stack, sizeof stack, 0x19, -2); if (r < 0) return r;
  r = APT(0x00030040, NULL, 0); if (r < 0) return r;
  wait_wake(true); return 0; }

static void go_home(void) {
  u32 menu = menu_id(), rep[16], c[8], cmd; if (!registered(menu)) { unlock(1); sleep_if_closed(); return; }  // no HOME menu to go to
  bool was = apt_busy; apt_busy = true; APT0(0x002B0000, NULL); snd_pause(true);
  CALL0(gsp_handle, 0x00190000, NULL); CALL0(gsp_handle, 0x00180000, rep);
  static const u8 bpp[8] = { 4, 3, 2, 2, 2, 2, 2, 2 }; u32 tf = rep[4], bf = rep[8], tb = bpp[tf & 7], bb = bpp[bf & 7]; bool is3d = tf & 0x20;
  c[1] = is3d; c[2] = bb * 0x14000; c[3] = c[2] + (is3d ? tb * 0x19000 : 0); c[4] = tf & 7; c[5] = c[6] = 0; c[7] = bf & 7; c[0] = tb * 0x7000 + tb * 0x19000 + c[3];
  for (int i = 0; i < 300; i++) { if (APT(0x000C0104, NULL, ME, menu, 16, 0x20, 0, 0, D_STATIC(0x20, 0), P(c)) >= 0) break; svc_sleep(MS(10)); }
  for (int i = 0; i < 300; i++) if (take(&cmd, MS(10)) && cmd == 3) break;
  APT(0x00400042, NULL, 0x20, D_STATIC(0x20, 0), P(c)); CALL0(gsp_handle, 0x00170000, NULL);
  u32 z = 0; APT(0x002C0044, NULL, 0, 0, 0, D_STATIC(0, 0), P(&z)); active = false;
  wait_wake(false); apt_busy = was; ptm_speed(); snd_pause(false); if (!closing) gsp_black(0); }
bool apt_step(void) {
  if (closing) return false;
  if (do_sleep) { sleeping = true; do_sleep = false; snd_pause(true); svc_clear_event(woke); APT(0x003F0040, NULL, ME); while (svc_wait(woke, 0, MS(1000)) != 0 && !closing) { } sleeping = false; gsp_black(0); ptm_speed(); snd_pause(false); }
  if (refused && !apt_busy) { refused = false; sleep_if_closed(); }                                 // the lid was closed while music played, now it has ended
  if (home) { home = false; go_home(); }
  return !closing; }
void apt_leave(int kind, u64 title) {
  static u32 zero[0x300 / 4]; bool there = apt_menu_there(), chain = apt_homebrew() && (prm_flags & 4);
  if (!closing && there && (kind == EXIT_JUMP || (kind == EXIT_BACK && chain))) {
    u32 tl = 0, th_ = 0, media = 0, fl = 2; if (kind == EXIT_JUMP) { tl = (u32)title; th_ = (u32)(title >> 32) & 0xFFFFFF; media = (u32)(title >> 56); fl = 0; }
    APT(0x00310100, NULL, fl, tl, th_, media); APT(0x00320084, NULL, 0x300, 0x20, D_STATIC(0x300, 0), P(zero), D_STATIC(0x20, 2), P(zero)); }
  else if (closing || !apt_homebrew()) { u32 z = 0; APT(0x00220040, NULL, 1); APT(0x00270044, NULL, 0, 0, 0, D_STATIC(0, 0), P(&z)); }
  else APT(0x00040040, NULL, ME);                                                                  // no HOME menu, or a loader that waits for us to end
  svc_exit_process(); }
