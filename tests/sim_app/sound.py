"""Checks the recorded sound of the self-test and of the tracks scenario: pitch, sides, clicks.  python tests/sim_app/sound.py"""
import array, wave, math
def rd(p): w = wave.open(p); a = array.array('h', w.readframes(w.getnframes())); return a[0::w.getnchannels()], a[1::w.getnchannels()] if w.getnchannels() == 2 else a, w.getframerate()
l, r, f = rd('build/sim_app/selftest/sound.wav'); f = 67027964 / 2048 # real rate of one frame
for name, x, other, hz in (('left', l, r, 440), ('right', r, l, 660)):
    best = None; n = 24000
    for s in range(0, len(x) - n, 4000):
        if min(max(map(abs, x[k:k + 200])) for k in range(s, s + n, 400)) > 3000: best = s; break
    best += 4000; m = 16000; seg = x[best:best + m]; up = [i - 1 + seg[i - 1] / (seg[i - 1] - seg[i]) for i in range(1, m) if seg[i - 1] < 0 <= seg[i]]; fr = (len(up) - 1) * f / (up[-1] - up[0]); w = 2 * math.pi * fr / f
    c = sum(v * math.cos(w * i) for i, v in enumerate(seg)) * 2 / m; q = sum(v * math.sin(w * i) for i, v in enumerate(seg)) * 2 / m; amp = math.hypot(c, q)
    rest = sum((v - c * math.cos(w * i) - q * math.sin(w * i)) ** 2 for i, v in enumerate(seg)) / m
    print(f'self-test {name}: {fr:.2f} Hz (expected {hz}), level {amp:.0f}, everything else {10 * math.log10(rest / (amp * amp / 2)):.1f} dB, other side at most {max(map(abs, other[best:best + m]))}')
l, r, _ = rd('build/sim_app/tracks/sound.wav')
for a, b in ((9, 10), (10.5, 12.9), (13.3, 13.9), (15, 17), (17, 20), (21, 23.9)):
    x = l[int(a * f):int(b * f)]; d = sorted(abs(x[i] - x[i - 1]) for i in range(1, len(x))); gap = run = 0
    for v in x: run = run + 1 if v == 0 else 0; gap = max(gap, run)
    print(f'tracks {a:5.1f}..{b:4.1f} s: level {math.sqrt(sum(v * v for v in x) / len(x)):6.0f}, largest step {d[-1]}, 99.9 % of steps below {d[int(len(d) * .999)]}, longest silence {gap / f * 1000:.1f} ms')
