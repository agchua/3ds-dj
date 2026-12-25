#pragma once
#include "dj.h"
typedef double f64;
void demo_init(void); void demo_make(u32 upto_frame); const i16 *demo_ring(void); void demo_view(eng_view *v, f64 seconds);
void demo_song(f32 bpm, int transpose, u32 seed); void demo_keep(int song); void demo_back(int song);
