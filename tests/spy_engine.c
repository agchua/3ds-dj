// core/engine.c, unchanged, with measuring points around the calls to its parts: time per part, NaN or infinity between the modules, the plain master.
#include "spy.h"
#include "../core/eng_int.h"
u64 spy_ns(void);
spy_t spy;
static void look(int where, const f32 *l, const f32 *r) {
  for (int i = 0; i < BLK; i++) if (!(l[i] > -1e6f && l[i] < 1e6f && r[i] > -1e6f && r[i] < 1e6f)) { if (!spy.bad) { spy.bad_where = where; spy.bad_block = spy.blocks; } spy.bad++; return; }
}
#define T(i, call) do { u64 t0_ = spy_ns(); call; spy.now[i] += (u32)(spy_ns() - t0_); } while (0)
static void s_adj(const eng_view *v) { T(SP_ADJ, adj_block(v)); }
static void s_deck(int d, f32 *l, f32 *r) { T(SP_DECK, deck_render(d, l, r)); look(SP_DECK, l, r); }
static void s_seq(double b, double k, int n) { T(SP_SEQ, seq_run(b, k, n)); }
static void s_syn(f32 *l, f32 *r) { T(SP_SYN, syn_render(l, r)); look(SP_SYN, l, r); }
static void s_smp(f32 *l, f32 *r) { T(SP_SMP, smp_render(l, r)); look(SP_SMP, l, r); }
static void s_strip(int c, f32 *l, f32 *r) { T(SP_MIX, mix_strip(c, l, r)); look(SP_MIX, l, r); }
static void s_add(int c, const f32 *l, const f32 *r) { T(SP_MIX, mix_add(c, l, r)); }
static void s_fx(int u, f32 *l, f32 *r, f32 bpm, double b) { T(SP_FX, fx_run(u, l, r, bpm, b)); look(SP_FX, l, r); }
static void s_end(i16 *lr, int m, const u8 *p, i16 *mas) { f32 *l, *r; mix_bus(&l, &r); look(SP_END, l, r); T(SP_END, mix_end(lr, m, p, mas)); if (spy.mas) memcpy(spy.mas, mas, BLK * 4); }
#define adj_block(v) s_adj(v)
#define deck_render(d, l, r) s_deck(d, l, r)
#define seq_run(a, b, n) s_seq(a, b, n)
#define syn_render(l, r) s_syn(l, r)
#define smp_render(l, r) s_smp(l, r)
#define mix_strip(c, l, r) s_strip(c, l, r)
#define mix_add(c, l, r) s_add(c, l, r)
#define fx_run(u, l, r, b, t) s_fx(u, l, r, b, t)
#define mix_end(a, b, c, d) s_end(a, b, c, d)
#undef T
#include "../core/engine.c"
