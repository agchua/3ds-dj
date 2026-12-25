// Writes a surf_t (or a sheet of them) as PNG without any library.
#pragma once
#include <stdio.h>
#include <stdlib.h>
#include "dj.h"
static u32 png_crc(u32 c, const u8 *p, size_t n) { while (n--) { c ^= *p++; for (int k = 0; k < 8; k++) c = c >> 1 ^ (0xEDB88320u & (0u - (c & 1))); } return c; }
static void png_be(u8 *p, u32 v) { p[0] = (u8)(v >> 24); p[1] = (u8)(v >> 16); p[2] = (u8)(v >> 8); p[3] = (u8)v; }
static void png_chunk(FILE *f, const char *t, const u8 *d, u32 n) { u8 h[8], c[4]; png_be(h, n); memcpy(h + 4, t, 4); fwrite(h, 1, 8, f); if (n) fwrite(d, 1, n, f); png_be(c, ~png_crc(png_crc(~0u, h + 4, 4), d, n)); fwrite(c, 1, 4, f); }
static void png_rgb(const char *path, const u8 *rgb, int w, int h) { FILE *f = fopen(path, "wb"); if (!f) { printf("cannot write %s\n", path); return; } fwrite("\x89PNG\r\n\x1a\n", 1, 8, f); u8 ih[13]; png_be(ih, (u32)w); png_be(ih + 4, (u32)h); ih[8] = 8; ih[9] = 2; ih[10] = ih[11] = ih[12] = 0; png_chunk(f, "IHDR", ih, 13);
  size_t row = (size_t)w * 3 + 1, raw = row * (size_t)h, cap = raw + raw / 65535 * 5 + 16, o = 0; u8 *z = malloc(cap); z[o++] = 0x78; z[o++] = 1; u32 a = 1, b = 0; u8 *r = malloc(raw); for (int y = 0; y < h; y++) { r[row * (size_t)y] = 0; memcpy(r + row * (size_t)y + 1, rgb + (size_t)y * (size_t)w * 3, (size_t)w * 3); } for (size_t i = 0; i < raw; i++) { a = (a + r[i]) % 65521; b = (b + a) % 65521; }
  for (size_t i = 0; i < raw;) { u32 n = raw - i > 65535 ? 65535 : (u32)(raw - i); z[o++] = i + n == raw; z[o++] = (u8)n; z[o++] = (u8)(n >> 8); z[o++] = (u8)~n; z[o++] = (u8)(~n >> 8); memcpy(z + o, r + i, n); o += n; i += n; } png_be(z + o, b << 16 | a); o += 4; png_chunk(f, "IDAT", z, (u32)o); png_chunk(f, "IEND", NULL, 0); fclose(f); free(z); free(r); }
static void png_blit(u8 *rgb, int W, int ox, int oy, const surf_t *s) { for (int y = 0; y < s->h; y++) for (int x = 0; x < s->w; x++) { u16 c = s->px[x * s->h + s->h - 1 - y]; u8 *p = rgb + ((size_t)(oy + y) * (size_t)W + (size_t)(ox + x)) * 3; p[0] = (u8)((c >> 11) * 255 / 31); p[1] = (u8)((c >> 5 & 63) * 255 / 63); p[2] = (u8)((c & 31) * 255 / 31); } }
__attribute__((unused)) static void png_surf(const char *path, const surf_t *s) { u8 *r = malloc((size_t)s->w * (size_t)s->h * 3); png_blit(r, s->w, 0, 0, s); png_rgb(path, r, s->w, s->h); free(r); }
