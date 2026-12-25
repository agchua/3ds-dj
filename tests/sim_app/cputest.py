"""Writes and assembles the interpreter tests. Expected values come from hand-written constants and from a separate
model in this file (exact integers and fractions), not from cpu.c.  Usage: cputest.py <arm-gcc> <output folder>"""
import random, struct, subprocess, sys, os
from fractions import Fraction as Q
from math import isqrt
gcc, out = sys.argv[1], sys.argv[2]; here = os.path.dirname(os.path.abspath(__file__)); random.seed(3); M = 0xFFFFFFFF
asm, exp, names = [], [], []
def s32(v): v &= M; return v - (1 << 32) if v >> 31 else v
def sx(v, n): v &= (1 << n) - 1; return v - (1 << n) if v >> (n - 1) else v
lab = [0]
def T(name, ins, code, outs, thumb=False):
    """ins: {reg: value}; outs: [(reg or 'flags' or 'ge', expected)]"""
    if thumb: lab[0] += 1; asm.extend([' mov r7, #0', ' msr CPSR_f, r7', f' ldr r7, =tt{lab[0]}+1', ' bx r7', '.pool', '.thumb', '.thumb_func', f'tt{lab[0]}:'])
    for r, v in ins.items():
        if r == 'flags': asm.append(f' ldr r6, ={v & M:#x}\n msr CPSR_fs, r6' if not thumb else f' @flags')
        elif r[0] == 's': asm.append(f' ldr r6, ={v & M:#x}\n vmov {r}, r6')
        elif r[0] == 'd': asm.append(f' ldr r6, ={v & M:#x}\n ldr r7, ={v >> 32:#x}\n vmov {r}, r6, r7')
        else: asm.append(f' ldr {r}, ={v & M:#x}')
    asm.extend(' ' + l if not l.endswith(':') else l for l in code)
    if thumb: asm.extend([' .align 2', ' bx pc', ' nop', '.arm'])
    if any(o in ('flags', 'ge') for o, _ in outs): asm.append(' mrs r6, CPSR')
    for o, v in outs:
        if o == 'flags': asm.append(' and r7, r6, #0xF8000000\n str r7, [r11], #4')
        elif o == 'ge': asm.append(' and r7, r6, #0x000F0000\n str r7, [r11], #4')
        elif o[0] == 's': asm.append(f' vmov r7, {o}\n str r7, [r11], #4')
        elif o[0] == 'd': asm.append(f' vmov r6, r7, {o}\n str r6, [r11], #4\n str r7, [r11], #4'); exp.append(v & M); names.append(name + ' ' + o + ' low'); v >>= 32
        else: asm.append(f' str {o}, [r11], #4')
        exp.append(v & M); names.append(name + ' ' + o)
    asm.append(f' b pl{len(names)}\n.pool\npl{len(names)}:')
CORN = [0, 1, 2, 0x7FFFFFFF, 0x80000000, 0x80000001, M, M - 1, 0xFFFF, 0x8000, 0x7FFF8000, 0x80017FFF, 0x00FF80FF]
def rv(): return random.choice(CORN) if random.random() < .35 else random.getrandbits(32) >> random.choice([0, 0, 0, 8, 20])
NZCV = lambda n, z, c, v, q=0: (n << 31 | z << 30 | c << 29 | v << 28 | q << 27)
# --- data processing, all operand kinds
def shift(kind, x, n, c, byreg):
    if n == 0 and (byreg or kind == 'lsl'): return x, c
    if kind == 'rrx': return (c << 31 | x >> 1), x & 1
    big = x
    if kind == 'lsl': r = big << n; return r & M, r >> 32 & 1
    if kind == 'lsr': return big >> n, (big << 1 >> n) & 1
    if kind == 'asr': y = s32(x); return y >> n & M, (y << 1 >> n) & 1
    k = n & 31; r = (x >> k | x << (32 - k)) & M if k else x; return r, r >> 31
def alu(op, a, b, c, sc):
    def add(x, y, k): t = x + y + k; r = t & M; st = s32(x) + s32(y) + k; return r, t >> 32, int(st != s32(r))
    v = None
    if op in ('and', 'tst'): r = a & b
    elif op in ('eor', 'teq'): r = a ^ b
    elif op == 'orr': r = a | b
    elif op == 'bic': r = a & ~b & M
    elif op == 'mov': r = b
    elif op == 'mvn': r = ~b & M
    elif op in ('sub', 'cmp'): r, sc, v = add(a, ~b & M, 1)
    elif op == 'rsb': r, sc, v = add(b, ~a & M, 1)
    elif op in ('add', 'cmn'): r, sc, v = add(a, b, 0)
    elif op == 'adc': r, sc, v = add(a, b, c)
    elif op == 'sbc': r, sc, v = add(a, ~b & M, c)
    elif op == 'rsc': r, sc, v = add(b, ~a & M, c)
    return r, sc, v
OPS = 'and eor sub rsb add adc sbc rsc tst teq cmp cmn orr mov bic mvn'.split()
for op in OPS:
    for k in range(26):
        a, b, c, v = rv(), rv(), random.getrandbits(1), random.getrandbits(1); ty = random.choice(['imm', 'reg', 'shi', 'shr']); ins = {'r1': a, 'r2': b, 'flags': NZCV(0, 0, c, v)}; kind = random.choice(['lsl', 'lsr', 'asr', 'ror'])
        if ty == 'imm': rot = random.randrange(16) * 2; i8 = random.getrandbits(8); b2 = (i8 >> rot | i8 << (32 - rot)) & M; o2 = f'#{i8}, {rot}'; sc = b2 >> 31 if rot else c
        elif ty == 'reg': b2, sc, o2 = b, c, 'r2'
        elif ty == 'shi':
            if random.random() < .15: b2, sc = shift('rrx', b, 1, c, 0); o2 = 'r2, rrx'
            else: n = random.randint(1, 31) if kind in ('lsl', 'ror') else random.choice([32, random.randint(1, 31)]); b2, sc = shift(kind, b, n, c, 0); o2 = f'r2, {kind} #{n}'
        else: n = random.choice([0, 1, 31, 32, 33, 255, 256, 0x1F20, random.randrange(40)]); ins['r3'] = n; b2, sc = shift(kind, b, n & 255, c, 1); o2 = f'r2, {kind} r3'
        r, cf, vf = alu(op, a, b2, c, sc); vf = v if vf is None else vf; cmpo = op in ('tst', 'teq', 'cmp', 'cmn'); fl = NZCV(r >> 31, int(r == 0), cf, vf)
        code = f'{op} r1, {o2}' if cmpo else f'{op}s r0, {o2}' if op in ('mov', 'mvn') else f'{op}s r0, r1, {o2}'
        T(code, ins, [code], ([] if cmpo else [('r0', r)]) + [('flags', fl)])
        if k % 5 == 0 and not cmpo: T(code + ' (no S)', ins, [code.replace(op + 's', op, 1)], [('r0', r), ('flags', NZCV(0, 0, c, v))])
# --- condition codes against every flag combination
CC = dict(eq=lambda n, z, c, v: z, ne=lambda n, z, c, v: not z, cs=lambda n, z, c, v: c, cc=lambda n, z, c, v: not c, mi=lambda n, z, c, v: n, pl=lambda n, z, c, v: not n, vs=lambda n, z, c, v: v, vc=lambda n, z, c, v: not v, hi=lambda n, z, c, v: c and not z, ls=lambda n, z, c, v: not c or z, ge=lambda n, z, c, v: n == v, lt=lambda n, z, c, v: n != v, gt=lambda n, z, c, v: not z and n == v, le=lambda n, z, c, v: z or n != v)
for f in range(16):
    want = 0; code = ['mov r0, #0']
    for i, (cc, fn) in enumerate(CC.items()): code.append(f'orr{cc} r0, r0, #{1 << i:#x}'); want |= int(bool(fn(f >> 3, f >> 2 & 1, f >> 1 & 1, f & 1))) << i
    T(f'conditions with flags {f:X}', {'flags': f << 28}, code, [('r0', want)])
# --- multiplies
for k in range(14):
    a, b, c, d = rv(), rv(), rv(), rv(); I = {'r1': a, 'r2': b, 'r3': c, 'r4': d}; acc = d << 32 | c
    T('mul', I, ['mul r0, r1, r2'], [('r0', a * b)]); T('mla', I, ['mla r0, r1, r2, r3'], [('r0', a * b + c)]); r = a * b & M; T('muls', dict(I, flags=0x30000000), ['muls r0, r1, r2'], [('r0', r), ('flags', NZCV(r >> 31, int(r == 0), 1, 1))])
    for nm, v in (('umull', a * b), ('smull', s32(a) * s32(b)), ('umlal', a * b + acc), ('smlal', s32(a) * s32(b) + acc), ('umaal', a * b + c + d)): T(nm, I, [f'{nm} r3, r4, r1, r2'], [('r3', v), ('r4', v >> 32)])
    v = s32(a) * s32(b) + acc & (1 << 64) - 1; T('smlals', I | {'flags': 0}, ['smlals r3, r4, r1, r2'], [('flags', NZCV(v >> 63, int(v == 0), 0, 0))])
    H = lambda x, t: sx(x >> 16 if t == 't' else x, 16); Qf = lambda t: NZCV(0, 0, 0, 0, int(t != s32(t)))
    for x in 'bt':
        for y in 'bt':
            p = H(a, x) * H(b, y); T(f'smul{x}{y}', I, [f'smul{x}{y} r0, r1, r2'], [('r0', p)]); T(f'smla{x}{y}', I | {'flags': 0}, [f'smla{x}{y} r0, r1, r2, r3'], [('r0', p + s32(c)), ('flags', Qf(p + s32(c)))]); T(f'smlal{x}{y}', I, [f'smlal{x}{y} r3, r4, r1, r2'], [('r3', p + acc), ('r4', (p + acc) >> 32)])
        p = s32(a) * H(b, x) >> 16; T(f'smulw{x}', I, [f'smulw{x} r0, r1, r2'], [('r0', p)]); T(f'smlaw{x}', I | {'flags': 0}, [f'smlaw{x} r0, r1, r2, r3'], [('r0', p + s32(c)), ('flags', Qf(p + s32(c)))])
    for X in ('', 'x'):
        bb = (b >> 16 | b << 16) & M if X else b; p1, p2 = H(a, 'b') * H(bb, 'b'), H(a, 't') * H(bb, 't')
        for nm, p in (('ad', p1 + p2), ('sd', p1 - p2)):
            q = int(p != s32(p)); t = s32(p) + s32(c); T(f'smu{nm}{X}', I, [f'smu{nm}{X} r0, r1, r2'], [('r0', p)]); T(f'sml{nm}{X}', I | {'flags': 0}, [f'sml{nm}{X} r0, r1, r2, r3'], [('r0', t), ('flags', NZCV(0, 0, 0, 0, int(q or t != s32(t))))]); T(f'smlal{nm[0] if 0 else ""}{"d" if nm == "ad" else "s"}{X}'.replace('smlals', 'smlsld').replace('smlald', 'smlald'), I, [('smlald' if nm == 'ad' else 'smlsld') + X + ' r3, r4, r1, r2'], [('r3', p + acc), ('r4', (p + acc) >> 32)])
    for R, rr in (('', 0), ('r', 1 << 31)): T('smmul' + R, I, [f'smmul{R} r0, r1, r2'], [('r0', (s32(a) * s32(b) + rr) >> 32)]); T('smmla' + R, I, [f'smmla{R} r0, r1, r2, r3'], [('r0', ((s32(c) << 32) + s32(a) * s32(b) + rr) >> 32)]); T('smmls' + R, I, [f'smmls{R} r0, r1, r2, r3'], [('r0', ((s32(c) << 32) - s32(a) * s32(b) + rr) >> 32)])
    sad = sum(abs((a >> 8 * i & 255) - (b >> 8 * i & 255)) for i in range(4)); T('usad8', I, ['usad8 r0, r1, r2'], [('r0', sad)]); T('usada8', I, ['usada8 r0, r1, r2, r3'], [('r0', sad + c)])
# --- parallel, saturating, packing
def par(pre, op, a, b):
    un = pre[0] == 'u'; n = 8 if op.endswith('8') else 16; cnt = 32 // n; r = ge = 0; g = lambda v, i: (v >> n * i & (1 << n) - 1) if un else sx(v >> n * i, n)
    for i in range(cnt):
        j, sub = i, op.startswith('sub')
        if op == 'asx': j, sub = 1 - i, i == 0
        if op == 'sax': j, sub = 1 - i, i == 1
        v = g(a, i) - g(b, j) if sub else g(a, i) + g(b, j); flag = (v >= 0) if (sub or not un) else v >= 1 << n; ge |= (int(flag) * (3 if n == 16 else 1)) << (2 * i if n == 16 else i)
        if 'q' in pre: lo, hi = (0, (1 << n) - 1) if un else (-(1 << n - 1), (1 << n - 1) - 1); v = max(lo, min(hi, v))
        if 'h' in pre: v >>= 1
        r |= (v & (1 << n) - 1) << n * i
    return r, ge << 16
for pre in ('s', 'q', 'sh', 'u', 'uq', 'uh'):
    for op in ('add16', 'asx', 'sax', 'sub16', 'add8', 'sub8'):
        for k in range(5):
            a, b = rv(), rv(); r, ge = par(pre, op, a, b); T(pre + op, {'r1': a, 'r2': b}, [f'{pre}{op} r0, r1, r2'] , [('r0', r)] + ([('ge', ge)] if pre in 'su' else []))
for k in range(16):
    a, b, c = rv(), rv(), rv(); I = {'r1': a, 'r2': b, 'flags': 0}; sh = random.randint(1, 31); n = random.randint(1, 31)
    _, ge = par('u', 'sub8', a, b); ge >>= 16; T('usub8+sel', I | {'r3': c}, ['usub8 r0, r1, r2', 'sel r0, r3, r1'], [('r0', sum(((c if ge >> i & 1 else a) & 255 << 8 * i) for i in range(4)))])
    for nm, v in (('qadd', s32(a) + s32(b)), ('qsub', s32(a) - s32(b))): r = max(-2**31, min(2**31 - 1, v)); T(nm, I, [f'{nm} r0, r1, r2'], [('r0', r), ('flags', NZCV(0, 0, 0, 0, int(r != v)))])
    d2 = max(-2**31, min(2**31 - 1, 2 * s32(b)))
    for nm, v in (('qdadd', s32(a) + d2), ('qdsub', s32(a) - d2)): r = max(-2**31, min(2**31 - 1, v)); T(nm, I, [f'{nm} r0, r1, r2'], [('r0', r), ('flags', NZCV(0, 0, 0, 0, int(r != v or d2 != 2 * s32(b))))])
    for nm, lo, hi in (('ssat', -(1 << n - 1), (1 << n - 1) - 1), ('usat', 0, (1 << n) - 1)):
        for s, v in ((f'lsl #{sh}', s32(a << sh)), (f'asr #{sh}', s32(a) >> sh), ('asr #32', s32(a) >> 31)): r = max(lo, min(hi, v)); T(f'{nm} #{n} {s}', I, [f'{nm} r0, #{n}, r1, {s}'], [('r0', r), ('flags', NZCV(0, 0, 0, 0, int(r != v)))])
        m = n % 15 + 1; lo, hi = (-(1 << m - 1), (1 << m - 1) - 1) if nm == 'ssat' else (0, (1 << m) - 1); hv = [sx(a, 16), sx(a >> 16, 16)]; rr = [max(lo, min(hi, v)) for v in hv]; T(nm + '16', I, [f'{nm}16 r0, #{m}, r1'], [('r0', (rr[0] & 65535) | (rr[1] & 65535) << 16), ('flags', NZCV(0, 0, 0, 0, int(rr != hv)))])
    T('pkhbt', I, [f'pkhbt r0, r1, r2, lsl #{sh}'], [('r0', a & 65535 | (b << sh & 0xFFFF0000))]); T('pkhtb', I, [f'pkhtb r0, r1, r2, asr #{sh}'], [('r0', a & 0xFFFF0000 | (s32(b) >> sh & 65535))]); T('pkhtb32', I, ['pkhtb r0, r1, r2, asr #32'], [('r0', a & 0xFFFF0000 | (s32(b) >> 31 & 65535))])
    ro = random.choice([8, 16, 24]); w = (b >> ro | b << (32 - ro)) & M
    for nm, v in (('sxtb', sx(w, 8)), ('sxth', sx(w, 16)), ('uxtb', w & 255), ('uxth', w & 65535)): T(nm, I, [f'{nm} r0, r2, ror #{ro}'], [('r0', v)]); T(nm.replace('xt', 'xta'), I, [f'{nm.replace("xt", "xta")} r0, r1, r2, ror #{ro}'], [('r0', v + a)])
    for nm, f in (('sxt', lambda v: sx(v, 8)), ('uxt', lambda v: v & 255)): T(nm + 'b16', I, [f'{nm}b16 r0, r2, ror #{ro}'], [('r0', (f(w) & 65535) | (f(w >> 16) & 65535) << 16)]); T(nm + 'ab16', I, [f'{nm}ab16 r0, r1, r2, ror #{ro}'], [('r0', (f(w) + a & 65535) | (f(w >> 16) + (a >> 16) & 65535) << 16)])
    by = a.to_bytes(4, 'little'); T('rev', I, ['rev r0, r1', 'rev16 r3, r1', 'revsh r4, r1', 'clz r5, r1'], [('r0', int.from_bytes(by, 'big')), ('r3', by[1] | by[0] << 8 | by[3] << 16 | by[2] << 24), ('r4', sx(by[1] | by[0] << 8, 16)), ('r5', 32 - a.bit_length())])
# --- memory: hand-made expectations. scratch at 0x08100100 holds bytes 00 11 22 .. FF 80..8F
S = 0x08100100; pre = ['bl fill']; b16 = [i * 17 for i in range(16)] + [0x80 + i for i in range(16)]
def W(o, n=4): return int.from_bytes(bytes(b16[o:o + n]), 'little')
B = {'r1': S}
T('ldr forms', B, pre + ['ldr r0, [r1, #4]', 'ldr r2, [r1, #8]!', 'ldr r3, [r1], #-4', 'ldr r4, [r1, #-4]', 'sub r1, r1, #0x08100000'], [('r0', W(4)), ('r2', W(8)), ('r3', W(8)), ('r4', W(0)), ('r1', 0x104)])
T('ldr register offsets', B | {'r5': 2}, pre + ['ldr r0, [r1, r5, lsl #2]', 'ldr r2, [r1, r5, lsl #1]!', 'ldr r3, [r1, -r5, asr #1]', 'ldrb r4, [r1], r5', 'sub r1, r1, #0x08100000'], [('r0', W(8)), ('r2', W(4)), ('r3', W(3)), ('r4', W(4, 1)), ('r1', 0x106)])
T('unaligned word and half', B, pre + ['ldr r0, [r1, #1]', 'ldrh r2, [r1, #3]', 'ldrsh r3, [r1, #13]', 'str r0, [r1, #6]', 'ldr r4, [r1, #4]', 'ldr r5, [r1, #8]'], [('r0', W(1)), ('r2', W(3, 2)), ('r3', sx(W(13, 2), 16)), ('r4', W(4, 2) | (W(1) & 65535) << 16), ('r5', W(1) >> 16 | W(10, 2) << 16)])
T('bytes and halves', B, pre + ['ldrsb r0, [r1, #15]', 'ldrsh r2, [r1, #14]', 'ldrb r3, [r1, #15]', 'ldrh r4, [r1, #14]', 'strb r0, [r1, #1]', 'strh r3, [r1, #2]', 'ldr r5, [r1]'], [('r0', M), ('r2', sx(0xFFEE, 16)), ('r3', 255), ('r4', 0xFFEE), ('r5', 0x00FFFF00)])
T('halfword index', B | {'r5': 6}, pre + ['ldrh r0, [r1, r5]', 'ldrsb r2, [r1, r5]!', 'ldrsh r3, [r1], #-2', 'ldrh r4, [r1, #-4]!', 'sub r1, r1, #0x08100000'], [('r0', W(6, 2)), ('r2', W(6, 1)), ('r3', sx(W(6, 2), 16)), ('r4', W(0, 2)), ('r1', 0x100)])
T('ldrd strd', B, pre + ['ldrd r2, r3, [r1, #8]', 'strd r2, r3, [r1], #8', 'ldrd r4, r5, [r1, #-8]', 'sub r1, r1, #0x08100000'], [('r2', W(8)), ('r3', W(12)), ('r4', W(8)), ('r5', W(12)), ('r1', 0x108)])
for m, first, end in (('ia', 0, 12), ('ib', 4, 12), ('da', -8, -12), ('db', -12, -12)): T('ldm' + m, B, pre + ['add r1, r1, #16', f'ldm{m} r1!, {{r2, r3, r5}}', 'sub r1, r1, #0x08100000'], [('r2', W(16 + first)), ('r3', W(20 + first)), ('r5', W(24 + first)), ('r1', 0x110 + end)]); T('stm' + m, B | {'r2': 0xA1, 'r3': 0xA2, 'r5': 0xA3}, pre + ['add r1, r1, #16', f'stm{m} r1!, {{r2, r3, r5}}', 'ldr r1, =0x08100110', f'ldr r2, [r1, #{first}]', f'ldr r3, [r1, #{first + 4}]', f'ldr r5, [r1, #{first + 8}]'], [('r2', 0xA1), ('r3', 0xA2), ('r5', 0xA3)])
T('stm base first in list', B | {'r2': 7}, ['stmia r1!, {r1, r2}', 'ldr r0, =0x08100100', 'ldr r3, [r0]', 'sub r1, r1, r0'], [('r3', S), ('r1', 8)])
T('push pop pc', {'r4': 5}, ['adr lr, 1f', 'push {r4, lr}', 'mov r4, #0', 'pop {r4, pc}', '1:', 'add r4, r4, #1', 'ldr r0, =0x08100000', 'sub r0, sp, r0'], [('r4', 6), ('r0', 0)])
T('swp', B | {'r2': 0x1234}, pre + ['swp r0, r2, [r1]', 'swpb r3, r2, [r1]', 'ldr r4, [r1]'], [('r0', W(0)), ('r3', 0x34), ('r4', 0x1234)])
T('exclusive', B | {'r2': 0x55}, pre + ['ldrex r0, [r1]', 'strex r3, r2, [r1]', 'strex r4, r0, [r1]', 'ldr r5, [r1]'], [('r0', W(0)), ('r3', 0), ('r4', 1), ('r5', 0x55)])
T('exclusive cleared', B | {'r2': 0x55}, pre + ['ldrex r0, [r1]', 'clrex', 'strex r3, r2, [r1]', 'ldr r5, [r1]'], [('r3', 1), ('r5', W(0))])
T('exclusive b h d', B | {'r2': 0x8877, 'r3': 0x6655}, pre + ['ldrexb r0, [r1]', 'strexb r4, r2, [r1]', 'add r5, r1, #2', 'ldrexh r0, [r5]', 'strexh r6, r2, [r5]', 'add r4, r4, r6', 'ldr r0, [r1]', 'add r5, r1, #8', 'ldrexd r8, r9, [r5]', 'strexd r6, r2, r3, [r5]', 'add r4, r4, r6', 'ldrd r2, r3, [r5]'], [('r4', 0), ('r0', 0x88771177), ('r8', W(8)), ('r9', W(12)), ('r2', 0x8877), ('r3', 0x6655)])
T('pc relative', {}, ['adr r0, 1f', 'mov r2, pc', 'sub r0, r0, r2', 'ldr r3, 1f', 'b 2f', '1: .word 0x13579BDF', '2:', 'mov r1, #0', 'add pc, pc, r1', 'mov r1, #9', 'add r1, r1, #1', 'add r1, r1, #1'], [('r0', 8), ('r3', 0x13579BDF), ('r1', 2)])
T('jump table', {'r0': 2}, ['cmp r0, #3', 'ldrlo pc, [pc, r0, lsl #2]', 'b 9f', '.word 9f, 9f, 1f, 9f', '1:', 'mov r0, #77', '9:'], [('r0', 77)])
T('blx register and thumb return', {'r0': 5}, ['ldr r2, =thumbfn+1', 'blx r2', 'bl armfn', 'blx thumbfn'], [('r0', ((5 * 3 + 1) + 100) * 3 + 1)])
T('thread register', {}, ['mrc p15, 0, r0, c13, c0, 3'], [('r0', 0x08180000)])
T('msr flags', {'r1': 0xF80F0000}, ['msr CPSR_fs, r1', 'mov r0, #0'], [('flags', 0xF8000000), ('ge', 0xF0000)])
# --- Thumb: model shared with the ARM operations above (alu, shift)
for op, tn in (('and', 'ands'), ('eor', 'eors'), ('adc', 'adcs'), ('sbc', 'sbcs'), ('orr', 'orrs'), ('bic', 'bics'), ('mvn', 'mvns'), ('sub', 'subs'), ('add', 'adds'), ('cmp', 'cmp'), ('cmn', 'cmn'), ('tst', 'tst')):
    for k in range(5):
        a, b, c = rv(), rv(), random.getrandbits(1); r, cf, vf = alu(op, a, b, c, c); setc = ['movs r3, #1', 'lsrs r3, r3, #1'] if c else ['movs r3, #1', 'lsls r3, r3, #1'] # carry = c; V stays as before, so it is not compared for logic
        three = op in ('sub', 'add'); code = [f'{tn} r0, r1, r2'] if three else [f'{tn} r1, r2', 'mov r0, r1']; code = setc + code
        fl = NZCV(r >> 31, int(r == 0), cf, vf or 0); T('thumb ' + op, {'r1': a, 'r2': b, 'r5': 0}, ['movs r5, #0', 'adds r5, r5, #0'] + code, [('r0', a if op in ('cmp', 'cmn', 'tst') else r), ('flags', fl)], True)
for kind in ('lsl', 'lsr', 'asr', 'ror'):
    for n in (0, 1, 31, 32, 33, 200): a = rv(); r, c = shift(kind, a, n, 1, 1); T(f'thumb {kind} by {n}', {'r1': a, 'r2': n}, ['movs r3, #1', 'lsrs r3, r3, #1', f'{kind}s r1, r2'], [('r1', r)], True)
    if kind != 'ror':
        for n in (1, 7, 31, 32)[:3 if kind == 'lsl' else 4]: a = rv(); r, c = shift(kind, a, n, 0, 0); T(f'thumb {kind} #{n}', {'r1': a}, [f'{kind}s r0, r1, #{n}', 'sbcs r3, r3'], [('r0', r), ('r3', c - 1)], True)
T('thumb immediates', {'r1': 10}, ['movs r0, #200', 'adds r0, #100', 'subs r0, #1', 'adds r2, r1, #7', 'subs r3, r1, #3', 'rsbs r4, r1, #0', 'muls r1, r0'], [('r0', 299), ('r2', 17), ('r3', 7), ('r4', -10), ('r1', 2990)], True)
T('thumb memory', {'r1': S, 'r2': 0x89ABCDEF}, ['str r2, [r1, #4]', 'strh r2, [r1, #8]', 'strb r2, [r1, #11]', 'movs r3, #4', 'ldr r0, [r1, r3]', 'movs r3, #8', 'ldrsh r4, [r1, r3]', 'ldrh r5, [r1, #8]', 'movs r3, #11', 'ldrsb r3, [r1, r3]', 'ldrb r1, [r1, #11]'], [('r0', 0x89ABCDEF), ('r4', sx(0xCDEF, 16)), ('r5', 0xCDEF), ('r3', sx(0xEF, 8)), ('r1', 0xEF)], True)
T('thumb stack', {'r1': 3, 'r2': 4}, ['sub sp, #16', 'str r1, [sp, #8]', 'add r3, sp, #8', 'ldr r4, [r3]', 'push {r1, r2}', 'pop {r0, r5}', 'add sp, #16', 'stmia r3!, {r1, r2}', 'subs r3, #8', 'ldmia r3!, {r1}', 'mov r8, r5', 'add r8, r4', 'mov r2, r8'], [('r4', 3), ('r0', 3), ('r5', 4), ('r1', 3), ('r2', 7)], True)
T('thumb calls and branches', {'r0': 2}, ['bl thumbfn', 'blx armfn', 'cmp r0, #107', 'beq 1f', 'movs r0, #0', '1:', 'b 2f', 'movs r0, #1', '2:', 'sxtb r1, r0', 'uxth r2, r0', 'rev r3, r0', 'ldr r4, =0xCAFE1234', 'adr r5, 3f', 'ldr r5, [r5]', 'b 4f', '.align 2', '3: .word 0x5150', '4:', 'nop'], [('r0', 107), ('r1', 107), ('r2', 107), ('r3', 107 << 24), ('r4', 0xCAFE1234), ('r5', 0x5150)], True)
# --- VFP single, exact model with rounding mode and flush to zero
def tof(v, mode=0):
    """exact value -> float32 bits; mode 0 nearest, 1 up, 2 down, 3 to zero; tiny results become 0"""
    if v == 0: return 0
    sg, a = int(v < 0), abs(v); e = a.numerator.bit_length() - a.denominator.bit_length()
    if Q(2) ** e > a: e -= 1
    if e < -126: return sg << 31
    q = a / Q(2) ** (e - 23); n = q.numerator // q.denominator; fr = q - n; up = {0: fr > Q(1, 2) or (fr == Q(1, 2) and n & 1), 1: fr > 0 and not sg, 2: fr > 0 and sg, 3: False}[mode]; n += int(bool(up))
    if n == 1 << 24: n >>= 1; e += 1
    if e > 127: return sg << 31 | (0x7F800000 if mode == 0 or (mode == 1 and not sg) or (mode == 2 and sg) else 0x7F7FFFFF)
    return sg << 31 | e + 127 << 23 | n & 0x7FFFFF
def fr(b): return Q(*struct.unpack('<f', struct.pack('<I', b))[0].as_integer_ratio())
def rf(): return random.getrandbits(1) << 31 | random.randint(100, 150) << 23 | random.getrandbits(23)
NAN = 0x7FC00000; INF = 0x7F800000
def mode(m): return [f'ldr r6, ={0x03000000 | m << 22:#x}', 'vmsr FPSCR, r6']
rest = mode(0)
for m in range(4):
    for k in range(12):
        a, b, d = rf(), rf(), rf(); A, B2, D = fr(a), fr(b), fr(d); I = {'s1': a, 's2': b, 's0': d}
        for nm, v in (('vadd', A + B2), ('vsub', A - B2), ('vmul', A * B2), ('vnmul', None), ('vdiv', A / B2)):
            e = tof(A * B2, m) ^ 1 << 31 if v is None else tof(v, m); T(f'{nm}.f32 mode {m}', I, mode(m) + [f'{nm}.f32 s0, s1, s2'] + rest, [('s0', e)])
        p = fr(tof(A * B2, m)) ; q = -p
        for nm, v in (('vmla', D + p), ('vmls', D - p), ('vnmls', -D + p), ('vnmla', -D - p)): T(f'{nm}.f32 mode {m}', I, mode(m) + [f'{nm}.f32 s0, s1, s2'] + rest, [('s0', tof(v, m))])
        x = abs(A); n = x * Q(4) ** 60; r = isqrt(n.numerator // n.denominator) if n.denominator == 1 else None
        if r is not None: rq = Q(r, 2 ** 60); T(f'vsqrt.f32 mode {m}', I | {'s1': a & 0x7FFFFFFF}, mode(m) + ['vsqrt.f32 s0, s1'] + rest, [('s0', tof(rq if r * r == n else rq + Q(1, 2 ** 70), m))])
        iv = random.getrandbits(32); T(f'vcvt int to float mode {m}', {'s1': iv}, mode(m) + ['vcvt.f32.s32 s0, s1', 'vcvt.f32.u32 s2, s1'] + rest, [('s0', tof(Q(s32(iv)), m)), ('s2', tof(Q(iv), m))])
def clampi(v, lo, hi): return max(lo, min(hi, v))
for k in range(60):
    a = random.choice([rf(), tof(Q(random.randint(-10, 10), 2)), 0xCF000000, 0x4F000000, 0x4F800000, 0x4EFFFFFF, 0xBF000000, 0xBF7FFFFF, 0xC0200000]); A = fr(a); t = abs(A).numerator // abs(A).denominator * (1 if A >= 0 else -1); n = round(A) # half to even
    T('vcvt to int', {'s1': a}, ['vcvt.s32.f32 s0, s1', 'vcvt.u32.f32 s2, s1', 'vcvtr.s32.f32 s3, s1', 'vcvtr.u32.f32 s4, s1'], [('s0', clampi(t, -2**31, 2**31 - 1)), ('s2', clampi(t, 0, M)), ('s3', clampi(n, -2**31, 2**31 - 1)), ('s4', clampi(n, 0, M))])
T('special values', {'s0': 0, 's1': INF, 's2': 0xFF800000, 's3': 0x7FC12345, 's4': 0x3F800000}, ['vadd.f32 s5, s1, s2', 'vmul.f32 s6, s0, s1', 'vadd.f32 s7, s3, s4', 'vdiv.f32 s8, s4, s0', 'vdiv.f32 s9, s0, s0', 'vneg.f32 s10, s4', 'vsqrt.f32 s11, s10', 'vabs.f32 s12, s2', 'vcvt.s32.f32 s13, s3', 'vcvt.s32.f32 s14, s2', 'vcvt.u32.f32 s15, s1'], [('s5', NAN), ('s6', NAN), ('s7', NAN), ('s8', INF), ('s9', NAN), ('s10', 0xBF800000), ('s11', NAN), ('s12', INF), ('s13', 0), ('s14', 1 << 31), ('s15', M)])
T('flush to zero', {'s0': 0x00400000, 's1': 0x3F800000, 's2': 0x00800000, 's3': 0x3F000000}, ['vadd.f32 s4, s0, s0', 'vmul.f32 s5, s2, s3', 'vmov.f32 s6, s0'], [('s4', 0), ('s5', 0), ('s6', 0x00400000)])
for nm, a, b, f in (('less', 0x3F800000, 0x40000000, 8), ('equal', 0x3F800000, 0x3F800000, 6), ('greater', 0x40000000, 0x3F800000, 2), ('nan', NAN, 0, 3), ('zeros', 0x80000000, 0, 6)): T('vcmp ' + nm, {'s0': a, 's1': b}, ['vcmp.f32 s0, s1', 'vmrs APSR_nzcv, FPSCR'], [('flags', f << 28)]); T('vcmpe zero ' + nm, {'s0': a}, ['vcmpe.f32 s0, #0', 'vmrs APSR_nzcv, FPSCR'], [('flags', (3 if a == NAN else 6 if a << 1 & M == 0 else 2) << 28)])
db = lambda f: struct.unpack('<Q', struct.pack('<d', f))[0]
for k in range(25):
    a, b, d = (random.uniform(-1, 1) * 2.0 ** random.randint(-30, 30) for _ in range(3)); I = {'d1': db(a), 'd2': db(b), 'd0': db(d)}; p = a * b; f32 = tof(Q(a)); fv = struct.unpack('<f', struct.pack('<I', f32))[0]
    for nm, v in (('vadd', a + b), ('vsub', a - b), ('vmul', p), ('vnmul', -p), ('vdiv', a / b), ('vmla', d + p), ('vmls', d - p), ('vnmls', -d + p), ('vnmla', -d - p)): T(nm + '.f64', I, [f'{nm}.f64 d0, d1, d2'], [('d0', db(v))])
    T('f64 single operand', I, ['vabs.f64 d3, d1', 'vneg.f64 d4, d1', 'vsqrt.f64 d5, d3', 'vcvt.f32.f64 s12, d1', 'vcvt.f64.f32 d7, s12'], [('d3', db(abs(a))), ('d4', db(-a)), ('d5', db(abs(a) ** .5) if False else db(__import__('math').sqrt(abs(a)))), ('s12', f32), ('d7', db(fv))])
    iv = random.getrandbits(32); T('f64 and integers', I | {'s8': iv}, ['vcvt.f64.s32 d5, s8', 'vcvt.f64.u32 d6, s8', 'vcvt.s32.f64 s0, d1', 'vcvt.u32.f64 s1, d2', 'vcmp.f64 d1, d2', 'vmrs APSR_nzcv, FPSCR'], [('flags', (8 if a < b else 2) << 28), ('d5', db(float(s32(iv)))), ('d6', db(float(iv))), ('s0', clampi(int(a), -2**31, 2**31 - 1)), ('s1', clampi(int(b), 0, M))])
T('vfp load and store', B, pre + ['vldr s0, [r1, #4]', 'vldr d1, [r1, #8]', 'add r2, r1, #64', 'vstmia r2!, {s0-s3}', 'vldmdb r2!, {d4-d5}', 'vpush {d4}', 'vpop {d6}', 'vstr d1, [r2, #32]', 'ldr r3, [r2, #36]', 'sub r2, r2, r1', 'vmov r4, r5, d1', 'vmov s20, s21, r4, r5', 'vmov r8, r9, s20, s21'], [('s0', W(4)), ('d1', W(8, 8)), ('s8', W(4)), ('d6', W(4) | 0 << 32) if False else ('s12', W(4)), ('r3', W(12)), ('r2', 64), ('r4', W(8)), ('r9', W(12))])
T('fldmx', B, pre + ['.inst 0xECB10B05', 'sub r1, r1, #0x08100000'], [('d0', W(0, 8)), ('d1', W(8, 8)), ('r1', 0x114)])
T('conditional vfp', {'s0': 0x3F800000, 's1': 0x40000000, 'flags': 0x40000000}, ['vaddeq.f32 s2, s0, s1', 'vaddne.f32 s0, s0, s1', 'mov r0, #0'], [('s2', 0x40400000), ('s0', 0x3F800000)])
# --- compiled C, ARM and Thumb
cx = open(os.path.join(out, 'cross.bin'), 'rb').read(); n0 = len(exp)
for v in ('cross_arm', 'cross_thumb'):
    asm.append(f' mov r0, r11\n add r11, r11, #32\n bl {v}'); exp.extend(struct.unpack('<8I', cx)); names.extend(f'{v} part {i}' for i in range(8))
head = '''.syntax unified
.cpu arm1136jf-s
.arch armv6k
.fpu vfpv2
.text
.global _start
.arm
_start: ldr r11, =0x08000000
 mov r10, r11
'''
tail = ''' svc 0x03
.pool
fill: push {r0, r1, r2, r3}
 ldr r1, =0x08100100
 mov r0, #0
 mov r2, #0
1: strb r2, [r1, r0]
 add r2, r2, #17
 add r0, r0, #1
 cmp r0, #16
 blo 1b
 mov r2, #0x80
2: strb r2, [r1, r0]
 add r2, r2, #1
 add r0, r0, #1
 cmp r0, #32
 blo 2b
 pop {r0, r1, r2, r3}
 bx lr
.pool
armfn: add r0, r0, #100
 bx lr
.thumb
.thumb_func
.type thumbfn, %function
thumbfn: lsls r1, r0, #1
 adds r0, r0, r1
 adds r0, r0, #1
 bx lr
.arm
'''
os.makedirs(out, exist_ok=True); p = lambda n: os.path.join(out, n); body = '\n'.join(asm); open(p('cputest.S'), 'w').write(head + body + '\n' + tail.replace('armfn:', '.type armfn, %function\narmfn:'))
open(p('expected.bin'), 'wb').write(struct.pack(f'<{len(exp)}I', *[e & M for e in exp])); open(p('names.txt'), 'w', newline='\n').write('\n'.join(names) + '\n')
f = ['-O2', '-march=armv6k', '-mfloat-abi=hard', '-mfpu=vfp', '-ffp-contract=off', '-ffreestanding', '-fno-builtin', '-nostdlib', '-w']
run = lambda *a: subprocess.run([gcc, *a], check=True)
run(*f, '-marm', '-DFN=cross_arm', '-c', os.path.join(here, 'cross.c'), '-o', p('ca.o')); run(*f[:3], '-mfloat-abi=softfp' if 0 else '-mfloat-abi=soft', *f[4:], '-mthumb', '-DFN=cross_thumb', '-c', os.path.join(here, 'cross.c'), '-o', p('ct.o'))
open(p('t.ld'), 'w').write('ENTRY(_start) SECTIONS { . = 0x100000; .text : { *(.text*) *(.rodata*) *(.glue*) } .ARM.exidx : { *(.ARM.exidx*) } . = 0x08110000; .data (NOLOAD) : { *(.data*) *(.bss*) } }')
run('-Wa,-W', '-c', p('cputest.S'), '-o', p('cputest.o')); run('-nostdlib', '-march=armv6k', '-T', p('t.ld'), '-Wl,--no-warn-mismatch', p('cputest.o'), p('ca.o'), p('ct.o'), '-lgcc', '-o', p('cputest.elf')); subprocess.run([gcc.replace('gcc.exe', 'objcopy.exe'), '-O', 'binary', '-j', '.text', p('cputest.elf'), p('cputest.bin')], check=True)
print(len(exp), 'expected values')
