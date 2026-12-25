#include "../platform/demo/demo.h"
#include <stdio.h>
int main(void) { static u8 m[1<<16]; arena_init(m, sizeof m); demo_init(); FILE *f = fopen("out/demo.raw", "wb"); f32 pk = 0; double e = 0; for (u32 i = 0; i < 120; i++) { demo_make((i + 1) * SR); const i16 *r = demo_ring(); for (u32 k = i * SR; k < (i + 1) * SR; k++) { i16 q[2] = { r[(k % (1<<18)) * 2], r[(k % (1<<18)) * 2 + 1] }; f32 a = q[0] < 0 ? -q[0] : q[0]; if (a > pk) pk = a; e += (double)a * (double)a; fwrite(q, 4, 1, f); } } fclose(f); printf("peak %.0f rms %.0f\n", (double)pk, __builtin_sqrt(e / 120 / SR)); return 0; }
