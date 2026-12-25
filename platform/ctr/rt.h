// Our own small runtime for a normal 3DS application. Every number in these files comes from docs/facts-app.md (its sources are listed there).
#pragma once
#include "dj.h"
// ---- kernel (svc.S). Results: negative = error
void svc_exit_process(void) __attribute__((noreturn)); void svc_exit_thread(void) __attribute__((noreturn)); void svc_sleep(i64 ns); i32 svc_release_mutex(u32 h); i32 svc_signal_event(u32 h); i32 svc_clear_event(u32 h);
i32 svc_map_block(u32 h, u32 addr, u32 mine, u32 other); i32 svc_unmap_block(u32 h, u32 addr); i32 svc_close(u32 h); i32 svc_set_priority(u32 h, i32 prio); u64 svc_tick(void); i32 svc_send(u32 session);
i32 svc_limit_max(i64 *out, u32 h, const u32 *types, i32 n); i32 svc_limit_now(i64 *out, u32 h, const u32 *types, i32 n); void svc_debug(const char *s, u32 n);
i32 svc_wait(u32 h, u32 unused, i64 ns); i32 svc_create_mutex(u32 *out, u32 locked); i32 svc_create_event(u32 *out, u32 reset); i32 svc_connect_port(u32 *out, const char *name); i32 svc_resource_limit(u32 *out, u32 process);
i32 svc_control_memory(u32 *out, u32 a0, u32 a1, u32 size, u32 op, u32 perm); i32 svc_create_thread(u32 *out, void (*entry)(void *), void *arg, void *stack_top, i32 prio, i32 core); i32 svc_create_block(u32 *out, u32 addr, u32 size, u32 mine, u32 other);
u8 *tls(void); void thread_entry(void *);
#define FOREVER (-1ll)
#define MS(n) ((i64)(n) * 1000000)
#define TICK_HZ 268111856u
#define CUR_PROCESS 0xFFFF8001u
#define R_TIMEOUT 0x09401BFE
#define DONT_CARE 0x10000000u
static inline u32 ldrex(volatile u32 *p) { u32 v; __asm__ volatile("ldrex %0,[%1]" : "=&r"(v) : "r"(p) : "memory"); return v; }
static inline u32 strex(volatile u32 *p, u32 v) { u32 f; __asm__ volatile("strex %0,%2,[%1]" : "=&r"(f) : "r"(p), "r"(v) : "memory"); return f; }
static inline void clrex(void) { __asm__ volatile("clrex" ::: "memory"); }
static inline void dsb(void) { u32 z = 0; __asm__ volatile("mcr p15,0,%0,c7,c10,4" :: "r"(z) : "memory"); }
// ---- service calls (srv.c). CALL checks at compile time that the number of words fits the header
i32 ipc_call(u32 session, u32 header, const u32 *w, u32 n, u32 *reply /*16 words or NULL*/);
#define IPC_WORDS(h) (((h) >> 6 & 63) + ((h) & 63))
#define CALL0(s, h, rep) ({ _Static_assert(IPC_WORDS(h) == 0, "words"); ipc_call(s, h, NULL, 0, rep); })
#define CALL(s, h, rep, ...) ({ const u32 w_[] = { __VA_ARGS__ }; _Static_assert(sizeof w_ / 4 == IPC_WORDS(h), "words"); ipc_call(s, h, w_, sizeof w_ / 4, rep); })
#define D_STATIC(size, id) ((u32)(size) << 14 | (u32)(id) << 10 | 2)
#define D_READ(size) ((u32)(size) << 4 | 0xA)    // the service reads our buffer
#define D_WRITE(size) ((u32)(size) << 4 | 0xC)   // the service writes into it
#define P(x) ((u32)(uintptr_t)(x))
extern u32 srv_session; i32 srv_init(void); i32 srv_get(u32 *out, const char *name);
// ---- threads, memory, log (hal_ctr.c)
typedef struct { void (*fn)(void *); void *arg; u32 handle; i32 core; } thread_t; // must stay valid while it runs
i32 thread_start_arg(thread_t *t, void (*fn)(void *), void *arg, void *stack, u32 stack_bytes, i32 prio, i32 core); // core -2 = the usual one (0)
#define thread_start(t, fn, st, n, prio, core) thread_start_arg(t, fn, NULL, st, n, prio, core)
void log_open(void); void log_step(const char *what, i32 result); void log_text(const char *s); void log_close(void); char *hex8(char *d, u32 v);
char *cat(char *d, const char *s);
typedef struct { const char *what; i32 r; } step_t; extern step_t steps[40]; extern int nsteps;   // what the start-up did, for the test page and error screen
enum { EXIT_BACK, EXIT_REBOOT, EXIT_OFF, EXIT_JUMP };
extern volatile bool exit_asked; extern int exit_kind; extern u64 exit_title;
// ---- gsp.c
i32 gsp_init(void); void gsp_exit(void); void gsp_flush(const void *p, u32 n); void gsp_present(int screen, const void *l, const void *r, u32 format);
int gsp_vblanks(void); bool gsp_pending(void); bool gsp_wait(int ms); void gsp_black(int on); void gsp_right_away(void); void gsp_right_back(void); extern u32 gsp_handle; extern bool gsp_first_user;
#define FMT_TOP2D 0x142u
#define FMT_TOP3D 0x122u
#define FMT_BOTTOM 0x102u
// ---- hid.c
i32 hid_init(bool n3ds); void hid_exit(void); void hid_read(input_t *in); void hid_accel(bool on);
// ---- fs.c
i32 fs_init(void); void fs_exit(void); void fs_sync(int fd); i32 fs_title_name(u64 tid, u32 media, char *out, int cap);
// ---- csnd.c : audio thread and ring buffer
i32 snd_init(void *linear /*SND_LINEAR bytes*/, bool n3ds); void snd_exit(void); void snd_pause(bool on); extern void (*volatile snd_source)(i16 *lr, int frames);
#define SND_RING 8192u
#define SND_LINEAR (SND_RING * 2 * 2 + 0x2000)   // two rings and 4096 samples of silence for the clock test
typedef struct { u32 mask, info[3], late, lead, blocks; int chl, chr, chx; i32 core, err; u32 clock /*ticks per sample x 10, 0 = not known yet, all ones = never ended*/, nplace; i32 place0, place; /*reported minus calculated position, first and last*/ } snd_info; extern volatile snd_info snd;
void snd_clock(void);                    // self-test: compares the clock of the sound hardware with the system ticks, about 4 s
void snd_probe(void);                    // asks the sound module for the state of our left channel (answer in snd.info a moment later)
// ---- mic.c
void mic_memory(void *page_aligned, u32 bytes); u32 mic_total(void); extern i32 mic_err; void mic_exit(void);
// ---- apt.c
i32 apt_init(void); bool apt_step(void); bool apt_homebrew(void); i32 apt_cpu_limit(u32 percent); bool apt_is_n3ds(void); bool apt_menu_there(void); void apt_leave(int kind, u64 title) __attribute__((noreturn)); 
#define APT_SEEN 6
extern volatile u8 apt_seen[2][APT_SEEN]; extern volatile u32 apt_events; extern volatile bool apt_busy; // music is playing: refuse sleep when the lid closes
// ---- ptm.c
void ptm_init(void); void ptm_speed(void); i32 ptm_power(bool off); int ptm_battery(void); i32 am_list(u32 media, u64 *ids, u32 max, u32 *n); void ptm_exit(void); extern i32 mcu_err;
// ---- selftest.c
void selftest(void);   // returns when START is pressed
// ---- main_ctr.c
typedef struct { surf_t top, topr, bot; bool stereo, n3ds; input_t in; u32 back, draw_us, linear, heap, heap_bytes, free_bytes; int behind; i32 loader_core; } video_t; extern video_t vid;  // surfaces of the picture being drawn
void vid_begin(void); void vid_end(int vblanks); // read the input and choose the hidden buffers; show them after at least that many vertical blanks
bool error_page(const char *what, i32 r, bool can_go_on); // true = go on
