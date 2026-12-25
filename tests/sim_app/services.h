// The script (main.c) drives the simulated world through these.
#pragma once
#include "kernel.h"
extern u32 keys, new_keys; extern int touch_on, touch_x, touch_y, circle_x, circle_y; extern float slider; extern int lid_closed, suspended, sd_missing, battery; extern u32 mic_hz;
extern u64 lid_opens;                       // tick at which the script opens the lid again
extern const char *sd_root, *out_dir;
void w_notify(int signal); void w_home(void); void w_resume(int cmd); void w_lid(int closed); void w_shot(const char *name);
void w_report(void); void w_wav(const char *path);
extern u64 vblanks, presents, tears, underruns, late_frames; extern u32 snd_peak;
