// Notes and clock for an external synth, sent as a data signal on the right headphone channel. bridge/ turns it back into MIDI.
//
// Line code: biphase-mark, half cell = 2 samples, 8182 bit/s. The level toggles at the start of every cell and once more in the
// middle for a 1. Only intervals matter, so polarity, volume and coupling capacitors do not.
//   byte = sync (3 half cells without a toggle, then 1: impossible inside data) + 8 data bits, low first + even parity
//        = 11 cells = 44 samples = 1.34 ms, 744 bytes per second. Idle = a toggle every half cell (8182 Hz), any length.
// Even parity makes the level flip from byte to byte, so the signal has no DC.
// Clock, start and stop go out on their exact frame: a note byte that would still be on the wire at that moment waits.
// Two bytes are only for the bridge, which keeps them: BAR_MARK half a clock before every bar line while the synth runs, STOPPED once a beat
// while it does not. With them the bridge repairs lost clocks, a lost start or stop, and starts a synth that was plugged in late.
#include "dj.h"

#define HALF 2                 // samples per half cell; the bridge measures it, see BRX_HALF_US in bridge/decode.h
#define FRAME_H 22             // half cells per byte
#define FRAME_N (FRAME_H * HALF)
#define AMP 16384              // half of full scale: enough for the bridge, and little crosstalk into the music
#define QN 256                 // messages; note-ons only use the first half of the room
#define RTN 16
#define PREROLL (SR / 50)      // plain carrier before the first byte so that the bridge can lock
#define STALE (SR / 10)        // a note-on this late is dropped
#define BAR 96                 // clocks
#define REPEAT (SR / 25)       // a note off is repeated at least about this much later, so that one crackle in the plug cannot hit both
#define BAR_MARK 0xFD
#define STOPPED 0xF9
#define CTLN 40                // waiting controller values
#define CTL_GAP (SR / 80)      // at least this long from one controller message to the next: notes find the line free most of the time

typedef struct { u32 t; u8 b[3]; } msg_t;
typedef struct { u32 t; u8 b; } rt_t;
typedef struct { u8 b[6], n, left; u32 at, ord; } ctl_t; // left: how often it still has to be sent, 0 = free
enum { T_STOP, T_WAIT /*for the bar line*/, T_ARMED /*start byte is scheduled*/, T_RUN };

static struct {
  u32 now;                                 // frame number of the block start
  int active;                              // > 0 while midi_render is being called, that is in mode OUT_MIDI
  u8 route[NPART];                         // 0 off, 1..16, +32
  u32 held[NPART][4];                      // sounding notes
  u32 again[3][16][4]; u16 again_ch[3];    // per MIDI channel: notes whose off is sent once more when the line is free. 2 = new, 1 = waiting, 0 = due
  msg_t q[QN]; u32 qr, qw;
  rt_t rt[RTN]; u32 rr, rw; u32 next_tick; bool has_next;
  ctl_t ctl[CTLN]; u32 ctl_next, ctl_ord; u16 bent, pedal, wheel; // bent ...: MIDI channels that are not at rest
  int spp;                                 // song position to send, -1 none
  u32 quiet_until, again_next;
  // clock
  int tstate; bool started; double end, last_beat0; i32 tick; // tick = number of the next clock
  // byte sender
  u8 cur[6], cur_n, cur_i, status, rs_left; bool cur_low; u32 bits; int nbits, sub, level, idle; i32 amp;
} m;

static const u8 drum_note[16] = { 36, 38, 42, 46, 39, 37, 45, 48, 50, 49, 51, 56, 75, 70, 54, 62 }; // General MIDI, for the drum part

static u32 frame_of(u8 b) {                // bit h = toggle at the start of half cell h
  u32 f = 1u | 1u << 3, v = b; v ^= v >> 4; v ^= v >> 2; v ^= v >> 1; v = (v & 1) << 8 | b;
  for (int i = 0; i < 9; i++) f |= (1u | (v >> i & 1) << 1) << (4 + 2 * i);
  return f;
}
static inline bool before(u32 a, u32 b) { return (i32)(a - b) < 0; }
static inline int chan(int part) { return (m.route[part] & 31) - 1; } // -1 = off
static inline bool bit(const u32 *s, int n) { return s[n >> 5] >> (n & 31) & 1; }

static bool shared(int part, int note) {   // does another part on the same channel hold this note?
  for (int p = 0; p < NPART; p++) if (p != part && chan(p) == chan(part) && bit(m.held[p], note)) return true;
  return false;
}
static bool sounding(int ch, int note) { for (int p = 0; p < NPART; p++) if (chan(p) == ch && bit(m.held[p], note)) return true; return false; }
static bool push(u32 t, int b0, int b1, int b2, bool must) { // sorted by time, equal times keep their order
  u32 used = m.qw - m.qr; if (used >= (must ? QN : QN / 2)) return false;
  u32 i = m.qw++;
  for (; i != m.qr && before(t, m.q[(i - 1) % QN].t); i--) m.q[i % QN] = m.q[(i - 1) % QN];
  m.q[i % QN] = (msg_t){ t, { (u8)b0, (u8)b1, (u8)b2 } };
  return true;
}
static void off(int part, int note, u32 t) { // the caller has cleared the held bit
  if (shared(part, note)) return;
  int c = chan(part); push(t, 0x90 | c, note, 0, true); m.again[2][c][note >> 5] |= 1u << (note & 31); m.again_ch[2] |= (u16)(1u << c); // also covers a full queue
}
static void release(int part, u32 t) {
  for (int n = 0; n < 128; n++) if (bit(m.held[part], n)) { m.held[part][n >> 5] &= ~(1u << (n & 31)); off(part, n, t); }
}
static u32 q_end(void) { return m.qw != m.qr && before(m.now, m.q[(m.qw - 1) % QN].t) ? m.q[(m.qw - 1) % QN].t : m.now; } // after everything queued

void midi_init(void) { memset(&m, 0, sizeof m); m.level = 1; m.spp = -1; }

void midi_route(int part, int b) {
  if (part < 0 || part >= NPART) return;
  int ch = b & 31; if (ch > 16) ch = 0;
  u8 r = (u8)(ch ? ch | (b & 32) : 0);
  if (ch - 1 != chan(part)) {              // the old channel gets its note offs first
    if (chan(part) >= 0 && m.active) release(part, q_end());
    memset(m.held[part], 0, sizeof m.held[part]);
  }
  m.route[part] = r;
}
// "External only" silences the own voice only while the cable mode is really on; otherwise the part would be mute for no visible reason.
bool midi_local(int part) { return part < 0 || part >= NPART || !(m.route[part] & 32) || !m.active; }

// note < 0 with vel 0: all notes of the part off (for C_ALLOFF)
void midi_note(int part, int note, f32 vel, int offset) {
  if (part < 0 || part >= NPART || chan(part) < 0 || !m.active) return;
  u32 t = m.now + (u32)(offset > 0 ? offset : 0);
  if (note < 0) { if (!(vel > 0)) release(part, q_end()); return; }
  if (part == 3) note = drum_note[note & 15];
  if (note > 127) return;
  u32 *h = &m.held[part][note >> 5], k = 1u << (note & 31);
  if (vel > 0) {
    if (*h & k || shared(part, note)) push(t, 0x90 | chan(part), note, 0, true); // strike again
    if (push(t, 0x90 | chan(part), note, 1 + (int)(mx_clamp(vel, 0, 1) * 126.f + .5f), false)) *h |= k;
  } else if (*h & k) { *h &= ~k; off(part, note, t); }
}

// Controllers, voice number, pitch bend and single voice parameters for the synth. The line is slow: only the newest value of each waits, and
// it goes out when no note is due. All but the voice number are sent a second time a little later, in case a crackle swallows the first one.
void midi_ext(int ch, int kind, int d1, int d2) {
  if (ch < 1 || ch > 16 || !m.active) return;
  int c = ch - 1; u8 b[6] = { (u8)(kind | c), (u8)(d1 & 127), (u8)(d2 & 127) }, n = 3; bool one = false;
  switch (kind) {
  case 0xB0: if (d1 == 1) m.wheel = (u16)((m.wheel & ~(1u << c)) | (u32)(d2 > 0) << c); else if (d1 == 64) m.pedal = (u16)((m.pedal & ~(1u << c)) | (u32)(d2 > 0) << c); break;
  case 0xC0: n = 2; one = true; break;
  case 0xE0: b[2] = (u8)(d1 >> 7 & 127); one = true; m.bent = (u16)((m.bent & ~(1u << c)) | (u32)(d1 != 8192) << c); break;
  case 0xF0: if (d1 < 0 || d1 > 155) return; // DX7 voice parameter, F0 43 10 pp qq vv; the bridge adds the F7
    b[0] = 0xF0; b[1] = 0x43; b[2] = 0x10; b[3] = (u8)(d1 >> 7); b[4] = (u8)(d1 & 127); b[5] = (u8)(d2 & 127); n = 6; break;
  default: return;
  }
  ctl_t *k = NULL, *old = &m.ctl[0];
  for (int i = 0; i < CTLN && (!k || !k->left); i++) { ctl_t *x = &m.ctl[i];
    if (x->left && x->b[0] == b[0] && (one || !memcmp(x->b + 1, b + 1, n == 6 ? 4 : 1))) k = x; else if (!x->left && !k) k = x;
    if ((i32)(x->ord - old->ord) < 0) old = x; }
  if (!k) k = old;                         // full: the oldest gives way
  if (!k->left || before(m.now, k->at)) { k->at = m.now; k->ord = ++m.ctl_ord; } // one that is already waiting keeps its place
  memcpy(k->b, b, sizeof b); k->n = n; k->left = kind == 0xC0 ? 1 : 2;
  if (m.ctl_next - m.now > CTL_GAP) m.ctl_next = m.now;
}

void midi_panic(void) {
  m.qr = m.qw; m.cur_n = m.cur_i = m.status = 0; // a message cut in half is dropped by the bridge
  memset(m.ctl, 0, sizeof m.ctl);
  for (int c = 0; c < 16 && m.active; c++) {
    if (m.bent >> c & 1) push(m.now, 0xE0 | c, 0, 64, true);
    if (m.pedal >> c & 1) push(m.now, 0xB0 | c, 64, 0, true);
    if (m.wheel >> c & 1) push(m.now, 0xB0 | c, 1, 0, true); }
  m.bent = m.pedal = m.wheel = 0;
  for (int p = 0; p < NPART; p++) if (chan(p) >= 0 && m.active) {
    release(p, m.now); push(m.now, 0xB0 | chan(p), 123, 0, true);
    memset(m.again[2][chan(p)], 255, sizeof m.again[2][0]); m.again_ch[2] |= (u16)(1u << chan(p)); // synths that ignore "all notes off": every note off, one by one, when the line is free
  }
}

// ------------------------------------------------------------------ clock
static void rt_push(u32 t, int b) { if (m.rw - m.rr < RTN) m.rt[m.rw++ % RTN] = (rt_t){ t, (u8)b }; }
static i32 fl(double x) { i32 i = (i32)x; return i - (x < i); }
static i32 bar_pos(i32 tick) { i32 r = tick % BAR; return r < 0 ? r + BAR : r; }
static void start_at(i32 tick, u32 t) {    // tick is on a bar line. From the top: Start. Elsewhere: position, then Continue
  if (tick == 0) { rt_push(t, 0xFA); m.spp = -1; } else { m.spp = (tick / 6) & 0x3FFF; rt_push(t, 0xFB); }
  m.started = true;
}

void midi_run(double beat0, double beats_per_frame, int n, bool running) {
  if (m.active && !--m.active) { m.qr = m.qw; m.rr = m.rw; m.spp = -1; memset(m.held, 0, sizeof m.held); memset(m.again_ch, 0, sizeof m.again_ch); memset(m.again, 0, sizeof m.again); memset(m.ctl, 0, sizeof m.ctl); m.bent = m.pedal = m.wheel = 0; }
  double b = beat0;
  if (!running && beat0 == m.last_beat0) b = m.end; // the master stands still: the clock runs on so that the synth keeps the tempo
  m.last_beat0 = beat0;
  double err = b - m.end; m.end = b + beats_per_frame * n; m.has_next = false;
  if (!m.active) { m.tstate = T_STOP; m.started = false; m.tick = fl(b * 24.) + 1; return; }
  if (!running && m.tstate != T_STOP) {
    m.rr = m.rw; m.spp = -1; m.tstate = T_STOP;
    if (m.started) { rt_push(m.now, 0xFC); m.started = false; }
  }
  bool jump = err > 1. / 48 || err < -1. / 48;
  if (running && m.tstate == T_STOP) { m.tstate = T_WAIT; jump = true; } // the synth starts at the next bar line, never in the middle of a bar
  else if (jump && m.tstate >= T_ARMED) {
    double bars = err * .25, w = bars - fl(bars + .5);
    if (m.tstate == T_ARMED || w > 1. / 192 || w < -1. / 192) { // whole bars need no new start
      if (m.tstate == T_ARMED) { m.rr = m.rw; m.spp = -1; }
      m.tstate = T_WAIT;
    }
  }
  if (jump) m.tick = -fl(-(b * 24. - 1e-4)); // next clock at or after b
  if (!(beats_per_frame > 1e-7)) return;     // still or backwards: no clock
  double per = 1. / (24. * beats_per_frame);
  for (;;) {
    double at = ((double)m.tick - b * 24.) * per; if (at < 0) at = 0;
    u32 t = m.now + (u32)(at + .5);
    if (at + .5 >= n) { m.next_tick = t; m.has_next = at < 1e6; break; }
    i32 pos = bar_pos(m.tick); bool ready = !before(t, m.quiet_until); // a start in the opening silence would get lost
    if (pos == 0) { if (m.tstate == T_WAIT && ready) start_at(m.tick, t); if (m.tstate != T_STOP && ready) m.tstate = T_RUN; }
    rt_push(t, 0xF8);
    if (pos == BAR - 1 && m.tstate == T_RUN) rt_push(t + (u32)(per * .5), BAR_MARK);
    if (m.tstate == T_STOP && pos % 24 == 12) rt_push(t + (u32)(per * .5), STOPPED);
    if (pos == BAR - 1 && m.tstate == T_WAIT && ready) { // everything but the last byte goes out ahead, so the first clock is on time
      if (m.started) rt_push(t, 0xFC);
      start_at(m.tick + 1, t + (u32)(per * .5)); m.tstate = T_ARMED;
    }
    m.tick++;
  }
}

// ------------------------------------------------------------------ sender
static bool next_msg(u32 t) {
  if (m.spp >= 0) { m.cur[0] = 0xF2; m.cur[1] = m.spp & 127; m.cur[2] = (u8)(m.spp >> 7); m.spp = -1; m.cur_n = 3; m.cur_i = 0; m.cur_low = false; m.status = 0; return true; }
  const u8 *b = NULL; u8 tmp[3]; bool low = false;
  while (m.qr != m.qw && !before(t, m.q[m.qr % QN].t)) {
    const msg_t *q = &m.q[m.qr++ % QN];
    if ((q->b[0] & 0xF0) == 0x90 && q->b[2] && t - q->t > STALE) continue;
    b = q->b; break;
  }
  if (!b && !before(t, m.ctl_next)) {      // a controller, the one that has waited longest
    ctl_t *k = NULL; for (int i = 0; i < CTLN; i++) { ctl_t *x = &m.ctl[i]; if (x->left && !before(t, x->at) && (!k || (i32)(x->ord - k->ord) < 0)) k = x; }
    if (k) { memcpy(m.cur, k->b, 6); m.cur_n = k->n; m.cur_i = 0; m.cur_low = false; m.ctl_next = t + CTL_GAP; k->left--; k->at = t + REPEAT; k->ord = ++m.ctl_ord; goto status; }
  }
  if (!b && !m.again_ch[0] && (m.again_ch[1] | m.again_ch[2]) && !before(t, m.again_next)) { // everything moves up one stage
    memcpy(m.again[0], m.again[1], sizeof m.again[0]); memcpy(m.again[1], m.again[2], sizeof m.again[0]); memset(m.again[2], 0, sizeof m.again[0]);
    m.again_ch[0] = m.again_ch[1]; m.again_ch[1] = m.again_ch[2]; m.again_ch[2] = 0; m.again_next = t + REPEAT;
  }
  if (!b && m.again_ch[0]) {
    int c = __builtin_ctz(m.again_ch[0]), w = 0; u32 *a = m.again[0][c]; while (w < 3 && !a[w]) w++;
    if (!a[w]) { m.again_ch[0] &= (u16)(m.again_ch[0] - 1); return false; } // look again half a cell later
    int note = w * 32 + __builtin_ctz(a[w]); a[w] &= a[w] - 1; if (sounding(c, note)) return false;
    tmp[0] = (u8)(0x90 | c); tmp[1] = (u8)note; tmp[2] = 0; b = tmp; low = true;
  }
  if (!b) return false;
  memcpy(m.cur, b, 3); m.cur_n = 3; m.cur_i = 0; m.cur_low = low;
status:
  if (m.cur[0] >= 0xF0) { m.status = 0; return true; }
  if (m.cur[0] == m.status && m.rs_left) { m.cur_i = 1; m.rs_left--; } // running status, only inside a burst
  else { m.status = m.cur[0]; m.rs_left = 7; }
  return true;
}
static int next_byte(u32 t) {              // -1 = idle for half a cell
  if (before(t, m.quiet_until)) { while (m.rr != m.rw && !before(t, m.rt[m.rr % RTN].t)) m.rr++; return -1; }
  bool any = m.rr != m.rw; const rt_t *r = &m.rt[m.rr % RTN];
  bool fb_waits = any && r->b == 0xFB && (m.spp >= 0 || (m.cur_n && m.cur[0] == 0xF2)); // the position must arrive first
  if (any && !fb_waits && !before(t + HALF / 2, r->t)) { m.rr++; return r->b; }
  if (!fb_waits && (any || m.has_next)) { u32 due = any ? r->t : m.next_tick; if (before(due, t + FRAME_N) && !before(due, t)) return -1; }
  if (m.cur_i < m.cur_n && m.cur_low && m.qr != m.qw && !before(t, m.q[m.qr % QN].t)) { // a real note cuts a repeated note off short; that one stays due
    int c = m.cur[0] & 15; m.again[0][c][m.cur[1] >> 5] |= 1u << (m.cur[1] & 31); m.again_ch[0] |= (u16)(1u << c); m.cur_n = m.cur_i = m.status = 0;
  }
  if (m.cur_i >= m.cur_n) { m.cur_n = m.cur_i = 0; if (!next_msg(t)) return -1; }
  int b = m.cur[m.cur_i++]; if (m.cur_i == m.cur_n) m.cur_n = m.cur_i = 0;
  return b;
}

void midi_render(i16 *lr, int n) {
  if (!m.active) {                         // the mode was just switched on
    m.quiet_until = m.now + PREROLL; m.qr = m.qw; m.rr = m.rw; m.cur_n = m.cur_i = 0; m.nbits = m.sub = 0; m.amp = 0; m.spp = -1; m.status = 0;
    for (int p = 0; p < NPART; p++) if (chan(p) >= 0) push(m.now, 0xB0 | chan(p), 123, 0, true);
  }
  m.active = 4;
  for (int i = 0; i < n; i++) {
    if (!m.sub) {
      if (!m.nbits) {
        int b = next_byte(m.now + (u32)i);
        if (b < 0) { m.bits = 1; m.nbits = 1; m.idle += HALF; if (m.idle > 3 * FRAME_N) m.rs_left = 0; } else { m.idle = 0; m.bits = frame_of((u8)b); m.nbits = FRAME_H; }
      }
      if (m.bits & 1) m.level = -m.level;
      m.bits >>= 1; m.nbits--; m.sub = HALF;
    }
    m.sub--;
    if (m.amp < AMP) m.amp += AMP / 256;
    lr[2 * i + 1] = (i16)(m.level * m.amp);
  }
  m.now += (u32)n;
}
