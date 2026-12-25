// SD card driver, polled, CPU copies. Facts: docs/facts-bare-arm9.md sections 0, 6, 7, 8; values compared again with libn3ds tmio.h, tmio.c, sdmmc.c and Luma3DS sdmmc.c.
//
// THE INTERNAL eMMC CANNOT BE ADDRESSED FROM HERE:
//  1. we use controller 3 at 0x10007000. The eMMC is wired to controller 1, port 1 only, and start.S gives controller 1 no access rights in the MPU;
//  2. port_sd() is the only function that writes the port-select register, it writes only 0 (= SD slot) and checks the result and the slot switch;
//  3. send() asks again directly before each command and sends only commands from a fixed list (no MMC start, no erase, no lock, no write protection);
//  4. tools/build_firm.py refuses to build when one of these rules is broken in the sources or in the finished program.
#include "a9.h"
#define CFG9_SDMMCCTL 0x10000020u
#define SDC 0x10007000u
#define EMMC_CONTROLLER 0x10006u                   // page number only, for the check below
_Static_assert((SDC >> 12) != EMMC_CONTROLLER && SDC == 0x10007000u, "only controller 3 (SD slot) may be used");
#define SD_CMD      (SDC + 0x000)
#define SD_PORTSEL  (SDC + 0x002)
#define SD_ARG      (SDC + 0x004)
#define SD_STOP     (SDC + 0x008)
#define SD_BLKCOUNT (SDC + 0x00A)
#define SD_RESP     (SDC + 0x00C)
#define SD_STATUS   (SDC + 0x01C)
#define SD_IRQMASK  (SDC + 0x020)
#define SD_CLKCTL   (SDC + 0x024)
#define SD_BLKLEN   (SDC + 0x026)
#define SD_OPTION   (SDC + 0x028)
#define SD_SDIOMODE (SDC + 0x034)
#define SD_SDIOMASK (SDC + 0x038)
#define SD_DATACTL  (SDC + 0x0D8)
#define SD_RESET    (SDC + 0x0E0)
#define SD_EXTSDIO  (SDC + 0x0F4)
#define SD_CDMASK   (SDC + 0x0FC)
#define SD_CDMASK3  (SDC + 0x0FE)
#define SD_F32CNT   (SDC + 0x100)
#define SD_BLKLEN32 (SDC + 0x104)
#define SD_BLKCNT32 (SDC + 0x108)
#define SD_FIFO32   (SDC + 0x10C)

#define ST_RESPEND 0x00000001u
#define ST_DATAEND 0x00000004u
#define ST_REMOVED 0x00000008u
#define ST_PRESENT 0x00000020u
#define ST_UNLOCKED 0x00000080u
#define ST_TIMEOUT 0x00400000u
#define ST_DAT0    0x00800000u
#define ST_FIFORDY 0x03000000u
#define ST_BUSY    0x40000000u
#define ST_ERR     0x807F0000u
#define E_SOFT     0x00000001u                     // our own time limit
#define E_REFUSED  0x00000002u
#define R1_ERR     0xFDF98008u

static struct { bool up, dead, ro, hc, wrote; u32 rca, sectors, resp[4]; u16 clk, opt; bool again; } C;
bool sd_dead(void) { return C.dead || !C.up; }
bool sd_readonly(void) { return C.ro; }
u32  sd_sectors(void) { return C.sectors; }

static bool slot_is_sd(void) { return (R16(CFG9_SDMMCCTL) & 0x0301) == 0 && (R16(SD_PORTSEL) & 3) == 0; } // slot on controller 3, controller on the ARM9 side, power on, port 0
static __attribute__((noinline)) bool port_sd(void) { R16(SD_PORTSEL) = 0; return slot_is_sd(); }      // the one and only write to the port-select register
static void slot_power(bool on) { R16(CFG9_SDMMCCTL) = on ? 0x0048 : 0x0049; }

static bool allowed(u32 cmd) {
  switch (cmd) {
    case 0x0300: case 0x0408: case 0x0437: case 0x0769: case 0x0602: case 0x0403: case 0x0609: case 0x0507: // CMD0 8 55 ACMD41 2 3 9 7
    case 0x0446: case 0x0410: case 0x040D: case 0x050C: case 0x1C11: case 0x3C12: return true;              // ACMD6 CMD16 13 12 17 18
    case 0x0C18: case 0x2C19: return C.up && !C.ro;                                                         // CMD24 25: writing
  }
  return false;
}
static void fifo_in(u8 *b) {
  if (!((uintptr_t)b & 3)) { u32 *w = (u32 *)(void *)b; for (int i = 0; i < 128; i++) w[i] = R32(SD_FIFO32); }
  else for (int i = 0; i < 128; i++) { u32 v = R32(SD_FIFO32); *b++ = (u8)v; *b++ = (u8)(v >> 8); *b++ = (u8)(v >> 16); *b++ = (u8)(v >> 24); }
}
static void fifo_out(const u8 *b) {
  if (!((uintptr_t)b & 3)) { const u32 *w = (const u32 *)(const void *)b; for (int i = 0; i < 128; i++) R32(SD_FIFO32) = w[i]; }
  else for (int i = 0; i < 128; i++, b += 4) R32(SD_FIFO32) = b[0] | (u32)b[1] << 8 | (u32)b[2] << 16 | (u32)b[3] << 24;
}
// One command, with its data. 0 = good, otherwise error bits of STATUS or E_*.
static u32 send(u32 cmd, u32 arg, u8 *in, const u8 *out, u32 n) {
  if (C.dead) return E_REFUSED;
  if (C.up && ((R32(SD_STATUS) & ST_REMOVED) || !(R32(SD_STATUS) & ST_PRESENT))) { C.dead = true; return E_REFUSED; } // pulled out: open files are lost, never go on by itself
  u64 end = ticks() + MS(1000); while (R32(SD_STATUS) & ST_BUSY) if (late(end)) return E_SOFT;
  bool data = cmd & 0x0800; if (data != (in || out) || (data && !n)) return E_REFUSED;
  if (!port_sd()) { C.dead = true; return E_REFUSED; }
  R16(SD_CLKCTL) = C.clk; R16(SD_OPTION) = C.opt; R16(SD_BLKLEN) = 512; R16(SD_BLKLEN32) = 512;
  R16(SD_BLKCOUNT) = (u16)(data ? n : 1); R16(SD_BLKCNT32) = (u16)(data ? n : 1); R16(SD_STOP) = 0x0100; R16(SD_F32CNT) = 0x0402;
  R32(SD_ARG) = arg; R32(SD_STATUS) = 0;
  if (!allowed(cmd) || !slot_is_sd()) { C.dead = true; return E_REFUSED; }
  R16(SD_CMD) = (u16)cmd;
  u32 st, err = 0; end = ticks() + MS(1000);
  while (!((st = R32(SD_STATUS)) & (ST_RESPEND | ST_ERR))) if (late(end)) { err = E_SOFT; break; }
  err |= st & ST_ERR;
  if (!err) {
    if ((cmd & 0x0700) == 0x0600) { u32 r[4]; for (int i = 0; i < 4; i++) r[i] = R32(SD_RESP + 4 * (u32)i); for (int i = 0; i < 4; i++) C.resp[i] = r[3 - i] << 8 | (i < 3 ? r[2 - i] >> 24 : 0); }
    else C.resp[0] = R32(SD_RESP);
  }
  if (data && !err) {
    for (u32 b = 0; b < n && !err; b++) {
      end = ticks() + MS(2500);
      for (;;) {
        if ((st = R32(SD_STATUS)) & ST_ERR) { err = st & ST_ERR; break; }
        u32 f = R16(SD_F32CNT); if (in ? f & 0x0100 : !(f & 0x0200)) break;  // in: a whole block is there; out: the buffer is empty
        if (late(end)) { err = E_SOFT; break; }
      }
      if (err) break;
      R32(SD_STATUS) = ~ST_FIFORDY;                                          // acknowledge "ready" as both reference drivers do; writing 1 leaves the other bits alone
      if (in) { fifo_in(in); in += 512; } else { fifo_out(out); out += 512; }
    }
    end = ticks() + MS(3000);
    while (!err) { st = R32(SD_STATUS); if (st & ST_ERR) err = st & ST_ERR; else if ((st & ST_DATAEND) && !(st & ST_BUSY)) break; else if (late(end)) err = E_SOFT; }
  }
  if (err) { end = ticks() + MS(20); while (((R32(SD_STATUS) & (ST_BUSY | ST_RESPEND)) != ST_RESPEND || (data && !(R32(SD_STATUS) & ST_DATAEND))) && !late(end)) { } R16(SD_F32CNT) = 0x0402; } // late "end" bits must not reach the next command
  return err;
}
static u32 app(u32 cmd, u32 arg) { u32 e = send(0x0437, C.rca, 0, 0, 0); if (e) return e; if (!(C.resp[0] & 0x20)) return E_REFUSED; return send(cmd, arg, 0, 0, 0); }
static bool settled(u32 ms, bool *errbits) { // until the card is back in the "transfer" state and ready
  u64 end = ticks() + MS(ms); bool stopped = false;
  do {
    if (C.dead) return false;
    if (!send(0x040D, C.rca, 0, 0, 0)) { if (errbits && (C.resp[0] & R1_ERR)) *errbits = true; u32 s = C.resp[0] >> 9 & 15; if (s == 4 && (C.resp[0] & 0x100)) return true; if (!stopped && (s == 5 || s == 6)) { stopped = true; send(0x050C, 0, 0, 0, 0); } }
  } while (!late(end));
  return false;
}
static u32 csd(int at, int n) { u32 v = 0; for (int i = n; i--;) v = v << 1 | (C.resp[3 - (at + i) / 32] >> ((at + i) & 31) & 1); return v; }

static bool card_init(bool talk) {
  u32 e; u64 end; C.up = false; C.rca = 0; C.hc = false; C.clk = 0x0140; C.opt = 0xC0C9;
  if (!port_sd()) { if (talk) say("SD: slot switch not as expected"); return false; }
  R16(SD_F32CNT) = 0x0402; R16(SD_BLKLEN32) = 512; R16(SD_BLKCNT32) = 1; R16(SD_DATACTL) = 2; R16(SD_RESET) = 0; R16(SD_RESET) = 1;
  if (!port_sd()) return false;
  R16(SD_BLKCOUNT) = 1; R32(SD_IRQMASK) = 0; R16(SD_CLKCTL) = 0x0040; R16(SD_BLKLEN) = 512; R16(SD_OPTION) = C.opt;
  R16(SD_CDMASK) = 0xFFFF; R16(SD_CDMASK3) = 0xFFFF; R16(SD_SDIOMODE) = 0; R16(SD_SDIOMASK) = 0xFFFF; R16(SD_EXTSDIO) = 0x0700;
  end = ticks() + MS(500); while (!(R32(SD_STATUS) & ST_PRESENT)) if (late(end)) { if (talk) say("SD: no card found"); return false; }
  C.ro = C.ro || !(R32(SD_STATUS) & ST_UNLOCKED);
  R16(SD_CLKCTL) = C.clk; wait_ms(2);
  if ((e = send(0x0300, 0, 0, 0, 0))) { if (talk) say_n("SD: CMD0 error ", e, true, ""); return false; }
  wait_ms(1);
  u32 hcs = 0; e = send(0x0408, 0x1AA, 0, 0, 0);
  if (!e) { if ((C.resp[0] & 0xFFF) != 0x1AA) { if (talk) say_n("SD: CMD8 answer ", C.resp[0], true, ""); return false; } hcs = 0x40000000; }
  else if (e != ST_TIMEOUT) { if (talk) say_n("SD: CMD8 error ", e, true, ""); return false; }
  end = ticks() + MS(1200);
  for (;;) {
    e = app(0x0769, 0x10100000 | hcs); if (e) { if (talk) say_n("SD: ACMD41 error ", e, true, ""); return false; }
    if (C.resp[0] & 0x80000000) break;
    if (late(end)) { if (talk) say("SD: card does not get ready"); return false; }
    wait_ms(5);
  }
  if (!(C.resp[0] & 0x00100000)) { if (talk) say("SD: card refuses 3.3 V"); return false; }
  C.hc = C.resp[0] >> 30 & 1;
  if ((e = send(0x0602, 0, 0, 0, 0)) || (e = send(0x0403, 0, 0, 0, 0))) { if (talk) say_n("SD: CMD2/3 error ", e, true, ""); return false; }
  C.rca = C.resp[0] & 0xFFFF0000; if (!C.rca) { if (talk) say("SD: card has no address"); return false; }
  if ((e = send(0x0609, C.rca, 0, 0, 0))) { if (talk) say_n("SD: CMD9 error ", e, true, ""); return false; }
  u32 kind = csd(126, 2), sec = kind == 0 ? (csd(62, 12) + 1) << (csd(47, 3) + 2 + csd(80, 4) - 9) : kind == 1 ? (csd(48, 22) + 1) << 10 : 0;
  if (!sec || (kind == 0 && (csd(80, 4) < 9 || csd(80, 4) > 11))) { if (talk) say("SD: size unknown"); return false; }
  if (csd(12, 2)) C.ro = true;
  R16(SD_CLKCTL) = 0x0040; R16(SD_CLKCTL) = 0x0201; C.clk = 0x0301; R16(SD_CLKCTL) = C.clk;               // stop, new divider, go: 16.8 MHz
  if ((e = send(0x0507, C.rca, 0, 0, 0))) { if (talk) say_n("SD: CMD7 error ", e, true, ""); return false; }
  if (C.resp[0] & 0x02000000) { if (talk) say("SD: card is locked with a password"); return false; }
  if (!app(0x0446, 2)) C.opt = 0x40C9; else if (talk) say("SD: only 1 bit wide");
  if ((e = send(0x0410, 512, 0, 0, 0))) { if (talk) say_n("SD: CMD16 error ", e, true, ""); return false; }
  if (!settled(500, NULL)) { if (talk) say("SD: card is not in transfer state"); return false; }
  if (C.sectors && C.sectors != sec) return false;                                                       // not the card we started with
  C.sectors = sec; C.up = true; return true;
}
bool sd_start(void) {
  C.dead = C.ro = C.again = false; C.sectors = 0; slot_power(true);
  if (!card_init(true)) {
    if (C.dead) return false;
    say("SD: trying once more"); slot_power(false); wait_ms(10); slot_power(true); wait_ms(20); C.ro = false;
    if (!card_init(true)) return false;
  }
  say_n("SD: card ready, ", C.sectors >> 11, false, C.ro ? " MiB, write protected" : " MiB"); return true;
}
void sd_stop(void) { if (!sd_dead()) settled(2000, NULL); C.dead = true; }

static bool range(u32 s, u32 n) { return n && s < C.sectors && n <= C.sectors - s; }
bool blk_read(u32 s, u32 n, void *buf) {
  u8 *b = buf; if (sd_dead() || !range(s, n)) return false;
  while (n) {
    u32 k = n > 128 ? 128 : n; if (k > 1 && s + k == C.sectors) k--;        // some cards complain when a multi-block read ends at the very last sector
    int t = 0;
    for (;; t++) {
      u32 e = send(k > 1 ? 0x3C12 : 0x1C11, C.hc ? s : s << 9, b, 0, k);
      if (!e && !(C.resp[0] & R1_ERR)) break;
      if (t >= 2 || C.dead) return false;
      if (!settled(500, NULL) || t == 1) { if (C.again || C.dead) return false; C.again = true; if (!card_init(false)) { C.dead = true; return false; } }
    }
    s += k; n -= k; b += k * 512;
  }
  return true;
}
bool blk_write(u32 s, u32 n, const void *buf) {
  const u8 *b = buf; if (sd_dead() || C.ro || !range(s, n)) return false;
  while (n) {
    u32 k = n > 128 ? 128 : n;
    for (int t = 0;; t++) {
      u32 e = send(k > 1 ? 0x2C19 : 0x0C18, C.hc ? s : s << 9, 0, b, k); bool bad = e || (C.resp[0] & R1_ERR);
      if (!bad) { u64 end = ticks() + MS(1000); while (!(R32(SD_STATUS) & ST_DAT0) && !late(end)) { } }
      bool ok = settled(1000, &bad); if (ok && !bad) break;
      if (!ok || t >= 2 || C.dead) { C.ro = true; return false; }           // no more writing in this session
    }
    s += k; n -= k; b += k * 512;
  }
  return true;
}
