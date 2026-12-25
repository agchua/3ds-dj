// Client of the ARM9 file service. Protocol: ../pxi_proto.h (its comment is the specification).
#include "hw.h"
#define SYNC 0x10163000u
#define CNT 0x10163004u
#define RECV 0x1016300Cu
bool px_ok; static bool dead; static mtx lock; static u32 seq, log_at;
bool px_dead(void) { return dead || !px_ok; }
static bool bell(u8 a, u8 b, u32 ms) { u64 end = ticks64() + (u64)ms * (HZ / 1000); for (;;) { u8 v = R8(SYNC); if (v == a || v == b) return true; if (ticks64() > end) return false; udelay(20); } }
bool px_start(void) {
  volatile u32 *q = (volatile u32 *)PX_REQ_ADDR; for (u32 i = 0; i < sizeof(px_req_t) / 4; i++) q[i] = 0;
  PX_REQ->magic = PX_MAGIC_REQ; PX_REQ->version = PX_VERSION; dsb();
  R16(CNT) = 0xC008; R8(SYNC + 1) = PX_BELL_READY; if (!bell(PX_BELL_READY, PX_BELL_GO, 5000)) return false;
  for (int i = 0; i < 64 && !(R16(CNT) & 0x100); i++) (void)R32(RECV);
  R8(SYNC + 1) = PX_BELL_GO; if (!bell(PX_BELL_GO, PX_BELL_GO, 5000)) return false;
  for (u64 end = ticks64() + 5ull * HZ; !(px_ok = PX_RSP->magic == PX_MAGIC_RSP && PX_RSP->version == PX_VERSION);) { if (ticks64() > end) return false; msleep(1); } // a bell left over from the loader may come before the ARM9's first message
  dmb(); return true;
}
static int raw(u32 cmd, const char *path, u32 a0, u32 a1, u32 a2, u32 *aux) { // the mutex is held
  if (px_dead()) return PX_E_NOSD;
  if (path) { u32 i = 0; for (; path[i] && i < 1023; i++) PX_REQ->path[i] = path[i]; PX_REQ->path[i] = 0; if (path[i]) return PX_E_ARG; }
  PX_REQ->cmd = cmd; PX_REQ->arg[0] = a0; PX_REQ->arg[1] = a1; PX_REQ->arg[2] = a2; PX_REQ->arg[3] = 0; PX_REQ->seq = ++seq; dsb();
  u8 b = (u8)(0x80 | (seq & 0x7F)); R8(SYNC + 1) = b; u64 t = ticks64(), end = t + (u64)PX_TIMEOUT_US * (HZ / 1000000);
  while (R8(SYNC) != b || PX_RSP->seq != seq) {
    u64 n = ticks64(); if (PX_RSP->dead || n > end) { dead = true; return PX_E_IO; }
    if (n - t > HZ / 2000 && thr_self() != T_LOADER) thr_yield_tick();               // the loader has the lowest priority and may just wait
  }
  dmb(); if (aux) *aux = PX_RSP->aux; return PX_RSP->result;
}
int px_call(u32 cmd, const char *path, u32 a0, u32 a1, u32 a2, const void *out, u32 nout, void *in, u32 *aux) {
  if (!mtx_lock(&lock, 0)) return PX_E_IO;
  if (out && !px_dead()) copy_out(PX_DATA, out, nout);
  int r = raw(cmd, path, a0, a1, a2, aux); if (in && r > 0) { if ((u32)r > a2) r = PX_E_IO; else copy_in(in, PX_DATA, (u32)r); }
  if (cmd == PX_PREPARE_REBOOT || cmd == PX_PREPARE_POWEROFF) dead = true;          // the ARM9 has stopped now
  mtx_unlock(&lock); return r;
}
int px_list(const char *path, u32 skip, void *buf, u32 cap, u32 *more) { // copies the records, checked, into buf
  mtx_lock(&lock, 0); int n = raw(PX_LIST, path, skip, 0, 0, more); u32 at = 0;
  for (int i = 0; i < n; i++) { const volatile px_dirent *d = (const volatile px_dirent *)(PX_DATA_ADDR + at); u32 k = at + 8 < PX_DATA_SIZE ? d->rec : 0; if (k < 12 || (k & 3) || at + k > PX_DATA_SIZE || at + k > cap) { n = PX_E_IO; break; } at += k; }
  if (n > 0) copy_in(buf, PX_DATA, at);
  mtx_unlock(&lock); return n;
}
int px_log(char *o, int cap) { if (!px_ok) return 0; u32 n = PX_RSP->log_len; dmb(); if (n > sizeof PX_RSP->log) n = sizeof PX_RSP->log; int k = 0; while (log_at < n && k < cap - 1) o[k++] = PX_RSP->log[log_at++]; o[k] = 0; return k; }
