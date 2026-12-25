// Own FAT16/FAT32 driver. Facts: docs/facts-bare-arm9.md section 9 (Microsoft FAT specification).
//
// Order of writes, so that a power cut after ANY single sector leaves all older files intact:
//   new data goes to free clusters first; then the FAT entries of the new clusters, last one first; then the link from the old end of the chain;
//   then the directory entry. Replacing a file (mode 1) builds the new content beside the old one; one directory sector switches over; only then the old
//   clusters are freed. The worst result of a cut is lost clusters (space, not data). FSInfo is a hint and is written last.
// There is no delete, no rename and no format function.
#include "fat.h"
#ifdef __arm__
void *memcpy(void *, const void *, size_t); void *memset(void *, int, size_t); int memcmp(const void *, const void *, size_t);
#else
#include <string.h>
#endif

#define WIN 32                       // FAT sectors held in memory
#define BATCH 32                     // clusters allocated in one step
#define COMMIT_EVERY (512u << 10)    // a growing file gets its new size on the card at least this often
#define MAX_GAP (16u << 20)
#define FAT_DATE 0x5C21              // 2026-01-01; the program has no clock
#define NONE 0xFFFFFFFFu

static struct {
  bool up, ro, fat32, freeok, infodirty; u8 sh;          // sectors per cluster = 1 << sh
  u32 copy0, copies, fatsz, fat0, root, rootsecs, rootclus, data, nclus, info, hint, nfree;
} V;
typedef struct { bool used, write, dirty, replace; u32 first, size, chain, last, cidx, cclus, dsec, doff, oldfirst, oldsize, since; } file_t;
static file_t F[FAT_NFD];
static u8 win[WIN * 512] __attribute__((aligned(32))), dbuf[512] __attribute__((aligned(32))), scratch[512] __attribute__((aligned(32)));
static u32 winbase, wdirty, dsec;

static u32 r16(const u8 *p) { return p[0] | (u32)p[1] << 8; }
static u32 r32(const u8 *p) { return r16(p) | r16(p + 2) << 16; }
static void w16(u8 *p, u32 v) { p[0] = (u8)v; p[1] = (u8)(v >> 8); }
static void w32(u8 *p, u32 v) { w16(p, v); w16(p + 2, v >> 16); }
static u32 umin(u32 a, u32 b) { return a < b ? a : b; }
static u8 up(u8 c) { return c >= 'a' && c <= 'z' ? (u8)(c - 32) : c; }

// ---------------------------------------------------------------- the only call of blk_write
enum { W_FAT, W_DATA, W_INFO };
static int put(int kind, u32 sec, u32 n, const void *b) {
  if (!V.up || V.ro) return FE_DENIED;
  u32 ds = V.nclus << V.sh; bool ok;
  if (kind == W_FAT) ok = n == 1 && sec >= V.fat0 && sec - V.fat0 < V.fatsz * (V.copy0 + V.copies);
  else if (kind == W_INFO) ok = n == 1 && V.info && sec == V.info;
  else ok = n && sec >= V.data && sec - V.data < ds && n <= ds - (sec - V.data);
  if (ok && blk_write(sec, n, b)) return 0;
  V.ro = true; return FE_IO;               // a failed write: nothing more is written in this session
}
static bool isclus(u32 c) { return c >= 2 && c - 2 < V.nclus; }
static u32 csec(u32 c) { return V.data + ((c - 2) << V.sh); }

// ---------------------------------------------------------------- FAT
static int fat_flush(void) {
  if (wdirty == NONE) return 0;
  u32 s = wdirty; wdirty = NONE;
  for (u32 k = 0; k < V.copies; k++) { int e = put(W_FAT, V.fat0 + (V.copy0 + k) * V.fatsz + s, 1, win + (s - winbase) * 512); if (e) return e; }
  return 0;
}
static u8 *fat_at(u32 c, u32 *sec) {       // NULL = I/O error
  u32 byte = c << (V.fat32 ? 2 : 1), s = byte >> 9; if (sec) *sec = s;
  if (winbase == NONE || s < winbase || s >= winbase + WIN) {
    if (fat_flush()) return NULL;
    u32 b = s & ~(WIN - 1u); winbase = NONE;
    if (!blk_read(V.fat0 + V.copy0 * V.fatsz + b, umin(WIN, V.fatsz - b), win)) return NULL;
    winbase = b;
  }
  return win + (byte - winbase * 512);
}
static int fat_get(u32 c, u32 *v) { u8 *p = isclus(c) ? fat_at(c, NULL) : NULL; if (!p) return FE_IO; *v = V.fat32 ? r32(p) & 0x0FFFFFFF : r16(p); return 0; }
static int fat_set(u32 c, u32 v) {
  u32 s; u8 *p = isclus(c) ? fat_at(c, &s) : NULL; if (!p) return FE_IO;
  if (wdirty != s) { int e = fat_flush(); if (e) return e; }
  u32 old = V.fat32 ? r32(p) & 0x0FFFFFFF : r16(p);
  if (V.fat32) w32(p, (r32(p) & 0xF0000000) | (v & 0x0FFFFFFF)); else w16(p, v);
  wdirty = s;
  if (V.freeok) { if (!old && v && V.nfree) V.nfree--; else if (old && !v) V.nfree++; V.infodirty = true; }
  return 0;
}
static int fat_link(u32 c, u32 *next) {    // *next = 0 at the end of the chain; a link to nowhere is an error
  u32 v; int e = fat_get(c, &v); if (e) return e;
  if (v >= (V.fat32 ? 0x0FFFFFF8u : 0xFFF8u)) { *next = 0; return 0; }
  if (!isclus(v) || v == c) return FE_IO;
  *next = v; return 0;
}
static int chain_len(u32 first, u32 *len, u32 *last) {
  u32 n = 0, c = first, l = 0;
  while (c) { if (!isclus(c) || ++n > V.nclus) return FE_IO; l = c; int e = fat_link(c, &c); if (e) return e; }
  *len = n; *last = l; return 0;
}
static int grab(u32 *list, u32 max) {      // finds free clusters; changes nothing
  u32 n = 0, c = isclus(V.hint) ? V.hint : 2;
  for (u32 seen = 0; seen < V.nclus && n < max; seen++) { u32 v; int e = fat_get(c, &v); if (e) return e; if (!v) list[n++] = c; if (++c - 2 >= V.nclus) c = 2; }
  V.hint = c; return (int)n;
}
static int chain_add(u32 *first, u32 *last, const u32 *list, u32 n) { // from the tail: whatever reaches the card never points to an unfinished part
  int e; u32 eoc = V.fat32 ? 0x0FFFFFFF : 0xFFFF;
  for (u32 i = n; i--;) if ((e = fat_set(list[i], i + 1 == n ? eoc : list[i + 1]))) return e;
  if (*last && (e = fat_set(*last, list[0]))) return e;
  if ((e = fat_flush())) return e;
  if (!*first) *first = list[0];
  *last = list[n - 1]; return 0;
}
static int chain_free(u32 first, u32 size) { // a chain that looks damaged is left alone: better lose space than somebody's clusters
  u32 n, last, c = first; if (!first || chain_len(first, &n, &last) || (u64)n << (V.sh + 9) < size) return 0;
  while (c) { u32 nx; int e = fat_link(c, &nx); if (e || (e = fat_set(c, 0))) return e; c = nx; }
  return fat_flush();
}
static int info_flush(void) {
  if (!V.infodirty || !V.info || V.ro) return 0;
  V.infodirty = false; if (!blk_read(V.info, 1, scratch)) return FE_IO;
  w32(scratch + 488, V.nfree); return put(W_INFO, V.info, 1, scratch);
}

// ---------------------------------------------------------------- directories
typedef struct { u32 clus, sec, left, off, count; } dpos;   // left = sectors after this one in the cluster (or in the FAT16 root)
typedef struct { char name[768], shortn[13]; u8 attr; u32 first, size, dsec, doff; } dent;
static dent E;                                               // the entry read last
static u16 lname[260];

static bool dload(u32 s) { if (dsec == s) return true; dsec = NONE; if (!blk_read(s, 1, dbuf)) return false; dsec = s; return true; }
static void dopen(dpos *d, u32 clus) {     // 0 = root directory
  *d = (dpos){ 0 }; if (!clus && V.fat32) clus = V.rootclus;
  d->clus = clus; if (clus) { d->sec = csec(clus); d->left = (1u << V.sh) - 1; } else { d->sec = V.root; d->left = V.rootsecs - 1; }
}
static int dstep(dpos *d) {                // 1 = moved, 0 = end of the directory's space
  if (++d->count >= 65536) return 0;
  if ((d->off += 32) < 512) return 1;
  if (d->left) { d->off = 0; d->left--; d->sec++; return 1; }
  if (!d->clus) return 0;
  u32 n; int e = fat_link(d->clus, &n); if (e) return e; if (!n) return 0;
  d->clus = n; d->sec = csec(n); d->left = (1u << V.sh) - 1; d->off = 0; return 1;
}
static u8 sfn_sum(const u8 *n) { u8 s = 0; for (int i = 0; i < 11; i++) s = (u8)(((s & 1) << 7) + (s >> 1) + n[i]); return s; }
static void sfn_text(const u8 *e, char *o) {
  int n = 0; for (int i = 0; i < 11; i++) {
    int end = i < 8 ? 8 : 11; bool rest = false; for (int k = i; k < end; k++) rest |= e[k] != ' ';
    if (!rest) { if (i < 8) { i = 7; continue; } break; }
    if (i == 8) o[n++] = '.';
    u8 c = e[i]; if (c < 0x20 || c >= 0x7F) c = '_';
    if (c >= 'A' && c <= 'Z' && (e[12] & (i < 8 ? 0x08 : 0x10))) c += 32;
    o[n++] = (char)c;
  }
  o[n] = 0;
}
static void utf8_from16(const u16 *s, int n, char *o) {
  for (int i = 0; i < n; i++) {
    u32 c = s[i];
    if (c >= 0xD800 && c < 0xDC00 && i + 1 < n && s[i + 1] >= 0xDC00 && s[i + 1] < 0xE000) { c = 0x10000 + ((c - 0xD800) << 10) + (s[++i] - 0xDC00u); }
    else if (c >= 0xD800 && c < 0xE000) c = 0xFFFD;
    if (c < 0x80) *o++ = (char)c;
    else if (c < 0x800) { *o++ = (char)(0xC0 | c >> 6); *o++ = (char)(0x80 | (c & 63)); }
    else if (c < 0x10000) { *o++ = (char)(0xE0 | c >> 12); *o++ = (char)(0x80 | (c >> 6 & 63)); *o++ = (char)(0x80 | (c & 63)); }
    else { *o++ = (char)(0xF0 | c >> 18); *o++ = (char)(0x80 | (c >> 12 & 63)); *o++ = (char)(0x80 | (c >> 6 & 63)); *o++ = (char)(0x80 | (c & 63)); }
  }
  *o = 0;
}
static int utf16_from8(const char *in, u16 *o, int max) {   // units, or -1 when the text is not valid or too long
  const u8 *s = (const u8 *)in; int n = 0;
  while (*s) {
    u32 c = *s++; int more = c < 0x80 ? 0 : c >= 0xC2 && c < 0xE0 ? 1 : c >= 0xE0 && c < 0xF0 ? 2 : c >= 0xF0 && c < 0xF5 ? 3 : -1;
    if (more < 0) return -1; int m = more; if (more) c &= 0x3Fu >> more;
    while (m--) { if ((*s & 0xC0) != 0x80) return -1; c = c << 6 | (*s++ & 63); }
    if ((more == 2 && c < 0x800) || (more == 3 && c < 0x10000) || c > 0x10FFFF || (c >= 0xD800 && c < 0xE000)) return -1;
    if (n + (c > 0xFFFF) >= max) return -1;
    if (c > 0xFFFF) { o[n++] = (u16)(0xD7C0 + (c >> 10)); o[n++] = (u16)(0xDC00 + (c & 0x3FF)); } else o[n++] = (u16)c;
  }
  return n;
}
static const u8 lpos[13] = { 1, 3, 5, 7, 9, 14, 16, 18, 20, 22, 24, 28, 30 };
static int dread(dpos *d, bool *done) {    // next real entry into E: 1, 0 = no more, <0 error
  int want = 0, total = 0; u8 sum = 0;
  while (!*done) {
    if (!dload(d->sec)) return FE_IO;
    u32 sec = d->sec, off = d->off; u8 e[32]; memcpy(e, dbuf + off, 32);
    if (!e[0]) { *done = true; return 0; }
    int s = dstep(d); if (s < 0) return s; if (!s) *done = true;
    if (e[0] == 0xE5) { want = total = 0; continue; }
    if ((e[11] & 0x3F) == 0x0F) {
      int q = e[0] & 0x1F;
      if (e[0] & 0x40) { if (q < 1 || q > 20) { want = total = 0; continue; } total = want = q; sum = e[13]; }
      if (!total || q != want || e[13] != sum) { want = total = 0; continue; }
      for (int i = 0; i < 13; i++) lname[(q - 1) * 13 + i] = (u16)r16(e + lpos[i]);
      want--; continue;
    }
    if (e[11] & 0x08) { want = total = 0; continue; }       // volume label
    sfn_text(e, E.shortn); E.name[0] = 0;
    if (total && !want && sfn_sum(e) == sum) { int n = 0; while (n < total * 13 && lname[n]) n++; if (n <= 255) utf8_from16(lname, n, E.name); }
    if (!E.name[0]) memcpy(E.name, E.shortn, 13);
    E.attr = e[11]; E.first = r16(e + 26) | (V.fat32 ? r16(e + 20) << 16 : 0); E.size = r32(e + 28); E.dsec = sec; E.doff = off;
    return 1;
  }
  return 0;
}
static bool same(const char *a, const char *b, u32 n) { for (u32 i = 0; i < n; i++) if (!a[i] || up((u8)a[i]) != up((u8)b[i])) return false; return !a[n]; }
static int lookup(u32 dir, const char *name, u32 n) {        // 0 = found, in E
  dpos d; bool done = false; dopen(&d, dir); int r;
  while ((r = dread(&d, &done)) > 0) if (same(E.name, name, n) || same(E.shortn, name, n)) return 0;
  return r ? r : FE_NOENT;
}
// Walks to the parent folder. *leaf = last part of the path ("" for the root itself), *dir = first cluster of the parent (0 = root).
static int walk(const char *p, u32 *dir, const char **leaf, u32 *len) {
  if (!V.up) return FE_NOSD;
  if (same("sdmc:", p, 5)) p += 5;
  if (*p != '/') return FE_ARG;
  *dir = 0; *leaf = p; *len = 0;
  for (;;) {
    while (*p == '/') p++;
    if (!*p) return 0;
    if (*len) { int e = lookup(*dir, *leaf, *len); if (e) return e; if (!(E.attr & 0x10)) return FE_NOENT; if (!isclus(E.first) || (V.fat32 && E.first == V.rootclus)) return FE_IO; *dir = E.first; } // a folder that claims to be the root would lead writes out of our folder
    u32 n = 0; while (p[n] && p[n] != '/') n++;
    if (p[0] == '.' && (n == 1 || (n == 2 && p[1] == '.'))) return FE_ARG;
    *leaf = p; *len = n; p += n;
  }
}

bool fat_path_writable(const char *p) {
  static const char root[] = FAT_WRITE_ROOT; u32 n = sizeof root - 1;
  for (u32 i = 0; i < n; i++) if (!p[i] || up((u8)p[i]) != up((u8)root[i])) return false;
  const char *part = p + n;                // every part: not empty, not "." or "..", no ending in dot or space, no character that FAT forbids
  for (const char *c = part;; c++) {
    if (*c == '/' || !*c) {
      if (c == part) return false;
      if (c[-1] == '.' || c[-1] == ' ') return false;
      if (!*c) return true;
      part = c + 1; continue;
    }
    if ((u8)*c < 0x20 || *c == 0x7F || *c == ':' || *c == '\\' || *c == '*' || *c == '?' || *c == '"' || *c == '<' || *c == '>' || *c == '|') return false;
  }
}

static bool sfn_char(u8 c) { return (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '~' || c == '!' || c == '#' || c == '$' || c == '%' || c == '&' || c == '(' || c == ')' || c == '@' || c == '^' || c == '{' || c == '}'; }
static int sfn_taken(u32 dir, const u8 *s) {                 // 1 taken, 0 free
  dpos d; dopen(&d, dir);
  for (;;) { if (!dload(d.sec)) return FE_IO; const u8 *e = dbuf + d.off; if (!e[0]) return 0; if (e[0] != 0xE5 && (e[11] & 0x3F) != 0x0F && !memcmp(e, s, 11)) return 1; int r = dstep(&d); if (r <= 0) return r; }
}
static int sfn_make(u32 dir, const char *name, u32 n, u8 *s) {
  u32 dot = n; for (u32 i = n; i-- > 1;) if (name[i] == '.') { dot = i; break; }
  memset(s, ' ', 11); u32 b = 0, x = 0; bool exact = true; u32 h = 2166136261u;
  for (u32 i = 0; i < n; i++) h = (h ^ up((u8)name[i])) * 16777619u;
  for (u32 i = 0; i < dot; i++) { u8 c = up((u8)name[i]); if (!sfn_char(c)) { exact = false; if (c == ' ' || c == '.' || (c & 0xC0) == 0x80) continue; c = '_'; } if (b < 8) s[b++] = c; else exact = false; }
  for (u32 i = dot + 1; i < n; i++) { u8 c = up((u8)name[i]); if (!sfn_char(c)) { exact = false; if (c == ' ' || (c & 0xC0) == 0x80) continue; c = '_'; } if (x < 3) s[8 + x++] = c; else exact = false; }
  if (!b) { s[b++] = '_'; exact = false; }
  if (exact) return sfn_taken(dir, s) ? FE_IO : 0;           // the caller has looked for this name already, so it must be free
  for (u32 t = 0; t < 200; t++) {
    u32 k; if (t < 4) { k = umin(b, 6); s[k] = '~'; s[k + 1] = (u8)('1' + t); }
    else { k = umin(b, 2); for (int i = 0; i < 4; i++) s[k + (u32)i] = (u8)"0123456789ABCDEF"[h >> (12 - 4 * i) & 15]; s[k + 4] = '~'; s[k + 5] = (u8)('1' + t % 9); k += 4; if (t % 9 == 8) h = h * 16777619u + 1; }
    for (u32 i = k + 2; i < 8; i++) s[i] = ' ';
    int r = sfn_taken(dir, s); if (r <= 0) return r;
  }
  return FE_FULL;
}
static int zero_cluster(u32 c) { memset(scratch, 0, 512); for (u32 i = 0; i < 1u << V.sh; i++) { if (dsec == csec(c) + i) dsec = NONE; int e = put(W_DATA, csec(c) + i, 1, scratch); if (e) return e; } return 0; }

// Adds an entry with its long name. The sector that makes it visible is written last.
static int entry_add(u32 dir, const char *name, u32 n, u8 attr, u32 first) {
  static u16 u[260]; static char tmp[1024]; if (!n || n >= sizeof tmp) return FE_ARG;
  if (!dir) return FE_DENIED;                                // never in the root directory
  memcpy(tmp, name, n); tmp[n] = 0; int nu = utf16_from8(tmp, u, 256); if (nu < 1 || nu > 255) return FE_ARG;
  u8 s[11]; int e = sfn_make(dir, tmp, n, s); if (e) return e;
  char txt[13]; u8 se[32] = { 0 }; memcpy(se, s, 11); sfn_text(se, txt); bool plain = true; for (u32 i = 0; i <= n && plain; i++) plain = i < 13 && txt[i] == tmp[i];
  u32 parts = plain ? 0 : ((u32)nu + 12) / 13, need = parts + 1;
  struct { u32 sec, off; } slot[22]; u32 k = 0, mark = NONE; // mark = index of the first slot at or behind the end marker
  dpos d; dopen(&d, dir);
  for (;;) {
    if (!dload(d.sec)) return FE_IO;
    u8 c = dbuf[d.off]; if (mark == NONE) { if (!c) mark = k; else if (c != 0xE5) k = 0; }
    if (mark != NONE || c == 0xE5) { slot[k].sec = d.sec; slot[k++].off = d.off; if (k == need + (mark != NONE)) break; }
    if (mark == NONE && k == need) break;
    u32 lastc = d.clus; int r = dstep(&d); if (r < 0) return r;
    if (!r) {
      if (k == need) break;
      if (d.count >= 65535) return FE_FULL;
      u32 c1; r = grab(&c1, 1); if (r < 0) return r; if (!r) return FE_FULL;
      if ((e = zero_cluster(c1))) return e;
      u32 f = dir, l = lastc; if ((e = chain_add(&f, &l, &c1, 1))) return e;
      d.clus = c1; d.sec = csec(c1); d.left = (1u << V.sh) - 1; d.off = 0;
    }
  }
  // sectors in the order of the slots
  u32 g[4], ng = 0, vis = 0; for (u32 i = 0; i < k; i++) { if (!ng || g[ng - 1] != slot[i].sec) { if (ng == 4) return FE_IO; g[ng++] = slot[i].sec; } if (i == mark) vis = ng - 1; }
  if (mark == NONE || mark >= need) vis = ng - 1;
  u8 sum = sfn_sum(s);
  for (u32 step = 0; step < ng; step++) {                    // behind the marker first (still invisible), then the rest in order
    u32 q = step < ng - 1 - vis ? ng - 1 - step : step - (ng - 1 - vis);
    if (!dload(g[q])) return FE_IO;
    bool change = false;
    for (u32 i = 0; i < k; i++) if (slot[i].sec == g[q]) {
      u8 *o = dbuf + slot[i].off;
      if (i >= need) { if (o[0]) { o[0] = 0; change = true; } continue; }   // the new end marker
      change = true; memset(o, 0, 32);
      if (i < parts) {
        u32 p = parts - i; o[0] = (u8)(p | (i ? 0 : 0x40)); o[11] = 0x0F; o[13] = sum;
        for (u32 j = 0; j < 13; j++) { u32 at = (p - 1) * 13 + j; w16(o + lpos[j], at < (u32)nu ? u[at] : at == (u32)nu ? 0 : 0xFFFF); }
      } else { memcpy(o, s, 11); o[11] = attr; w16(o + 16, FAT_DATE); w16(o + 18, FAT_DATE); w16(o + 24, FAT_DATE); if (V.fat32) w16(o + 20, first >> 16); w16(o + 26, first); }
    }
    if (change && (e = put(W_DATA, g[q], 1, dbuf))) { dsec = NONE; return e; }
  }
  E.attr = attr; E.first = first; E.size = 0; E.dsec = slot[parts].sec; E.doff = slot[parts].off; return 0;
}

// ---------------------------------------------------------------- files
static file_t *fd_(int fd) { return V.up && fd >= 0 && fd < FAT_NFD && F[fd].used ? &F[fd] : NULL; }
static u32 cbytes(void) { return 512u << V.sh; }

static int commit(file_t *f) {             // everything the directory entry refers to is on the card already
  if (!f->dirty) return 0;
  int e = fat_flush(); if (e) return e;
  if (!dload(f->dsec)) return FE_IO;
  u8 *o = dbuf + f->doff; if (V.ro) return FE_DENIED;
  if (V.fat32) w16(o + 20, f->first >> 16); w16(o + 26, f->first); w32(o + 28, f->size); w16(o + 22, 0); w16(o + 24, FAT_DATE); o[11] |= 0x20;
  if ((e = put(W_DATA, f->dsec, 1, dbuf))) { dsec = NONE; return e; }
  f->dirty = false; f->since = 0;
  if (f->replace) { f->replace = false; e = chain_free(f->oldfirst, f->oldsize); }
  return e;
}

int fat_open(const char *path, int mode) {
  if (mode < 0 || mode > 2) return FE_ARG;
  if (!V.up) return FE_NOSD;
  if (mode && (!fat_path_writable(path) || V.ro)) return FE_DENIED;
  u32 dir, n; const char *leaf; int e = walk(path, &dir, &leaf, &n); if (e) return e; if (!n) return FE_DENIED;
  int fd = 0; while (fd < FAT_NFD && F[fd].used) fd++;
  if (fd == FAT_NFD) return FE_NOFD;
  e = lookup(dir, leaf, n);
  if (e == FE_NOENT && mode) e = entry_add(dir, leaf, n, 0x20, 0); else if (!e && (E.attr & 0x10)) return mode ? FE_DENIED : FE_NOENT;
  if (e) return e;
  if (mode && (E.attr & 0x01)) return FE_DENIED;             // write protected by its owner
  for (int i = 0; i < FAT_NFD; i++) if (F[i].used && F[i].dsec == E.dsec && F[i].doff == E.doff && (mode || F[i].write)) return FE_DENIED;
  file_t f = { .used = true, .write = mode != 0, .first = E.first, .size = E.size, .dsec = E.dsec, .doff = E.doff };
  if (f.first && !isclus(f.first)) return FE_IO;
  if (f.size && !f.first) return FE_IO;
  if (mode == 1 && (f.first || f.size)) { f.oldfirst = f.first; f.oldsize = f.size; f.replace = f.dirty = true; f.first = f.size = 0; }
  if (mode && f.first) { if ((e = chain_len(f.first, &f.chain, &f.last))) return e; if ((u64)f.chain << (V.sh + 9) < f.size) return FE_IO; }
  F[fd] = f; return fd;
}
static int cluster_at(file_t *f, u32 idx, u32 *c) {
  if (!f->cclus || f->cidx > idx) { f->cidx = 0; f->cclus = f->first; }
  if (!isclus(f->cclus)) { f->cclus = 0; return FE_IO; }
  while (f->cidx < idx) { u32 n; int e = fat_link(f->cclus, &n); if (e || !n) { f->cclus = 0; return FE_IO; } f->cclus = n; f->cidx++; }
  *c = f->cclus; return 0;
}
static int run_at(file_t *f, u32 off, u32 want, u32 *sec, u32 *in, u32 *bytes) { // contiguous piece that starts at off
  u32 cs = V.sh + 9, idx = off >> cs, c; int e = cluster_at(f, idx, &c); if (e) return e;
  u32 o = off & (cbytes() - 1), have = cbytes() - o; *sec = csec(c) + (o >> 9); *in = o & 511;
  while (have < want) { u32 p = c; if ((e = cluster_at(f, ++idx, &c))) return e; if (c != p + 1) break; have += cbytes(); }
  *bytes = umin(have, want); return 0;
}
i32 fat_read(int fd, u32 off, void *buf, u32 n) {
  file_t *f = fd_(fd); if (!f) return V.up ? FE_ARG : FE_NOSD;
  if (off >= f->size) return 0;
  n = umin(umin(n, f->size - off), 0x40000000); u8 *b = buf; u32 left = n;
  while (left) {
    u32 sec, in, len; int e = run_at(f, off, left, &sec, &in, &len); if (e) return e;
    off += len; left -= len;
    while (len) {
      u32 k; if (!in && len >= 512) { k = len & ~511u; if (!blk_read(sec, k >> 9, b)) return FE_IO; sec += k >> 9; }
      else { k = umin(512 - in, len); if (!blk_read(sec, 1, scratch)) return FE_IO; memcpy(b, scratch + in, k); sec++; in = 0; }
      b += k; len -= k;
    }
  }
  return (i32)n;
}
// Writes n bytes at sector sec + in; b = NULL writes zeros. old = bytes of the first sector on that still belong to the file
static int wbytes(u32 sec, u32 in, const u8 *b, u32 n, u64 old) {
  while (n) {
    u32 k; int e;
    if (b && !in && n >= 512) { k = n & ~511u; e = put(W_DATA, sec, k >> 9, b); sec += k >> 9; old = old > k ? old - k : 0; }
    else {
      k = umin(512 - in, n); if (old && k < 512) { if (!blk_read(sec, 1, scratch)) return FE_IO; if (old < 512) memset(scratch + old, 0, 512 - (u32)old); } else memset(scratch, 0, 512);
      if (b) memcpy(scratch + in, b, k); else memset(scratch + in, 0, k);
      e = put(W_DATA, sec, 1, scratch); sec++; in = 0; old = old > 512 ? old - 512 : 0;
    }
    if (e) return e; if (b) b += k; n -= k;
  }
  return 0;
}
static i32 write_(file_t *f, u32 off, const u8 *b, u32 n) {  // off <= size
  u32 done = 0;
  while (done < n) {
    u32 want = n - done, len = 0; u64 cap = (u64)f->chain << (V.sh + 9); int e;
    if (off < cap) {
      if (want > cap - off) want = (u32)(cap - off);
      u32 sec, in; if ((e = run_at(f, off, want, &sec, &in, &len))) return e;
      u32 at = off - in; if ((e = wbytes(sec, in, b, len, f->size > at ? f->size - at : 0))) return e;
    } else {
      u32 list[BATCH], k = (u32)(((u64)want + cbytes() - 1) >> (V.sh + 9)); int got = grab(list, umin(k, BATCH)); if (got < 0) return got;
      if (!got) return done ? (i32)done : FE_FULL;
      for (u32 i = 0; i < (u32)got && len < want;) {         // data first, in runs of neighbouring clusters
        u32 j = i + 1; while (j < (u32)got && list[j] == list[j - 1] + 1) j++;
        u32 m = (u32)(((u64)(j - i) << (V.sh + 9)) < want - len ? (j - i) << (V.sh + 9) : want - len);
        if ((e = wbytes(csec(list[i]), 0, b ? b + len : NULL, m, 0))) return e;
        len += m; i = j;
      }
      if ((e = chain_add(&f->first, &f->last, list, (u32)got))) return e;
      f->chain += (u32)got;
    }
    off += len; done += len; if (b) b += len;
    if (off > f->size) { f->size = off; f->dirty = true; }
    if ((f->since += len) >= COMMIT_EVERY && !f->replace && (e = commit(f))) return e;
  }
  return (i32)done;
}
i32 fat_write(int fd, u32 off, const void *buf, u32 n) {
  file_t *f = fd_(fd); if (!f) return V.up ? FE_ARG : FE_NOSD;
  if (!f->write || V.ro) return FE_DENIED;
  n = umin(umin(n, 0x40000000), 0xFFFFFFFFu - off); if (!n) return 0;
  if (off > f->size) { u32 gap = off - f->size; if (gap > MAX_GAP) return FE_ARG; i32 r = write_(f, f->size, NULL, gap); if (r < 0) return r; if ((u32)r < gap) return FE_FULL; }
  return write_(f, off, buf, n);
}
int fat_size(int fd, u32 *size) { file_t *f = fd_(fd); if (!f) return FE_ARG; *size = f->size; return 0; }
int fat_close(int fd) { file_t *f = fd_(fd); if (!f) return V.up ? FE_ARG : FE_NOSD; int e = f->write ? commit(f) : 0; f->used = false; int i = info_flush(); return e ? e : i; }
int fat_close_all(void) { int e = 0; for (int i = 0; i < FAT_NFD; i++) if (V.up && F[i].used) { int r = fat_close(i); if (r) e = r; } return e; }
bool fat_readonly(void) { return V.ro; }

int fat_mkdir(const char *path) {
  u32 dir, n; const char *leaf; int e = walk(path, &dir, &leaf, &n); if (e) return e; if (!n) return 0;
  e = lookup(dir, leaf, n); if (!e) return E.attr & 0x10 ? 0 : FE_DENIED; if (e != FE_NOENT) return e;
  if (!fat_path_writable(path) || V.ro || !dir) return FE_DENIED;
  u32 c, first = 0, last = 0; int r = grab(&c, 1); if (r < 0) return r; if (!r) return FE_FULL;
  if ((e = zero_cluster(c))) return e;
  memset(scratch, 0, 512); // "." and ".."
  for (int i = 0; i < 2; i++) { u8 *o = scratch + 32 * i; u32 t = i ? dir : c; memset(o, ' ', 11); o[0] = '.'; if (i) o[1] = '.'; o[11] = 0x10; w16(o + 24, FAT_DATE); if (V.fat32) w16(o + 20, t >> 16); w16(o + 26, t); }
  if ((e = put(W_DATA, csec(c), 1, scratch)) || (e = chain_add(&first, &last, &c, 1)) || (e = entry_add(dir, leaf, n, 0x10, c))) return e;
  return info_flush();
}
static bool too_long(const char *s) { for (int i = 0; i < 256; i++) if (!s[i]) return false; return true; } // the mailbox record holds 255 bytes
int fat_list(const char *path, u32 skip, bool (*cb)(void *, const char *, bool, u32), void *ctx, bool *more) {
  u32 dir, n; const char *leaf; *more = false; int e = walk(path, &dir, &leaf, &n); if (e) return e;
  if (n) { if ((e = lookup(dir, leaf, n))) return e; if (!(E.attr & 0x10)) return FE_NOENT; dir = E.first; if (!isclus(dir)) return FE_IO; }
  dpos d; bool done = false; dopen(&d, dir); int r, count = 0;
  while ((r = dread(&d, &done)) > 0) {
    if (E.shortn[0] == '.') continue;                        // "." and ".."
    if (skip) { skip--; continue; }
    if (!cb(ctx, too_long(E.name) ? E.shortn : E.name, E.attr & 0x10, E.attr & 0x10 ? 0 : E.size)) { *more = true; break; }
    count++;
  }
  return r < 0 ? r : count;
}

// ---------------------------------------------------------------- finding and checking the volume
static bool is_bpb(const u8 *b) { u32 spc = b[13]; return (b[0] == 0xEB || b[0] == 0xE9) && r16(b + 510) == 0xAA55 && r16(b + 11) == 512 && spc && !(spc & (spc - 1)) && r16(b + 14) && (b[16] == 1 || b[16] == 2); }
int fat_mount(u32 card, bool readonly, const char **msg) {
  u8 *b = scratch; memset(&V, 0, sizeof V); memset(F, 0, sizeof F); winbase = wdirty = dsec = NONE; const char *dummy; if (!msg) msg = &dummy;
  *msg = "FAT: card cannot be read"; if (!blk_read(0, 1, b)) return FE_IO;
  *msg = "FAT: no partition table, format as FAT32"; if (r16(b + 510) != 0xAA55) return FE_NOSD;
  u32 part = 0, psize = card;
  if (!memcmp(b + 3, "EXFAT   ", 8)) { *msg = "FAT: this is exFAT, format as FAT32"; return FE_NOSD; }
  if (!is_bpb(b)) {
    u8 t[64]; memcpy(t, b + 446, 64); bool ex = false, ok = false;
    for (int i = 0; i < 4 && !ok; i++) {
      u8 *q = t + 16 * i; u32 ty = q[4], s = r32(q + 8), z = r32(q + 12);
      if (!s || !z || (card && (s >= card || z > card - s)) || (ty != 1 && ty != 4 && ty != 6 && ty != 7 && ty != 0x0E && ty != 0x0B && ty != 0x0C)) continue;
      if (!blk_read(s, 1, b)) { *msg = "FAT: card cannot be read"; return FE_IO; }
      if (!memcmp(b + 3, "EXFAT   ", 8)) { ex = true; continue; }
      if (is_bpb(b)) { part = s; psize = z; ok = true; }
    }
    if (!ok) { *msg = ex ? "FAT: this is exFAT, format as FAT32" : "FAT: no FAT partition, format as FAT32"; return FE_NOSD; }
  }
  u32 spc = b[13], res = r16(b + 14), nf = b[16], re = r16(b + 17), tot = r16(b + 19), fs = r16(b + 22), flags = 0, info = 0; while (1u << V.sh < spc) V.sh++;
  if (!tot) tot = r32(b + 32);
  V.fat32 = !fs; if (V.fat32) { fs = r32(b + 36); flags = r16(b + 40); V.rootclus = r32(b + 44); info = r16(b + 48); }
  *msg = "FAT: damaged boot sector";
  if (!tot || !fs || fs > 0x00400000 || (psize && tot > psize) || part + tot < part || r16(b + (V.fat32 ? 42 : 17)) == (V.fat32 ? 0xFFFFu : 0u)) return FE_NOSD;
  V.rootsecs = (re * 32 + 511) / 512; u32 head = res + nf * fs + V.rootsecs; if (head >= tot) return FE_NOSD;
  V.nclus = (tot - head) >> V.sh; V.fatsz = fs; V.fat0 = part + res; V.root = V.fat0 + nf * fs; V.data = V.root + V.rootsecs; V.copies = nf;
  if (V.nclus < 4085 && !V.fat32) { *msg = "FAT: FAT12 is not supported, use FAT32"; return FE_NOSD; }
  if (((u64)V.nclus + 2) << (V.fat32 ? 2 : 1) > (u64)fs * 512) return FE_NOSD;
  if (V.fat32 && (V.rootclus - 2 >= V.nclus || re)) return FE_NOSD;
  if (flags & 0x80) { V.copy0 = flags & 15; V.copies = 1; if (V.copy0 >= nf) return FE_NOSD; }
  V.hint = 2; V.ro = readonly;
  if (V.fat32 != (V.nclus >= 65525)) V.ro = true;            // type and size contradict each other: other systems may read it differently, so do not write
  if (V.fat32 && info && info < res && blk_read(part + info, 1, b) && r32(b) == 0x41615252 && r32(b + 484) == 0x61417272 && r32(b + 508) == 0xAA550000) {
    V.info = part + info; V.nfree = r32(b + 488); V.freeok = V.nfree <= V.nclus; u32 h = r32(b + 492); if (h >= 2 && h - 2 < V.nclus) V.hint = h;
  }
  V.up = true; *msg = V.fat32 ? (V.ro ? "FAT32 found, read only" : "FAT32 found") : (V.ro ? "FAT16 found, read only" : "FAT16 found"); return 0;
}
