"""Audio mixer of the dongle: 3DS left through 47 ohm to tip and to ring of AUDIO, FM-1 tip and ring through 47 ohm each to the same side.
Solves the resistor network for every load and every way it can be plugged in. Pure arithmetic, no measurement: the sources are taken as ideal
voltages behind an output resistance, which neither maker publishes, so several are tried."""
import itertools, math, sys

R = 47.0; P_MAX = 0.25; OPEN = 1e9; SHORT = 1e-3
DB = lambda x: 20 * math.log10(max(abs(x), 1e-12))

def solve(n, parts, fixed):
    """node voltages; parts = (a, b, ohm), fixed = {node: volt}, node 0 = ground"""
    g = [[0.0] * (n + 1) for _ in range(n)]
    for a, b, r in parts:
        for i, j in ((a, b), (b, a)): g[i][i] += 1 / r; g[i][j] -= 1 / r
    for k, v in {0: 0.0, **fixed}.items(): g[k] = [0.0] * (n + 1); g[k][k] = 1.0; g[k][n] = v
    for i in range(n):
        p = max(range(i, n), key=lambda k: abs(g[k][i])); g[i], g[p] = g[p], g[i]
        for k in range(n):
            if k != i and g[k][i]:
                f = g[k][i] / g[i][i]
                for j in range(i, n + 1): g[k][j] -= f * g[i][j]
    return [g[i][n] / g[i][i] for i in range(n)]

# nodes: 1 3DS behind its output resistance, 2 / 3 FM-1 tip / ring behind theirs, 4 / 5 AUDIO tip / ring, 6 7 8 ideal sources
def run(v3, fl, fr, load, ro3=1.0, rof=1.0, in3=True, infm=True, ring_short=False, load_l=None):
    p = [(6, 1, ro3 if in3 else OPEN), (7, 2, rof if infm else OPEN), (8, 3, rof if infm else OPEN), (1, 4, R), (1, 5, R), (2, 4, R), (3, 5, R),
         (4, 0, load_l or load), (5, 0, SHORT if ring_short else load)]
    if not in3: p.append((1, 0, OPEN))
    if not infm: p += [(2, 0, OPEN), (3, 0, OPEN)]
    return solve(9, p, {6: v3, 7: fl, 8: fr})

bad = 0
def ok(c, t):
    global bad
    bad += not c; print(("ok   " if c else "FAIL ") + t)

print("load per ear      3DS alone    FM-1 alone   both cables in: 3DS / FM-1    FM-1 left heard right")
for name, z in (("16 ohm earphones", 16), ("32 ohm headphones", 32), ("64 ohm headphones", 64), ("250 ohm headphones", 250), ("10 k line input", 1e4)):
    a = run(1, 0, 0, z, infm=False)[4]; b = run(0, 1, 1, z, in3=False)[4]; c = run(1, 0, 0, z)[4]; d = run(0, 1, 1, z)[4]; e = run(0, 1, 0, z)
    print(f"{name:18}{DB(a):7.1f} dB  {DB(b):9.1f} dB  {DB(c):12.1f} / {DB(d):5.1f} dB  {DB(e[5] / e[4]):16.1f} dB")
    ok(abs(c / d - 1) < .05, "     both devices equally loud for equal voltage")
    if z >= 32: ok(DB(c) > -11.5, "     loss below 11.5 dB")
    ok(e[5] / e[4] < .05, "     FM-1 stays stereo: under 5 % crosses over")

print("\nworst case, 1.5 V rms from both devices (more than either is likely to give):")
heat = 0; least3 = leastf = 1e9; back = 0
for z, ro3, rof, s, sh, i3, ifm in itertools.product((SHORT, 16, 32, 1e4), (.1, 1, 10), (.1, 1, 10), (1, -1), (False, True), (False, True), (False, True)):
    v = run(1.5, 1.5 * s, 1.5 * s, z, ro3, rof, i3, ifm, sh)
    heat = max([heat] + [(v[a] - v[b]) ** 2 / R for a, b in ((1, 4), (1, 5), (2, 4), (3, 5))])
    if i3 and not ifm: least3 = min(least3, v[1] / ((v[6] - v[1]) / ro3)) if v[6] != v[1] else least3
    if ifm and not i3: leastf = min(leastf, v[2] / ((v[7] - v[2]) / rof)) if v[7] != v[2] else leastf
ok(heat < P_MAX, f"hottest resistor {heat * 1e3:.0f} mW of {P_MAX * 1e3:.0f} mW, also with a mono plug or a short on AUDIO")
ok(least3 > 16, f"3DS never sees less than {least3:.1f} ohm (headphones: 16 to 32), even with AUDIO shorted")
ok(leastf > 16, f"FM-1 never sees less than {leastf:.1f} ohm per side, even with AUDIO shorted")
a = run(1, 0, 0, 32, infm=False); ok(abs(a[4] - a[5]) < 1e-6, "3DS music is equally loud in both ears"); a = run(1, 0, 0, 1e4, infm=False, ring_short=True)
ok(a[4] > .3, f"mono plug in AUDIO: the 3DS still plays at {DB(a[4]):.1f} dB instead of being shorted")
print("RESULT " + ("all checks passed" if not bad else f"{bad} FAILED")); sys.exit(bad != 0)
