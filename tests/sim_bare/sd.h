// SD/MMC controller 3 (0x10007000, a Toshiba TMIO type) with an SD card behind it. Written from GBATEK "DSi SD/MMC I/O Ports" and "DSi SD/MMC Protocol" plus "3DS CONFIG9".
// The card is a real state machine (idle, ready, ident, stby, tran, data, rcv, prg): a command that is illegal in the present state gets no answer, as on a real card, and is reported.
// Time: SDCLK = 67.027964 MHz / divider; a step of `now` is half a period of that clock.
#pragma once
#include "cpu.h"
enum { C_IDLE, C_READY, C_IDENT, C_STBY, C_TRAN, C_DATA, C_RCV, C_PRG };
static const char *const cst[] = { "idle", "ready", "ident", "stand-by", "transfer", "data", "receive", "programming" };
#define CHUNK 64u                                                          // sectors per piece of the card image held in memory
static struct { // the card
  bool present, wp, sdsc, app, hcs, cwp /*CSD write protection*/; int state; u32 sectors, rca, ocrpolls, csr; u64 power, prg_end; u8 **chunk; u8 *wrote; u32 nwrote, *wlist, wcap;
} K = { .present = true, .rca = 0 };
static struct { // the controller
  u16 cfg /*0x10000020*/, port, stop, blkcnt, clk, blklen, opt, sdio, sdiomask, d8, extsdio, cdm, cdm3, f32, bl32, bc32, rst; u32 arg, resp[4], stat /*sticky bits*/, mask;
  u64 det /*card detect settles*/, clkon, resp_at, end_at; bool busy, data, rd, multi, timeout, resp_done; u32 r[4], r136; u16 cmd;
  u32 left, sec, fill, pos; u64 nextb, busfree, sb; u8 fifo[512], q[2][512]; int nq; u64 cmds, blocks, overflowed;
} S = { .cfg = 0x0200, .clk = 0x0100, .opt = 0x40EE, .rst = 7, .cdm = 0xFFFF, .cdm3 = 0xFFFF };
static u32 flaky, nflaky; static bool spoil;
static u32 detect_ms = 250;                                                // [3dbrew EMMC]: about 250 ms until the card is reported
#define MSs(x) ((u64)((double)(x) * 134055.928))
static u32 rnd32(u32 x) { x ^= x >> 16; x *= 0x7FEB352Du; x ^= x >> 15; x *= 0x846CA68Bu; return x ^ x >> 16; }
static u8 *sector(u32 s) { u32 c = s / CHUNK; if (!K.chunk[c]) { u32 *p = malloc(CHUNK * 512); for (u32 i = 0; i < CHUNK * 128; i++) p[i] = rnd32(c * CHUNK * 128 + i) | 0x11; K.chunk[c] = (u8 *)p; } return K.chunk[c] + s % CHUNK * 512; } // never written before: rubbish, as on a used card
static void card_load(const char *path) { // format of run.py: "SIMCARD1", sectors, number of runs, then per run: first sector, count, kind (0 zero, 1 data follows)
  FILE *f = fopen(path, "rb"); char m[8]; u32 h[2]; if (!f || fread(m, 1, 8, f) != 8 || memcmp(m, "SIMCARD1", 8) || fread(h, 4, 2, f) != 2) { printf("no card image %s\n", path); exit(2); }
  K.sectors = h[0]; K.chunk = calloc(h[0] / CHUNK + 1, sizeof(u8 *)); K.wrote = calloc(h[0] / 8 + 1, 1);
  for (u32 i = 0; i < h[1]; i++) { u32 r[3]; if (fread(r, 4, 3, f) != 3) exit(2); for (u32 k = 0; k < r[1]; k++) { u8 *p = sector(r[0] + k); if (r[2]) { if (fread(p, 1, 512, f) != 512) exit(2); } else memset(p, 0, 512); } } fclose(f);
}
static void card_save(const char *path) { FILE *f = fopen(path, "wb"); if (!f) return; for (u32 i = 0; i < K.nwrote; i++) { fwrite(&K.wlist[i], 4, 1, f); fwrite(sector(K.wlist[i]), 1, 512, f); } fclose(f); }
static void card_put(u32 s, const u8 *b) { if (!(K.wrote[s / 8] >> (s & 7) & 1)) { K.wrote[s / 8] |= (u8)(1 << (s & 7)); if (K.nwrote == K.wcap) K.wlist = realloc(K.wlist, (K.wcap = K.wcap * 2 + 1024) * 4); K.wlist[K.nwrote++] = s; } memcpy(sector(s), b, 512); }
static u64 sdclk(u64 n) { u32 d = S.clk & 0xFF; return n * (d ? d * 8 : 4); }
static void bits(u32 *v, int at, int n, u32 x) { for (int i = 0; i < n; i++) if (x >> i & 1) v[(at + i) / 32] |= 1u << ((at + i) & 31); }

// The card's side of a command. Returns the kind of answer: 0 none, 1 R1, 2 R1b, 3 R2 (136 bits), 4 R3 (OCR, no checksum), 6 R6, 7 R7
static int card_cmd(u32 ix, u32 arg, u32 *ans, u32 *csd) {
  if (!K.present || S.cfg & 1) return 0;
  if (now < K.power + MSs(5.2)) { wrong("SD: command %u only %.2f ms after switching the slot on; the supply needs 4.2 ms and the card 1 ms", ix, (double)(now - K.power) / 134055.928); return 0; }
  if (K.state == C_PRG && now >= K.prg_end) K.state = C_TRAN;
  bool app = K.app; K.app = false; int st = K.state; u32 csr = K.csr | (u32)st << 9 | (st == C_PRG ? 0 : 0x100); K.csr = 0; bool mine = (arg >> 16) == K.rca; *ans = csr;
#define ILLEGAL do { wrong("SD: card gets %sCMD%u in the state \"%s\": not allowed, no answer", app ? "A" : "", ix, cst[st]); K.csr |= 1u << 22; return 0; } while (0)
#define NEED(x) do { if (!(x)) ILLEGAL; } while (0)
  if (app) switch (ix) {
    case 6: NEED(st == C_TRAN); if ((arg & 3) == 1 || (arg & 3) == 3) ILLEGAL; *ans |= 0x20; return 1;
    case 41: NEED(st == C_IDLE); if (!K.ocrpolls && !(arg & 0x00FF8000)) { *ans = 0x00FF8000; return 4; } if (!(arg & 0x00300000)) stop("SD: ACMD41 %08X without a voltage near 3.3 V", arg); { bool wait = ++K.ocrpolls < 12 || (!K.sdsc && !(arg >> 30 & 1 && K.hcs)); *ans = 0x00FF8000 | (wait ? 0 : 0x80000000u | (K.sdsc ? 0 : 0x40000000u)); if (!wait) K.state = C_READY; } return 4;
    case 42: stop("SD: ACMD42 must never be sent (a lost CMD55 would turn it into CMD42, password lock)"); default: stop("SD: ACMD%u is not one of the expected commands", ix); }
  switch (ix) {
    case 0: K.state = C_IDLE; K.rca = 0; K.ocrpolls = 0; K.hcs = false; K.csr = 0; return 0;
    case 8: NEED(st == C_IDLE); if (K.sdsc) return 0; if ((arg >> 8 & 15) != 1) return 0; K.hcs = true; *ans = arg & 0xFFF; return 7;
    case 55: if (st == C_READY || st == C_IDENT) ILLEGAL; if (st != C_IDLE && !mine) return 0; if (st == C_IDLE && arg >> 16) return 0; K.app = true; *ans |= 0x20; return 1;
    case 2: NEED(st == C_READY); memset(csd, 0, 16); bits(csd, 120, 8, 0x1B); bits(csd, 64, 32, 0x53494D31); bits(csd, 24, 32, 0x12345678); K.state = C_IDENT; return 3;
    case 3: NEED(st == C_IDENT || st == C_STBY); K.rca = 0xB368; *ans = K.rca << 16 | (csr & 0x1FFF) | (csr >> 8 & 0xC000) | (csr >> 6 & 0x2000); K.state = C_STBY; return 6;
    case 7: if (mine) { NEED(st == C_STBY); K.state = C_TRAN; return 2; } NEED(st == C_STBY || st == C_TRAN); K.state = C_STBY; return 0;
    case 9: if (!mine) return 0; NEED(st == C_STBY); memset(csd, 0, 16); bits(csd, 96, 8, 0x32); bits(csd, 84, 12, 0x5B5); bits(csd, 80, 4, 9); bits(csd, 12, 2, K.cwp ? 2 : 0);
      if (K.sdsc) { u32 c = K.sectors >> 9; bits(csd, 62, 12, c - 1); bits(csd, 47, 3, 7); } else { bits(csd, 126, 2, 1); bits(csd, 48, 22, K.sectors / 1024 - 1); } return 3;
    case 12: NEED(st == C_DATA || st == C_RCV); if (st == C_RCV) { K.state = C_PRG; K.prg_end = now + MSs(2); } else K.state = C_TRAN; return 2;
    case 13: if (!mine) return 0; NEED(st >= C_STBY); return 1;
    case 16: NEED(st == C_TRAN); if (arg != 512) { K.csr |= 1u << 29; } return 1;
    case 17: case 18: case 24: case 25: { NEED(st == C_TRAN); u32 s = arg; if (K.sdsc) { if (arg & 511) stop("SD: byte address %08X is not a multiple of 512", arg); s >>= 9; } if (s >= K.sectors) { wrong("SD: CMD%u for sector %u, the card has %u", ix, s, K.sectors); *ans |= 1u << 31; return 1; }
      if (ix >= 24 && (K.wp || K.cwp)) { wrong("SD: writing although the card is write protected"); *ans |= 1u << 26; return 1; } S.sec = s; K.state = ix < 24 ? C_DATA : C_RCV; return 1; }
    case 1: case 27: case 28: case 29: case 32: case 33: case 38: case 42: stop("SD: CMD%u must never be sent to the card", ix);
  }
  stop("SD: CMD%u is not one of the expected commands", ix);
}
static void sd_err(u32 bit, const char *why) { wrong("SD: %s", why); S.stat |= 1u << bit; }
static void sd_update(void) {
  if (S.busy && !S.resp_done && now >= S.resp_at) {
    S.resp_done = true; S.stat |= S.timeout ? 1u << 22 : 1; if (!S.timeout) { if (S.r136) memcpy(S.resp, S.r, 16); else { S.resp[3] = S.resp[2]; S.resp[2] = S.resp[1]; S.resp[1] = S.resp[0]; S.resp[0] = S.r[0]; } } if (S.timeout || !S.data) S.busy = false;
  }
  if (!S.busy || !S.data || !S.resp_done) return;
  if (spoil && S.blocks != S.sb && now > S.nextb) { S.stat |= 1u << 17; if (S.left) { S.stat |= 4; S.busy = false; S.left = 0; S.data = false; spoil = false; K.state = S.rd ? C_DATA : C_RCV; if (!S.multi) K.state = C_TRAN; return; } spoil = false; }
  if (S.rd) {
    for (;;) {
      if (!S.fill && S.nq) { memcpy(S.fifo, S.q[0], 512); memcpy(S.q[0], S.q[1], 512); S.nq--; S.fill = 512; S.pos = 0; }
      if (!S.left || now < S.nextb) break;
      if (S.nq == 2 || (S.nq == 1 && S.fill)) { if (!(S.clk & 0x200)) sd_err(20, "receive overflow: the CPU is too slow and the clock does not pause by itself (CLKCTL bit 9)"); S.nextb = now + sdclk(50); break; } // waits with the clock stopped
      if (S.sec >= K.sectors) { S.left = 0; break; }
      memcpy(S.q[S.nq++], sector(S.sec++), 512); S.blocks++; S.left--; S.nextb = (S.nextb + sdclk(5000) < now ? now : S.nextb) + sdclk((S.opt & 0x8000 ? 4096 : 1024) + 40); if (!S.left) S.end_at = now + sdclk(120);
    }
    if (!S.left && now >= S.end_at && !(S.stat & 4)) { S.stat |= 4; S.busy = false; K.state = S.multi && !(S.stop & 0x100) ? C_DATA : C_TRAN; }
  } else {
    if (S.fill == 512 && now >= S.busfree) { // the block goes to the card
      if (S.sec >= K.sectors) stop("SD: write behind the end of the card"); card_put(S.sec++, S.fifo); S.blocks++; S.left--; S.fill = 0; S.busfree = now + sdclk((S.opt & 0x8000 ? 4096 : 1024) + 40) + MSs(S.blocks % 37 ? 0.15 : 12); if (!S.left) S.end_at = S.busfree; }
    if (!S.left && now >= S.end_at && !(S.stat & 4)) { S.stat |= 4; S.busy = false; if (S.multi && !(S.stop & 0x100)) K.state = C_RCV; else { K.state = C_PRG; K.prg_end = now + MSs(S.blocks % 11 ? 0.6 : 25); } }
  }
}
static void sd_command(u16 cmd) {
  static const int want[16] = { 0 }; (void)want; u32 ix = cmd & 63, ty = cmd >> 8 & 7; S.cmd = cmd; S.cmds++;
  if (S.cfg & 0x200) stop("SD: command %04X while the slot belongs to controller 1", cmd); if (S.cfg & 0x100) stop("SD: command %04X while controller 3 is mapped to the ARM11", cmd); if (S.port & 1) stop("SD: port 1 (internal memory) is selected");
  if (!(S.rst & 1)) stop("SD: command %04X while the controller is held in reset", cmd); if (S.busy) { S.stat |= 1u << 31; stop("SD: command %04X while %04X is still running (ILA)", cmd, S.cmd); }
  if (!(S.clk & 0x100)) stop("SD: command %04X with the card clock switched off", cmd); if (__builtin_popcount(S.clk & 0xFF) > 1) stop("SD: CLKCTL %04X: more than one divider bit stops the clock", S.clk);
  if (K.state == C_IDLE && now < S.clkon + sdclk(74)) wrong("SD: only %llu clocks before the first command, a card needs 74", (unsigned long long)((now - S.clkon) / sdclk(1))); if (S.stat & ~0x3FFu & 0x807F0000u) wrong("SD: old error flags %08X not acknowledged before command %04X", S.stat, cmd); if (S.stat & 5) wrong("SD: old end flags %X not acknowledged before command %04X", S.stat & 5, cmd);
  if (K.present && K.state < C_STBY && sdclk(1) < 335) wrong("SD: card clock %.0f kHz during identification, at most 400 are allowed", 134055.928 / (double)sdclk(1));
  bool d = cmd & 0x800; if (d && (S.blklen != 512 || S.bl32 != 512)) stop("SD: block length %u/%u", S.blklen, S.bl32); if (d && (!S.blkcnt || S.bc32 != S.blkcnt)) stop("SD: block count %u/%u", S.blkcnt, S.bc32); if (d && !(S.d8 & 2 && S.f32 & 2)) stop("SD: 32-bit FIFO used without both DATA32 bits (%04X, %04X)", S.d8, S.f32);
  if (d && !(cmd & 0x2000) && S.blkcnt != 1) stop("SD: single-block command with block count %u", S.blkcnt); if (!!(cmd & 0x40) != K.app && K.present) wrong("SD: command type bits of %04X do not fit: the card %s an ACMD", cmd, K.app ? "expects" : "does not expect"); if (d && S.fill) wrong("SD: %u bytes left in the FIFO before command %04X", S.fill, cmd);
  u32 ans = 0, lg[4] = { 0 }; int k = card_cmd(ix, S.arg, &ans, lg); static const u8 fit[8] = { 0xFF /*auto*/, 0, 0, 1 /*none*/, 0xC2 /*R1 R6 R7*/, 4 /*R1b*/, 8, 0x10 };
  if (k && ty && !(fit[ty] >> k & 1)) stop("SD: command %04X: response type %u, but the card answers with R%d", cmd, ty, k); bool w = ix == 24 || ix == 25, r = ix == 17 || ix == 18; if (!(cmd & 0x40) && ty && (d != (w || r) || (d && !!(cmd & 0x1000) != r) || (d && !!(cmd & 0x2000) != (ix == 18 || ix == 25)))) stop("SD: data bits of command %04X are wrong (ILA)", cmd);
  S.busy = true; S.resp_done = false; S.data = d && k && !(ans & 0xFDF90008u); if (d && k && !S.data) S.data = false; S.rd = r; S.multi = cmd & 0x2000; S.sb = S.blocks; spoil = S.data && flaky && ++nflaky % flaky == 0; S.left = S.blkcnt; S.fill = S.pos = 0; S.nq = 0; S.timeout = !k && ix != 0 && !(ix == 7 && !(S.arg >> 16));
  S.r136 = k == 3; if (k == 3) { for (int i = 0; i < 4; i++) S.r[i] = lg[i] >> 8 | (i < 3 ? lg[i + 1] << 24 : 0); } else S.r[0] = ans;
  S.resp_at = now + sdclk(S.timeout ? 0x30 + 0x290 : 0x30 + 8 + (k == 3 ? 136 : k ? 48 : 0)) + (k == 2 ? MSs(0.05) : 0); S.nextb = S.resp_at + MSs(0.25) + sdclk(1064); S.busfree = S.resp_at;
}
static u32 sd_io(u32 a, int sz, bool wr, u32 v) {
  u32 o = a & 0xFFF; sd_update();
#define WIDTH(n) do { if (sz != (n)) wrong("%s of %d bytes at %08X, documented width %d", wr ? "store" : "load", sz, a, n); } while (0)
#define IDLE do { if (wr && S.busy) stop("SD: register %03X changed while command %04X is running", o, S.cmd); } while (0)
  if (o == 0x10C) { WIDTH(4); if (!S.data || !S.resp_done) stop("SD: FIFO access without a transfer"); if (wr) { if (S.rd) stop("SD: FIFO write during a read"); if (S.fill >= 512) stop("SD: FIFO write while it is full (RXOVERFLOW)"); if (!S.left) stop("SD: more data written than announced"); memcpy(S.fifo + S.fill, &v, 4); S.fill += 4; sd_update(); return 0; }
    if (!S.rd) stop("SD: FIFO read during a write"); if (!S.fill) stop("SD: FIFO read while it is empty (TXUNDERRUN)"); memcpy(&v, S.fifo + S.pos, 4); S.pos += 4; S.fill -= 4; sd_update(); return v; }
#define REG16(off, f) case off: IDLE; WIDTH(2); if (wr) S.f = (u16)v; return S.f
  switch (o) {
    case 0x00: WIDTH(2); if (wr) sd_command((u16)v); return S.cmd;
    case 0x02: IDLE; WIDTH(2); if (wr) { if (v & 1) stop("SD: port 1 of the controller (internal memory) must never be selected"); S.port = v & 0xE; } return S.port | 0x200;
    case 0x04: IDLE; WIDTH(4); if (wr) S.arg = v; return S.arg; REG16(0x08, stop); REG16(0x0A, blkcnt); case 0x26: IDLE; WIDTH(2); if (wr) S.blklen = v > 512 ? 512 : (u16)v; return S.blklen;
    case 0x0C: case 0x10: case 0x14: case 0x18: if (wr) stop("SD: response register written"); WIDTH(4); if (S.busy && !S.resp_done) wrong("SD: response read before it is there"); return S.resp[(o - 0xC) / 4];
    case 0x1C: { WIDTH(4); if (wr) { S.stat &= v; return 0; } u32 st = S.stat | 0x400; bool det = now >= S.det && !(S.cfg & 1); if (K.present && det) st |= 0x20; if (K.present && !K.wp) st |= 0x80; bool d0 = !(K.state == C_PRG && now < K.prg_end) && !(S.busy && S.data && !S.rd && now < S.busfree); if (K.present && d0) st |= 1u << 23; if (S.busy) st |= 1u << 30; else st |= 1u << 29; if (S.data && S.rd && S.nq) st |= 1u << 24; if (S.data && !S.rd && S.busy && S.left && !S.fill) st |= 1u << 25; return st; }
    case 0x20: WIDTH(4); if (wr) S.mask = v & 0x8B7F031D; return S.mask;
    case 0x24: IDLE; WIDTH(2); if (wr) { if (v & 0xF800) wrong("SD: CLKCTL %04X", v); if (v & 0x100 && (!(S.clk & 0x100) || (S.clk & 255) != (v & 255))) S.clkon = now; if (S.clk & 0x100 && v & 0x100 && (S.clk ^ v) & 0xFF) wrong("SD: divider changed while the clock is running (%04X to %04X)", S.clk, v); S.clk = v & 0x7FF; } return S.clk;
    case 0x28: IDLE; WIDTH(2); if (wr) S.opt = (v & 0xC1FF) | 0x4000; return S.opt; case 0x2C: WIDTH(4); return 0x2000;
    REG16(0x34, sdio); case 0x36: WIDTH(2); return 0; REG16(0x38, sdiomask); case 0x3A: WIDTH(2); return 0; REG16(0xD8, d8);
    case 0xE0: WIDTH(2); if (wr) { if (!(v & 1)) { S.stop = 0; memset(S.resp, 0, 16); S.stat = 0; S.clk &= ~0x500; S.opt = 0x40EE; S.busy = S.data = false; } else if (!(S.rst & 1) && S.det < now) { } S.rst = (v & 1) | 6; } return S.rst;
    REG16(0xF4, extsdio); case 0xF6: return 0; case 0xF8: case 0xFA: WIDTH(2); return 0; REG16(0xFC, cdm); REG16(0xFE, cdm3);
    case 0x100: WIDTH(2); if (wr) { if (v & 0x400) { S.fill = S.pos = 0; S.nq = 0; } S.f32 = v & 0x1802; if (S.f32 & 0x1800) wrong("SD: FIFO interrupts switched on"); } return S.f32 | (S.data && S.rd && S.fill == 512 ? 0x100 : 0) | (S.fill ? 0x200 : 0);
    REG16(0x104, bl32); REG16(0x108, bc32);
  }
  stop("SD: register %08X is not documented (or not expected here)", a);
}
static u32 cfg9_sdmmc(int sz, bool wr, u32 v) {
  u32 a = 0x10000020; WIDTH(2); if (wr) { if (v & 0x200) stop("CFG9_SDMMC_CTL %04X: the SD slot goes to controller 1, the controller of the internal memory", v); if (v & 0x100) stop("CFG9_SDMMC_CTL %04X: controller 3 goes to the ARM11", v); if (v & 6) stop("CFG9_SDMMC_CTL %04X switches the supply of the internal memory or Wi-Fi off", v);
    sd_update(); if (S.busy) stop("SD: slot switched during a command"); if (S.cfg & 1 && !(v & 1)) { K.power = now; K.state = C_IDLE; K.rca = 0; } if (v & 1 && K.state == C_PRG && now < K.prg_end) stop("SD: supply switched off while the card is still programming"); if ((S.cfg ^ v) & 0x301) S.det = now + MSs(detect_ms); S.cfg = (u16)v; }
  return S.cfg;
}
