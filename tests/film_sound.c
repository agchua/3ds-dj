#include "../platform/demo/demo.h"
#include <stdio.h>
#include <stdlib.h>
int main(int n, char **v) { (void)n; static u8 m[1 << 16]; arena_init(m, sizeof m); demo_init(); u32 a = (u32)(60 * 32 / 124.0 / 2 * SR), e = a + (u32)(atof(v[1]) * SR); FILE *f = fopen("out/film.raw", "wb"); if (!f) return 1; for (u32 k = a; k < e; k++) { demo_make(k + 1); fwrite(demo_ring() + (k % (1u << 18)) * 2, 4, 1, f); } return fclose(f); }
