// Built-in pad kits: one small synth voice, sixteen settings per kit. Kit 0 is the first kit of the program and must stay bit for bit the same (tests/test_kits.c has its checksums).
// Signal path: oscillators (chord notes or a set of partials, with FM and ring modulation) + noise -> filter -> drive -> envelope
//   -> + second layer (noise or crackle with its own filter and decay) -> bit and rate reduction -> high pass -> DC filter -> echo -> normalised.
#include "kits.h"
enum { SAW, SINE, SQR };
enum { LOW, BAND, HIGH };
enum { METAL = 1, DENSE, GONG, BAR, DRUM, BELL, COW, TINE, ORGAN };
typedef struct { u8 n; f32 r[8], a[8]; } set_t;                                    // partials: ratio to the base pitch, level
static const set_t sets[] = { {0},
  [METAL] = { 6, { 1, 1.47f, 1.79f, 2.41f, 2.83f, 3.59f }, { 1, 1, 1, 1, 1, 1 } },
  [DENSE] = { 8, { 1, 1.34f, 1.71f, 2.09f, 2.63f, 3.17f, 3.83f, 4.71f }, { 1, 1, 1, 1, 1, 1, 1, 1 } },
  [GONG]  = { 6, { 1, 2.01f, 2.76f, 3.52f, 4.66f, 5.9f }, { 1, 0.5f, 0.35f, 0.25f, 0.18f, 0.12f } },
  [BAR]   = { 4, { 1, 2.756f, 5.404f, 8.933f }, { 1, 0.35f, 0.2f, 0.08f } },       // a free bar
  [DRUM]  = { 6, { 1, 1.593f, 2.135f, 2.295f, 2.653f, 2.917f }, { 1, 0.5f, 0.35f, 0.25f, 0.2f, 0.15f } }, // a round skin
  [BELL]  = { 6, { 1, 2, 2.4f, 3, 4, 5.4f }, { 1, 0.6f, 0.4f, 0.3f, 0.35f, 0.2f } },
  [COW]   = { 2, { 1, 1.504f }, { 1, 0.8f } },
  [TINE]  = { 3, { 1, 4, 14 }, { 1, 0.12f, 0.08f } },
  [ORGAN] = { 6, { 1, 2, 3, 4, 6, 8 }, { 1, 0.8f, 0.5f, 0.3f, 0.2f, 0.15f } },
};
typedef struct {
  f32 len, hz, oct, drop, dt;        // seconds, base pitch, octaves of glide over the length, octaves of fast drop, its time constant
  f32 vr, vd; u8 vsq;                // pitch LFO rate, depth in octaves, square shape
  u8 n; i8 note[4]; f32 det; u8 wave; f32 noise;
  u8 ft; f32 fc, fo, fd, k;          // filter type, cutoff, octaves of glide, octaves with the drop, damping
  f32 att, hold, dec, rate; u8 reps; f32 rhold, rdec; // repeats at the start use rhold, rdec
  f32 swell, drive, echo, fb;
  // from here on not used by kit 0
  u8 key, set, cg; f32 pd, rnd;      // MIDI note instead of hz, partials instead of note[], choke group, extra decay per partial in 1/s, random pitch of every repeat in octaves
  f32 mr, mi, mt, ring;              // FM: ratio, depth in turns, its decay time; ring modulation in Hz
  f32 zn; u8 zt; f32 zc, zk, zd, zw, za, pop; // second layer: level, filter type, cutoff, damping, decay (0 = none), wait, attack, crackles a second instead of noise
  u8 bits, rh; f32 hp;               // bits, samples held, final high pass in Hz
} kit_t;
#pragma GCC diagnostic ignored "-Woverride-init"   // wanted: a row takes a macro and then changes single fields of it
#define KICK(l, f, o, t, d, v) .len = l, .hz = f, .drop = o, .dt = t, .n = 1, .wave = SINE, .fc = 6000, .k = 1.4f, .att = 0.001f, .hold = 0.03f, .dec = d, .drive = v
#define TOM(l, f, d) .len = l, .hz = f, .drop = 0.8f, .dt = 0.035f, .n = 1, .wave = SINE, .fc = 4000, .k = 1.4f, .att = 0.001f, .hold = 0.01f, .dec = d, .drive = 1.6f
#define SKIN(l, f, d) .len = l, .hz = f, .drop = 0.25f, .dt = 0.04f, .set = DRUM, .wave = SINE, .pd = 14, .fc = 5000, .k = 1.4f, .att = 0.001f, .hold = 0.003f, .dec = d, .drive = 1.8f
#define HAT(l, f, c, d) .cg = 3, .len = l, .hz = f, .set = METAL, .wave = SQR, .ft = HIGH, .fc = c, .k = 0.9f, .hp = c * 0.8f, .att = 0.001f, .hold = 0.002f, .dec = d, .drive = 1.5f
#define CYMB(l, f, c, d) .len = l, .hz = f, .set = DENSE, .wave = SQR, .ft = HIGH, .fc = c, .k = 1, .att = 0.001f, .hold = 0.004f, .dec = d, .drive = 1.5f
#define HISS(l, t, c, d) .len = l, .noise = 1, .ft = t, .fc = c, .k = 0.8f, .att = 0.002f, .hold = 0.003f, .dec = d, .drive = 1
#define CLAP(l, c, d) .len = l, .noise = 1, .ft = BAND, .fc = c, .k = 0.7f, .att = 0.001f, .hold = 0.003f, .dec = 0.006f, .rate = 95, .reps = 3, .rhold = 0.001f, .rdec = 0.004f, .drive = 1.6f, LAYER(0.9f, BAND, c, d), .zw = 0.03f
#define LAYER(a, t, c, d) .zn = a, .zt = t, .zc = c, .zk = 0.9f, .zd = d
#define PING(l, f, d) .len = l, .hz = f, .n = 1, .wave = SINE, .fc = 9000, .k = 1.4f, .att = 0.001f, .dec = d, .drive = 1.2f
#define WOOD(l, f, d) .len = l, .hz = f, .set = BAR, .wave = SINE, .pd = 60, .fc = 9000, .k = 1.4f, .att = 0.001f, .dec = d, .drive = 1.6f
#define KGONG(l, m) .len = l, .key = m, .set = GONG, .wave = SINE, .det = 0.0012f, .pd = 2.5f, .fc = 8000, .k = 1.4f, .att = 0.001f, .hold = 0.01f, .dec = 0.2f, .drive = 1.4f, LAYER(0.25f, BAND, 2600, 0.006f)
#define STAB(m, ...) .len = 0.7f, .key = m, .n = 4, .note = { __VA_ARGS__ }, .det = 0.0024f, .dt = 0.08f, .fc = 700, .fd = 3, .k = 0.7f, .att = 0.002f, .hold = 0.06f, .dec = 0.11f, .drive = 1.4f
#define ORGN(m, ...) .len = 0.6f, .key = m, .n = 4, .note = { __VA_ARGS__ }, .wave = SINE, .mr = 2, .mi = 0.16f, .mt = 0.3f, .fc = 5000, .k = 1.2f, .att = 0.003f, .hold = 0.22f, .dec = 0.05f, .drive = 1.6f, LAYER(0.12f, BAND, 3000, 0.004f)
#define DUBC(m, ...) .len = 1.3f, .key = m, .n = 4, .note = { __VA_ARGS__ }, .det = 0.0024f, .dt = 0.05f, .fc = 550, .fd = 1.8f, .k = 0.35f, .att = 0.003f, .hold = 0.03f, .dec = 0.07f, .drive = 1.1f, .echo = 0.18f, .fb = 0.55f
#define BASS(m) .len = 0.8f, .key = m, .n = 2, .note = { 0, 12 }, .dt = 0.09f, .fc = 260 + (m - 33) * 9, .fd = 3.2f, .k = 0.6f, .att = 0.002f, .hold = 0.2f, .dec = 0.1f, .drive = 2
#define EPNO(m) .len = 0.85f, .key = m, .set = TINE, .wave = SINE, .pd = 9, .mr = 1, .mi = 0.22f, .mt = 0.18f, .fc = 9000, .k = 1.4f, .att = 0.001f, .hold = 0.02f, .dec = 0.2f, .drive = 1.3f
#define TUBE(m) .len = 1.1f, .key = m, .set = BELL, .wave = SINE, .pd = 1.6f, .fc = 12000, .k = 1.4f, .att = 0.001f, .dec = 0.26f, .drive = 0.8f
#define MBOX(m) .len = 0.6f, .key = m, .set = BAR, .wave = SINE, .pd = 14, .fc = 13000, .k = 1.4f, .att = 0.001f, .dec = 0.12f, .drive = 0.8f, LAYER(0.12f, BAND, 5000, 0.003f)
static const kit_t kit[NKIT][NPAD] = {
{ // DJ FX
  /* 1 air horn, three blasts */ { .len = 1.2f, .hz = 466, .drop = -0.12f, .dt = 0.03f, .n = 3, .note = { 0, 4, 7 }, .det = 0.008f, .noise = 0.04f, .fc = 3800, .k = 0.8f, .att = 0.006f, .hold = 0.6f, .dec = 0.07f, .rate = 7.5f, .reps = 2, .rhold = 0.075f, .rdec = 0.012f, .drive = 2.5f },
  /* 2 siren */      { .len = 2.4f, .hz = 760, .vr = 0.8333f, .vd = 0.55f, .n = 1, .det = 0.004f, .fc = 3000, .k = 0.7f, .att = 0.02f, .hold = 2.2f, .dec = 0.05f, .drive = 1.2f },
  /* 3 dub siren */  { .len = 2.6f, .hz = 620, .oct = -0.5f, .vr = 6, .vd = 0.3f, .vsq = 1, .n = 1, .fc = 2200, .fo = -1, .k = 0.4f, .att = 0.01f, .hold = 0.9f, .dec = 0.05f, .drive = 1.2f, .echo = 0.28f, .fb = 0.55f },
  /* 4 riser */      { .len = 3.75f, .hz = 110, .oct = 3, .n = 2, .note = { 0, 7 }, .det = 0.01f, .noise = 0.6f, .fc = 300, .fo = 5, .k = 0.5f, .att = 0.05f, .hold = 9, .swell = 1.6f, .drive = 1 },
  /* 5 downlifter */ { .len = 2.4f, .hz = 880, .oct = -4, .n = 1, .det = 0.01f, .noise = 0.75f, .fc = 9000, .fo = -6, .k = 0.5f, .att = 0.005f, .hold = 0.2f, .dec = 0.8f, .drive = 1 },
  /* 6 impact */     { .len = 1.8f, .hz = 38, .drop = 2.6f, .dt = 0.05f, .n = 1, .wave = SINE, .noise = 0.25f, .fc = 250, .fd = 4, .k = 1, .att = 0.001f, .hold = 0.05f, .dec = 0.4f, .drive = 3, .echo = 0.061f, .fb = 0.4f },
  /* 7 laser */      { .len = 0.8f, .hz = 150, .drop = 5, .dt = 0.07f, .n = 1, .wave = SINE, .fc = 9000, .k = 1.4f, .att = 0.001f, .hold = 0.03f, .dec = 0.09f, .drive = 1.5f, .echo = 0.12f, .fb = 0.35f },
  /* 8 minor stab */ { .len = 1.1f, .hz = 220, .n = 4, .note = { 0, 3, 7, 10 }, .det = 0.006f, .dt = 0.07f, .fc = 450, .fd = 3.2f, .k = 0.6f, .att = 0.002f, .hold = 0.04f, .dec = 0.1f, .drive = 1.2f, .echo = 0.176f, .fb = 0.4f },
  /* 9 rave stab */  { .len = 0.8f, .hz = 174.6f, .drop = 0.3f, .dt = 0.02f, .n = 4, .note = { 0, 7, 12, 15 }, .det = 0.014f, .fc = 2500, .fd = 1.5f, .k = 0.5f, .att = 0.002f, .hold = 0.16f, .dec = 0.07f, .drive = 2.5f, .echo = 0.053f, .fb = 0.35f },
  /* 10 orchestra */ { .len = 1.2f, .hz = 130.8f, .n = 4, .note = { 0, 12, 19, 27 }, .det = 0.011f, .dt = 0.12f, .noise = 0.12f, .fc = 900, .fd = 2.6f, .k = 1, .att = 0.003f, .hold = 0.09f, .dec = 0.16f, .drive = 1.6f, .echo = 0.067f, .fb = 0.5f },
  /* 11 scratch */   { .len = 0.5f, .hz = 420, .vr = 6, .vd = 1.7f, .n = 1, .det = 0.02f, .noise = 0.35f, .ft = 1, .fc = 1500, .k = 0.6f, .att = 0.004f, .hold = 0.3f, .dec = 0.03f, .rate = 12, .reps = 3, .rhold = 0.05f, .rdec = 0.01f, .drive = 2 },
  /* 12 snare roll */{ .len = 1.875f, .hz = 190, .oct = 0.6f, .n = 1, .wave = SINE, .noise = 0.6f, .fc = 2500, .fo = 2, .k = 1, .att = 0.001f, .hold = 0.005f, .dec = 0.05f, .rate = 17.0667f, .reps = 31, .rhold = 0.005f, .rdec = 0.03f, .swell = 1.2f, .drive = 1.4f },
  /* 13 kick */      { .len = 0.6f, .hz = 47, .drop = 2.4f, .dt = 0.024f, .n = 1, .wave = SINE, .noise = 0.02f, .fc = 5000, .k = 1.4f, .att = 0.001f, .hold = 0.05f, .dec = 0.11f, .drive = 1.8f },
  /* 14 clap */      { .len = 0.6f, .noise = 1, .ft = 1, .fc = 1400, .k = 0.7f, .att = 0.001f, .hold = 0.004f, .dec = 0.075f, .rate = 95, .reps = 3, .rhold = 0.001f, .rdec = 0.004f, .drive = 1.6f, .echo = 0.031f, .fb = 0.3f },
  /* 15 open hat */  { .len = 0.55f, .noise = 1, .ft = 2, .fc = 7500, .k = 0.8f, .att = 0.001f, .hold = 0.02f, .dec = 0.1f, .drive = 1 },
  /* 16 reverse crash */ { .len = 1.875f, .noise = 1, .ft = 2, .fc = 3500, .fo = 0.8f, .k = 0.9f, .att = 0.01f, .hold = 9, .swell = 2.6f, .drive = 1 },
},
{ // CLUB: hard analogue style
  /* kick */       { KICK(0.55f, 48, 2.3f, 0.022f, 0.12f, 2.6f), .noise = 0.03f },
  /* snare */      { TOM(0.4f, 185, 0.045f), LAYER(1.1f, HIGH, 1700, 0.075f) },
  /* closed hat */ { HAT(0.13f, 420, 8000, 0.02f), .noise = 0.3f },
  /* open hat */   { HAT(0.5f, 420, 8000, 0.11f), .noise = 0.3f },
  /* clap */       { CLAP(0.45f, 1300, 0.07f) },
  /* rim */        { .len = 0.1f, .hz = 480, .n = 2, .note = { 0, 21 }, .wave = SINE, .fc = 8000, .k = 1.4f, .att = 0.0005f, .dec = 0.009f, .drive = 3 },
  /* low tom */    { TOM(0.55f, 82, 0.12f), .noise = 0.04f },
  /* mid tom */    { TOM(0.5f, 120, 0.11f), .noise = 0.04f },
  /* high tom */   { TOM(0.45f, 175, 0.1f), .noise = 0.04f },
  /* crash */      { CYMB(1.8f, 610, 4200, 0.4f), .noise = 0.6f },
  /* ride */       { CYMB(1.2f, 840, 5200, 0.26f), .noise = 0.1f, LAYER(0.5f, HIGH, 7000, 0.008f) },
  /* shaker */     { HISS(0.16f, BAND, 5600, 0.025f), .hp = 2500 },
  /* cowbell */    { .len = 0.4f, .hz = 555, .set = COW, .wave = SQR, .ft = BAND, .fc = 1300, .k = 0.8f, .att = 0.001f, .hold = 0.01f, .dec = 0.07f, .drive = 2 },
  /* conga */      { TOM(0.3f, 230, 0.06f), LAYER(0.3f, BAND, 1800, 0.006f) },
  /* tambourine */ { HISS(0.3f, HIGH, 5000, 0.05f), .rate = 38, .reps = 2, .rhold = 0.002f, .rdec = 0.007f, .hp = 4000 },
  /* noise stab */ { HISS(0.4f, LOW, 2600, 0.03f), .fo = -2, .hold = 0.1f, .k = 0.3f, .drive = 3 },
},
{ // DEEP: long decays, soft
  /* kick */       { KICK(1.9f, 42, 1.3f, 0.016f, 0.38f, 1.5f) },
  /* snare */      { .len = 0.5f, .hz = 172, .drop = 0.3f, .dt = 0.02f, .n = 2, .note = { 0, 11 }, .wave = SINE, .fc = 4000, .k = 1.4f, .att = 0.001f, .dec = 0.075f, .drive = 1.2f, LAYER(0.45f, HIGH, 2300, 0.055f) },
  /* closed hat */ { HAT(0.12f, 330, 7000, 0.016f) },
  /* open hat */   { HAT(0.8f, 330, 7000, 0.17f) },
  /* clap */       { CLAP(0.6f, 1050, 0.11f) },
  /* rim */        { PING(0.1f, 1650, 0.006f), .ring = 390, .drive = 2 },
  /* low tom */    { TOM(1.1f, 74, 0.24f), .drop = 0.3f, .drive = 1 },
  /* mid tom */    { TOM(0.95f, 108, 0.2f), .drop = 0.3f, .drive = 1 },
  /* high tom */   { TOM(0.8f, 160, 0.17f), .drop = 0.3f, .drive = 1 },
  /* crash */      { CYMB(2, 370, 3600, 0.45f), .noise = 0.25f },
  /* ride */       { CYMB(1.3f, 520, 4600, 0.28f) },
  /* maracas */    { HISS(0.1f, BAND, 5000, 0.012f), .att = 0.008f, .hp = 2500 },
  /* claves */     { PING(0.15f, 2450, 0.018f) },
  /* cowbell */    { .len = 0.6f, .hz = 530, .set = COW, .wave = SQR, .ft = BAND, .fc = 800, .k = 0.7f, .att = 0.001f, .hold = 0.004f, .dec = 0.11f, .drive = 1.2f },
  /* conga */      { PING(0.5f, 245, 0.09f), .drop = 0.12f, .dt = 0.02f },
  /* bass tone */  { .len = 1.6f, .key = 33, .n = 1, .wave = SINE, .mr = 1, .mi = 0.12f, .mt = 0.5f, .fc = 2000, .k = 1.4f, .att = 0.003f, .hold = 0.5f, .dec = 0.22f, .drive = 2 },
},
{ // ELECTRO
  /* kick */       { KICK(0.45f, 50, 3.2f, 0.013f, 0.09f, 3.6f) },
  /* snare */      { TOM(0.35f, 215, 0.05f), LAYER(1.4f, BAND, 2600, 0.11f) },
  /* closed hat */ { HAT(0.1f, 560, 8600, 0.014f) },
  /* open hat */   { HAT(0.4f, 560, 8600, 0.085f) },
  /* clap */       { CLAP(0.4f, 1750, 0.05f) },
  /* rim */        { PING(0.09f, 900, 0.008f), .mr = 2.3f, .mi = 0.35f, .mt = 0.02f },
  /* low zap tom */  { TOM(0.55f, 78, 0.11f), .drop = 2.2f, .dt = 0.05f },
  /* mid zap tom */  { TOM(0.5f, 125, 0.1f), .drop = 2.2f, .dt = 0.05f },
  /* high zap tom */ { TOM(0.45f, 200, 0.09f), .drop = 2.2f, .dt = 0.05f },
  /* crash */      { CYMB(1.4f, 700, 4400, 0.3f), .ring = 1370, .noise = 0.3f },
  /* metal ride */ { PING(0.9f, 1720, 0.18f), .mr = 1.414f, .mi = 0.4f, .mt = 1, .ft = HIGH, .fc = 3000 },
  /* FM bell */    { PING(0.45f, 620, 0.08f), .mr = 1.52f, .mi = 0.45f, .mt = 0.05f },
  /* zap */        { PING(0.35f, 130, 0.06f), .drop = 5.2f, .dt = 0.035f, .drive = 2.5f },
  /* robot */      { .len = 0.45f, .hz = 196, .n = 1, .wave = SQR, .ring = 311, .ft = BAND, .fc = 900, .fo = 1.6f, .k = 0.3f, .att = 0.003f, .hold = 0.3f, .dec = 0.03f, .drive = 2 },
  /* blips */      { .len = 0.6f, .hz = 740, .n = 1, .wave = SQR, .rnd = 1.2f, .fc = 5000, .k = 1, .att = 0.001f, .hold = 0.03f, .dec = 0.02f, .rate = 12.5f, .reps = 6, .rhold = 0.03f, .rdec = 0.01f, .drive = 1 },
  /* data burst */ { HISS(0.35f, LOW, 9000, 0.03f), .hold = 0.12f, .bits = 3, .rh = 9 },
},
{ // LO-FI: few bits, low rate
  /* kick */       { KICK(0.5f, 52, 1.7f, 0.025f, 0.09f, 3), .bits = 7, .rh = 3 },
  /* snare */      { SKIN(0.35f, 178, 0.05f), LAYER(1.1f, BAND, 2300, 0.06f), .bits = 6, .rh = 3 },
  /* closed hat */ { HAT(0.12f, 380, 6500, 0.018f), .noise = 0.4f, .bits = 6, .rh = 2 },
  /* open hat */   { HAT(0.4f, 380, 6500, 0.08f), .noise = 0.4f, .bits = 6, .rh = 2 },
  /* clap */       { CLAP(0.4f, 1150, 0.06f), .bits = 6, .rh = 3 },
  /* rim */        { WOOD(0.12f, 610, 0.014f), .bits = 6, .rh = 3 },
  /* low tom */    { SKIN(0.5f, 88, 0.1f), .bits = 6, .rh = 4 },
  /* mid tom */    { SKIN(0.45f, 128, 0.09f), .bits = 6, .rh = 4 },
  /* high tom */   { SKIN(0.4f, 186, 0.08f), .bits = 6, .rh = 4 },
  /* crash */      { CYMB(1.3f, 450, 3000, 0.28f), .noise = 0.4f, .bits = 6, .rh = 3 },
  /* ride */       { CYMB(0.9f, 640, 3400, 0.2f), .bits = 7, .rh = 3 },
  /* shaker */     { HISS(0.16f, BAND, 4200, 0.025f), .att = 0.02f, .bits = 5, .rh = 3 },
  /* dusty keys */ { .len = 1.2f, .key = 57, .n = 4, .note = { 0, 3, 7, 10 }, .wave = SINE, .vr = 4, .vd = 0.006f, .mr = 1, .mi = 0.18f, .mt = 0.3f, .fc = 1800, .k = 1.2f, .att = 0.002f, .hold = 0.1f, .dec = 0.24f, .drive = 1.4f, .bits = 7, .rh = 3 },
  /* muted bass */ { .len = 0.6f, .key = 45, .n = 1, .dt = 0.05f, .fc = 220, .fd = 1.8f, .k = 1, .att = 0.002f, .hold = 0.08f, .dec = 0.09f, .drive = 2, .bits = 7, .rh = 4 },
  /* vinyl hit */  { .len = 0.5f, .hz = 330, .n = 3, .note = { 0, 3, 7 }, .det = 0.008f, .drop = -0.3f, .dt = 0.03f, .noise = 0.15f, .ft = BAND, .fc = 1100, .k = 0.5f, .att = 0.002f, .hold = 0.09f, .dec = 0.07f, .drive = 2, .bits = 5, .rh = 5 },
  /* reverse hat */{ HISS(0.6f, HIGH, 4500, 0.1f), .hold = 1, .swell = 2.4f, .bits = 6, .rh = 2, .hp = 3000 },
},
{ // DUB TECH
  /* kick */       { KICK(0.7f, 45, 1.6f, 0.028f, 0.15f, 1.9f), .fc = 1500 },
  /* snare */      { SKIN(0.6f, 205, 0.04f), LAYER(0.6f, BAND, 3200, 0.045f), .echo = 0.11f, .fb = 0.35f },
  /* closed hat */ { HAT(0.1f, 610, 9000, 0.012f), .noise = 0.6f },
  /* open hat */   { HAT(0.45f, 610, 9000, 0.09f), .noise = 0.6f },
  /* clap */       { CLAP(0.9f, 1500, 0.04f), .echo = 0.16f, .fb = 0.45f },
  /* rim echo */   { WOOD(0.9f, 760, 0.011f), .echo = 0.14f, .fb = 0.55f },
  /* low perc */   { PING(0.6f, 95, 0.09f), .mr = 1.41f, .mi = 0.3f, .mt = 0.05f, .drop = 0.4f, .dt = 0.03f },
  /* mid perc */   { PING(0.5f, 165, 0.07f), .mr = 1.73f, .mi = 0.3f, .mt = 0.05f, .drop = 0.3f, .dt = 0.03f },
  /* high perc */  { PING(0.45f, 290, 0.06f), .mr = 2.24f, .mi = 0.3f, .mt = 0.04f, .drop = 0.2f, .dt = 0.03f },
  /* wash */       { CYMB(1.8f, 480, 5200, 0.38f), .noise = 0.8f, .att = 0.012f },
  /* ride */       { CYMB(1, 760, 6000, 0.2f), .noise = 0.2f },
  /* shaker */     { HISS(0.14f, HIGH, 4800, 0.02f), .att = 0.016f, .hp = 4000 },
  /* steam */      { HISS(1.2f, BAND, 3000, 0.2f), .fo = 1, .k = 0.35f, .att = 0.08f, .hold = 0.15f },
  /* tick */       { HISS(0.06f, BAND, 3600, 0.004f), .k = 0.3f },
  /* metal echo */ { PING(1.2f, 540, 0.035f), .mr = 2.76f, .mi = 0.45f, .mt = 0.04f, .echo = 0.21f, .fb = 0.55f },
  /* dub chord */  { DUBC(57, 0, 3, 7, 10) },
},
{ // BREAKS: close to an acoustic set
  /* kick */       { SKIN(0.45f, 53, 0.075f), .drop = 0.9f, .dt = 0.018f, .pd = 30, .fc = 2500, .hold = 0.02f, LAYER(0.45f, BAND, 2400, 0.007f) },
  /* snare */      { SKIN(0.4f, 192, 0.055f), LAYER(0.8f, HIGH, 1500, 0.07f), .noise = 0.1f },
  /* closed hat */ { HAT(0.14f, 510, 7400, 0.022f), .noise = 0.75f, LAYER(0.4f, HIGH, 9000, 0.004f) },
  /* open hat */   { HAT(0.7f, 510, 7400, 0.15f), .noise = 0.75f },
  /* hand clap */  { CLAP(0.35f, 1650, 0.035f), .rate = 70, .zw = 0.04f },
  /* side stick */ { WOOD(0.15f, 420, 0.016f), LAYER(0.6f, BAND, 2600, 0.008f) },
  /* floor tom */  { SKIN(0.7f, 84, 0.14f), LAYER(0.3f, BAND, 1800, 0.008f) },
  /* mid tom */    { SKIN(0.6f, 122, 0.12f), LAYER(0.3f, BAND, 2100, 0.008f) },
  /* high tom */   { SKIN(0.5f, 176, 0.1f), LAYER(0.3f, BAND, 2500, 0.008f) },
  /* crash */      { CYMB(2, 430, 2800, 0.42f), .noise = 0.75f, .att = 0.003f },
  /* ride */       { CYMB(1.4f, 690, 4600, 0.24f), .noise = 0.12f, LAYER(0.6f, BAND, 6000, 0.01f) },
  /* ghost snare */{ SKIN(0.2f, 205, 0.025f), .fc = 1800, LAYER(0.7f, BAND, 2000, 0.025f) },
  /* flam */       { SKIN(0.4f, 186, 0.05f), LAYER(1.2f, HIGH, 1300, 0.07f), .zw = 0.028f, .rate = 36, .reps = 1, .rhold = 0.001f, .rdec = 0.01f },
  /* splash */     { CYMB(0.8f, 790, 4800, 0.15f), .noise = 0.6f },
  /* ride bell */  { CYMB(1.2f, 940, 1500, 0.22f), .ft = BAND, .fc = 3000 },
  /* tambourine */ { HISS(0.25f, HIGH, 5600, 0.04f), .rate = 45, .reps = 1, .rhold = 0.002f, .rdec = 0.006f, .hp = 4500 },
},
{ // KULINTANG: a row of eight gongs in A minor pentatonic, a large gong, skins and wood
  /* large gong */ { KGONG(1.9f, 45), .dec = 0.42f, .pd = 5, .drive = 1.8f },
  /* deep drum */  { SKIN(0.5f, 92, 0.09f), LAYER(0.3f, BAND, 1500, 0.008f) },
  /* shaker */     { HISS(0.13f, HIGH, 6000, 0.018f), .att = 0.012f, .hp = 5000, .cg = 3 },
  /* long shaker */{ HISS(0.4f, HIGH, 6000, 0.07f), .att = 0.03f, .hp = 5000, .cg = 3 },
  /* gong A3 */    { KGONG(0.95f, 57) }, /* gong C4 */ { KGONG(0.95f, 60) }, /* gong D4 */ { KGONG(0.95f, 62) }, /* gong E4 */ { KGONG(0.95f, 64) },
  /* gong G4 */    { KGONG(0.9f, 67) },  /* gong A4 */ { KGONG(0.9f, 69) },  /* gong C5 */ { KGONG(0.85f, 72) }, /* gong D5 */ { KGONG(0.85f, 74) },
  /* claves */     { WOOD(0.14f, 2300, 0.016f), .pd = 100 },
  /* wood block */ { WOOD(0.18f, 820, 0.022f) },
  /* agogo */      { .len = 0.5f, .hz = 880, .set = COW, .wave = SINE, .mr = 2.71f, .mi = 0.2f, .mt = 0.06f, .fc = 9000, .k = 1.4f, .att = 0.001f, .dec = 0.09f, .drive = 1.5f },
  /* scraper */    { HISS(0.45f, BAND, 2700, 0.015f), .fo = 0.8f, .k = 0.35f, .rate = 42, .reps = 13, .rhold = 0.001f, .rdec = 0.006f },
},
{ // STABS AM: bright saw chords, organ chords, chords with echo
  /* Am7 */   { STAB(57, 0, 3, 7, 10) }, /* Dm7 */ { STAB(50, 0, 3, 7, 10) }, /* Em7 */ { STAB(52, 0, 3, 7, 10) }, /* Fmaj7 */ { STAB(53, 0, 4, 7, 11) },
  /* G7 */    { STAB(55, 0, 4, 7, 10) },  /* Cmaj7 */ { STAB(48, 0, 4, 7, 11) }, /* Am9 */ { STAB(45, 0, 10, 14, 15) }, /* Dm9 */ { STAB(50, 0, 10, 14, 15) },
  /* Am */    { ORGN(57, 0, 3, 7, 12) }, /* F */ { ORGN(53, 0, 4, 7, 12) }, /* G */ { ORGN(55, 0, 4, 7, 12) }, /* Em */ { ORGN(52, 0, 3, 7, 12) },
  /* Am11 */  { DUBC(45, 0, 7, 10, 17) }, /* Fmaj7 wide */ { DUBC(53, 0, 7, 11, 16) }, /* Dm11 */ { DUBC(50, 0, 3, 10, 17) }, /* E7sus4 */ { DUBC(52, 0, 5, 7, 10) },
},
{ // BASS AM: A1 C2 D2 E2, G2 A2 C3 D3, E3 G3 A3 C4, D4 E4 G4 A4
  { BASS(33) }, { BASS(36) }, { BASS(38) }, { BASS(40) }, { BASS(43) }, { BASS(45) }, { BASS(48) }, { BASS(50) },
  { BASS(52) }, { BASS(55) }, { BASS(57) }, { BASS(60) }, { BASS(62) }, { BASS(64) }, { BASS(67) }, { BASS(69) },
},
{ // BELLS: electric piano A3 C4 D4 E4 G4 A4 C5 D5, tubes A4 C5 E5 G5, music box A5 C6 D6 E6
  { EPNO(57) }, { EPNO(60) }, { EPNO(62) }, { EPNO(64) }, { EPNO(67) }, { EPNO(69) }, { EPNO(72) }, { EPNO(74) },
  { TUBE(69) }, { TUBE(72) }, { TUBE(76) }, { TUBE(79) }, { MBOX(81) }, { MBOX(84) }, { MBOX(86) }, { MBOX(88) },
},
{ // RISERS: noise and effects
  /* noise riser */  { .len = 2, .noise = 1, .ft = BAND, .fc = 350, .fo = 4.8f, .k = 0.35f, .att = 0.05f, .hold = 9, .swell = 1.4f, .drive = 1.5f },
  /* tone riser */   { .len = 1.6f, .hz = 110, .oct = 3, .n = 2, .note = { 0, 7 }, .det = 0.012f, .fc = 500, .fo = 4, .k = 0.5f, .att = 0.03f, .hold = 9, .swell = 1, .drive = 1.5f },
  /* downlifter */   { .len = 1.3f, .hz = 1200, .oct = -4, .n = 1, .det = 0.01f, .noise = 0.6f, .fc = 10000, .fo = -5, .k = 0.5f, .att = 0.004f, .hold = 0.2f, .dec = 0.45f, .drive = 1.2f },
  /* boom */         { KICK(1.3f, 36, 2.4f, 0.06f, 0.28f, 3), .noise = 0.2f, .fc = 400, .fd = 3, .echo = 0.07f, .fb = 0.35f },
  /* sweep up */     { .len = 0.5f, .noise = 1, .ft = BAND, .fc = 500, .fo = 4.5f, .k = 0.2f, .att = 0.01f, .hold = 9, .drive = 1.5f },
  /* sweep down */   { .len = 0.5f, .noise = 1, .ft = BAND, .fc = 11000, .fo = -4.5f, .k = 0.2f, .att = 0.003f, .hold = 0.2f, .dec = 0.12f, .drive = 1.5f },
  /* zap up */       { PING(0.3f, 180, 0.04f), .oct = 5, .hold = 0.16f, .drive = 2 },
  /* zap down */     { PING(0.4f, 90, 0.07f), .drop = 6, .dt = 0.05f, .drive = 2.5f, .mr = 0.5f, .mi = 0.2f, .mt = 1 },
  /* siren */        { .len = 1, .hz = 700, .vr = 2, .vd = 0.6f, .n = 1, .det = 0.006f, .fc = 3200, .k = 0.6f, .att = 0.01f, .hold = 0.85f, .dec = 0.03f, .drive = 1.5f },
  /* alarm */        { .len = 0.6f, .hz = 1050, .n = 1, .wave = SQR, .vr = 6.667f, .vd = 0.2f, .vsq = 1, .fc = 4000, .k = 1, .att = 0.003f, .hold = 0.5f, .dec = 0.02f, .drive = 1 },
  /* gated noise */  { .len = 0.75f, .noise = 1, .fc = 2000, .fo = 2.3f, .k = 0.4f, .att = 0.002f, .hold = 0.02f, .dec = 0.006f, .rate = 21.333f, .reps = 14, .rhold = 0.018f, .rdec = 0.005f, .drive = 1.5f },
  /* ring robot */   { .len = 0.6f, .hz = 140, .oct = -0.7f, .n = 1, .det = 0.02f, .ring = 640, .vr = 9, .vd = 0.15f, .fc = 4500, .k = 0.5f, .att = 0.004f, .hold = 0.45f, .dec = 0.03f, .drive = 2 },
  /* whoosh */       { .len = 1, .noise = 1, .ft = BAND, .fc = 900, .vr = 0.5f, .fo = 0.7f, .k = 0.6f, .att = 0.35f, .hold = 0.05f, .dec = 0.13f, .drive = 1.2f },
  /* sub fall */     { .len = 1.2f, .hz = 110, .oct = -1.7f, .n = 1, .wave = SINE, .fc = 2000, .k = 1.4f, .att = 0.004f, .hold = 0.7f, .dec = 0.14f, .drive = 1.6f },
  /* computer */     { .len = 0.5f, .hz = 1400, .n = 1, .wave = SINE, .rnd = 1.3f, .fc = 9000, .k = 1.4f, .att = 0.001f, .hold = 0.022f, .dec = 0.006f, .rate = 25, .reps = 11, .rhold = 0.022f, .rdec = 0.005f, .drive = 1.2f },
  /* glitch */       { .len = 0.4f, .hz = 260, .n = 2, .note = { 0, 6 }, .wave = SQR, .rnd = 2, .noise = 0.3f, .fc = 9000, .k = 1, .att = 0.001f, .hold = 0.02f, .dec = 0.01f, .rate = 32, .reps = 11, .rhold = 0.015f, .rdec = 0.004f, .drive = 1.5f, .bits = 3, .rh = 7 },
},
{ // TAPE DUST: textures of records and tape
  /* crackle */      { .len = 2.2f, .noise = 1, .fc = 900, .k = 1, .att = 0.02f, .hold = 9, .drive = 0.04f, LAYER(6, BAND, 2600, 0), .pop = 28 },
  /* tape hiss */    { .len = 1.4f, .noise = 1, .ft = HIGH, .fc = 2200, .k = 1.2f, .att = 0.15f, .hold = 9, .drive = 0.6f },
  /* mains hum */    { .len = 0.9f, .hz = 60, .n = 3, .note = { 0, 12, 19 }, .noise = 0.05f, .fc = 420, .k = 0.8f, .att = 0.05f, .hold = 9, .drive = 1.5f },
  /* needle drop */  { KICK(0.5f, 62, 0.9f, 0.03f, 0.04f, 2), .noise = 0.3f, .fc = 700, LAYER(5, BAND, 3000, 0.25f), .pop = 90, .zw = 0.02f },
  /* tape stop */    { .len = 0.9f, .key = 57, .oct = -4, .n = 4, .note = { 0, 3, 7, 10 }, .det = 0.004f, .fc = 3500, .fo = -2.5f, .k = 0.9f, .att = 0.004f, .hold = 0.7f, .dec = 0.06f, .drive = 1.2f },
  /* tape start */   { .len = 0.8f, .key = 57, .drop = -4, .dt = 0.16f, .n = 4, .note = { 0, 3, 7, 10 }, .det = 0.004f, .fc = 2800, .fd = -2, .k = 0.9f, .att = 0.01f, .hold = 0.66f, .dec = 0.03f, .drive = 1.2f },
  /* scratch out */  { .len = 0.25f, .hz = 300, .vr = 2, .vd = 2.2f, .n = 1, .det = 0.02f, .noise = 0.4f, .ft = BAND, .fc = 1600, .k = 0.6f, .att = 0.006f, .hold = 0.18f, .dec = 0.015f, .drive = 2 },
  /* scratch back */ { .len = 0.3f, .hz = 900, .oct = -2.6f, .vr = 11, .vd = 0.5f, .n = 1, .det = 0.02f, .noise = 0.4f, .ft = BAND, .fc = 2300, .fo = -1.2f, .k = 0.5f, .att = 0.006f, .hold = 0.2f, .dec = 0.02f, .drive = 2 },
  /* worn chord */   { .len = 1.5f, .key = 57, .n = 4, .note = { 0, 3, 7, 14 }, .wave = SINE, .vr = 1.9f, .vd = 0.018f, .mr = 1, .mi = 0.15f, .mt = 2, .noise = 0.04f, .fc = 1900, .k = 1, .att = 0.1f, .hold = 1, .dec = 0.15f, .drive = 1.6f, LAYER(1.5f, BAND, 3000, 0), .pop = 14 },
  /* radio static */ { .len = 0.7f, .hz = 1900, .oct = -1, .n = 1, .wave = SINE, .vr = 5, .vd = 0.5f, .noise = 0.75f, .ft = BAND, .fc = 1900, .k = 0.5f, .att = 0.01f, .hold = 9, .drive = 2, .bits = 5, .rh = 3 },
  /* run-out groove */ { .len = 1.8f, .noise = 1, .ft = BAND, .fc = 480, .k = 0.4f, .att = 0.002f, .hold = 0.004f, .dec = 0.012f, .rate = 1.8f, .reps = 3, .rhold = 0.004f, .rdec = 0.012f, .drive = 2, LAYER(1.4f, BAND, 3600, 0), .pop = 40 },
  /* spin back */    { .len = 0.8f, .hz = 1500, .oct = -4.2f, .vr = 13, .vd = 0.35f, .n = 2, .note = { 0, 5 }, .noise = 0.35f, .ft = BAND, .fc = 4200, .fo = -3, .k = 0.6f, .att = 0.01f, .hold = 0.6f, .dec = 0.05f, .drive = 2 },
  /* one pop */      { HISS(0.08f, BAND, 1500, 0.003f), .k = 0.3f, .att = 0.0005f },
  /* rewind */       { .len = 0.7f, .hz = 900, .oct = 1.4f, .rnd = 0.9f, .n = 2, .note = { 0, 4 }, .noise = 0.15f, .ft = BAND, .fc = 3000, .k = 0.6f, .att = 0.002f, .hold = 0.014f, .dec = 0.006f, .rate = 34, .reps = 22, .rhold = 0.014f, .rdec = 0.006f, .drive = 1.5f },
  /* flutter tone */ { .len = 0.6f, .key = 69, .n = 1, .wave = SINE, .vr = 14, .vd = 0.04f, .noise = 0.05f, .fc = 3000, .k = 1.2f, .att = 0.01f, .hold = 0.4f, .dec = 0.05f, .drive = 1.5f },
  /* motor thump */  { .len = 0.5f, .hz = 75, .n = 2, .note = { 0, 7 }, .wave = SINE, .noise = 0.35f, .fc = 260, .k = 0.6f, .att = 0.004f, .hold = 0.01f, .dec = 0.035f, .rate = 8, .reps = 2, .rhold = 0.01f, .rdec = 0.02f, .drive = 2 },
},
};
const char *const kit_name[NKIT + 1] = { "DJ FX", "CLUB", "DEEP", "ELECTRO", "LO-FI", "DUB TECH", "BREAKS", "KULINTANG", "STABS AM", "BASS AM", "BELLS", "RISERS", "TAPE DUST", NULL };

typedef struct { f32 a1, a2, a3, k, s1, s2; } svf;                                 // state variable filter
static void svf_set(svf *s, f32 hz, f32 k) {
  f32 fc = mx_clamp(hz, 30, 14000) / (2 * SR), g = mx_sin(fc) / mx_cos(fc);
  s->k = k; s->a1 = 1 / (1 + g * (g + k)); s->a2 = g * s->a1; s->a3 = g * s->a2;
}
static inline f32 svf_run(svf *s, f32 x, int type) {
  f32 v3 = x - s->s2, v1 = s->a1 * s->s1 + s->a2 * v3, v2 = s->s2 + s->a2 * s->s1 + s->a3 * v3; s->s1 = 2 * v1 - s->s1; s->s2 = 2 * v2 - s->s2;
  return type == LOW ? v2 : type == BAND ? v1 : x - s->k * v1 - v2;
}
static f32 saw(f32 p, f32 d) {                                                     // corrected at the edge so that high notes do not alias much
  f32 y = 2 * p - 1;
  if (p < d) { p /= d; y -= p + p - p * p - 1; } else if (p > 1 - d) { p = (p - 1) / d; y -= p * p + p + p + 1; }
  return y;
}
static inline f32 wrap(f32 p) { return p >= 1 ? p - 1 : p; }
static f32 decay(f32 sec) { return mx_exp2(-1.442695f / (sec * SR + 1)); }         // factor per sample, sec = time constant
static const kit_t *row(int k, int pad) { return k >= 0 && k < NKIT && pad >= 0 && pad < NPAD ? &kit[k][pad] : NULL; }
u32 kit_frames(int k, int pad) { const kit_t *q = row(k, pad); return q ? (u32)(q->len * SR) & ~1u : 0; }
int kit_choke(int k, int pad) { const kit_t *q = row(k, pad); return q ? q->cg : 0; }
void kit_render(int k0, int pad, i16 *o, u32 n) {
  const kit_t *q = row(k0, pad); if (!q || !n) return;
  const set_t *set = &sets[q->set]; const bool plus = k0 > 0;                      // plus: the stages that kit 0 does not have
  const f32 base = q->key ? mx_note_hz(q->key) : q->hz, A = plus ? 8000 : 14000; const u32 E = (u32)(q->echo * SR);
  u32 seed = 77 + pad + k0 * 16, next = q->reps ? (u32)(SR / q->rate) : n; int reps = q->reps;
  f32 ph[16] = {0}, mp[16] = {0}, dp[16] = {0}, ratio[16], lv[16], ld[16], dz = 1, kz = q->dt > 0 ? mx_exp2(-16 * 1.442695f / (q->dt * SR)) : 0;
  int nn = q->set ? set->n : q->n, no = nn * (q->det > 0 ? 2 : 1); svf f1 = {0}, f2 = {0}, f3 = {0};
  f32 low = 0, dc = 0, env = 0, amp = 1, kd = 1, mixn = q->noise, mixt = nn ? (1 - mixn) / nn : 0, rnd = 0; i32 hold = 0, peak = 1; bool up = true;
  for (int i = 0; i < no; i++) ratio[i] = mx_exp2(q->note[i % nn & 3] * (1 / 12.0f)) * (1 + (i < nn ? -q->det : q->det)), ph[i] = i * 0.37f - mx_floor(i * 0.37f);
  if (q->set) { f32 s = 0; for (int i = 0; i < no; i++) { int j = i % nn; ratio[i] = set->r[j] * (1 + (i < nn ? -q->det : q->det)); lv[i] = set->a[j]; ld[i] = q->pd > 0 && j ? decay(1 / (q->pd * j)) : 1; if (i < nn) s += lv[i]; } mixt = (1 - mixn) / s; }
  if (q->wave == SINE) ph[0] = 0;
  if (q->det > 0) mixt *= 0.6f;
  #define TRIG() (up = true, hold = (i32)((reps ? q->rhold : q->hold) * SR), kd = mx_exp2(-1.442695f / ((reps ? q->rdec : q->dec) * SR + 1)), rnd = q->rnd > 0 ? mx_randf(&seed) * q->rnd : 0)
  TRIG();
  f32 mi = q->mi, mk = q->mt > 0 ? decay(q->mt) : 1, rp = 0, rd = q->ring / SR, zenv = 0, zup = 1 / ((q->za > 0 ? q->za : 0.001f) * SR), zk = q->zd > 0 ? decay(q->zd) : 1, pop = q->pop * (16777216.0f / SR);
  f32 step = q->bits ? A * mx_exp2(1.0f - q->bits) : 0, inv = q->bits ? 1 / step : 0, held = 0; const u32 zw = (u32)(q->zw * SR); bool zrise = true; int hc = 0;
  if (q->zn > 0) svf_set(&f2, q->zc, q->zk);
  if (q->hp > 0) svf_set(&f3, q->hp, 1.2f);
  for (u32 i = 0; i < n; i++) {
    if (!(i & 15)) {                                                               // control rate
      f32 u = (f32)i / n, lfo = mx_sin(q->vr * i / SR), hz;
      if (q->vsq) lfo = lfo >= 0 ? 1 : -1;
      hz = base * mx_exp2(q->oct * u + q->drop * dz + q->vd * lfo + rnd) / SR;
      for (int k = 0; k < no; k++) dp[k] = mx_clamp(hz * ratio[k], 0, 0.45f);
      svf_set(&f1, q->fc * mx_exp2(q->fo * u + q->fd * dz), q->k); dz *= kz;
      amp = q->swell > 0 ? mx_pow(u, q->swell) + 0.002f : 1;
    }
    if (i == next && reps) { reps--; next += (u32)(SR / q->rate); TRIG(); }
    if (up) { env += 1 / (q->att * SR); if (env >= 1) env = 1, up = false; } else if (hold > 0) hold--; else env *= kd;
    f32 t = 0, x;
    for (int k = 0; k < no; k++) {
      f32 y, p = ph[k];
      if (q->mi > 0) { p += mx_sin(mp[k]) * mi; mp[k] += dp[k] * q->mr; if (mp[k] >= 1) mp[k] -= mx_floor(mp[k]); }
      y = q->wave == SINE ? mx_sin(p) : q->wave == SAW ? saw(p, dp[k]) : saw(p, dp[k]) - saw(wrap(p + 0.5f), dp[k]);
      if (q->set) { y *= lv[k]; lv[k] *= ld[k]; }
      t += y; ph[k] += dp[k]; if (ph[k] >= 1) ph[k] -= 1;
    }
    mi *= mk;
    if (rd > 0) { t *= mx_sin(rp); rp = wrap(rp + rd); }
    x = t * mixt + (mixn > 0 ? mx_randf(&seed) * mixn : 0);
    x = svf_run(&f1, x, q->ft);
    x = mx_tanh(x * q->drive); low += (x - low) * 0.0015f;                         // the drive makes some DC: high pass at 8 Hz
    x = (x - low) * env * amp * A;
    if (plus) {
      if (q->zn > 0 && i >= zw) {
        f32 z = mx_randf(&seed);
        if (pop > 0) z = (f32)(mx_rand(&seed) >> 8) < pop ? z * z * z * 4 : 0;     // many small crackles, a few loud ones
        if (zrise) { zenv += zup; if (zenv >= 1) zenv = 1, zrise = false; } else zenv *= zk;
        x += svf_run(&f2, z, q->zt) * zenv * q->zn * A;
      }
      if (q->rh) { if (!hc) hc = q->rh, held = x; hc--; x = held; }
      if (q->bits) x = step * mx_floor(x * inv + 0.5f);
      if (q->hp > 0) x = svf_run(&f3, x, HIGH);
      dc += (x - dc) * 0.0023f; x -= dc;                                           // 12 Hz
    }
    if (E && i >= E) x += o[i - E] * q->fb;
    if (n - i < 400) x *= (n - i) * (1 / 400.0f);
    i32 y = mx_iclamp((i32)x, -32768, 32767); o[i] = (i16)y; y = y < 0 ? -y : y; if (y > peak) peak = y;
  }
  #undef TRIG
  f32 g = 27000.0f / peak; for (u32 i = 0; i < n; i++) o[i] = (i16)(o[i] * g);
}
