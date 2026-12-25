// The scripted DJ session of test_all.c, one function per part.
static u32 t_play;                    // block where the first deck starts
static void keep(int d, double need) { double b = tbeat(on[d], v.d[d].pos); if (b + need > 94 && (b < 111 || b + need > 126)) { C(C_SEEK_REL, d, 0, (f32)(-4 * floor((b - 32) / 4))); go(20); } } // stay in the part with all sounds
static void solo(int d) { par(CH_MASTER, P_XFADE, (f32)d); }
static void s_load(void) {
  begin("load a .djt and a .wav at the same time"); load(0, 0); load(1, 1); solo(0); go(2);
  bool a = wait_state(0, TRK_READY, 60), b = wait_state(1, TRK_READY, 60); check(a && b, "both tracks ready after %.1f s of sound", done * (double)BLK / SR); check_track(0); check_track(1);
}
// The sound is 2.0 ms behind the playhead because of the limiter; bass another 2.4 ms because of the phase of the neutral equaliser. Both are the same for every channel.
static void s_play(void) {
  begin("record on, play"); C(C_REC, 0, 1, 0); go(4); C(C_PLAY, 0, 1, 0); t_play = goal; secs(.6); u32 a = goal; secs(14); double sp, bpm; int n; double m = kick_delay(a, goal, 0, false, &sp, &n, &bpm);
  check(n > 24 && m < 5 && m > 0 && sp < 1, "deck A alone: %d kicks, sound %.2f ms behind the playhead, spread %.2f ms", n, m, sp); check(fabs(bpm - 122) < .02, "tempo of the sound %.3f bpm (true 122)", bpm);
  check(fabs((double)v.bpm - 122) < .02 && v.master == 0, "master clock %.3f bpm, led by deck %c", (double)v.bpm, 'A' + v.master);
}
static void s_blend(void) {
  begin("sync, then blend from A to B"); C(C_SEEK, 0, 0, (f32)((.25 + 124 * 60 / 122.) * SR)); beats(1.3); C(C_SYNC, 1, 1, 0); C(C_PLAY, 1, 1, 0); go(40); check(v.d[1].playing && v.d[1].synced && fabs((double)v.d[1].bpm - 122) < .01, "deck B runs at %.3f bpm", (double)v.d[1].bpm);
  while (tbeat(on[0], v.d[0].pos) < 129) go(4);
  u32 a = goal; beats(9); u32 b = goal; solo(1); beats(1); u32 c = goal; beats(9); double s0, s1; int n0, n1; double m0 = kick_delay(a, b, 0, false, &s0, &n0, NULL), m1 = kick_delay(c, goal, 1, false, &s1, &n1, NULL), w = worst_phase(a, goal);
  check(w < 3, "true beats of the two decks: at most %.3f ms apart", w); check(n0 > 6 && n1 > 6 && fabs(m0 - m1) < 3 && s0 < 2 && s1 < 2, "in the sound: A %.2f ms (spread %.2f), B %.2f ms (spread %.2f), so %.2f ms apart", m0, s0, m1, s1, fabs(m0 - m1));
  par(1, P_LOW, 0); beats(.5); slide(CH_MASTER, P_XFADE, 1, .5f, 2); for (int i = 1; i <= 8; i++) { par(0, P_LOW, .5f - .0625f * (f32)i); par(1, P_LOW, .0625f * (f32)i); go(4); } slide(0, P_FILTER, .5f, .85f, 2); slide(CH_MASTER, P_XFADE, .5f, 1, 2); par(0, P_LOW, .5f); par(0, P_FILTER, .5f);
  while (v.d[0].playing && tbeat(on[1], v.d[1].pos) < 60) go(16);
  check(!v.d[0].playing && v.d[1].playing, "A has run out, B plays on"); secs(1); check(v.master == 1, "the clock follows B now");
}
static void s_eq(void) {
  begin("equaliser and filter"); C(C_SYNC, 1, 0, 0); par(1, P_SPEED, 1); solo(1); beats(2); keep(1, 60); beats(1); u32 a = goal; beats(4); double x = low_level(a, goal); par(1, P_LOW, 0); beats(1); a = goal; beats(4); double y = low_level(a, goal);
  check(x - y > 20, "bass kill: below 90 Hz %.1f dB down", x - y); par(1, P_LOW, .5f); beats(1); a = goal; beats(4); x = low_level(a, goal); par(1, P_FILTER, .85f); beats(1); a = goal; beats(4); y = low_level(a, goal); check(x - y > 20, "high pass: %.1f dB down", x - y);
  slide(1, P_FILTER, .85f, .15f, 4); slide(1, P_FILTER, .15f, .5f, 2); static const int P[3] = { P_LOW, P_MID, P_HIGH }; for (int i = 0; i < 3; i++) { par(1, P[i], 0); beats(.5); par(1, P[i], 1); beats(.5); par(1, P[i], .5f); beats(.5); }
  par(1, P_GAIN, .7f); beats(1); par(1, P_GAIN, .5f); par(1, P_VOL, .4f); beats(1); par(1, P_VOL, 1); beats(1);
}
static void s_loops(void) {
  begin("load an .mp3 while B plays, loops and rolls"); keep(1, 70); u32 a = goal; load(0, have_mp3 ? 2 : 3); go(2); bool ok = wait_state(0, TRK_READY, 40); check(ok, "track ready after %.1f s of sound", (goal - a) * (double)BLK / SR); check_track(0);
  check(v.d[1].playing && gap_ms(a, goal, NULL) < 5, "B plays through the loading"); keep(1, 120); solo(0); par(CH_MASTER, P_XFADE, .5f);
  C(C_SEEK, 0, 0, (f32)((on[0]->b0 + 40 * 60 / on[0]->bpm) * SR)); C(C_SYNC, 0, 1, 0); go(4); C(C_PLAY, 0, 1, 0); beats(3); a = goal; keep(1, 60); double w = 0; static const f32 L[] = { 4, 2, 1 };
  for (int i = 0; i < 3; i++) { C(C_LOOP_BEATS, 0, 0, L[i]); go(2); double lo = v.d[0].loop_a, hi = v.d[0].loop_b; u32 b = goal; beats(9); bool in = true; for (u32 k = b; k < goal; k++) in &= lg[k].pos[0] >= lo - 1 && lg[k].pos[0] <= hi + 1; double want = L[i] * 60. * SR / on[0]->bpm; check(in && fabs(hi - lo - want) < 1, "%.0f beat loop: %.1f frames (true %.1f), playhead stays inside", (double)L[i], hi - lo, want); w = fmax(w, worst_phase(b, goal)); C(C_LOOP_BEATS, 0, 0, 0); beats(1); }
  check(w < 3, "phase to B during the loops: at most %.3f ms", w); keep(0, 60); keep(1, 60); C(C_LOOP_BEATS, 0, 0, 4); beats(1); C(C_LOOP_SCALE, 0, 0, .5f); beats(2); C(C_LOOP_SCALE, 0, 0, .25f); beats(1); C(C_LOOP_SCALE, 0, 0, 2); beats(2); C(C_LOOP_MOVE, 0, 0, 1); beats(2); C(C_LOOP_BEATS, 0, 0, 0); beats(2);
  static const f32 R[] = { .5f, .25f, .125f, .0625f }; for (int i = 0; i < 4; i++) { double p = tbeat(on[0], v.d[0].pos), q = v.beat; C(C_ROLL, 0, 0, R[i]); beats(1.7); C(C_ROLL, 0, 0, 0); go(8); p = tbeat(on[0], v.d[0].pos) - p; q = v.beat - q; w = fabs(p - q); check(w < .01, "roll 1/%.0f beat: the track went on underneath (%.4f beats off)", 1 / (double)R[i], w); beats(1.3); }
  a = goal; beats(4); w = worst_phase(a, goal); check(w < 3, "phase after the rolls: at most %.3f ms", w);
}
static void s_scratch(void) {
  begin("scratching, brake, reverse"); keep(0, 80); keep(1, 80); static const f32 S[] = { 1, -1, 2, -2.5f, .3f, 0, -1, 3, 0, 1.5f, -.5f }; 
  for (int r = 0; r < 2; r++) { C(C_SLIP, 0, r, 0); C(C_TOUCH, 0, 1, 0); for (int i = 0; i < 11; i++) { C(C_SCRATCH, 0, 0, S[i]); go(12); } C(C_TOUCH, 0, 0, 0); beats(6); u32 a = goal; beats(4); double w = worst_phase(a, goal); check(fabs((double)v.d[0].speed * on[0]->bpm / (double)v.bpm - 1) < .002 && w < 3, "%s: back at the beat, at most %.3f ms off", r ? "scratch with slip" : "scratch", w); }
  C(C_CENSOR, 0, 1, 0); beats(1.4); C(C_CENSOR, 0, 0, 0); beats(3); u32 a = goal; beats(3); double w = worst_phase(a, goal); check(w < 3, "after censor: at most %.3f ms off", w); C(C_SLIP, 0, 0, 0);
  C(C_REVERSE, 0, 1, 0); beats(2); C(C_REVERSE, 0, 0, 0); beats(1); C(C_BRAKE, 0, 0, 1); C(C_PLAY, 0, 0, 0); secs(1.4); check(!v.d[0].playing && fabsf(v.d[0].speed) < 1e-6f, "brake: stopped after 1 s"); C(C_BRAKE, 0, 0, 0); C(C_PLAY, 0, 1, 0); beats(4); a = goal; beats(4); w = worst_phase(a, goal); check(w < 3, "started again on the beat: at most %.3f ms off", w);
}
static void s_tempo(void) {
  begin("tempo change with key lock"); keep(0, 70); keep(1, 70); C(C_KEYLOCK, 0, 1, 0); C(C_KEYLOCK, 1, 1, 0); beats(2); u32 a = goal; slide(1, P_SPEED, 1, 1.05f, 8); beats(4); double w = worst_phase(a, goal); check(w < 3 && fabs((double)v.bpm - on[1]->bpm * 1.05) < .02, "B from 100 to 105 %%: clock %.3f bpm (true %.3f), A follows within %.3f ms", (double)v.bpm, on[1]->bpm * 1.05, w);
  solo(0); beats(1); a = goal; beats(9); double s0, s1; int n0, n1; double m0 = kick_delay(a, goal, 0, true, &s0, &n0, NULL); solo(1); beats(1); a = goal; beats(9); double m1 = kick_delay(a, goal, 1, true, &s1, &n1, NULL);
  check(n0 > 6 && n1 > 6 && fabs(m0 - m1) < 3 && s0 < 3 && s1 < 3, "key lock, in the sound: A %.2f ms (spread %.2f), B %.2f ms (spread %.2f)", m0, s0, m1, s1);
  par(CH_MASTER, P_XFADE, .5f); C(C_KEYSHIFT, 0, 0, 3); beats(3); C(C_KEYSHIFT, 0, 0, 0); slide(1, P_SPEED, 1.05f, 1, 4); C(C_KEYLOCK, 0, 0, 0); C(C_KEYLOCK, 1, 0, 0); beats(2);
}
static void s_fx(void) {
  begin("effects"); C(C_FX_TYPE, 1, FX_REVERB, 0); C(C_FX_ASSIGN, 1, 2, 0); C(C_FX_ASSIGN, 0, 1, 0);
  for (int t = 0; t < FX_COUNT; t++) { keep(0, 20); keep(1, 20); bool r = t == FX_CRUSH || t == FX_GATE || t == FX_NOISE || t == FX_RINGMOD || t == FX_ROLL || t == FX_DRIVE; if (r) rough(fx_name[t]); printf("       %s at %.2f s\n", fx_name[t], (double)goal * BLK / SR); C(C_FX_TYPE, 0, t, 0); C(C_FX_BEATS, 0, 0, t == FX_ECHO ? .75f : 1); par(CH_FX0, P_FXA, .5f); par(CH_FX0, P_FXB, .5f); par(CH_FX0, P_WET, .5f); C(C_FX_ON, 0, 1, 0); if (t & 1) C(C_FX_ON, 1, 1, 0); beats(2); slide(CH_FX0, P_FXA, .5f, .8f, 1); slide(CH_FX0, P_WET, .5f, .9f, 1); C(C_FX_ON, 0, 0, 0); C(C_FX_ON, 1, 0, 0); beats(r ? 3 : 2); if (r) smooth(); }
  C(C_FX_ASSIGN, 0, 16, 0); C(C_FX_TYPE, 0, FX_ECHO, 0); C(C_FX_ON, 0, 1, 0); beats(3); C(C_FX_ON, 0, 0, 0); C(C_FX_ASSIGN, 0, 3, 0); beats(4);
}
static void s_seq(void) {
  begin("drums and synths from the sequencer"); keep(0, 60); keep(1, 60); rough("drum sounds"); C(C_SEQ_CLEAR, 3, 0, 0); C(C_SEQ_LEN, 3, 16, 0); C(C_SWING, 0, 0, 0); C(C_SEQ_STEP, 3, 0 | 0 << 8 | 1 << 16, 1); // one kick a bar
  C(C_PLAY, 0, 0, 0); solo(1); C(C_SEQ_RUN, 0, 1, 0); beats(4); par(1, P_VOL, 0); beats(13.5) /* the echo and reverb of the part before ring out */; u32 a = goal; beats(33); double lo = 1e9, hi = -1e9; int n = 0;
  for (u32 i = a + 4; i + 8 < goal; i++) { double p = lg[i].beat / 4, q = lg[i + 1].beat / 4; if (floor(p) == floor(q)) continue; double at = (i + 1 + (floor(q) - p) / (q - p)) * BLK; for (i64 f = (i64)at - 330; f < (i64)at + 660; f++) if (fabs(mono(mas, f)) > .01) { double ms = ((double)f - at) * 1000 / SR; lo = fmin(lo, ms); hi = fmax(hi, ms); n++; break; } }
  check(n >= 7 && lo > 0 && hi < 5 && hi - lo < 1, "%d drum hits: %.2f to %.2f ms after the clock's beat", n, lo, hi); double c = clock_ms(a, goal, 1), b4 = 0; for (u32 i = a; i < goal; i++) b4 = fmax(b4, fabs(4 * wrap((lg[i].beat - tbeat(on[1], lg[i].pos[1])) / 4))); check(c < 3, "clock against the true beat of deck B: at most %.3f ms", c); check(b4 < .1, "bars of sequencer and deck %s", b4 < .1 ? "coincide" : "DO NOT coincide");
  par(1, P_VOL, 1); for (int p = 0; p < 4; p++) { C(C_SEQ_CLEAR, p, SEQ_FACTORY(p), 0); C(C_PATCH, p, 1, 0); } keep(1, 60); beats(16); C(C_NOTE, 0, 57, .8f); C(C_NOTE, 0, 60, .8f); C(C_ARP, 1, 1, 0); C(C_NOTE, 1, 64, .7f); beats(4); check(v.voices > 0, "%d voices", v.voices); C(C_NOTE, 0, 57, 0); C(C_NOTE, 0, 60, 0); C(C_NOTE, 1, 64, 0); C(C_ARP, 1, 0, 0); beats(8);
  C(C_SEQ_RUN, 0, 0, 0); beats(4); smooth(); check(v.d[1].playing && !v.seq_run, "sequencer stopped, deck goes on");
}
static double similar(u32 a, u32 b, int n, int *lag) { double best = -2; for (int k = -24; k <= 24; k++) { double xy = 0, xx = 0, yy = 0; for (int i = 0; i < n; i++) { double x = mono(mas, (i64)a + i), y = mono(mas, (i64)b + i + k); xy += x * y; xx += x * x; yy += y * y; } double r = xy / sqrt(xx * yy + 1e-20); if (r > best) best = r, *lag = k; } return best; }
static bool wait_pad(int p, double limit) { for (double t = 0; t < limit; t += .05) { if (v.pad_full >> p & 1 && v.armed_pad != p && !v.mic_rec) return true; secs(.05); } return false; }
static void s_sampler(void) {
  begin("sampler: grab from a deck, microphone, master take"); C(C_SEQ_RUN, 0, 0, 0); solo(1); keep(1, 60); beats(9); int lag; C(C_PAD_CLEAR, 2, 0, 0); go(4); u32 g = goal; double fr = 4 * 60. * SR / (double)v.d[1].bpm; C(C_PAD_GRAB, 2, 1, 4); go(1); int nb = 0; while (!(v.pad_full >> 2 & 1) && nb < 400) { go(1); nb++; } u32 worst = 0; for (u32 i = g; i < goal; i++) if (part_ns[i][SP_SMP] + part_ns[i][SP_DECK] > worst) worst = part_ns[i][SP_SMP] + part_ns[i][SP_DECK];
  check(v.pad_full >> 2 & 1, "4 beats of deck B on pad 3 after %d blocks, dearest of them %.0f us for decks and sampler", nb + 1, worst * 1e-3); par(1, P_VOL, 0); beats(1); u32 h = goal; C(C_PAD, 2, 0, 1); beats(5); double r = similar(g * BLK + 66 - (u32)fr + 400, h * BLK + 66 + 400, (int)fr - 1200, &lag); check(r > .98 && abs(lag) <= 2, "the pad plays what the deck played: correlation %.4f, %d frames off", r, lag);
  double lv = level(mas, goal - 60, goal, 0); check(lv < -80, "the one shot ends (%.0f dB)", lv); C(C_PAD_MODE, 2, 2, 0); C(C_PAD, 2, 0, 1); u32 a = goal + 4; beats(9); check(gap_ms(a, goal, NULL) < 8, "as a loop without a gap (%.1f ms)", gap_ms(a, goal, NULL)); C(C_PAD, 2, 0, 1); beats(1); C(C_PAD_MODE, 2, 0, 0);
  C(C_PAD_CLEAR, 5, 0, 0); C(C_PAD_CLEAR, 7, 0, 0); go(2); C(C_MIC_REC, 5, 1, 0); secs(3); C(C_MIC_REC, 5, 0, 0); go(4); check(wait_pad(5, 5), "microphone take on pad 6"); h = goal; C(C_PAD, 5, 0, 1); secs(2); int z = 0; double pk = 0; i64 f0 = (i64)h * BLK + SR / 2; for (i64 f = f0; f < f0 + SR; f++) { z += mono(mas, f - 1) < 0 && mono(mas, f) >= 0; pk = fmax(pk, fabs(mono(mas, f))); } check(abs(z - 440) <= 2 && pk > .4 && pk < .7, "it plays 440 Hz: %d Hz, peak %.2f after normalising", z, pk);
  par(1, P_VOL, 1); C(C_RESAMPLE, 7, 1, 0); beats(4); C(C_RESAMPLE, 7, 0, 0); go(8); check(wait_pad(7, 5), "master take on pad 8"); C(C_PAD_SLICE, 7, 8, 0); go(8); rough("hits of the built-in kit"); for (int i = 0; i < 16; i++) { C(C_PAD, i, 0, .8f); beats(.25); C(C_PAD, i, 0, 0); } secs(2); smooth();
}
static void s_modes(void) {
  begin("output modes"); keep(1, 60); solo(1); beats(4); u32 a; bool ok;
  C(C_OUTMODE, 0, OUT_SPLIT_CUE, 0); par(0, P_CUE, 1); par(0, P_VOL, 0); C(C_SYNC, 0, 1, 0); C(C_PLAY, 0, 1, 0); keep(0, 40); go(8); a = goal; beats(6); ok = true; for (i64 f = (i64)a * BLK; f < (i64)goal * BLK; f++) ok &= cap[f * 2] == (i16)((mas[f * 2] + mas[f * 2 + 1]) >> 1); double r = level(cap, a, goal, 1); check(ok && r > -40, "split cue: left is the mono master, right the headphones (%.0f dB, deck A with its fader closed)", r); par(0, P_CUE, 0); go(8); a = goal; beats(2); r = level(cap, a, goal, 1); check(r < -80, "cue button off: headphones silent (%.0f dB)", r); C(C_PLAY, 0, 0, 0); par(0, P_VOL, 1);
  C(C_OUTMODE, 0, OUT_SYNC, 0); go(8); a = goal; beats(12); ok = true; int n = 0, len = 0; double w = 0; for (i64 f = (i64)a * BLK; f < (i64)(goal - 1) * BLK; f++) { ok &= cap[f * 2] == (i16)((mas[f * 2] + mas[f * 2 + 1]) >> 1) && (cap[f * 2 + 1] == 0 || cap[f * 2 + 1] == 32767); if (cap[f * 2 + 1] && !cap[f * 2 - 1]) { double t = (double)(f - 64) / BLK - 1; u32 i = (u32)t; double b = lg[i].beat + (lg[i + 1].beat - lg[i].beat) * (t - i); w = fmax(w, fabs(wrap(b * 2)) * 30000 / (double)lg[i].bpm); n++; } len += cap[f * 2 + 1] != 0; }
  check(ok && n >= 23 && n <= 25 && w < 3, "sync: %d pulses in 12 beats, %.2f ms long, at most %.3f ms from the half beat of the sound", n, len * 1000. / SR / (n ? n : 1), w);
  static const int N[4] = { 60, 64, 67, 72 }; C(C_SEQ_CLEAR, 0, 0, 0); C(C_SEQ_LEN, 0, 16, 0); C(C_SCALE, 0, 0, 0); for (int i = 1; i < 5; i++) C(C_SEQ_CLEAR, i, 0, 0); for (int i = 0; i < 4; i++) C(C_SEQ_STEP, 0, i * 4 | N[i] << 8 | 1 << 16, .8f); C(C_MIDI, 0, 3, 0); C(C_OUTMODE, 0, OUT_MIDI, 0); rough("synth notes"); beats(2); C(C_SEQ_RUN, 0, 1, 0); a = goal; beats(33); C(C_SEQ_RUN, 0, 0, 0); beats(2); smooth();
  static brx_t d; brx_init(&d); int on_n = 0, off_n = 0, clk = 0, bad = 0, next = -1; u8 msg[3]; int k = 0; double t = (a - 60.) * BLK; u16 adc[256]; while (t < (goal - 1.) * BLK) { for (int i = 0; i < 256; i++, t += (double)SR / BRX_RATE) { i64 f = (i64)t; double x = t - (double)f; adc[i] = (u16)(2048 + (cap[f * 2 + 1] * (1 - x) + cap[f * 2 + 3] * x) * 1500 / 32768); } brx_adc(&d, adc, 256);
    for (int b; (b = brx_get(&d)) >= 0;) { if (b >= 0xF8) { clk += b == 0xF8; continue; } if (b & 0x80) k = 0; msg[k++] = (u8)b; if (k < 3) continue; k = 1; if (msg[0] == 0x92 && msg[2]) { int i = 0; while (i < 4 && N[i] != msg[1]) i++; if (i == 4 || (next >= 0 && i != next)) bad++; next = (i + 1) & 3; on_n++; } else if (msg[0] == 0x82 || msg[0] == 0x92) off_n++; } }
  check(on_n >= 28 && on_n <= 33 && off_n >= on_n && !bad && !d.errors, "MIDI cable: %d notes on, %d off (each sent twice for safety), %d out of order, %u line errors, %d clocks", on_n, off_n, bad, d.errors, clk); C(C_MIDI, 0, 0, 0); C(C_OUTMODE, 0, OUT_STEREO, 0); beats(2);
}
static void s_cues(void) {
  begin("hot cues on the card"); keep(1, 20); C(C_QUANT, 1, 1, 0); C(C_HOTCUE_CLEAR, 1, 3, 0); go(2); C(C_HOTCUE, 1, 3, 0); go(2); u32 q = v.d[1].hot[3]; double e = wrap(tbeat(on[1], q)) * 60000 / on[1]->bpm; loader_save_cues(1); secs(.5); beats(2); C(C_HOTCUE, 1, 3, 0); beats(1);
  int s = 1; load(1, s); go(8); wait_state(1, TRK_READY, 40); go(2); check(fabs(e) < 3 && q != NO_CUE && v.d[1].hot[3] == q, "cue set %.2f ms from the beat, and it is there again after a reload", e); check(!v.d[1].playing, "a new track stops the deck");
}
static void s_auto(void) {
  begin("auto DJ"); C(C_PLAY, 1, 0, 0); load(0, 0); go(8); wait_state(0, TRK_READY, 40); C(C_SYNC, 0, 0, 0); par(0, P_SPEED, 1); solo(0); C(C_PLAY, 0, 1, 0); secs(1); C(C_AUTODJ, 0, 1, 0); int live = 0; u32 first = goal; C(C_SEEK, 0, 0, (f32)((.25 + 100 * 60 / 122.) * SR));
  for (int k = 0; k < 2; k++) {
    u32 a = goal; while (!v.d[!live].playing && goal - a < 90 * SR / BLK) go(8);
    if (!v.d[!live].playing) { check(false, "mix %d never began", k + 1); break; }
    on[0] = song_of(0); on[1] = song_of(1); u32 m = goal; while (v.d[live].playing && goal - m < 40 * SR / BLK) go(8);
    double w = worst_phase(m + 64, goal - 8), len = (goal - m) * (double)BLK / SR; check(!v.d[live].playing && w < 3, "mix %d: %s into %s, %.1f s long, beats at most %.3f ms apart", k + 1, on[live]->file, on[!live]->file, len, w); live = !live; beats(8);
    if (!k) { C(C_SEEK_REL, live, 0, (f32)(4 * floor((100 - tbeat(on[live], v.d[live].pos)) / 4))); go(8); }
  }
  u32 f = 0; double g = gap_ms(first, goal, &f); check(g < 8, "longest silence %.2f ms (at %.2f s)", g, f / (double)SR); C(C_AUTODJ, 0, 0, 0); beats(2);
}
static void s_stoprec(void) {
  begin("recording"); C(C_REC, 0, 0, 0); go(4); u32 n = v.rec_frames; secs(4); u32 a = 0; while (a < goal && lg[a].rec_frames != BLK) a++;
  rec_at = a; FILE *f = fopen(SD "/3ds/dj3/rec/mix001.wav", "rb"); u8 h[44] = { 0 }; static i16 x[8192]; u32 k = 0, bad = 0; if (f && fread(h, 1, 44, f) == 44) for (size_t g; (g = fread(x, 4, 4096, f)) > 0; k += (u32)g) if ((a + (u64)0) * BLK + k + g <= (u64)MAXB * BLK && memcmp(x, mas + ((size_t)a * BLK + k) * 2, g * 4)) bad++;
  if (f) fclose(f);
  u32 hs = h[40] | (u32)h[41] << 8 | (u32)h[42] << 16 | (u32)h[43] << 24; check(k == n && hs == n * 4 && !bad && n > SR * 60, "%.1f s recorded: %u frames in the file, %u rendered, header says %u, %u of %u pieces differ from the output", n / (double)SR, k, n, hs / 4, bad, k / 4096 + 1);
  u32 d = 0, m = 0; for (u32 b = a; b < goal; b++) if (lg[b].outmode == OUT_STEREO && lg[b - 1].outmode == OUT_STEREO) { m++; d += memcmp(cap + (size_t)b * BLK * 2, mas + (size_t)b * BLK * 2, BLK * 4) != 0; } check(!d, "in stereo mode the output is the master, bit for bit (%u blocks)", m);
}
static u16 scr[2][320 * 240], tops[2][400 * 240];
static void s_ui(int nviz) {
  begin("the interface and every visual on the running player"); C(C_PLAY, 0, 1, 0); C(C_PLAY, 1, 1, 0); go(8); input_t in = { .us = 1000000 }; surf_t L = { tops[0], 400, 240 }, R = { tops[1], 400, 240 }; u32 f = 0; int total = viz_total(), blank = 0; u64 t = hal_us();
  for (int m = 0; m < total && m < nviz; m++) { for (int k = 0; k < 3; k++) { in.us += 33000; in.cx = in.cy = 0; ui_input(&in); surf_t b = { scr[f & 1], 320, 240 }; ui_draw(&b); viz_draw(&L, k == 2 ? &R : NULL, &v, m, 1, f++, in.us); go(4); } u16 c0 = tops[0][0]; bool same = true; for (int i = 0; i < 400 * 240 && same; i++) same = tops[0][i] == c0; blank += same; keep(0, 30); keep(1, 30); }
  check(total > 50 && blank < total / 10, "%d visuals drawn three times each, %d of them empty in the third picture, %.1f ms per visual on this PC", total < nviz ? total : nviz, blank, (double)(hal_us() - t) * 1e-3 / (total < nviz ? total : nviz));
}
static void s_chaos(int blocks) {
  begin("chaos: random touches, buttons, commands and loads at any moment"); u32 r = 99, end = goal + (u32)blocks, xr = v.xruns; input_t in = { .us = 1000000000ull }; u32 n = 0; freerun = true; ev_set(&e_go); u32 a = done; int hold = 0; vbeat = -1e18;
  while (done < end) {
    if (hold-- <= 0) { hold = (int)(mx_rand(&r) % 12); in.touch = mx_rand(&r) % 3 != 0; in.tx = (i16)(mx_rand(&r) % 320); in.ty = (i16)(mx_rand(&r) % 240); in.held = mx_rand(&r) % 4 ? 0 : 1u << (mx_rand(&r) % 16) & 0xCFFF; in.cx = (i16)(mx_rand(&r) % 5 ? 0 : (int)(mx_rand(&r) % 300) - 150); in.cy = (i16)(mx_rand(&r) % 5 ? 0 : (int)(mx_rand(&r) % 300) - 150); }
    in.us += 16700; ui_input(&in); surf_t b = { scr[n & 1], 320, 240 }; ui_draw(&b);
    int op = 1 + (int)(mx_rand(&r) % (C_COUNT - 1)); f32 x = mx_rand(&r) % 9 ? mx_randf(&r) * (mx_rand(&r) % 3 ? 2 : 200) : mx_rand(&r) % 2 ? NAN : 1e30f; int q = op == C_PARAM ? (int)(mx_rand(&r) % P_COUNT) : (int)(mx_rand(&r) % 20) - 1; if (op != C_REC && op != C_OUTMODE) C(op, (int)(mx_rand(&r) % (mx_rand(&r) % 4 ? 13 : 131)) - 1, mx_rand(&r) % 5 ? q : q * 256 + (int)(mx_rand(&r) % 70), x);
    if (n % 60 == 0) loader_request((int)(mx_rand(&r) & 1), mx_rand(&r) % 5 ? (snprintf((char *)tp, 200, "sdmc:/music/%s", SONG[mx_rand(&r) % NSONG].file), (char *)tp) : "sdmc:/music/missing.mp3");
    n++; look_view(); vbeat = -1e18; ev_wait(&e_done, 2);
  }
  freerun = false; goal = done + 2; go(2); check(!spy.bad, "%u rounds over %u blocks: no NaN or infinity between the modules (first in part %d)", n, done - a, spy.bad ? spy.bad_where : -1); (void)xr;
  static const input_t none = { .us = 0 }; in = none; in.us = 5000000000ull; for (int i = 0; i < 4; i++) { in.us += 16700; ui_input(&in); go(4); }
  C(C_AUTODJ, 0, 0, 0); C(C_PANIC, 0, 0, 0); for (int d = 0; d < 2; d++) { C(C_REVERSE, d, 0, 0); C(C_PLAY, d, 0, 0); C(C_BRAKE, d, 0, 0); loader_eject(d); } C(C_SEQ_RUN, 0, 0, 0); C(C_OUTMODE, 0, OUT_STEREO, 0); secs(30); u32 c = goal; secs(1); double l = level(mas, c, goal, 0);
  check(l < -80 && v.voices == 0 && !v.seq_run, "PANIC and stop: 30 s later %.0f dB, %d voices", l, v.voices);
}
static void s_after(void) { // still a normal player?
  begin("normal use after the chaos"); for (int i = 0; i < 4; i++) C(C_SEQ_CLEAR, i, 0, 0); C(C_MASTER, -1, 0, 0); C(C_KEYSHIFT, 0, 0, 0); for (int d = 0; d < 2; d++) { C(C_KEYLOCK, d, 0, 0); C(C_SLIP, d, 0, 0); C(C_SYNC, d, 0, 0); C(C_SPINUP, d, 0, 0); C(C_QUANT, d, 1, 0); par(d, P_SPEED, 1); par(d, P_VOL, 1); par(d, P_GAIN, .5f); } par(CH_MASTER, P_VOL, 1); par(CH_MASTER, P_GAIN, .5f); for (int p = P_LOW; p <= P_FILTER; p++) par(CH_MASTER, p, .5f); par(CH_MASTER, P_XCURVE, 0); solo(0);
  char p[300]; for (int i = 0; i < NSONG; i++) { snprintf(p, sizeof p, SD "/music/%s.cue3", SONG[i].file); remove(p); } load(0, 1); go(8); bool ok = wait_state(0, TRK_READY, 60); check(ok, "track loads"); check_track(0); C(C_SEEK, 0, 0, 0); C(C_PLAY, 0, 1, 0); secs(1); u32 a = goal; secs(9); double sp, bpm = 0; int n; double m = kick_delay(a, goal, 0, false, &sp, &n, &bpm); check(n > 14 && m > 0 && m < 5 && sp < 1 && fabs(bpm - 125) < .05, "plays at %.3f bpm, sound %.2f ms behind the playhead", bpm, m);
}

static u32 t_chaos;
static void session(bool quick) {
  s_load(); s_play(); s_blend(); s_eq(); s_loops(); s_scratch(); s_tempo(); s_fx(); s_seq(); s_sampler(); s_modes(); s_cues(); s_auto(); s_stoprec(); t_chaos = goal; if (quick) return;
  s_ui(1000); s_chaos(12000); s_after();
}
static void report(void) {
  puts("over the whole session"); u32 n = done, hot = 0, lim = 0; f32 top; int pk = 0; for (size_t f = 0; f < (size_t)n * BLK * 2; f++) { int a = abs(mas[f]); if (a > pk) pk = a; hot += a > 32700; } for (u32 b = 0; b < n; b++) lim += lg[b].limited;
  check(!spy.bad, "NaN or infinity between the modules: %u blocks", spy.bad); check(!hot, "highest sample of the master %d of 32767 (limiter ceiling 32700); the limiter worked in %.1f %% of the blocks", pk, lim * 100. / n);
  static i16 t[SR * 4]; memcpy(t, mas + ((size_t)t_play * BLK + SR * 6) * 2, sizeof t); for (int i = SR; i < SR * 2; i++) for (int c = 0; c < 2; c++) t[i * 2 + c] = (i16)(t[i * 2 + c] + 1300); int found = clicks(t, 0, SR * 2, false, &top, false); check(found == 1 || found == 2, "the click detector finds a step of 4 %% put into the music on purpose");
  int k = clicks(mas, 0, (i64)t_chaos * BLK, true, &top, true); check(!k, "clicks outside the intended ones: %d (highest value %.1f, limit 9)", k, (double)top);
  u32 at = 0; double g = gap_ms(t_play + 8, sec[8].at /* until the sequencer part */, &at); check(g < 8, "longest silence while a deck plays: %.2f ms (at %.2f s)", g, at / (double)SR);
  int tear = 0, cmp = 0; for (int i = 0; i < nvw && rec_at != 0xFFFFFFFFu; i++) { if (i && vw[i].frames < vw[i - 1].frames) break; /* a second recording has begun: rec_at belongs to the first */ u32 b = rec_at + vw[i].frames / BLK - 1; if (b >= n) continue; cmp++; tear += lg[b].beat != vw[i].beat || lg[b].pos[0] != vw[i].pos[0] || lg[b].pos[1] != vw[i].pos[1]; } check(!vbad && !tear && cmp > 1000, "views: %u read while the audio ran, %u with impossible values, %d of %d differ from what the audio thread published", views, vbad, tear, cmp);
  printf("       blocks that took longer than real time on this busy PC: %u; arena left at the end: %.3f MB, files still open: %u\n", lg[n - 1].xruns, arena_left() / 1048576., host_files_open);
  static const char *const N[SP_N] = { "auto DJ", "decks", "sequencer", "synth", "sampler", "mixer", "effects", "output" }; u32 *q = malloc(n * 4u); printf("cost per block of 7820 us, on this PC (us)%*s mean   half   99 %%    max\n", 14, "");
  for (int s = 0; s < nsec; s++) { u32 a = sec[s].at, b = s + 1 < nsec ? sec[s + 1].at : n; if (b <= a) continue; double m = 0; for (u32 i = a; i < b; i++) { q[i - a] = lg[i].ns; m += lg[i].ns; } qsort(q, b - a, 4, cmp32); printf("  %-52.52s %6.1f %6.1f %6.1f %6.1f\n", sec[s].name, m * 1e-3 / (b - a), q[(b - a) / 2] * 1e-3, q[(b - a) * 99 / 100] * 1e-3, q[b - a - 1] * 1e-3); }
  for (int p = 0; p < SP_N; p++) { double m = 0; for (u32 i = 0; i < n; i++) { q[i] = part_ns[i][p]; m += q[i]; } qsort(q, n, 4, cmp32); printf("  part: %-46s %6.1f %6.1f %6.1f %6.1f\n", N[p], m * 1e-3 / n, q[n / 2] * 1e-3, q[(size_t)n * 99 / 100] * 1e-3, q[n - 1] * 1e-3); }
  free(q);
}
