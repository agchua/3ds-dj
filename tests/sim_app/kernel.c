// Memory, threads, waiting and supervisor calls. Behaviour from 3dbrew (SVC, Kernel ABI, Multi-threading),
// libctru's use of the calls, and error values as documented there. Everything a correct program never
// does ends the run with a message instead of an error code.
#include "kernel.h"
u8 *fcram, *rpt[PAGES], *wpt[PAGES], dirty[FCRAM_MAX >> 5], fresh[FCRAM_MAX >> 5]; u32 linear_base = 0x30000000, code_base, code_size;
core_t cores[4]; thread *threads[64]; int nthreads, ncores = 2, is_new, cpu_limit, running = 1; const char *end_reason = "time over"; u64 now3; static u64 seq = 1; static thread *cur;
u32 commit_now, commit_max, mem_limit = 0x04000000;
enum { M_FREE, M_CODE, M_HEAP, M_LINEAR, M_SHARED, M_STACK, M_STATIC };
static u8 mstate[PAGES], used[FCRAM_MAX >> 12];
#define PG(a) ((a) >> 12)

// ---- timed events ----
static struct { u64 t; evfn f; u32 a; } evs[256]; static int nev;
void at(u64 t, evfn f, u32 a) { if (nev == 256) stop("simulator: event list full"); evs[nev].t = t; evs[nev].f = f; evs[nev++].a = a; }
static u64 next_event(void) { u64 n = FOREVER; for (int i = 0; i < nev; i++) if (evs[i].t < n) n = evs[i].t; for (int i = 0; i < nthreads; i++) if (threads[i]->state != S_READY && threads[i]->state != S_DEAD && threads[i]->wake < n) n = threads[i]->wake; return n; }

// ---- memory ----
int range_ok(u32 a, u32 n, int perm) { if (!n) return 1; if (a + n - 1 < a) return 0; for (u32 p = PG(a); p <= PG(a + n - 1); p++) if ((perm & R_ && !rpt[p]) || (perm & W_ && !wpt[p])) return 0; return 1; }
void need_range(u32 a, u32 n, int perm, const char *what) { if (!range_ok(a, n, perm)) stop("%s: buffer %08X + %X is not %s memory of the program", what, a, n, perm & W_ ? "writable" : "readable"); }
static void map_page(u32 p, u8 *m, int perm, int st) { rpt[p] = perm & R_ ? m : NULL; wpt[p] = perm & W_ ? m : NULL; mstate[p] = (u8)st; }
void map_static(u32 a, u32 n, u8 *m, int perm) { for (u32 o = 0; o < n; o += 0x1000) map_page(PG(a + o), m + o, perm, M_STATIC); }
static u32 top_page(void) { return mem_limit >> 12; }
static int alloc_top(void) { for (int p = (int)top_page() - 1; p >= 0; p--) if (!used[p]) { used[p] = 1; return p; } return -1; }
static int alloc_run(u32 n) { for (u32 p = 0, k = 0; p < top_page(); p++) { k = used[p] ? 0 : k + 1; if (k == n) { memset(used + p + 1 - n, 1, n); return (int)(p + 1 - n); } } return -1; }
static void commit(u32 n) { commit_now += n; if (commit_now > commit_max) commit_max = commit_now; }
static void map_new(u32 a, u32 n, int perm, int st, int fill) { for (u32 o = 0; o < n; o += 0x1000) { int p = alloc_top(); if (p < 0) stop("out of memory while loading"); memset(fcram + ((u32)p << 12), fill, 0x1000); map_page(PG(a + o), fcram + ((u32)p << 12), perm, st); } commit(n); }
u8 *phys(u32 pa, u32 n) { if (pa >= 0x20000000 && pa - 0x20000000 + (u64)n <= FCRAM_MAX) return fcram + (pa - 0x20000000); return NULL; }
int linear_owned(u32 pa, u32 n) { u32 a = pa - 0x20000000 + linear_base; if (!n) return 1; for (u32 p = PG(a); p <= PG(a + n - 1); p++) if (mstate[p] != M_LINEAR) return 0; return 1; }
u32 linear_pa(u32 a, u32 n, const char *what) { u32 pa = a - linear_base + 0x20000000; if (a - linear_base >= FCRAM_MAX || !linear_owned(pa, n)) stop("%s: %08X + %X is not inside the linear heap", what, a, n); return pa; }
static u32 control_memory(u32 op, u32 a0, u32 a1, u32 n, u32 perm, u32 *out) {
  if ((a0 | a1 | n) & 0xFFF) stop("ControlMemory: address or size not page aligned (%X %X %X)", a0, a1, n);
  if (perm & ~3u) stop("ControlMemory: permission %X", perm); int lin = op >> 16 & 1; if (op & ~0x100FFu) stop("ControlMemory: operation %X", op); if (!n) stop("ControlMemory: size 0");
  switch (op & 0xFF) {
  case 1: { u32 bytes = n; int st = mstate[PG(a0)]; if (st != M_HEAP && st != M_LINEAR) stop("ControlMemory free: %08X was not allocated", a0);
    for (u32 o = 0; o < n; o += 0x1000) { u32 p = PG(a0 + o); if (mstate[p] != st) stop("ControlMemory free: %08X + %X is only partly allocated", a0, n); used[(rpt[p] - fcram) >> 12] = 0; map_page(p, NULL, 0, M_FREE); } commit_now -= bytes; *out = a0; return 0; }
  case 3: { if (perm != 3) stop("ControlMemory commit: permission %X, expected 3", perm); if (a1) stop("ControlMemory commit: second address must be 0");
    if (commit_now + n > mem_limit) { note("ControlMemory: %X bytes more than the limit allows", n); return E_MEMORY; }
    if (lin) { if (a0) stop("linear ControlMemory: address must be 0"); int p = alloc_run(n >> 12); if (p < 0) { note("ControlMemory: no contiguous block of %X", n); return E_MEMORY; } a0 = linear_base + ((u32)p << 12); memset(fcram + ((u32)p << 12), 0, n); memset(dirty + ((u32)p << 7), 0, n >> 5); for (u32 o = 0; o < n; o += 0x1000) map_page(PG(a0 + o), fcram + ((u32)p << 12) + o, 3, M_LINEAR); commit(n); }
    else { if (a0 < 0x08000000 || a0 + (u64)n > 0x0E000000) stop("ControlMemory: heap address %08X + %X outside 08000000-0E000000", a0, n); for (u32 o = 0; o < n; o += 0x1000) if (mstate[PG(a0 + o)]) stop("ControlMemory: %08X already in use", a0 + o); map_new(a0, n, 3, M_HEAP, 0); }
    *out = a0; return 0; }
  default: stop("ControlMemory operation %X is not simulated", op); } }

// ---- objects and handles ----
static struct { obj *o; u32 gen; } table[0x200]; static u32 gen = 1; static int count[16];
static const int limits[16] = { [T_EVENT] = 32, [T_MUTEX] = 32, [T_SEM] = 8, [T_TIMER] = 8, [T_ARBITER] = 2, [T_THREAD] = 32, [T_BLOCK] = 16 };
static const char *const tnames[] = { "?", "event", "mutex", "semaphore", "timer", "arbiter", "thread", "process", "resource limit", "memory block", "session" };
static obj process = { .type = T_PROCESS, .name = "process", .refs = 1 };
obj *obj_new(otype t, const char *n) { obj *o = calloc(1, sizeof *o); o->type = t; o->name = n; return o; }
obj *event_new(const char *n, int reset) { obj *o = obj_new(T_EVENT, n); o->reset = reset; o->kernel = 1; return o; }
static obj *user_obj(otype t, const char *n) { if (count[t] >= limits[t]) stop("limit reached: more than %d objects of type %s", limits[t], tnames[t]); count[t]++; return obj_new(t, n); }
u32 handle_new(obj *o) { for (u32 i = 0; i < 0x200; i++) if (!table[i].o) { table[i].o = o; o->refs++; gen = gen % 0x7FFF + 1; table[i].gen = gen; return i << 15 | gen; } stop("handle table full (512 handles)"); }
obj *handle_get(u32 h) { if (h == 0xFFFF8000) return cur->o; if (h == 0xFFFF8001) return &process; u32 i = h >> 15; return i < 0x200 && table[i].o && table[i].gen == (h & 0x7FFF) ? table[i].o : NULL; }
static obj *want(u32 h, otype t, const char *what) { obj *o = handle_get(h); if (!o) stop("%s: handle %08X is not open", what, h); if (t && o->type != t) stop("%s: handle %08X is a %s (%s), expected a %s", what, h, tnames[o->type], o->name, tnames[t]); return o; }
void session_closed(obj *o);
void handle_drop(u32 h) { obj *o = handle_get(h); if (!o || h >= 0xFFFF8000) stop("CloseHandle: handle %08X is not open", h); table[h >> 15].o = NULL; if (--o->refs == 0) { if (!o->kernel && o->type < 16) count[o->type]--; if (o->type == T_SESSION) session_closed(o); if (o->type == T_MUTEX && o->owner) note("mutex closed while locked"); } }
int handles_open(void) { int n = 0; for (int i = 0; i < 0x200; i++) n += table[i].o != NULL; return n; }
void handles_report(void) { for (int i = 0; i < 0x200; i++) if (table[i].o) printf("  open at the end: %s %s\n", tnames[table[i].o->type], table[i].o->name ? table[i].o->name : ""); }

// ---- threads ----
void cores_break_exclusive(cpu *self, u32 a, u32 n) { for (int k = 0; k < ncores; k++) if (cores[k].cur && &cores[k].cur->c != self) { cpu *c = &cores[k].cur->c; if (c->ex_on && c->ex_addr < a + n && a < c->ex_addr + c->ex_size) c->ex_on = 0; } }
thread *thread_new(u32 entry, u32 arg, u32 sp, int prio, int core, const char *name) {
  if (nthreads == 32) stop("simulator: more than 32 threads in one run"); thread *t = calloc(1, sizeof *t); t->o = user_obj(T_THREAD, name); t->o->th = t; t->id = nthreads; t->name = name; t->prio = prio; t->core = core; t->entry = entry; t->top = t->minsp = sp; t->tls = 0x1FF82000 + 0x200 * (u32)nthreads;
  for (int i = 0; i < 15; i++) t->c.r[i] = 0xDEAD0000u + (u32)i; for (int i = 0; i < 32; i++) t->c.s[i] = 0x7F812345; t->c.r[0] = arg; t->c.r[13] = sp; t->c.r[15] = entry & ~1u; t->c.thumb = entry & 1; t->c.tls = t->tls; t->c.fpscr = 0x03C00000; t->c.zres = 1; // the kernel starts threads in round-to-zero mode
  if ((t->tls & 0xFFF) == 0 && !rpt[PG(t->tls)]) { map_new(t->tls, 0x1000, 3, M_STATIC, 0xCD); }
  t->state = S_READY; t->seq = seq++; threads[nthreads++] = t; return t; }
static int eff_prio(thread *t) { int p = t->prio; for (int i = 0; i < nthreads; i++) if (threads[i]->state == S_WAIT) for (int k = 0; k < threads[i]->nw; k++) if (threads[i]->w[k]->type == T_MUTEX && threads[i]->w[k]->owner == t && threads[i]->prio < p) p = threads[i]->prio; return p; }
void thread_ready(thread *t) { t->state = S_READY; t->seq = seq++; t->wake = FOREVER; t->nw = 0; }
void ipc_done(thread *t, u64 delay) { t->state = S_IPC; t->wake = NOW + delay; t->c.r[0] = 0; }
static int can(thread *t, obj *o) { switch (o->type) { case T_EVENT: case T_TIMER: return o->sig; case T_MUTEX: return !o->owner || o->owner == t; case T_SEM: return o->count > 0; case T_THREAD: return o->th->state == S_DEAD; default: stop("waiting for a %s (%s)", tnames[o->type], o->name); } }
static void take(thread *t, obj *o) { if ((o->type == T_EVENT || o->type == T_TIMER) && o->reset != 1) o->sig = 0; else if (o->type == T_MUTEX) o->owner = t, o->locks++; else if (o->type == T_SEM) o->count--; }
static int try_wait(thread *t) { if (t->all) { for (int i = 0; i < t->nw; i++) if (!can(t, t->w[i])) return 0; for (int i = 0; i < t->nw; i++) take(t, t->w[i]); t->c.r[1] = 0; } else { int i = 0; while (i < t->nw && !can(t, t->w[i])) i++; if (i == t->nw) return 0; take(t, t->w[i]); t->c.r[1] = (u32)i; } t->c.r[0] = 0; return 1; }
static void wake_waiters(obj *o) { for (;;) { thread *b = NULL; for (int i = 0; i < nthreads; i++) { thread *t = threads[i]; if (t->state != S_WAIT) continue; int hit = 0; for (int k = 0; k < t->nw; k++) hit |= t->w[k] == o; if (hit && (!b || t->prio < b->prio || (t->prio == b->prio && t->seq < b->seq)) && can(t, o)) { int ok = 1; if (t->all) for (int k = 0; k < t->nw; k++) ok &= can(t, t->w[k]); if (ok) b = t; } } if (!b) return; if (!try_wait(b)) return; thread_ready(b); } }
void obj_signal(obj *o) { if (o->type != T_EVENT && o->type != T_TIMER) stop("signal of a %s", tnames[o->type]); o->sig = 1; wake_waiters(o); if (o->reset == 2) o->sig = 0; }
static void end_thread(thread *t) { t->state = S_DEAD; for (int i = 0; i < 0x200; i++) if (table[i].o && table[i].o->type == T_MUTEX && table[i].o->owner == t) { note("thread %s ended while it held mutex %s", t->name, table[i].o->name); table[i].o->owner = NULL; table[i].o->locks = 0; wake_waiters(table[i].o); } wake_waiters(t->o); }
static void start_wait(thread *t, u64 ns, int all) { t->all = all; if (try_wait(t)) { t->nw = 0; return; } if (!ns) { t->c.r[0] = E_TIMEOUT; t->nw = 0; return; } t->state = S_WAIT; t->seq = seq++; t->waits++; t->wake = (s64)ns < 0 ? FOREVER : NOW + (u64)((unsigned __int128)ns * TICKS / 1000000000ull) + 1; }
static void timer_fire(u64 t, u32 h) { (void)t; obj *o = handle_get(h); if (!o || o->type != T_TIMER || !o->due || o->due > NOW) return; obj_signal(o); if (o->interval) { o->due += o->interval; at(o->due, timer_fire, h); } else o->due = 0; }

// ---- requests ----
void reply(req *r, u32 res, int normal, int trans) { for (int i = 1; i < 64; i++) r->cb[i] = 0xBADC0DE0u + (u32)i; r->cb[0] = r->cmd << 16 | (u32)normal << 6 | (u32)trans; r->cb[1] = res; if ((s32)res < 0) note("%s command %04X answered %08X", r->s->name, r->cmd, res); }
void reply_static(req *r, int a, int id, const void *p, u32 n) { u32 d = r->cb[0x40 + 2 * id], to = r->cb[0x41 + 2 * id]; if ((d & 0x3C0F) != ((u32)id << 10 | 2)) stop("%s command %04X: no receive buffer %d prepared (descriptor %08X)", r->s->name, r->cmd, id, d); if (d >> 14 < n) stop("%s command %04X: receive buffer %d has %u bytes, answer has %u", r->s->name, r->cmd, id, d >> 14, n); need_range(to, n, W_, "static receive buffer"); for (u32 i = 0; i < n; i++) wpt[PG(to + i)][(to + i) & 0xFFF] = ((const u8 *)p)[i]; r->cb[a] = n << 14 | (u32)id << 10 | 2; r->cb[a + 1] = to; }
static void request(thread *t, u32 h) {
  obj *s = want(h, T_SESSION, "SendSyncRequest"); static req r; memset(&r, 0, sizeof r); r.t = t; r.s = s; r.cb = (u32 *)(void *)(rpt[PG(t->tls)] + ((t->tls + 0x80) & 0xFFF)); r.hdr = r.cb[0]; r.cmd = r.hdr >> 16; r.nn = r.hdr >> 6 & 63; r.nt = r.hdr & 63; s->sent++;
  if (r.hdr & 0xF000) stop("%s: reserved bits in header %08X", s->name, r.hdr); if (r.nn + r.nt + 1 > 64) stop("%s: header %08X is longer than the command buffer", s->name, r.hdr); memcpy(r.w, r.cb, 256);
  for (u32 i = r.nn + 1, e = r.nn + r.nt + 1; i < e;) { u32 d = r.w[i++];
    if (!(d & 2) && !(d & 8)) { u32 n = (d >> 26) + 1; if (d & 0x03FFFFCF) stop("%s command %04X: bad handle descriptor %08X", s->name, r.cmd, d); if (d & 0x20) { r.pid = 1; r.cb[i] = r.w[i] = 0x2A; i++; continue; }
      while (n--) { if (i >= e) stop("%s command %04X: handles run past the header count", s->name, r.cmd); u32 x = r.w[i++]; obj *o = x ? handle_get(x) : NULL; if (x && !o) stop("%s command %04X: handle %08X in the request is not open", s->name, r.cmd, x); if (r.nh == 8) stop("too many handles"); r.h[r.nh++] = o; if (d & 0x10 && x) handle_drop(x); } }
    else if (i >= e) stop("%s command %04X: descriptor %08X without pointer", s->name, r.cmd, d);
    else if (d & 8) { u32 n = d >> 4, p = d >> 1 & 3; if (d & 1 || !p) stop("%s command %04X: bad buffer descriptor %08X", s->name, r.cmd, d); need_range(r.w[i], n, (p & 1 ? R_ : 0) | (p & 2 ? W_ : 0), "mapped buffer"); if (r.nmap == 4) stop("too many buffers"); r.map[r.nmap].a = r.w[i++]; r.map[r.nmap].perm = p; r.map[r.nmap++].n = n; }
    else { u32 id = d >> 10 & 15, n = d >> 14; if (d & 0x3FD) stop("%s command %04X: bad static descriptor %08X", s->name, r.cmd, d); need_range(r.w[i], n, R_, "static buffer"); r.st[id].a = r.w[i++]; r.st[id].n = n; r.st[id].on = 1; } }
  t->state = S_IPC; t->wake = FOREVER; service_call(&r); }

// ---- supervisor calls ----
static u32 cost(u32 n) { switch (n) { case 0x32: return 5825; case 0x24: return 4005; case 0x25: return 6918; case 0x0A: return 946; case 0x28: return 340; case 0x18: return 3285; case 0x19: return 1389; case 0x23: return 2937; case 0x08: return 5214; case 0x17: return 4329; case 0x14: return 1324; case 0x22: return 5664; case 0x1B: return 5163; default: return 1000; } }
static void svc(thread *t, u32 n) {
  cpu *c = &t->c; u32 a0 = c->r[0], a1 = c->r[1], a2 = c->r[2], a3 = c->r[3], a4 = c->r[4]; u32 pre = cost(n); c->now += pre; t->svccyc += pre; t->svcs++; t->lastsvc = n; c->ex_on = 0; if (c->r[13] < t->minsp) t->minsp = c->r[13];
  c->r[1] = 0xBAD00001; c->r[2] = 0xBAD00002; c->r[3] = 0xBAD00003; c->r[12] = 0xBAD0000C; c->r[0] = 0;
  switch (n) {
  case 0x01: { u32 out = 0; c->r[0] = control_memory(a0, a1, a2, a3, a4, &out); c->r[1] = out; break; }
  case 0x03: running = 0; end_reason = "ExitProcess"; t->state = S_DEAD; break;
  case 0x08: { int core = (s32)a4; if ((s32)a0 > 0x3F || (s32)a0 < 0) stop("CreateThread: priority %d out of range", (s32)a0); if (a0 < 0x18) stop("CreateThread: priority %02X is stronger than an application may use (18)", a0); if (a3 & 7) stop("CreateThread: stack top %08X not 8 byte aligned", a3); if (core == -2 || core == -1) core = 0; if (core < 0 || core > 3) stop("CreateThread: core %d", core);
    need_range(a3 - 64, 64, W_, "thread stack"); if (a1 - code_base >= code_size) stop("CreateThread: entry %08X is not program code", a1);
    if (core == 3 || (core == 2 && !is_new)) { note("CreateThread: core %d refused", core); c->r[0] = E_PRIO; break; } if (core == 1 && !cpu_limit) { note("CreateThread: core 1 refused, no CPU time limit was set"); c->r[0] = E_PRIO; break; }
    u32 fn = a1; for (u32 o = 0; o < 16; o += 4) if (range_ok(a2 + o, 4, R_) && !(a2 & 3)) { u32 v = rd32(a2 + o); if (v - code_base < code_size && strcmp(sym(a1), "work")) { fn = v; break; } } // a common start routine gets the real function in its argument
    thread *x = thread_new(a1, a2, a3, (int)a0, core, strdup(sym(fn))); c->r[1] = handle_new(x->o); break; }
  case 0x09: end_thread(t); break;
  case 0x0A: { u64 ns = (u64)a1 << 32 | a0; if (!ns) { t->seq = seq++; break; } t->state = S_ARB; t->arb = 0; t->wake = (s64)ns < 0 ? FOREVER : NOW + (u64)((unsigned __int128)ns * TICKS / 1000000000ull) + 1; t->waits++; break; }
  case 0x0B: c->r[1] = (u32)want(a1, T_THREAD, "GetThreadPriority")->th->prio; break;
  case 0x0C: { obj *o = want(a0, T_THREAD, "SetThreadPriority"); if (a1 < 0x18 || a1 > 0x3F) stop("SetThreadPriority: %X", a1); o->th->prio = (int)a1; break; }
  case 0x11: c->r[0] = (u32)t->core; break;
  case 0x13: { obj *o = user_obj(T_MUTEX, "program mutex"); if (a1) o->owner = t, o->locks = 1; c->r[1] = handle_new(o); break; }
  case 0x14: { obj *o = want(a0, T_MUTEX, "ReleaseMutex"); if (o->owner != t) stop("ReleaseMutex: %s is not held by this thread", o->name); if (!--o->locks) { o->owner = NULL; wake_waiters(o); } break; }
  case 0x15: { if ((s32)a1 < 0 || (s32)a2 < (s32)a1) stop("CreateSemaphore %d %d", a1, a2); obj *o = user_obj(T_SEM, "program semaphore"); o->count = (int)a1; o->max = (int)a2; c->r[1] = handle_new(o); break; }
  case 0x16: { obj *o = want(a1, T_SEM, "ReleaseSemaphore"); if (o->count + (int)a2 > o->max) stop("ReleaseSemaphore above its maximum"); c->r[1] = (u32)o->count; o->count += (int)a2; wake_waiters(o); break; }
  case 0x17: case 0x1A: { if (a1 > 2) stop("CreateEvent/Timer: reset type %X", a1); obj *o = user_obj(n == 0x17 ? T_EVENT : T_TIMER, "program event"); o->reset = (int)a1; c->r[1] = handle_new(o); break; }
  case 0x18: obj_signal(want(a0, T_EVENT, "SignalEvent")); break;
  case 0x19: want(a0, T_EVENT, "ClearEvent")->sig = 0; break;
  case 0x1B: { obj *o = want(a0, T_TIMER, "SetTimer"); s64 iv = (s64)((u64)a4 << 32 | a1), in = (s64)((u64)a3 << 32 | a2); if (iv < 0 || in < 0) stop("SetTimer: negative time"); o->interval = (u64)((unsigned __int128)iv * TICKS / 1000000000ull); o->due = NOW + (u64)((unsigned __int128)in * TICKS / 1000000000ull) + 1; at(o->due, timer_fire, a0); break; }
  case 0x1C: want(a0, T_TIMER, "CancelTimer")->due = 0; break;
  case 0x1D: want(a0, T_TIMER, "ClearTimer")->sig = 0; break;
  case 0x1E: { if (a1 & 0xFFF || a2 & 0xFFF || !a2) stop("CreateMemoryBlock: %08X + %X not page aligned", a1, a2); if (a0 & ~0x10000003u || a3 & ~3u) stop("CreateMemoryBlock: permissions %X %X", a3, a0); if (!a1) stop("CreateMemoryBlock: address 0 is not allowed for an application"); need_range(a1, a2, 3, "CreateMemoryBlock"); for (u32 o = 0; o < a2; o += 0x1000) if (mstate[PG(a1 + o)] != M_HEAP && mstate[PG(a1 + o)] != M_CODE) stop("CreateMemoryBlock: %08X is not normal heap", a1 + o);
    obj *o = user_obj(T_BLOCK, "program memory block"); o->addr = a1; o->size = a2; o->my = a3; o->other = a0; c->r[1] = handle_new(o); break; }
  case 0x1F: { obj *o = want(a0, T_BLOCK, "MapMemoryBlock"); if (!o->kernel) stop("MapMemoryBlock: the program maps its own block"); if (a1 & 0xFFF || a1 < 0x08000000 || a1 + (u64)o->size > 0x14000000) stop("MapMemoryBlock: address %08X", a1); if (a3 != 0x10000000) stop("MapMemoryBlock %s: other permission %X, a system block needs 10000000", o->name, a3); if (a2 & ~o->other || !(a2 & 1)) stop("MapMemoryBlock %s: permission %X not allowed (%X)", o->name, a2, o->other); if (o->mapped) stop("MapMemoryBlock %s: already mapped", o->name);
    for (u32 k = 0; k < o->size; k += 0x1000) { if (mstate[PG(a1 + k)]) stop("MapMemoryBlock %s: %08X already in use", o->name, a1 + k); map_page(PG(a1 + k), o->mem + k, (int)a2, M_SHARED); } o->mapped = a1; break; }
  case 0x20: { obj *o = want(a0, T_BLOCK, "UnmapMemoryBlock"); if (!o->mapped || o->mapped != a1) stop("UnmapMemoryBlock %s: not mapped at %08X", o->name, a1); for (u32 k = 0; k < o->size; k += 0x1000) map_page(PG(a1 + k), NULL, 0, M_FREE); o->mapped = 0; break; }
  case 0x21: c->r[1] = handle_new(user_obj(T_ARBITER, "arbiter")); break;
  case 0x22: { want(a0, T_ARBITER, "ArbitrateAddress"); if (a1 & 3) stop("ArbitrateAddress: %08X", a1); need_range(a1, 4, a2 == 2 || a2 == 4 ? 3 : 1, "ArbitrateAddress"); u64 ns = (u64)c->r[5] << 32 | a4;
    if (a2 == 0) { for (s32 k = (s32)a3; k; k--) { thread *b = NULL; for (int i = 0; i < nthreads; i++) if (threads[i]->state == S_ARB && threads[i]->arb == a1 && (!b || threads[i]->prio < b->prio)) b = threads[i]; if (!b) break; b->c.r[0] = 0; thread_ready(b); } break; }
    if (a2 > 4) stop("ArbitrateAddress: type %X", a2); s32 v = (s32)rd32(a1); if (v < (s32)a3) { if (a2 == 2 || a2 == 4) wr32(a1, (u32)v - 1); t->state = S_ARB; t->arb = a1; t->waits++; t->wake = a2 >= 3 && (s64)ns >= 0 ? NOW + (u64)((unsigned __int128)ns * TICKS / 1000000000ull) + 1 : FOREVER; t->c.r[0] = 0; } break; }
  case 0x23: handle_drop(a0); break;
  case 0x24: t->w[0] = want(a0, T_NONE, "WaitSynchronization"); t->nw = 1; start_wait(t, (u64)a3 << 32 | a2, 0); break;
  case 0x25: { if ((s32)a2 < 1 || a2 > 64) stop("WaitSynchronizationN: %d objects", (s32)a2); need_range(a1, a2 * 4, R_, "WaitSynchronizationN"); for (u32 i = 0; i < a2; i++) t->w[i] = want(rd32(a1 + i * 4), T_NONE, "WaitSynchronizationN"); t->nw = (int)a2; start_wait(t, (u64)a4 << 32 | a0, (int)(a3 & 1)); break; }
  case 0x27: c->r[1] = handle_new(want(a1, T_NONE, "DuplicateHandle")); break;
  case 0x28: c->r[0] = (u32)NOW; c->r[1] = (u32)(NOW >> 32); break;
  case 0x2D: { char nm[12] = { 0 }; int k = 0; for (; k < 12; k++) { need_range(a1 + (u32)k, 1, R_, "ConnectToPort"); if (!(nm[k] = (char)rpt[PG(a1 + (u32)k)][(a1 + (u32)k) & 0xFFF])) break; } if (k > 11) stop("ConnectToPort: name too long"); obj *s; if (!port_open(nm, &s)) { note("ConnectToPort: no port %s", nm); c->r[0] = E_NOPORT; break; } c->r[1] = handle_new(s); break; }
  case 0x32: request(t, a0); break;
  case 0x35: want(a1, T_PROCESS, "GetProcessId"); c->r[1] = 0x2A; break;
  case 0x38: { want(a1, T_PROCESS, "GetResourceLimit"); obj *o = obj_new(T_LIMIT, "resource limit"); o->kernel = 1; c->r[1] = handle_new(o); break; }
  case 0x39: case 0x3A: { want(a1, T_LIMIT, "GetResourceLimitValues"); need_range(a0, a3 * 8, W_, "GetResourceLimitValues"); need_range(a2, a3 * 4, R_, "GetResourceLimitValues"); for (u32 i = 0; i < a3; i++) { u32 k = rd32(a2 + i * 4); u64 v; if (k == 1) v = n == 0x39 ? mem_limit : commit_now; else stop("GetResourceLimitValues: type %u is not simulated", k); wr32(a0 + i * 8, (u32)v); wr32(a0 + i * 8 + 4, (u32)(v >> 32)); } break; }
  case 0x3C: stop("the program called Break(%u)", a0);
  case 0x3D: { need_range(a0, a1, R_, "OutputDebugString"); printf("[%8.3f] debug: ", (double)NOW / (double)TICKS); for (u32 i = 0; i < a1; i++) putchar(rpt[PG(a0 + i)][(a0 + i) & 0xFFF]); if (a1 && rpt[PG(a0 + a1 - 1)][(a0 + a1 - 1) & 0xFFF] != '\n') putchar('\n'); break; }
  default: stop("supervisor call %02X is not in the documented list for this program", n); } }

// ---- scheduler ----
static u64 *prof; u64 *kernel_prof(void) { return prof; }
static thread *pick(int k) { thread *b = NULL; int bp = 99; for (int i = 0; i < nthreads; i++) { thread *t = threads[i]; if (t->core != k || t->state != S_READY) continue; int p = eff_prio(t); if (p < bp || (p == bp && t->seq < b->seq)) b = t, bp = p; } return b; }
static void run_core(int k, u64 end) {
  core_t *q = &cores[k]; if (k == 1) { u64 w = q->t / 3 % 536224; if (w < 536224ull * (u32)(100 - cpu_limit) / 100) { if (q->cur) q->cur->c.ex_on = 0; q->t = end; return; } }
  while (q->t < end && running) { now3 = q->t; thread *t = pick(k); if (!t) { q->cur = NULL; q->t = end; return; }
    if (q->cur != t) { t->c.ex_on = 0; q->cyc += 300; q->t += 300 * (u64)q->unit; q->cur = t; if (q->t >= end) return; } cur = t; u64 b = q->cyc; t->c.now = b; u32 n = 0; int r = cpu_run(&t->c, b + (end - q->t + (u64)q->unit - 1) / (u64)q->unit + 1, &n);
    now3 = q->t + (t->c.now - b) * (u64)q->unit; if (r == RUN_SVC) svc(t, n); if (t->c.r[13] < t->minsp) t->minsp = t->c.r[13];
    u64 d = t->c.now - b; if (d > 60000) stop("simulator: one slice took %llu cycles (svc %02X, started %llu before the end)", (unsigned long long)d, n, (unsigned long long)(end - q->t)); q->cyc = t->c.now; q->t += d * (u64)q->unit; t->cycles += d; q->busy += d * (u64)q->unit; u32 o = t->c.r[15] - code_base; if (o < code_size && r == RUN_TIME) prof[o >> 2] += 1; } }
void kernel_init(u32 text, u32 ro, u32 data, u32 total) { (void)total; prof = calloc(code_size / 4 + 1, 8); code_base = 0x100000; map_new(code_base, text, 7, M_CODE, 0); map_new(code_base + text, ro, 3, M_CODE, 0); map_new(code_base + text + ro, data, 3, M_CODE, 0xCC); }
void kernel_run(u64 until) {
  for (int k = 0; k < ncores; k++) if (cores[k].t < now3) cores[k].t = now3; u64 g = now3;
  while (running && g < until * 3) { u64 e = next_event(), end = g + 6000; int any = 0; for (int k = 0; k < ncores; k++) any |= pick(k) != NULL; if (e != FOREVER && e * 3 < end) end = e * 3 > g ? e * 3 : g; else if (!any) { if (e == FOREVER) stop("every thread waits for something that never comes"); end = e * 3; } if (end > until * 3) end = until * 3;
    for (int k = 0; k < ncores; k++) if (end > g) run_core(k, end); g = end; now3 = g; if (!running) return;
    for (int i = 0; i < nthreads; i++) { thread *t = threads[i]; if (t->state != S_READY && t->state != S_DEAD && t->wake <= NOW) { if (t->state == S_WAIT) t->c.r[0] = E_TIMEOUT; else if (t->state == S_ARB) t->c.r[0] = t->arb ? E_TIMEOUT : 0; thread_ready(t); } }
    for (int i = 0; i < nev;) if (evs[i].t <= NOW) { u64 tt = evs[i].t; evfn f = evs[i].f; u32 a = evs[i].a; evs[i] = evs[--nev]; cur = NULL; f(tt, a); i = 0; } else i++; } }
void kernel_freeze(u64 to) { u64 d = to * 3 - now3; for (int k = 0; k < ncores; k++) cores[k].t += d; now3 += d; } // console asleep: nothing runs
void kernel_protect(u32 text, u32 ro) { for (u32 o = 0; o < text; o += 0x1000) wpt[PG(code_base + o)] = NULL; for (u32 o = 0; o < ro; o += 0x1000) wpt[PG(code_base + text + o)] = NULL; }
void kernel_stack(u32 top, u32 n) { map_new(top - n, n, 3, M_STACK, 0xCD); }
void kernel_page(u32 a) { map_new(a, 0x1000, 3, M_CODE, 0); }
