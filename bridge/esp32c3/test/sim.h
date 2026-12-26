#pragma once
#ifdef __cplusplus
extern "C" {
#endif
typedef struct { double hum /*V, mains hum with harmonics at the input, for an open cable*/, peak /*V at the jack for a full-scale sample*/, lp /*Hz*/, noise /*ADC steps rms*/, rate /*true ADC rate*/, ppm, bpm; int invert, run, cable; void (*block)(void); unsigned long long samples; } sim_t;
extern sim_t sim;
void sim_reset(void); unsigned short sim_adc(void); void sim_note(int part, int note, float vel); void sim_route(int part, int ch); void sim_ext(int ch, int kind, int d1, int d2);
#ifdef __cplusplus
}
#endif
