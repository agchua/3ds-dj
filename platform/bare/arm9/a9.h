// Private header of the ARM9 side.
#pragma once
#include "fat.h"
#include "../pxi_proto.h"
#define R8(a)  (*(volatile u8 *)(a))
#define R16(a) (*(volatile u16 *)(a))
#define R32(a) (*(volatile u32 *)(a))
#define HZ9 67027964u                              // timer and SD controller input clock
#define MS(x) ((u64)(x) * 67028u)
u64  ticks(void);                                  // HZ9 per second, since start
static inline bool late(u64 end) { return ticks() > end; }
void wait_ms(u32 ms);
void say(const char *s);                           // one line for the ARM11's boot screen
void say_n(const char *s, u32 v, bool hex, const char *t);
void halt(void) __attribute__((noreturn));
static inline void drain(void) { __asm__ volatile("mcr p15,0,%0,c7,c10,4" :: "r"(0) : "memory"); }
// sd.c
bool sd_start(void);                               // everything up to the first readable sector
void sd_stop(void);                                // waits until the card is ready, then refuses every further command
bool sd_dead(void), sd_readonly(void); u32 sd_sectors(void);
