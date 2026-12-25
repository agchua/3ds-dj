// Private header of the bare-metal ARM11 side. Register facts: docs/facts-bare-arm11.md (section numbers in the comments below refer to it).
#pragma once
#ifdef NO_FLOAT                        // sys.c: compiled without VFP, so without core/dj.h, whose helpers use floats
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
typedef uint8_t u8; typedef uint16_t u16; typedef uint32_t u32; typedef uint64_t u64; typedef int16_t i16; typedef int32_t i32; typedef int64_t i64;
#else
#include "dj.h"
#include "../pxi_proto.h"
#endif
#define R8(a)  (*(volatile u8 *)(a))
#define R16(a) (*(volatile u16 *)(a))
#define R32(a) (*(volatile u32 *)(a))
static inline void dsb(void) { __asm__ volatile("mcr p15,0,%0,c7,c10,4" :: "r"(0) : "memory"); }
static inline void dmb(void) { __asm__ volatile("mcr p15,0,%0,c7,c10,5" :: "r"(0) : "memory"); }
static inline u32 irq_off(void) { u32 c; __asm__ volatile("mrs %0,cpsr\n\tcpsid i" : "=r"(c) :: "memory"); return c; }
static inline void irq_back(u32 c) { __asm__ volatile("msr cpsr_c,%0" :: "r"(c) : "memory"); }

// ---- sys.c: MMU, interrupts, time, threads, mutexes
#define TICK 131072u                   // timer steps per tick (0.978 ms); 8 ticks are exactly BLK frames (section 4.3)
#define HZ 134055928u                  // timer input
enum { T_AUDIO, T_MAIN, T_VIZ, T_LOADER, T_AHEAD, T_IDLE, T_COUNT }; // number = priority, 0 first
extern bool sys_crashed; extern volatile u32 sys_ticks, sys_switches; extern u32 clk_mul;
void mmu_setup(void); void sys_init(void);
void clk_set(u32 mul);                 // 1 = 268 MHz; 2 or 3 when the loader left a faster New 3DS clock on
u64  ticks64(void);                    // timer steps since start, 134 MHz
void udelay(u32 us);                   // busy wait, works everywhere, also with interrupts off
void msleep(u32 ms);                   // gives the CPU to other threads
void thr_start(int id, void (*fn)(void), void *stack, u32 bytes); void thr_yield_tick(void); void thr_wait_block(void); int thr_self(void); extern volatile bool thr_ahead_first; // T_AHEAD goes before the loader
u32  thr_stack_left(int id);
typedef struct { volatile u32 held; } mtx; bool mtx_lock(mtx *m, u32 ms /*0 = for ever*/); void mtx_unlock(mtx *m);
void cache_clean_all(void);
void copy_in(void *dst, const void *src_aligned, u32 n); void copy_out(void *dst_aligned, const void *src, u32 n); // for uncached memory: bursts on the aligned side
void irq_on(int id);
// ---- lcd.c
enum { TOP, BOT };
bool lcd_init(bool screens_on); extern bool lcd_ok, lcd_is3d;
#ifndef NO_FLOAT
surf_t lcd_back(int scr, int eye); surf_t lcd_over(void); void input_poll(input_t *in);
#endif
void lcd_show(int scr); void lcd_wait(int scr);   // draw into back, show, wait until the old picture is free
void lcd_over_show(bool on);  // one extra picture for the bottom screen: boot log, power menu, exceptions
void lcd_3d(bool on); void lcd_black(bool on); u32 lcd_line(int scr); void lcd_fill(u32 rgb /*0x00BBGGRR, 0xFFFFFFFF = off*/);
u32  lcd_measure(void);                // timer steps for 4 pictures
// ---- i2c.c : I2C buses and the MCU
extern bool mcu_ok; extern u8 mcu_model, mcu_ver[2];
bool i2c_read(int bus, u8 dev, int reg /*-1 none*/, u8 *out, int n);
bool mcu_read(u8 reg, u8 *out, int n); bool mcu_write(u8 reg, const u8 *d, int n);   // the write side has a white list
bool mcu_init(void); void mcu_led(u8 r, u8 g, u8 b); void mcu_acc(bool on);
bool ext_init(void); bool ext_read(u8 out[4]);       // New 3DS: ZL, ZR, C-stick
// ---- codec.c : SPI, touch, circle pad, sound path
typedef struct { bool ok, pen; i16 x, y, cx, cy; } adc_t; extern bool codec_ok; extern u8 codec_err;
bool codec_init(void); void codec_adc(adc_t *a); void codec_jack(void); extern bool codec_phones; void codec_mic(bool on); void codec_off(void);
// ---- sound.c
extern void (*volatile snd_fill)(i16 *lr, int frames); extern bool snd_ok, snd_posreg; extern volatile u32 snd_late, snd_blocks; extern volatile i32 snd_drift;
#define MIC_N 8192
extern i16 mic_buf[MIC_N]; extern volatile u32 mic_w, mic_over; bool mic_on(void); void mic_off(void); extern u32 mic_rate; // measured by mic_on, samples per second
bool snd_init(void); void snd_thread(void); void snd_off(void); void mic_irq(void);
// ---- pxi.c
extern bool px_ok; bool px_start(void); bool px_dead(void);
int  px_call(u32 cmd, const char *path, u32 a0, u32 a1, u32 a2, const void *out, u32 nout, void *in, u32 *aux); // in: receives min(result, a2) bytes
int  px_list(const char *path, u32 skip, void *buf, u32 cap, u32 *more); int px_log(char *out, int cap);          // new ARM9 log text
// ---- hal_bare.c
extern struct ev_s { bool power, home, closed; } hw_ev; extern u8 hw_volume, hw_slider; extern int hw_battery;
void input_init(void); void power_go(int what) __attribute__((noreturn)); extern volatile int power_want; /* -1 none, else as hal_power */
#define BIGBSS __attribute__((section(".fcbss,\"aw\",%nobits@"), aligned(32))) // large buffers: FCRAM instead of AXI, not zeroed
// ---- main_bare.c
void blog(const char *s, int st /*0 plain, 1 ok, 2 failed, 3 note*/); void NORET_exc(u32 kind, u32 *f) __attribute__((noreturn));
