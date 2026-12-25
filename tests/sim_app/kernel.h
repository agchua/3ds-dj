// Kernel objects and the interface between kernel.c, services.c and main.c.
#pragma once
#include "sim.h"
#define TICKS 268111856ull          // system clock
#define US(n) ((u64)(n) * 268111856ull / 1000000)
#define FOREVER (~0ull)
#define RES(level, summary, module, desc) ((u32)(level) << 27 | (u32)(summary) << 21 | (u32)(module) << 10 | (u32)(desc))
enum { E_HANDLE = 0xD8E007F7, E_TIMEOUT = 0x09401BFE, E_MEMORY = 0xC860180A, E_PRIO = 0xD9001BEA, E_NOPORT = 0xD88007FA, E_CLOSED = 0xC920181A };
typedef enum { T_NONE, T_EVENT, T_MUTEX, T_SEM, T_TIMER, T_ARBITER, T_THREAD, T_PROCESS, T_LIMIT, T_BLOCK, T_SESSION } otype;
typedef struct obj obj; typedef struct thread thread;
struct obj { otype type; int refs; const char *name; int kernel;   // kernel = made by a system module
  int sig, reset;                                                  // event, timer
  thread *owner; int locks; int count, max;                        // mutex, semaphore
  u64 due, interval;                                               // timer (ticks)
  u32 addr, size, my, other, mapped; u8 *mem; obj *mapper;         // memory block; mapped = address in the program
  int svc; void *data; u64 pos; u32 sent;                          // session
  thread *th; };
enum { S_READY, S_WAIT, S_IPC, S_ARB, S_DEAD };
struct thread { obj *o; cpu c; int id, prio, core, state; u64 seq, wake; obj *w[64]; int nw, all; u32 arb; u32 entry, top, minsp; const char *name;
  u64 cycles, svcs, svccyc, waits; u32 lastsvc, tls; };
typedef struct { u64 t, cyc; thread *cur; int unit; u64 busy; } core_t; // t in thirds of a tick; unit = thirds of a tick per cycle
extern core_t cores[4]; extern thread *threads[64]; extern int nthreads; extern int ncores, is_new, cpu_limit; extern u64 now3;
extern int running; extern const char *end_reason; extern u32 commit_now, commit_max, mem_limit;
#define NOW (now3 / 3)
typedef void (*evfn)(u64 t, u32 arg);
void at(u64 tick, evfn fn, u32 arg);

obj *obj_new(otype t, const char *name); obj *event_new(const char *name, int reset);
u32 handle_new(obj *o); obj *handle_get(u32 h); void handle_drop(u32 h); int handles_open(void); void handles_report(void);
void obj_signal(obj *o); void thread_ready(thread *t); void ipc_done(thread *t, u64 delay);
void kernel_init(u32 text, u32 ro, u32 data, u32 total); void kernel_run(u64 until); void map_static(u32 addr, u32 size, u8 *mem, int perm);
thread *thread_new(u32 entry, u32 arg, u32 sp, int prio, int core, const char *name);
int  range_ok(u32 a, u32 n, int perm); void need_range(u32 a, u32 n, int perm, const char *what);
u8  *phys(u32 pa, u32 n); u32 linear_pa(u32 va, u32 n, const char *what); int linear_owned(u32 pa, u32 n); // physical address helpers
const char *sym(u32 pc); // function name and offset

// ---- requests ----
typedef struct { thread *t; obj *s; u32 *cb, hdr, cmd, nn, nt, w[66]; struct { u32 a, n; int on; } st[16]; struct { u32 a, n, perm; } map[4]; int nmap; obj *h[8]; int nh, pid; } req;
void reply(req *r, u32 result, int normal, int trans); // starts a reply: header, result; other words become garbage
void reply_static(req *r, int at, int id, const void *p, u32 n);
void service_call(req *r);                              // services.c; answers and calls ipc_done
int  service_open(const char *name, obj **out);         // 0 = no such service
int  port_open(const char *name, obj **out);
void services_init(void); void services_exit_check(void);
