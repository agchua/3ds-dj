// djprep: raw signed 16 bit stereo PCM at SR on stdin -> one .djt file. Same analysis and ADPCM code as on the console.
// usage: djprep out.djt [tags.txt]    tags.txt: line 1 title, line 2 artist (UTF-8). tools/djprep.py runs this together with ffmpeg.
#include "dj.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif
void hal_dmb(void) {} // wanted by the track cache in adpcm.c, not used here
static int die(const char *msg) { fprintf(stderr, "djprep: %s\n", msg); return 1; }
static void tag(FILE *f, char *dst, int cap) { // one line, cut at a whole UTF-8 character
  char b[1024] = ""; if (!f || !fgets(b, sizeof b, f)) return;
  int n = (int)strcspn(b, "\r\n"); if (n > cap - 1) { n = cap - 1; while (n > 0 && ((u8)b[n] & 0xC0) == 0x80) n--; }
  memcpy(dst, b, (size_t)n); dst[n] = 0;
  while (!strchr(b, '\n') && fgets(b, sizeof b, f)) {} // the rest of a very long line
}
int main(int c, char **v) {
  if (c < 2) return die("usage: djprep out.djt [tags.txt] < pcm");
#ifdef _WIN32
  _setmode(_fileno(stdin), _O_BINARY);
#endif
  static u8 mem[4096]; arena_init(mem, sizeof mem);
  void *an = malloc(ana_state_size()); u32 cap = 0, blocks = 0; u64 frames = 0; u8 *audio = NULL; wave_pt *wave = NULL; adpcm_state st[2] = {{0}}; i16 pcm[BLK * 2];
  if (!an) return die("out of memory");
  ana_init(an);
  for (size_t got = 1; got;) {
    memset(pcm, 0, sizeof pcm); got = fread(pcm, 4, BLK, stdin); if (!got) break;
    if (blocks == cap) {
      cap = cap ? cap * 2 : 1u << 15; u8 *na = realloc(audio, (size_t)cap * ADPCM_BLOCK); if (na) audio = na;
      wave_pt *nw = realloc(wave, (size_t)cap * sizeof *wave); if (nw) wave = nw;
      if (!na || !nw) return die("out of memory");
    }
    ana_block(an, pcm, &wave[blocks]); adpcm_encode(st, pcm, audio + (size_t)blocks * ADPCM_BLOCK); blocks++; frames += got;
    if (frames > 0x7FFFFFFFu - BLK || (u64)blocks * (ADPCM_BLOCK + 4) > 0x7FFF0000u) return die("track too long for the file format");
  }
  if (ferror(stdin)) return die("cannot read the input");
  if (frames < SR / 10) return die("no audio (less than 0.1 s decoded)");
  djt_header h = { .magic = DJT_MAGIC, .version = 1, .header_bytes = sizeof h, .rate = SR, .frames = (u32)frames, .blocks = blocks, .wave_off = sizeof h, .audio_off = (u32)(sizeof h + blocks * sizeof *wave) };
  ana_finish(an, h.frames, &h.bpm, &h.beat0, &h.key, &h.energy, &h.gain); for (int i = 0; i < 8; i++) h.cue[i] = NO_CUE;
  if (c > 2) { FILE *t = fopen(v[2], "rb"); if (!t) return die("cannot open the tag file"); tag(t, h.title, sizeof h.title); tag(t, h.artist, sizeof h.artist); fclose(t); }
  FILE *f = fopen(v[1], "wb"); if (!f) return die("cannot create the output file");
  bool ok = fwrite(&h, sizeof h, 1, f) == 1 && fwrite(wave, sizeof *wave, blocks, f) == blocks && fwrite(audio, ADPCM_BLOCK, blocks, f) == blocks;
  if (fclose(f) || !ok) { remove(v[1]); return die("write failed (disk full?)"); }
  printf("%.3f %d %d %d %.3f %.1f\n", (double)h.bpm, h.beat0, h.key, h.energy, (double)h.gain, (double)frames / SR); return 0; // bpm beat0 key energy gain seconds
}
