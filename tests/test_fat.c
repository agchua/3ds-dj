// Test of platform/bare/arm9/fat.c on images made by tests/mkfat.py:
//   python tools/cc.py --run python tests/mkfat.py build/fat
//   python tools/cc.py test_fat.exe tests/test_fat.c platform/bare/arm9/fat.c -- build/fat/fat16 build/fat/fat32 ...
// The checker below reads the image with its own code (nothing shared with fat.c). Every single sector written is one possible power cut.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../platform/bare/arm9/fat.h"

static u8 *img; static u32 nsec; static u64 nread, nwrite;
typedef struct { u32 sec; u8 d[512]; } wlog; static wlog *W; static u32 nw, capw; static bool logging;
static u64 failat;  // the n-th written sector fails from here on (0 = never)
static int fails; static bool quiet; static const char *image = "";
#define CHECK(c, ...) do { if (!(c) && !quiet) { if (fails++ < 25) { printf("FAIL %s line %d: ", image, __LINE__); printf(__VA_ARGS__); printf("\n"); } } } while (0)
bool blk_read(u32 s, u32 n, void *b) { if (!n || s >= nsec || n > nsec - s) { CHECK(0, "read outside the card %u+%u", s, n); return false; } memcpy(b, img + (size_t)s * 512, n * 512); nread += n; return true; }
bool blk_write(u32 s, u32 n, const void *b) {
  if (!n || s >= nsec || n > nsec - s) { CHECK(0, "write outside the card %u+%u", s, n); return false; }
  for (u32 i = 0; i < n; i++) {
    if (failat && nwrite + 1 >= failat) return false;
    nwrite++; if (logging) { if (nw == capw) { capw = capw ? capw * 2 : 4096; W = realloc(W, capw * sizeof *W); } W[nw].sec = s + i; memcpy(W[nw++].d, (const u8 *)b + i * 512, 512); }
    memcpy(img + (size_t)(s + i) * 512, (const u8 *)b + i * 512, 512);
  }
  return true;
}
// ---------------------------------------------------------------- the checker
static u32 crct[256]; static u32 crc(const u8 *p, u32 n) { u32 c = ~0u; while (n--) c = crct[(c ^ *p++) & 255] ^ c >> 8; return ~c; }
static u32 g2(const u8 *p) { return p[0] | p[1] * 256u; } static u32 g4(const u8 *p) { return g2(p) | g2(p + 2) << 16; }
typedef struct { char path[1200]; bool dir; u32 size, crc, first; } node; static node N[600]; static int nn;
static struct { u32 fat, fatsz, nf, root, rootn, data, spc, n, rootc, info, only; bool f32; } G;
static u8 *owner; static u32 used; static bool bad; static char why[200]; static u8 *filebuf;   // owner: 0 none, 1 ours (/3ds/dj3...), 2 somebody else's
static void geometry(void) {
  const u8 *b = img; u32 p = 0; if (g2(b + 11) != 512) { for (int i = 0; i < 4; i++) if (b[446 + 16 * i + 4]) p = g4(b + 446 + 16 * i + 8); b = img + (size_t)p * 512; }
  u32 fs = g2(b + 22); G.f32 = !fs; if (!fs) fs = g4(b + 36); G.fatsz = fs; G.nf = b[16]; G.fat = p + g2(b + 14); G.root = G.fat + G.nf * fs; G.rootn = g2(b + 17); G.data = G.root + G.rootn / 16; G.spc = b[13];
  u32 t = g2(b + 19) ? g2(b + 19) : g4(b + 32); G.n = (p + t - G.data) / G.spc; G.rootc = G.f32 ? g4(b + 44) : 0; G.info = G.f32 ? p + g2(b + 48) : 0; G.only = G.f32 && (g2(b + 40) & 0x80) ? (g2(b + 40) & 15) + 1 : 0;
}
static u32 fatv(u32 k, u32 c) { const u8 *f = img + (size_t)(G.fat + k * G.fatsz) * 512; return G.f32 ? g4(f + c * 4) & 0x0FFFFFFF : g2(f + c * 2); }
static bool eoc(u32 v) { return v >= (G.f32 ? 0x0FFFFFF8u : 0xFFF8u); }
#define BAD(...) do { if (!bad) { bad = true; snprintf(why, sizeof why, __VA_ARGS__); } } while (0)
static u32 load(u32 k, u32 c, u32 want, u8 who, const char *name) { // whole chain into filebuf; clusters
  u32 n = 0; u32 cb = G.spc * 512; bool dir = want == ~0u;
  while (1) { if (c < 2 || c >= G.n + 2) { BAD("%s: chain leads to %u", name, c); return n; } if (owner[c]) { BAD("%s: cluster %u used twice", name, c); return n; } owner[c] = who; used++;
    if (dir || n * cb < want) memcpy(filebuf + (size_t)n * cb, img + (size_t)(G.data + (c - 2) * G.spc) * 512, cb); n++; u32 v = fatv(k, c); if (eoc(v)) return n; c = v; }
}
static void tree(u32 k, u32 c, const char *path) {
  u8 who = !strncmp(path, "/3ds/dj3", 8) && (!path[8] || path[8] == '/') ? 1 : 2; u32 bytes; u8 *d;
  if (c) { bytes = load(k, c, ~0u, who, path) * G.spc * 512; d = malloc(bytes); memcpy(d, filebuf, bytes); } else { bytes = G.rootn * 32; d = malloc(bytes); memcpy(d, img + (size_t)G.root * 512, bytes); }
  u16 l[270]; int have = 0, next = 0; u8 sum = 0;
  for (u32 o = 0; o < bytes && d[o]; o += 32) {
    u8 *e = d + o; if (e[0] == 0xE5) { have = 0; continue; }
    if (e[11] == 15) { int q = e[0] & 63; if (e[0] & 64) { have = q; next = q; sum = e[13]; memset(l, 0, sizeof l); } if (!have || q != next || q < 1 || q > 20 || sum != e[13]) { have = 0; continue; } next--; for (int i = 0; i < 13; i++) l[(q - 1) * 13 + i] = (u16)g2(e + (i < 5 ? 1 + 2 * i : i < 11 ? 4 + 2 * i : 6 + 2 * i)); continue; }
    if (e[11] & 8) { have = 0; continue; }
    char nm[800]; int m = 0; u8 s = 0; for (int i = 0; i < 11; i++) s = (u8)((s >> 1 | s << 7) + e[i]);
    if (have && !next && s == sum) { for (int i = 0; i < have * 13 && l[i]; i++) { u32 u = l[i]; if ((u & 0xFC00) == 0xD800) u = 0x10000 + ((u & 0x3FF) << 10 | (l[++i] & 0x3FF)); if (u < 128) nm[m++] = (char)u; else if (u < 0x800) m += sprintf(nm + m, "%c%c", 0xC0 | u >> 6, 0x80 | (u & 63)); else if (u < 0x10000) m += sprintf(nm + m, "%c%c%c", 0xE0 | u >> 12, 0x80 | (u >> 6 & 63), 0x80 | (u & 63)); else m += sprintf(nm + m, "%c%c%c%c", 0xF0 | u >> 18, 0x80 | (u >> 12 & 63), 0x80 | (u >> 6 & 63), 0x80 | (u & 63)); } nm[m] = 0; }
    else { for (int i = 0; i < 8 && e[i] != ' '; i++) nm[m++] = (char)e[i]; if (e[8] != ' ') { nm[m++] = '.'; for (int i = 8; i < 11 && e[i] != ' '; i++) nm[m++] = (char)e[i]; } nm[m] = 0; }
    have = 0; u32 fc = g2(e + 26) | (G.f32 ? g2(e + 20) << 16 : 0), sz = g4(e + 28);
    if (!strcmp(nm, ".") || !strcmp(nm, "..")) { if (nm[1] == 0 && fc != c) BAD("%s: '.' is wrong", path); continue; }
    if (nn >= 600) { BAD("too many entries"); break; }
    node *t = &N[nn++]; snprintf(t->path, sizeof t->path, "%s/%s", path, nm); t->dir = e[11] & 16; t->size = sz; t->first = fc; t->crc = 0;
    if (t->dir) { char p2[1200]; strcpy(p2, t->path); tree(k, fc, p2); }
    else { u8 w = !strncmp(t->path, "/3ds/dj3/", 9) ? 1 : 2; if (fc) { u32 cl = load(k, fc, sz, w, t->path); if ((u64)cl * G.spc * 512 < sz) BAD("%s: chain too short", t->path); } else if (sz) BAD("%s: size without clusters", t->path); t->crc = fc || !sz ? crc(filebuf, sz) : 0; }
  }
  free(d);
}
static bool scan(u32 k) { memset(owner, 0, G.n + 2); used = 0; nn = 0; bad = false; tree(k, G.rootc, ""); return !bad; }
static node *find(const char *p) { for (int i = 0; i < nn; i++) if (!strcmp(N[i].path, p)) return &N[i]; return NULL; }

// ---------------------------------------------------------------- the older files, from the list
typedef struct { char kind, path[1100]; u32 size, crc; } want; static want L[64]; static int nl;
static void verify(const char *when, u32 cut, u32 size2, u32 crc2, bool append_done) { // both FAT copies; config.bin old or new, log only grows
  for (u32 k = 0; k < G.nf; k++) { if (G.only && k + 1 != G.only) continue;
    scan(k); CHECK(!bad, "%s, cut after %u, FAT %u: %s", when, cut, k, why);
    for (int i = 0; i < nl; i++) { node *t = find(L[i].path); CHECK(t, "%s, cut %u: %s is gone", when, cut, L[i].path); if (!t) continue;
      if (L[i].kind == 'D') { CHECK(t->dir, "%s: no folder any more", L[i].path); continue; }
      bool ok = t->size == L[i].size && t->crc == L[i].crc;
      if (!ok && !strcmp(L[i].path, "/3ds/dj3/config.bin")) ok = t->size == size2 && t->crc == crc2;
      if (!ok && append_done && !strcmp(L[i].path, "/3ds/dj3/log of things.txt")) { u32 z = t->size; ok = z >= L[i].size; u32 cb = G.spc * 512, c = t->first, n = 0; while (n < L[i].size && c >= 2 && !eoc(c)) { u32 m = L[i].size - n < cb ? L[i].size - n : cb; memcpy(filebuf + n, img + (size_t)(G.data + (c - 2) * G.spc) * 512, m); n += m; c = fatv(k, c); } ok = ok && crc(filebuf, L[i].size) == L[i].crc; }
      CHECK(ok, "%s, cut after %u, FAT %u: %s damaged (size %u, was %u)", when, cut, k, L[i].path, t->size, L[i].size); } }
}
// ---------------------------------------------------------------- what the program does
static u8 A[1 << 20], B[1 << 20]; static u32 rs = 1; static u32 rnd(void) { rs ^= rs << 13; rs ^= rs >> 17; rs ^= rs << 5; return rs; }
static bool full; static u32 kept[2]; // written to the recording, to the big one
static bool cnt(void *c, const char *n, bool d, u32 s) { (void)n; (void)d; (void)s; ++*(int *)c; return true; }
#define OK(x) do { int r_ = (x); CHECK(full ? r_ >= 0 || r_ == FE_FULL || r_ == FE_NOENT /* its folder did not fit */ : r_ >= 0, "%s = %d", #x, r_); } while (0)
static void scenario(void) {
  int fd; OK(fat_mkdir("sdmc:/3ds")); OK(fat_mkdir("sdmc:/3ds/dj3")); OK(fat_mkdir("sdmc:/3ds/dj3/rec")); OK(fat_mkdir("SDMC:/3DS/DJ3/Rec"));
  OK(fd = fat_open("sdmc:/3ds/dj3/config.bin", 1)); if (fd >= 0) { OK(fat_write(fd, 0, A + 100, 3001)); OK(fat_write(fd, 3001, A + 3101, 1999)); OK(fat_close(fd)); }
  OK(fd = fat_open("sdmc:/3ds/dj3/log of things.txt", 2)); if (fd >= 0) { u32 z = 0; fat_size(fd, &z); CHECK(z == 5000, "size %u", z); OK(fat_write(fd, z, A, 4000)); OK(fat_close(fd)); }
  OK(fd = fat_open("sdmc:/3ds/dj3/rec/mix000.wav", 1)); kept[0] = 0;
  if (fd >= 0) { u8 h[44] = { 0 }; OK(fat_write(fd, 0, h, 44)); for (u32 i = 0; i < 9; i++) { i32 r = fat_write(fd, 44 + kept[0], A + kept[0], 7000 + i); OK(r); if (r > 0) kept[0] += (u32)r; } memset(h, 7, 44); OK(fat_write(fd, 0, h, 44)); OK(fat_close(fd)); }
  for (int i = 0; i < 14; i++) { char p[200]; snprintf(p, sizeof p, "sdmc:/3ds/dj3/rec/%s %d – é %.*s.bin", i & 1 ? "Take" : "a longer name for take", i, i * 6, "xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx"); OK(fd = fat_open(p, 1)); if (fd >= 0) { OK(fat_write(fd, 0, A + i, (u32)i * 97)); OK(fat_close(fd)); } }
  OK(fat_mkdir("sdmc:/3ds/dj3/rec/Neuer Ordner")); OK(fd = fat_open("sdmc:/3ds/dj3/rec/Neuer Ordner/GAP.BIN", 1)); if (fd >= 0) { OK(fat_write(fd, 3000, A, 10)); OK(fat_close(fd)); }
}
static void readback(const char *p, u32 off, const u8 *w, u32 n) {
  int fd = fat_open(p, 0); CHECK(fd >= 0, "open %s = %d", p, fd); if (fd < 0) return; memset(B, 0xAA, n + 8);
  for (u32 a = 0; a < n;) { u32 m = 1 + rnd() % 9000; if (m > n - a) m = n - a; i32 r = fat_read(fd, off + a, B + a, m); CHECK(r == (i32)m, "%s: read %d of %u at %u", p, r, m, a); if (r <= 0) break; a += (u32)r; }
  CHECK(!memcmp(B, w, n) && B[n] == 0xAA, "%s: content differs", p); fat_close(fd);
}
static u32 lost(u32 k) { u32 n = 0; for (u32 c = 2; c < G.n + 2; c++) n += fatv(k, c) && !owner[c]; return n; }

int main(int argc, char **argv) {
  for (u32 i = 0; i < 256; i++) { u32 c = i; for (int k = 0; k < 8; k++) c = c & 1 ? 0xEDB88320u ^ c >> 1 : c >> 1; crct[i] = c; }
  for (u32 i = 0; i < sizeof A; i++) A[i] = (u8)(rnd() >> 11);
  const u32 newcrc = crc(A + 100, 5000);
  static const char *const good[] = { "sdmc:/3ds/dj3/a", "SDMC:/3DS/Dj3/x y/z.bin" }, *const no[] = { "sdmc:/3ds/dj3", "sdmc:/3ds/dj3/", "sdmc:/3ds/dj33/a", "sdmc:/music/a", "sdmc:/boot.firm", "/3ds/dj3/a", "sdmc:/3ds/dj3/../x", "sdmc:/3ds/dj3/a/../../../x", "sdmc:/3ds/dj3//a", "sdmc:/3ds/dj3/./a", "sdmc:/3ds/dj3/a.", "sdmc:/3ds/dj3/a ", "sdmc:/3ds/dj3/a:b", "sdmc:/3ds/dj3/a\\b", "sdmc:/3ds/dj3/a/", "sdmc://3ds/dj3/a", "", "sdmc:" };
  for (u32 i = 0; i < sizeof good / sizeof *good; i++) CHECK(fat_path_writable(good[i]), "%s refused", good[i]);
  for (u32 i = 0; i < sizeof no / sizeof *no; i++) CHECK(!fat_path_writable(no[i]), "%s allowed", no[i]);
  for (int a = 1; a < argc; a++) {
    image = argv[a]; char p[600]; snprintf(p, sizeof p, "%s.img", argv[a]); FILE *f = fopen(p, "rb"); if (!f) { printf("no %s\n", p); return 2; }
    fseek(f, 0, SEEK_END); size_t size = (size_t)ftell(f); rewind(f); nsec = (u32)(size / 512); u8 *base = malloc(size), *live = malloc(size); if (fread(base, 1, size, f) != size) return 2; fclose(f); img = live; memcpy(img, base, size);
    snprintf(p, sizeof p, "%s.lst", argv[a]); f = fopen(p, "rb"); nl = 0; char line[1300]; while (fgets(line, sizeof line, f)) { want *w = &L[nl]; int at = 0; line[strcspn(line, "\n")] = 0; if (sscanf(line, "%c %u %x %n", &w->kind, &w->size, &w->crc, &at) == 3) { strcpy(w->path, line + at); nl++; } } fclose(f);
    full = strstr(argv[a], "full"); geometry(); owner = malloc(G.n + 2); filebuf = malloc((size_t)G.n * G.spc * 512 + 4096); nw = 0; logging = false;
    const u32 K = G.only ? G.only - 1 : 0; scan(K); const u32 lost0 = lost(K); verify("untouched image", 0, 0, 0, false); u8 *own0 = malloc(G.n + 2); scan(K); memcpy(own0, owner, G.n + 2);
    // reading, and everything that must be refused without a single write
    const char *msg; int e = fat_mount(nsec, false, &msg); CHECK(!e && !fat_readonly(), "mount %d %s", e, msg); u64 w0 = nwrite;
    for (int i = 0; i < nl; i++) if (L[i].kind == 'F') { snprintf(p, sizeof p, "sdmc:%s", L[i].path); int fd = fat_open(p, 0); CHECK(fd >= 0, "open %s = %d", p, fd); u32 z = 0; fat_size(fd, &z); i32 r = fat_read(fd, 0, B, sizeof B); CHECK(z == L[i].size && r == (i32)z && crc(B, z) == L[i].crc, "read %s: %d", p, r); fat_close(fd); }
    int n = 0; bool more; e = fat_list("sdmc:/music", 0, cnt, &n, &more); CHECK(e == 8 && n == 8 && !more, "list /music = %d", e); n = 0; e = fat_list("sdmc:/", 0, cnt, &n, &more); CHECK(e == 5, "list / = %d", e); n = 0; e = fat_list("sdmc:/music/", 5, cnt, &n, &more); CHECK(e == 3, "list with skip = %d", e);
    static const char *const deny[] = { "sdmc:/music/new.wav", "sdmc:/boot.firm", "sdmc:/3ds/other app/save.dat", "sdmc:/3ds/dj3/locked.bin", "sdmc:/3ds/dj3/samples", "sdmc:/3ds/dj3/../x" };
    for (u32 i = 0; i < sizeof deny / sizeof *deny; i++) for (int m = 1; m < 3; m++) { e = fat_open(deny[i], m); CHECK(e == FE_DENIED, "%s mode %d = %d", deny[i], m, e); }
    CHECK(fat_mkdir("sdmc:/new") < 0 && fat_mkdir("sdmc:/3ds/x") < 0 && fat_mkdir("sdmc:/3ds/dj3/KEEP.DAT") < 0 && fat_open("sdmc:/3ds/dj3/none/x", 1) < 0 && fat_open("sdmc:/no", 0) == FE_NOENT, "refusals"); CHECK(nwrite == w0, "%u writes during refused calls", (u32)(nwrite - w0));
    // the scenario, every written sector logged
    logging = true; scenario(); OK(fat_close_all()); CHECK(!fat_readonly(), "went read only"); logging = false; u32 total = nw, scen = 0;
    CHECK(!fat_mount(nsec, false, &msg), "%s", msg);
    if (!full) { readback("sdmc:/3ds/dj3/config.bin", 0, A + 100, 5000); readback("sdmc:/3ds/dj3/log of things.txt", 5000, A, 4000); readback("sdmc:/3ds/dj3/rec/mix000.wav", 44, A, kept[0]); CHECK(kept[0] == 63036, "recorded %u", kept[0]); static u8 z[3000]; readback("sdmc:/3ds/dj3/rec/Neuer Ordner/GAP.BIN", 0, z, 3000); readback("sdmc:/3ds/dj3/rec/neuer ordner/gap.bin", 3000, A, 10); n = 0; e = fat_list("sdmc:/3ds/dj3/rec", 0, cnt, &n, &more); CHECK(e == 16, "list rec = %d", e); }
    else readback("sdmc:/3ds/dj3/rec/mix000.wav", 44, A, kept[0]);
    verify("finished", 0, 5000, newcrc, true); CHECK(lost(K) == lost0, "%u clusters lost", lost(K) - lost0);
    if (G.info) { u32 fr = 0; for (u32 c = 2; c < G.n + 2; c++) fr += !fatv(K, c); u32 v = g4(img + (size_t)G.info * 512 + 488); CHECK(v == fr || v == ~0u, "FSInfo says %u free, really %u", v, fr); }
    for (u32 i = 0; i < total; i++) { u32 s = W[i].sec; bool ok = (s >= G.fat && s < G.fat + G.nf * G.fatsz) || (G.info && s == G.info) || (s >= G.data && own0[(s - G.data) / G.spc + 2] != 2 && !(full && fatv(K, (s - G.data) / G.spc + 2) == 0 && own0[(s - G.data) / G.spc + 2])); CHECK(ok, "sector %u does not belong to our folder", s); }
    if (full) { verify("before a replacement that cannot fit", 0, 5000, newcrc, true); node was = *find("/3ds/dj3/config.bin"); u32 l0 = lost(K); int fd = fat_open("sdmc:/3ds/dj3/config.bin", 1); CHECK(fd >= 0, "open"); i32 r = 0; for (u32 o = 0; o < 900000 && r >= 0; o += 60000) { r = fat_write(fd, o, A, 60000); if (r != 60000) break; } CHECK(r != 60000, "card is not full"); e = fat_close(fd); CHECK(e == FE_FULL, "close = %d", e); scan(K); node *t = find("/3ds/dj3/config.bin"); CHECK(t && t->crc == was.crc && t->size == was.size, "old file lost on a full card"); CHECK(lost(K) == l0, "clusters lost"); CHECK(!fat_readonly(), "read only"); }
    // power cut after every single written sector
    u8 *after = malloc(size); memcpy(img, base, size);
    for (u32 cut = 0; cut <= total; cut++) {
      if (cut) memcpy(img + (size_t)W[cut - 1].sec * 512, W[cut - 1].d, 512);
      verify("power cut", cut, 5000, newcrc, true);
      if (cut % 41 == 7) { u8 *keep = img; memcpy(after, img, size); img = after; CHECK(!fat_mount(nsec, false, &msg), "%s", msg); bool f0 = full; full = true; // after the cut the program starts again and works on
        int fd = fat_open("sdmc:/3ds/dj3/after.bin", 1); if (fd >= 0) { fat_write(fd, 0, A, 9000); fat_close(fd); } fd = fat_open("sdmc:/3ds/dj3/config.bin", 1); if (fd >= 0) { fat_write(fd, 0, A + 100, 5000); fat_close(fd); } full = f0; verify("restart after a cut", cut, 5000, newcrc, true); img = keep; scen++; }
    }
    // random work against a model
    memcpy(img, base, size); CHECK(!fat_mount(nsec, false, &msg), "%s", msg); static u8 M[6][150000]; static u32 ms[6]; memset(ms, 0, sizeof ms); u32 ops = full ? 0 : 1500; bool ex[6] = { 0 };
    for (u32 i = 0; i < ops; i++) {
      u32 q = rnd() % 6; snprintf(p, sizeof p, "sdmc:/3ds/dj3/random file number %u.dat", q); int m = 1 + (rnd() % 5 != 0), fd = fat_open(p, m); CHECK(fd >= 0, "open %s = %d", p, fd); if (fd < 0) break; if (m == 1) ms[q] = 0; ex[q] = true;
      for (u32 j = rnd() % 4; j--;) { u32 off = rnd() % (ms[q] + 1 + (rnd() % 4 ? 0 : 5000)), len = rnd() % (rnd() % 3 ? 700 : 30000), src = rnd() % 500000; if (off + len > 150000) continue; i32 r = fat_write(fd, off, A + src, len); CHECK(r == (i32)len, "write %d of %u", r, len); if (len) { if (off > ms[q]) memset(M[q] + ms[q], 0, off - ms[q]); memcpy(M[q] + off, A + src, len); if (off + len > ms[q]) ms[q] = off + len; } }
      if (rnd() & 1) { u32 off = rnd() % (ms[q] + 1), len = rnd() % 40000; i32 r = fat_read(fd, off, B, len); u32 w = len < ms[q] - off ? len : ms[q] - off; CHECK(r == (i32)w && !memcmp(B, M[q] + off, w), "random read"); }
      OK(fat_close(fd)); if (fails > 20) break;
    }
    if (ops) { for (u32 q = 0; q < 6; q++) if (ex[q]) { snprintf(p, sizeof p, "/3ds/dj3/random file number %u.dat", q); for (u32 k = 0; k < G.nf; k++) { if (G.only && k + 1 != G.only) continue; scan(k); node *t = find(p); CHECK(t && t->size == ms[q] && t->crc == crc(M[q], ms[q]), "random file %u", q); } } verify("random work", 0, 0, 0, false); CHECK(lost(K) == lost0, "random work lost %u clusters", lost(K) - lost0); }
    // a card that fails while writing: driver turns read only, older files stay
    for (u32 q = 3; q < total && q < 200; q += 13) { memcpy(img, base, size); CHECK(!fat_mount(nsec, false, &msg), "%s", msg); failat = nwrite + q; quiet = true; scenario(); fat_close_all(); quiet = false; failat = 0; CHECK(fat_readonly(), "still writing after an error"); verify("write error", q, 5000, newcrc, true); }
    printf("%-22s %5u sectors written, %u cuts, %u restarts, %u random jobs, kept %u of 63036 bytes, %s\n", argv[a], total, total + 1, scen, ops, kept[0], fails ? "FAIL" : "ok"); fflush(stdout);
    free(base); free(live); free(owner); free(filebuf); free(own0); free(after);
  }
  printf("%s\n", fails ? "FAILED" : "all good"); return fails != 0;
}
