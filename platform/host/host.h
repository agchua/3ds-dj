// The machine behind core/ on a PC (Windows or POSIX): files, clock, microphone from a WAV file. No sound output and no window.
#pragma once
#include "dj.h"
void host_init(const char *sd_folder, const char *mic_wav /*NULL = no microphone*/);   // "sdmc:/x" becomes "<sd_folder>/x". Call before app_init()
// Frames the microphone has heard since hal_mic_start. NULL = real time. A program that renders faster than real time supplies its own count.
extern u32 (*host_mic_clock)(void);
extern u32 host_files_open, host_reads, host_writes; extern int host_power; // counters; last hal_power argument, -1 = none
