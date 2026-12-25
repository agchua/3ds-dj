// A console on the PC that runs the finished file out/dj3.firm exactly as it would lie on the SD card: loader checks, both processors instruction by instruction, devices at register level.
// It knows nothing about our sources; the ELF files are read for symbol names in messages only. What it cannot show: real electrical timing, cache and bus speed, chips that differ from the documents.
//   build:  python tools/cc.py simbare.exe tests/sim_bare/sim.c -O3 -fno-sanitize=all -Wno-double-promotion -Wno-misleading-indentation
//   run:    tests/sim_bare/run.py does everything (card image, scenarios, checks). By hand: build/simbare.exe key=value ...
//   firm= card= script= out=(folder for pictures, sound.wav, card.new)   codec=0 mcu=0 n3ds=1 mul=1..3 (clock) card=none wp=1 sdsc=1 cwp=1 posreg=0 three60=1 exc=1 (deliver exceptions) screens=0
//   slow=2.. (that many times fewer ARM11 instructions per second)   flaky=N (every Nth data command fails with a checksum error)   a9late= a11late= (ms by which one processor starts later)   detect= (ms until the card is reported)   model= (MCU model number)   limit= (ms)
// Script, one command per line: wait MS | down KEYS | up KEYS | tap KEY | touch X Y | release | pad X Y | slider V | mcu HEXBITS | lid 0/1 | jack 0/1 | shot NAME | print SYMBOL | poke ADDR|SYMBOL VALUE | eject | say TEXT | end
#include "dev.h"
#include "png.h"
typedef struct { u32 a, n; const char *s; bool f; } sy; static sy *syt; static int nsy; static const char *outdir = "."; static u64 limit = ~0ull;
static int cmpsy(const void *a, const void *b) { u32 x = ((const sy *)a)->a, y = ((const sy *)b)->a; return x < y ? -1 : x > y; }
static u8 *slurp(const char *p, u32 *n) { FILE *f = fopen(p, "rb"); if (!f) return NULL; fseek(f, 0, SEEK_END); *n = (u32)ftell(f); fseek(f, 0, SEEK_SET); u8 *b = malloc(*n + 1); if (fread(b, 1, *n, f) != *n) exit(2); b[*n] = 0; fclose(f); return b; }
static void elf(const char *p) { u32 n; u8 *b = slurp(p, &n); if (!b) return; u32 sh = *(u32 *)(b + 32), k = *(u16 *)(b + 48); for (u32 i = 0; i < k; i++) { u32 *h = (u32 *)(b + sh + i * 40); if (h[1] != 2) continue; u32 *st = (u32 *)(b + sh + h[6] * 40); for (u32 j = 0; j < h[5]; j += 16) { u32 *e = (u32 *)(b + h[4] + j); u32 ty = e[3] & 15; const char *s = (char *)b + st[4] + e[0]; if (ty > 2 || !*s || *s == '$' || !e[1]) continue; syt = realloc(syt, (size_t)(nsy + 1) * sizeof *syt); syt[nsy++] = (sy){ e[1], e[2], s, ty == 2 }; } } }
static const sy *find(u32 a) { int lo = 0, hi = nsy; while (lo < hi) { int m = (lo + hi) / 2; if (syt[m].a <= a) lo = m + 1; else hi = m; } return lo && a - syt[lo - 1].a < 0x20000 ? syt + lo - 1 : NULL; }
static const char *sym(u32 a) { static char b[4][96]; static int k; const sy *s = find(a); k = (k + 1) & 3; if (s) snprintf(b[k], 96, "%s+%X (%08X)", s->s, a - s->a, a); else snprintf(b[k], 96, "%08X", a); return b[k]; }
static u32 symaddr(const char *n) { for (int i = 0; i < nsy; i++) if (!strcmp(syt[i].s, n)) return syt[i].a; char *e; u32 a = (u32)strtoul(n, &e, 16); if (*e) { printf("no symbol %s\n", n); exit(2); } return a; }
static void regs(cpu_t *c) { printf("  %s pc %s  lr %s  cpsr %08X\n   ", c->name, sym(c->pc), sym(c->r[14]), get_cpsr(c)); for (int i = 0; i < 14; i++) printf(" r%d=%08X", i, c->r[i]); printf("\n"); }

// ---------------------------------------------------------------- the picture as the panels show it
static void pixel(const pdc_t *p, u32 base, u32 x, u32 y, u8 *o) { u32 a = base + x * p->step + (239 - y) * bpp(p->fmt); const u8 *q = phys(&A11, a); if ((p->fmt & 7) == 2) { u32 c = *(const u16 *)q; o[0] = (u8)((c >> 11) * 255 / 31); o[1] = (u8)((c >> 5 & 63) * 255 / 63); o[2] = (u8)((c & 31) * 255 / 31); } else { o[0] = q[2]; o[1] = q[1]; o[2] = q[0]; } }
static void shot(const char *name) {
  bool three = (P[0].fmt >> 4 & 3) >= 2; u32 W = three ? 800 : 400; u8 *b = calloc(W * 480, 3), c[3];
  for (int s = 0; s < 2; s++) for (u32 e = 0; e < (s || !three ? 1u : 2u); e++) for (u32 x = 0; x < (s ? 320u : 400u); x++) for (u32 y = 0; y < 240; y++) {
    if (panel && bl[s] && lcdreg[s] >> 24 & 1) { c[0] = lcdreg[s] & 255; c[1] = lcdreg[s] >> 8 & 255; c[2] = lcdreg[s] >> 16 & 255; } else if (visible(s) && P[s].latched + P[s].frame > 0) pixel(P + s, e ? P[s].right : P[s].left, x, y, c); else c[0] = c[1] = c[2] = 0;
    memcpy(b + ((y + (u32)s * 240) * W + x + e * 400 + (s ? 40 : 0)) * 3, c, 3); }
  char f[300]; snprintf(f, sizeof f, "%s/%s.png", outdir, name); png_rgb(f, b, (int)W, 480); free(b); static u64 lt, lf; double rate = (double)(P[0].flips - lf) * 134055928.0 / (double)(now - lt + 1); lf = P[0].flips; lt = now; printf("%.0f ms: picture %s, %.0f new top pictures per second since the last one%s%s\n", MSNOW, f, rate, three ? " (left eye, right eye)" : "", !panel ? " (panels off)" : "");
}
// ---------------------------------------------------------------- script
static char *sc; static bool saw_end; static const char *const KN[12] = { "A", "B", "SELECT", "START", "RIGHT", "LEFT", "UP", "DOWN", "R", "L", "X", "Y" };
static void setkeys(char *s, bool on) { for (char *t = strtok(s, " ,"); t; t = strtok(NULL, " ,")) { if (!strcmp(t, "ZL") || !strcmp(t, "ZR")) { u8 b = t[1] == 'L' ? 4 : 2; keyz = on ? keyz | b : keyz & ~b; continue; } int i = 0; while (i < 12 && strcmp(KN[i], t)) i++; if (i == 12) { printf("script: key %s\n", t); exit(2); } keys = (u16)(on ? keys | 1 << i : keys & ~(1 << i)); } }
static u32 v2p(u32 a) { return a; }
static void script_ev(void) {
  static char pend_up[32]; if (*pend_up) { setkeys(pend_up, false); *pend_up = 0; script_next = now + MSs(120); return; }
  while (sc && *sc) {
    char l[256]; char *e = strchr(sc, '\n'); size_t n = e ? (size_t)(e - sc) : strlen(sc); snprintf(l, sizeof l, "%.*s", (int)(n > 255 ? 255 : n), sc); sc += n + (e != NULL); l[strcspn(l, "\r")] = 0; if (!*l || *l == '#') continue;
    char *a = strchr(l, ' '); if (a) *a++ = 0; else a = l + strlen(l); int x = 0, y = 0; sscanf(a, "%d %d", &x, &y);
    if (!strcmp(l, "wait")) { script_next = now + MSs(x); return; } else if (!strcmp(l, "down")) setkeys(a, true); else if (!strcmp(l, "up")) setkeys(a, false); else if (!strcmp(l, "tap")) { snprintf(pend_up, 32, "%s", a); setkeys(a, true); script_next = now + MSs(120); return; }
    else if (!strcmp(l, "touch")) { In.down = true; In.x = x; In.y = y; } else if (!strcmp(l, "release")) In.down = false; else if (!strcmp(l, "pad")) { In.cx = x; In.cy = y; } else if (!strcmp(l, "slider")) mcu[8] = (u8)x; else if (!strcmp(l, "mcu")) mcu_ev |= (u32)strtoul(a, NULL, 16);
    else if (!strcmp(l, "lid")) { mcu[0x0F] = (u8)((mcu[0x0F] & ~2) | (x ? 2 : 0)); mcu_ev |= x ? 1u << 6 : 1u << 5; } else if (!strcmp(l, "jack")) jack = (u8)x; else if (!strcmp(l, "shot")) shot(a); else if (!strcmp(l, "eject")) { sd_update(); K.present = false; S.stat |= 8; } else if (!strcmp(l, "say")) printf("%.0f ms: %s\n", MSNOW, a);
    else if (!strcmp(l, "print")) { u32 p = symaddr(a); u8 *q = phys(p < 0x10000000 ? &A9 : &A11, p); printf("%.0f ms: %s = %d\n", MSNOW, a, q ? *(i32 *)q : 0); } else if (!strcmp(l, "poke")) { char *v = strchr(a, ' '); *v++ = 0; u32 p = v2p(symaddr(a)); *(u32 *)phys(p < 0x10000000 ? &A9 : &A11, p) = (u32)strtoul(v, NULL, 16); }
    else if (!strcmp(l, "end")) { saw_end = true; script_end = 3; slice_end = 0; script_next = ~0ull; return; } else { printf("script: %s?\n", l); exit(2); }
  }
  script_next = ~0ull;
}
// ---------------------------------------------------------------- the loader: the checks of boot9strap, Luma3DS and fastboot3DS as documented (3dbrew "FIRM", GBATEK "FIRM Format"), the strictest of the three each time
static u32 rotr(u32 x, int n) { return x >> n | x << (32 - n); }
static void sha256(const u8 *d, u32 n, u8 *out) {
  static u32 k[64]; if (!k[0]) { int c = 0; for (u32 p = 2; c < 64; p++) { bool pr = true; for (u32 q = 2; q * q <= p; q++) if (p % q == 0) pr = false; if (pr) { long double r = cbrtl((long double)p); k[c++] = (u32)((r - floorl(r)) * 4294967296.0L); } } }
  u32 h[8] = { 0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19 }; u64 bitsn = (u64)n * 8; u32 tot = (n + 9 + 63) & ~63u;
  for (u32 o = 0; o < tot; o += 64) { u8 b[64]; for (u32 i = 0; i < 64; i++) { u32 j = o + i; b[i] = j < n ? d[j] : j == n ? 0x80 : j >= tot - 8 ? (u8)(bitsn >> (8 * (tot - 1 - j))) : 0; } u32 w[64]; for (int i = 0; i < 16; i++) w[i] = __builtin_bswap32(((u32 *)(void *)b)[i]); for (int i = 16; i < 64; i++) w[i] = w[i - 16] + (rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ w[i - 15] >> 3) + w[i - 7] + (rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ w[i - 2] >> 10);
    u32 v[8]; memcpy(v, h, 32); for (int i = 0; i < 64; i++) { u32 t = v[7] + (rotr(v[4], 6) ^ rotr(v[4], 11) ^ rotr(v[4], 25)) + ((v[4] & v[5]) ^ (~v[4] & v[6])) + k[i] + w[i], u = (rotr(v[0], 2) ^ rotr(v[0], 13) ^ rotr(v[0], 22)) + ((v[0] & v[1]) ^ (v[0] & v[2]) ^ (v[1] & v[2])); memmove(v + 1, v, 28); v[4] += t; v[0] = t + u; } for (int i = 0; i < 8; i++) h[i] += v[i]; }
  for (int i = 0; i < 8; i++) { u32 b = __builtin_bswap32(h[i]); memcpy(out + i * 4, &b, 4); }
}
#define NEEDL(c, ...) do { if (!(c)) { printf("LOADER refuses the file: "); printf(__VA_ARGS__); printf("\n"); exit(3); } } while (0)
static void load(const char *path) {
  for (u32 i = 0; i < 0x8000000; i += 4096) memset(ramlo + i + 64, 0xA7, 64); memset(ramlo + 0x7F00000, 0xA7, 0x100000); memset(ramlo + 0x2000000, 0x5C, 0x1000000); memset(axi, 0x39, 0x7FC00); memset(a9ram, 0x4D, 0x100000); // nobody promises cleared memory
  u32 n; u8 *f = slurp(path, &n); NEEDL(f && n >= 0x200, "no file %s", path); NEEDL(!memcmp(f, "FIRM", 4), "magic"); NEEDL(n <= 0x400000, "%u bytes, fastboot3DS takes 4 MiB", n); u32 *h = (u32 *)f, e11 = h[2], e9 = h[3]; bool in9 = false, in11 = false; NEEDL(e9, "no ARM9 entry"); NEEDL((h[4] & 3) == 1, "flag byte %02X: bit 0 = screens on, bit 1 must be 0", h[4]);
  for (int i = 0; i < 4; i++) { u32 *s = h + 16 + i * 12, o = s[0], a = s[1], z = s[2]; if (!z) continue; u8 d[32]; NEEDL(o >= 0x200 && !(o & 0x1FF) && !(z & 0x1FF) && !(a & 3) && o + z <= n && o + z > o && a + z > a, "section %d: offset %X, address %08X, size %X", i, o, a, z); sha256(f + o, z, d); NEEDL(!memcmp(d, s + 4, 32), "section %d: wrong SHA-256", i);
    bool r9 = a >= 0x08000040 && a + z <= 0x08100000, vr = a >= 0x18000000 && a + z <= 0x18600000, ax = a >= 0x1FF80000 && a + z <= 0x1FFFFC00, fc = a >= 0x20001000 + n && a + z <= 0x28000000; NEEDL(r9 || vr || ax || fc, "section %d: %08X..%08X is not an allowed place", i, a, a + z); NEEDL(s[3] == 2, "section %d: copy method %u", i, s[3]);
    for (int j = 0; j < i; j++) { u32 *t = h + 16 + j * 12; NEEDL(!t[2] || a >= t[1] + t[2] || a + z <= t[1], "sections %d and %d overlap", i, j); } memcpy(phys(r9 ? &A9 : &A11, a), f + o, z); if (e9 >= a && e9 < a + z && r9) in9 = true; if (e11 >= a && e11 < a + z) in11 = true; }
  NEEDL(in9 && !(e9 & 3), "ARM9 entry %08X outside its section", e9); NEEDL(in11 && !(e11 & 3), "ARM11 entry %08X outside the sections", e11); free(f);
  // state at the hand-over
  A9.cpsr = 0xC0 | M_SVC; A9.pc = e9; A9.sctlr = 0x00052078; A11.cpsr = 0x1C0 | M_SVC; A11.pc = e11; A11.sctlr = 0x00054078; for (int i = 0; i < 15; i++) { A9.r[i] = 0xD1D10000u + (u32)i * 4 + 1; A11.r[i] = 0xBAD00001u + (u32)i * 16; } for (int i = 0; i < 32; i++) A11.v.w[i] = 0x7FC00000 + (u32)i;
  static const char nm[] = "sdmc:/luma/payloads/dj3.firm"; u32 fb[6] = { 0x18300000, 0x18300000, 0x18346500, 0x18400000, 0x18400000, 0x18446500 }; memcpy(itcm + 0x3000, nm, sizeof nm); memcpy(itcm + 0x3200, fb, 24); u32 av[2] = { 0x01FFB000, 0x01FFB200 }; memcpy(itcm + 0x3100, av, 8); A9.r[0] = O.screens_off ? 1 : 2; A9.r[1] = 0x01FFB100; A9.r[2] = 0x0004BEEF;
  for (int s = 0; s < 2; s++) { memcpy(P[s].r, T2[s], sizeof T2[s]); u32 *r = P[s].r; r[0x68 / 4] = r[0x94 / 4] = s ? 0x18346500 : 0x18300000; r[0x6C / 4] = r[0x98 / 4] = s ? 0x18446500 : 0x18400000; r[0x70 / 4] = s ? 0x00080301 : 0x00080341; r[0x74 / 4] = 0x00010501; r[0x90 / 4] = 720; r[0x9C / 4] = 0x01920000; pdc_load(P + s); P[s].latch = P[s].t0 = (u64)s * 100000; if (s) P[s].t0 = 0; }
  if (O.screens_off) { gpucnt = 1; panel = false; } for (u32 i = 0; i < 0x200000; i += 4) *(u32 *)(vram + 0x300000 + i) = 0x20202020; G.tctrl = 7; G.tload = G.tval = 5000; G.dist = G.cpu = 1; G.en[0] = 0xFFFFFFFF; G.pend[1] = 0x1000; // leftovers
  X.send[0] = 0x33; X.send[1] = 0x44; X.cnt[0] = X.cnt[1] = 0x8000; X.n[0] = 5; X.n[1] = 3; T9.cnt[0] = 0xC0; codec_reset(); mcu[0] = 0x13; mcu[1] = 0x25; mcu[8] = 0; mcu[9] = 40; mcu[0x0B] = 76; mcu[0x0F] = 2; mcu[0x46] = 0; mcu[0x49] = 0x60; mcu[0x4A] = 0xBE; mcu_ev = 0x02000040; I2[1].ex = I2[2].ex = 0; I2[1].scl = 0;
}
static struct { u64 n; const sy *s; } prof[4096]; static u64 profacc;
static void finish(int code) {
  char f[300]; if (nwav) { snprintf(f, sizeof f, "%s/sound.wav", outdir); FILE *w = fopen(f, "wb"); if (w) { u32 n = nwav * 2, h[11] = { 0x46464952, 36 + n, 0x45564157, 0x20746D66, 16, 2 << 16 | 1, 32728, 32728 * 4, 16 << 16 | 4, 0x61746164, n }; fwrite(h, 4, 11, w); fwrite(wav, 2, nwav, w); fclose(w); } }
  if (K.sectors) { snprintf(f, sizeof f, "%s/card.new", outdir); card_save(f); } if (code == 3 && P[0].frame) shot("stopped");
  printf("simulated %.0f ms; ARM11 %.0f M instructions, ARM9 %.0f M; top screen %llu pictures of %llu, bottom %llu; SD %llu commands, %llu blocks, %u sectors changed; LED set %d times (last colour %02X%02X%02X)\n", MSNOW, (double)A11.ins * 1e-6, (double)A9.ins * 1e-6, (unsigned long long)P[0].flips, (unsigned long long)P[0].frame, (unsigned long long)P[1].flips, (unsigned long long)S.cmds, (unsigned long long)S.blocks, K.nwrote, leds, led[4], led[36], led[68]);
  if (silent_why) printf("sound path not open: %03X\n", silent_why); u64 tot = 0; for (int i = 0; i < 4096; i++) tot += prof[i].n; printf("ARM11 time:"); for (int k = 0; k < 14 && tot; k++) { int b = 0; for (int i = 1; i < 4096; i++) if (prof[i].n > prof[b].n) b = i; if (!prof[b].n) break; printf(" %s %.1f%%", prof[b].s ? prof[b].s->s : "?", 100.0 * (double)prof[b].n / (double)tot); prof[b].n = 0; } printf("\n");
  printf("RESULT %s, %u wrong\n", code == 3 ? "STOPPED" : script_end == 1 ? "POWEROFF" : script_end == 2 ? "RESTART" : saw_end ? "END" : "LIMIT", nwrong); fflush(stdout); exit(code ? code : nwrong ? 1 : 0);
}
static __attribute__((noinline)) void run11_1(void) { run_cpu(&A11, 1, 1, true); } static __attribute__((noinline)) void run11_n(void) { run_cpu(&A11, O.mul, O.slow, true); } static __attribute__((noinline)) void run9(void) { run_cpu(&A9, 1, 1, false); }
int main(int argc, char **argv) {
  setvbuf(stdout, NULL, _IOFBF, 1 << 16); const char *firm = "out/dj3.firm", *card = NULL, *script = NULL; int l9 = 0, l11 = 0; O.model = 0;
  for (int i = 1; i < argc; i++) { char *k = argv[i], *v = strchr(k, '='); if (!v) { printf("%s?\n", k); return 2; } *v++ = 0; int n = atoi(v);
#define OPT(name, act) else if (!strcmp(k, name)) { act; }
    if (0) { } OPT("firm", firm = v) OPT("card", card = v) OPT("script", script = v) OPT("out", outdir = v) OPT("codec", O.no_codec = !n) OPT("mcu", O.no_mcu = !n) OPT("n3ds", O.n3ds = n) OPT("mul", O.mul = (u32)n) OPT("slow", O.slow = (u32)n) OPT("flaky", flaky = (u32)n) OPT("wp", K.wp = n) OPT("cwp", K.cwp = n) OPT("sdsc", K.sdsc = n) OPT("posreg", O.posreg = n) OPT("three60", O.three60 = n) OPT("exc", O.real_exc = n) OPT("screens", O.screens_off = !n) OPT("a9late", l9 = n) OPT("a11late", l11 = n) OPT("detect", detect_ms = (u32)n) OPT("model", O.model = n) OPT("limit", limit = MSs(n)) else { printf("option %s?\n", k); return 2; } }
  cpu_tables(); mem_init(); elf("build/bare11/arm11.elf"); elf("build/bare9/arm9.elf"); qsort(syt, (size_t)nsy, sizeof *syt, cmpsy); if (O.n3ds && !O.model) O.model = 2; K.present = card && strcmp(card, "none"); if (K.present) card_load(card);
  load(firm); map11(); map9(); S.det = MSs(detect_ms); if (O.n3ds) S.cfg |= 0x80; u32 n; if (script && !(sc = (char *)slurp(script, &n))) { printf("no script\n"); return 2; } if (sc) script_next = 1;
  for (;;) {
    if (now >= next_ev) devices(); if (script_end) finish(0); if (now >= limit) finish(0);
    bool r11 = now >= MSs(l11) && !(A11.wfi && !A11.irq), r9 = now >= MSs(l9) && !idle9; u64 base = now, end = r11 && r9 ? now + 64 : r11 ? now + 4096 : r9 ? now + 512 : next_ev; if (end > next_ev) end = next_ev; if (now < MSs(l11) || now < MSs(l9)) if (end > now + 1000) end = now + 1000;
    if (end <= base) end = base + 1; slice_end = end;
    if (r11) { A11.count = base; who = &A11; if (O.mul == 1 && O.slow == 1) run11_1(); else run11_n(); if ((profacc += A11.count - base) > 2000) { const sy *s = find(A11.pc); size_t q = s ? (size_t)(s - syt) & 4095 : 0; prof[q].n += profacc; prof[q].s = s; profacc = 0; } end = A11.count; if (end < base + 1) end = base + 1; }
    if (r9) { A9.count = base; who = &A9; slice_end = end; run9(); if (!r11) end = A9.count; } now = end; if (!r11) A11.count = now; if (!r9) A9.count = now;
  }
}
