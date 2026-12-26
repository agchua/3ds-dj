"""python tools/cc.py --run python tests/sim_bare/run.py [names ...]   Runs out/dj3.firm in the simulated console (build/simbare.exe, see sim.c for how to build it) and checks what is left on the SD card.
Without names: every scenario below. Results go to build/simbare/<name>/: pictures, sound.wav, log.txt. The card is a used-looking 32 GB SDHC card, FAT32 with 32 KiB clusters, holding test songs only."""
import sys, struct, pathlib, subprocess, math, array, time
R = pathlib.Path(__file__).resolve().parent.parent.parent; O = R / 'build/simbare'; O.mkdir(parents=True, exist_ok=True); EXE = R / 'build/simbare.exe'

# ---------------------------------------------------------------- card
def tone(sec, rate=32728):
    a = array.array('h'); w = 2 * math.pi / rate
    for i in range(int(sec * rate)):
        b = (i / rate * 2) % 1; k = 14000 * math.exp(-b * 14) * math.sin(300 * (1 - math.exp(-b * 9)) / 9 * 2); v = int(k + 3500 * math.sin(i * w * 220) + 2000 * math.sin(i * w * 330)); a += array.array('h', (v, v))
    d = a.tobytes(); return struct.pack('<4sI4s4sIHHIIHH4sI', b'RIFF', 36 + len(d), b'WAVE', b'fmt ', 16, 1, 2, rate, rate * 4, 4, 16, b'data', len(d)) + d
def songs():
    d = R / 'build/sd/music'; f = {p.name: p.read_bytes() for p in sorted(d.glob('*.*'))} if d.exists() else {}
    return f or {'Tone.wav': tone(20)}
class Card:
    """A FAT32 (or FAT16) volume as a dictionary sector -> 512 bytes. Sectors that are never mentioned hold rubbish in the simulator."""
    def __init__(c, sectors, start, spc, fat16=False):
        c.d = {}; c.n = sectors; c.start = start; c.spc = spc; c.f16 = fat16; c.res = 1 if fat16 else 32; e = 2 if fat16 else 4; c.rootn = 512 if fat16 else 0; k = (sectors - start) // spc; c.fs = (k * e + 511) // 512 + 1
        if not fat16: c.res += (-(start + c.res + 2 * c.fs)) % 8192                                                    # data area on a 4 MiB boundary, as the SD formatter does
        c.fat0 = start + c.res; c.root = c.fat0 + 2 * c.fs; c.data = c.root + c.rootn // 16; c.clus = (sectors - c.data) // spc; c.fat = [0x0FFFFFF8, 0x0FFFFFFF] if not fat16 else [0xFFF8, 0xFFFF]
        c.zero = [(c.fat0, 2 * c.fs)]; c.tree = {}
    def alloc(c, n):
        a = len(c.fat); c.fat += list(range(a + 1, a + n)) + [0xFFFF if c.f16 else 0x0FFFFFFF]; return a
    def put(c, s, b):
        for i in range(0, len(b), 512): c.d[s + i // 512] = bytes(b[i:i + 512]).ljust(512, b'\0')
    def at(c, k): return c.data + (k - 2) * c.spc
    def blob(c, b):
        if not b: return 0
        k = c.alloc((len(b) + c.spc * 512 - 1) // (c.spc * 512)); c.put(c.at(k), b); return k
    def ent(c, name, attr, k, size, used):
        base, _, ext = name.upper().rpartition('.') if '.' in name else (name.upper(), '', ''); clean = lambda s: ''.join(x for x in s if x.isascii() and x.isalnum()); i = 1
        while True:
            t = f'~{i}'; s = (clean(base)[:8 - len(t)] + t).ljust(8).encode() + clean(ext)[:3].ljust(3).encode()
            if s not in used: break
            i += 1
        used.add(s); sm = 0
        for x in s: sm = ((sm & 1) << 7) + (sm >> 1) + x & 255
        u = name.encode('utf-16le'); u += b'\0\0' if len(u) % 26 else b''; n = (len(u) + 25) // 26; u = u.ljust(n * 26, b'\xff'); o = b''
        for p in range(n, 0, -1): w = u[p * 26 - 26:p * 26]; o += bytes([p | (0x40 if p == n else 0)]) + w[:10] + bytes([15, 0, sm]) + w[10:22] + b'\0\0' + w[22:]
        return o + s + bytes([attr, 0, 0]) + struct.pack('<HHHHHHHI', 0x5000, 0x5A21, 0x5A21, k >> 16, 0x5000, 0x5A21, k & 0xFFFF, size)
    def folder(c, tree, parent, root=False):
        used = set(); k = 0 if root and c.f16 else c.alloc(1); b = b'' if not root else b'DJ CARD    ' + bytes([8]) + bytes(20)
        if not root: b = b''.join(n.ljust(11).encode() + bytes([16]) + bytes(8) + struct.pack('<HHHHI', x >> 16, 0x5000, 0x5A21, x & 0xFFFF, 0) for n, x in (('.', k), ('..', parent)))
        for n, x in tree.items():
            if isinstance(x, dict): b += c.ent(n, 16, c.folder(x, 0 if root else k), 0, used)
            else: b += c.ent(n, 32, c.blob(x), len(x), used)
        room = c.rootn * 32 if root and c.f16 else c.spc * 512; assert len(b) <= room; c.put(c.root if root and c.f16 else c.at(k), b.ljust(room, b'\0')); return k
    def finish(c, tree):
        c.tree = tree
        rk = c.folder(tree, 0, True)
        f = array.array('H' if c.f16 else 'I', c.fat).tobytes(); c.put(c.fat0, f); c.put(c.fat0 + c.fs, f); tot = c.n - c.start; b = bytearray(512); b[:11] = b'\xEB\x58\x90MSDOS5.0'
        struct.pack_into('<HBHBHHBHHHII', b, 11, 512, c.spc, c.res, 2, c.rootn, 0, 0xF8, c.fs if c.f16 else 0, 63, 255, c.start, tot); b[510:] = b'\x55\xAA'
        if not c.f16:
            struct.pack_into('<IHHIHH', b, 36, c.fs, 0, 0, rk, 1, 6); b[82:90] = b'FAT32   '; i = bytearray(512); struct.pack_into('<I', i, 0, 0x41615252); struct.pack_into('<III', i, 484, 0x61417272, c.clus - len(c.fat) + 2, len(c.fat)); struct.pack_into('<I', i, 508, 0xAA550000)
            for z in (0, 6): c.put(c.start + z, b); c.put(c.start + 1 + z, i)
        else: b[54:62] = b'FAT16   '; c.put(c.start, b)
        m = bytearray(512); m[450] = 6 if c.f16 else 0x0C; struct.pack_into('<II', m, 454, c.start, tot); m[510:] = b'\x55\xAA'; c.put(0, m); c.rk = rk; return c
    def save(c, path):
        runs = [(s, n, 0, None) for s, n in c.zero]; ks = sorted(c.d); i = 0
        while i < len(ks):
            j = i
            while j + 1 < len(ks) and ks[j + 1] == ks[j] + 1: j += 1
            runs.append((ks[i], j - i + 1, 1, b''.join(c.d[k] for k in ks[i:j + 1]))); i = j + 1
        with open(path, 'wb') as f:
            f.write(b'SIMCARD1' + struct.pack('<II', c.n, len(runs)))
            for s, n, k, b in runs: f.write(struct.pack('<III', s, n, k)); f.write(b or b'')
        return path
def tree(folder=True):
    return {'Nintendo 3DS': {'Private': {'phtcache.bin': b'\x11' * 5000}}, 'luma': {'payloads': {'dj3.firm': (R / 'out/dj3.firm').read_bytes()}, 'config.ini': b'x' * 900}, 'boot.firm': b'\x22' * 200000,
            'music': {**songs(), 'A longer title, with commas & \u00e4\u00f6\u00fc.txt': b'no music'}, '3ds': {'other app': {'save.dat': b'\x33' * 7000}, 'boot.3dsx': b'\x44' * 30000, **({'dj3': {'ui old.txt': b'keep me' * 99}} if folder else {})}}

# ---------------------------------------------------------------- what is on the card afterwards
def read_tree(c, d, rubbish=bytes(512)):
    get = lambda s: d.get(s) if s in d else (bytes(512) if c.fat0 <= s < c.root else None); err = []; owner = {}
    fat = array.array('H' if c.f16 else 'I', b''.join(get(c.fat0 + i) for i in range(c.fs))); f2 = array.array('H' if c.f16 else 'I', b''.join(get(c.fat0 + c.fs + i) for i in range(c.fs)))
    if fat != f2: err.append(f'the two FATs differ in {sum(1 for a, b in zip(fat, f2) if a != b)} entries')
    end = 0xFFF8 if c.f16 else 0x0FFFFFF8
    def chain(k, who):
        o = []
        while k < end:
            if k < 2 or k >= c.clus + 2: err.append(f'{who}: cluster {k:X} out of range'); break
            if k in owner: err.append(f'{who}: cluster {k:X} also belongs to {owner[k]}'); break
            owner[k] = who; o.append(k); k = fat[k] & 0x0FFFFFFF
        return o
    out = {}
    def walk(secs, path):
        lfn = {}; seen = set()
        for s in secs:
            b = get(s)
            if b is None: err.append(f'{path}: folder sector {s} never written'); return
            for i in range(0, 512, 32):
                e = b[i:i + 32]
                if e[0] == 0: return
                if e[0] == 0xE5: lfn = {}; continue
                if e[11] == 15: lfn[e[0] & 31] = (e[1:11] + e[14:26] + e[28:32], e[13]); continue
                sm = 0
                for x in e[:11]: sm = ((sm & 1) << 7) + (sm >> 1) + x & 255
                if lfn and (any(v[1] != sm for v in lfn.values()) or sorted(lfn) != list(range(1, len(lfn) + 1))): err.append(f'{path}: broken long name at {e[:11]}')
                n = b''.join(lfn[k][0] for k in sorted(lfn)).decode('utf-16le', 'replace').split('\0')[0] if lfn else (e[:8].decode('latin1').rstrip() + ('.' + e[8:11].decode('latin1').rstrip() if e[8:11].strip() else '')); lfn = {}
                if e[11] & 8 or e[0] == 0x2E: continue
                if n.lower() in seen: err.append(f'{path}/{n}: twice')
                seen.add(n.lower()); k = struct.unpack_from('<H', e, 20)[0] << 16 | struct.unpack_from('<H', e, 26)[0]; size = struct.unpack_from('<I', e, 28)[0]; p = path + '/' + n
                if e[11] & 16: ch = chain(k, p); out[p] = None; walk([c.at(x) + j for x in ch for j in range(c.spc)], p)
                else:
                    ch = chain(k, p) if k else []; need = (size + c.spc * 512 - 1) // (c.spc * 512)
                    if len(ch) != need: err.append(f'{p}: {size} bytes, {len(ch)} clusters')
                    b2 = [get(c.at(ch[j // c.spc]) + j % c.spc) for j in range((size + 511) // 512) if j // c.spc < len(ch)]
                    if any(x is None for x in b2): err.append(f'{p}: part of it was never written')
                    out[p] = b''.join(x or rubbish for x in b2)[:size]
    walk(range(c.root, c.data) if c.f16 else [c.at(x) + j for x in chain(c.rk, '/') for j in range(c.spc)], '')
    lost = [k for k in range(2, min(len(fat), c.clus + 2)) if fat[k] and k not in owner]
    if lost: err.append(f'{len(lost)} lost clusters')
    return out, err
def check_card(c, new, name):
    d = dict(c.d); b = new.read_bytes() if new.exists() else b''; w = {}
    for i in range(0, len(b), 516): w[struct.unpack_from('<I', b, i)[0]] = b[i + 4:i + 516]
    a, _ = read_tree(c, d); d.update(w); z, err = read_tree(c, d); own = lambda p: p.lower() == '/3ds/dj3' or p.lower().startswith('/3ds/dj3/'); bad = 0
    for p in a:
        if not own(p) and (p not in z or z[p] != a[p]): err.append(f'{p} was changed')
    for p in z:
        if not own(p) and p not in a: err.append(f'{p} is new')
    for s in w:
        if s < c.start or (c.start <= s < c.fat0 and s not in (c.start + 1, c.start + 7)): err.append(f'sector {s} (partition table or boot sector) written')
    print(f'  card: {len(w)} sectors written; own files:', ', '.join(f'{p[9:]} ({len(v)})' if v is not None else p[9:] + '/' for p, v in z.items() if own(p) and len(p) > 9) or 'none')
    for e in err: print('  CARD ERROR', e)
    return z, len(err)
def wav(path):
    b = path.read_bytes() if path.exists() else b''; a = array.array('h', b[44:44 + (len(b) - 44) // 4 * 4]); return a[0::2], a[1::2]
def sound(path):
    l, r = wav(path); n = len(l); o = []
    for k in range(0, n, 32728): s = l[k:k + 32728]; o.append(int(math.sqrt(sum(x * x for x in s) / max(1, len(s)))))
    print('  sound level per second:', *o); return l, r, o
def tone_ok(s, hz, a, b, rate=32728.498):
    """Largest deviation of s[a:b] from a pure tone of this frequency, relative to its amplitude: finds clicks, gaps, repeated blocks."""
    s = s[a:b]; w = 2 * math.pi * hz / rate; c = sum(x * math.cos(w * i) for i, x in enumerate(s)) * 2 / len(s); d = sum(x * math.sin(w * i) for i, x in enumerate(s)) * 2 / len(s); amp = math.hypot(c, d)
    return amp, max(abs(x - c * math.cos(w * i) - d * math.sin(w * i)) for i, x in enumerate(s)) / max(1, amp)

# ---------------------------------------------------------------- scenarios: options, expected end, script
S = {}
def sc(name, opt, end, text): S[name] = (opt.split(), end, '\n'.join(x.strip() for x in text.strip().splitlines()) + '\n')
VARS = '\n'.join('print ' + v for v in ('snd_blocks', 'snd_late', 'snd_drift', 'clk_mul', 'sys_switches'))
def tap(x, y, ms=250): return f'touch {x} {y}\nwait 90\nrelease\nwait {ms}\n'
sc('boot', '', 'END', f'wait 1500\nshot a_start\nwait 1500\nshot b_later\nwait 1000\n{VARS}\nend')
MUSIC = 'wait 6000\n' + tap(80, 220, 700) + tap(60, 12, 1500)            # home page, both decks, list of songs
LOAD = MUSIC + tap(60, 54, 300) + tap(286, 36, 1500) + tap(60, 111, 300) + tap(286, 84, 1500) + tap(67, 226, 500)   # a .djt song on deck A, an MP3 on deck B
sc('play', 'limit=30000', 'END', LOAD + 'shot a_loaded\n' + tap(25, 188, 3000) + 'shot b_playing\n' + tap(295, 188, 3000) + f'shot c_both\n{VARS}\nend')
SELF = 'wait 1\ndown SELECT\nwait 2500\nup SELECT\nwait 300\n'
sc('selftest', '', 'END', SELF + 'shot a_page\ndown A\nwait 1000\nup A\nwait 300\ntap X\nwait 500\nshot b_written\ntap Y\nwait 600\nshot c_mic\ntap Y\nwait 200\npad 1200 -900\ntouch 200 100\nwait 200\nshot d_touch\nrelease\npad 0 0\ntap B\nwait 300\nshot e_3d\ntap B\nwait 200\ntap DOWN\nwait 200\nshot g_clock\ntap START\nwait 2500\nshot f_player\nend')
sc('poweroff', '', 'POWEROFF', 'wait 6000\nmcu 1\nwait 300\nshot a_menu\ntap B\nwait 300\nshot b_back\nmcu 4\nwait 300\ntap X\nwait 3000\nend')
sc('restart', '', 'RESTART', 'wait 6000\nmcu 4\nwait 300\n' + tap(100, 80, 3000) + 'end')
sc('nocard', 'card=none', 'END', 'wait 2500\nshot a_note\ntap A\nwait 2500\nshot b_player\nend')
sc('nofolder', '', 'END', 'wait 2500\nshot a_note\ntap A\nwait 2500\nshot b_player\nend')
sc('protected', 'wp=1', 'END', LOAD + tap(25, 188, 1500) + 'shot a_playing\nend')
sc('sdsc', 'sdsc=1', 'END', LOAD + tap(25, 188, 1500) + 'shot a_playing\nend')
sc('nocodec', 'codec=0', 'END', 'wait 2500\nshot a_note\ntap A\nwait 2500\nshot b_player\nend')
sc('nomcu', 'mcu=0', 'END', 'wait 2500\nshot a_note\ntap A\nwait 2500\nshot b_player\nend')
sc('dark', 'screens=0', 'RESTART', 'wait 1500\ntap A\nwait 3000\nend')
sc('n3ds', 'n3ds=1', 'END', SELF + 'down ZL\nwait 200\nshot a_zl\nup ZL\ndown ZR\nwait 200\nshot b_zr\nup ZR\ntap START\nwait 2500\nshot c_player\nend')
sc('n3ds804', 'n3ds=1 mul=3 a9late=700', 'END', LOAD + tap(25, 188, 1500) + 'shot a_playing\n' + VARS + '\nend')
sc('late11', 'a11late=900 posreg=0', 'END', 'wait 7000\nshot a_player\n' + VARS + '\nend')
sc('threed', '', 'END', LOAD + tap(25, 188, 500) + 'slider 200\nwait 1500\nshot a_3d\nslider 0\nwait 700\nshot b_2d\nend')
sc('threed60', 'three60=1', 'END', LOAD + tap(25, 188, 500) + 'slider 200\nwait 1500\nshot a_3d\nslider 0\nwait 700\nshot b_2d\nend')
sc('lid', '', 'END', 'wait 6000\nlid 0\nwait 600\nshot a_closed\nlid 1\nwait 600\nshot b_open\njack 1\nwait 500\nend')
sc('eject', '', 'END', LOAD + tap(25, 188, 500) + 'eject\nwait 2500\nshot a_after\nend')
sc('crash', 'exc=1', 'RESTART', 'wait 6500\npoke ui_draw E7F000F0\nwait 1800\nshot a_crash\ndown START\nwait 4000\nend')
sc('crash9', 'exc=1', 'END', 'wait 6500\npoke fat_list E7F000F0\n' + tap(80, 220, 700) + tap(60, 12, 1500) + 'shot a_after\ntap B\nwait 500\nshot b_on\nend')

REC = LOAD + tap(25, 188, 1200) + tap(113, 226, 400) + tap(287, 160, 4000)
sc('record', 'limit=40000', 'POWEROFF', REC + 'shot a_recording\n' + tap(287, 160, 700) + tap(67, 226, 400) + tap(142, 145, 3500) + f'shot b_done\n{VARS}\nmcu 1\nwait 300\ntap X\nwait 4000\nend')
sc('recoff', 'limit=40000', 'POWEROFF', REC + 'mcu 1\nwait 300\ntap X\nwait 6000\nend')                    # switched off while a recording runs
sc('flaky', 'flaky=40', 'END', LOAD + tap(25, 188, 2500) + 'shot a_playing\n' + VARS + '\nend')                 # every 40th data command of the card fails once
sc('flakyrec', 'flaky=23 limit=40000', 'POWEROFF', S['record'][2].rsplit('end', 1)[0] + 'end')
sc('slow', 'slow=2', 'END', LOAD.replace('wait 6000', 'wait 11000').replace('wait 1500', 'wait 5000') + tap(25, 188, 2000) + tap(295, 188, 3000) + f'shot a_both\n{VARS}\nend')  # a processor at half the assumed speed
sc('tour', 'limit=40000', 'END', LOAD + tap(25, 188, 300) + tap(20, 226, 300) + tap(40, 155, 500) + 'shot a_visuals\n' + tap(20, 226, 300) + tap(120, 68, 400) + 'touch 40 180\nwait 600\nshot b_synth\nrelease\nwait 200\n' + tap(20, 226, 300) + tap(200, 68, 400) + tap(60, 60, 400) + 'shot c_pads\n' + tap(20, 226, 300) + tap(280, 68, 400) + 'shot d_seq\n' + tap(20, 226, 300) + tap(200, 155, 400) + f'shot e_settings\n{VARS}\nend')
PLAYING = 'wait 6000\n' + tap(80, 220, 700) + tap(60, 12, 1500) + tap(60, 54, 300) + tap(286, 36, 1500) + tap(67, 226, 400) + tap(25, 188, 200) + tap(20, 226, 300) + tap(40, 155, 300)
def slow_tap(x, y, ms): return f'touch {x} {y}\nwait 170\nrelease\nwait {ms}\n'
for k in range(5): sc(f'visuals{k + 1}', 'limit=60000', 'END', PLAYING + slow_tap(302, 32, 130) * (2 * k) + slow_tap(100, 28, 100) + ''.join(slow_tap(287, 73, 230) + (f'shot v{i + 1:02d}\n' if i % 2 else '') for i in range(26)) + VARS + '\nend')   # two groups of visuals each; every picture runs for a moment
sc('cardlate', 'detect=450', 'END', 'wait 7000\nshot a_player\nend')
sc('must_fail_port', '', 'STOPPED', 'wait 600\npoke port_sd E3A00001\nwait 3000\nend')                           # the simulator must notice these two
sc('must_fail_cache', '', 'END', 'wait 6500\npoke cache_clean_all E12FFF1E\nwait 400\nend')

def check_selftest(snd, z, out):
    l, r, _ = snd; e = 0
    for s, hz in ((l, 440), (r, 660)): a, d = tone_ok(s, hz, int(3.4 * 32728), int(3.75 * 32728)); print(f'  tone {hz} Hz: amplitude {a:.0f}, largest deviation {d * 100:.2f} %'); e += not (7000 < a < 9000 and d < 0.02)
    return e + (z.get('/3ds/dj3/test.txt') != bytes((i * 7 + (i >> 8)) & 255 for i in range(1000)))
def check_record(snd, z, out):
    import re
    f = [v for p, v in z.items() if re.fullmatch(r'/3ds/dj3/rec/mix\d+\.wav', p)]; e = 0
    if len(f) != 1: print('  no recording'); return 1
    b = f[0]; n = struct.unpack_from('<I', b, 40)[0]; print(f'  recording: {len(b)} bytes, header says {n} of sound = {n / 4 / 32728:.2f} s'); a = array.array('h', b[44:44 + n]); l = a[0::2]; o = snd[0]; k = next(i for i, x in enumerate(l) if abs(x) > 500); probe = l[k:k + 64].tobytes(); ob = o.tobytes(); at = ob.find(probe)
    while at >= 0 and at & 1: at = ob.find(probe, at + 1)
    if at < 0 or b[:4] != b'RIFF' or n + 44 > len(b): print('  the recording is not what came out of the speakers'); return 1
    off = at // 2 - k; same = sum(1 for i in range(len(l)) if 0 <= i + off < len(o) and l[i] == o[i + off]); print(f'  {same} of {len(l)} recorded samples are exactly the ones played'); return same < len(l) - 700
check_recoff = check_flakyrec = check_record
def run(name, card, img):
    opt, end, text = S[name]; d = O / name; d.mkdir(exist_ok=True)
    for f in d.glob('*'): f.unlink()
    (d / 'script.txt').write_text(text); t = time.time(); c = [str(EXE), 'script=' + str(d / 'script.txt'), 'out=' + str(d.relative_to(R)).replace('\\', '/')] + ([] if any(o.startswith('card=') for o in opt) else ['card=' + str(img)]) + opt
    p = subprocess.run(c, cwd=R, capture_output=True, text=True, timeout=170); (d / 'log.txt').write_text(p.stdout + p.stderr); print(f'=== {name} ({" ".join(opt)}) {time.time() - t:.0f} s'); print(p.stdout.rstrip()); bad = 0 if f'RESULT {end}, 0 wrong' in p.stdout else 1
    if name.startswith('must_fail'): bad = p.returncode == 0; print('  noticed, as it must be' if not bad else '  NOT NOTICED'); return bad, sound(d / 'sound.wav'), {}, p.stdout
    if bad: print(f'  NOT AS EXPECTED: wanted {end} without errors, exit code {p.returncode}')
    z, e = check_card(card, d / 'card.new', name); return bad + e, sound(d / 'sound.wav'), z, p.stdout
def main():
    names = sys.argv[1:] or list(S); cards = {}; bad = []
    for n in names:
        kind = 'sd' if 'sdsc=1' in S[n][0] else 'nofolder' if n == 'nofolder' else 'hc'
        if kind not in cards:
            c = Card(62333952, 8192, 64) if kind != 'sd' else Card(1984 * 1024, 249, 64, True); c.finish(tree(n != 'nofolder')); cards[kind] = c, c.save(O / f'{kind}.card')
        b, snd, z, out = run(n, *cards[kind]); f = globals().get('check_' + n)
        if f and not b: b = f(snd, z, out) or 0
        if b: bad.append(n)
        sys.stdout.flush()
    print('\nALL GOOD' if not bad else '\nFAILED: ' + ' '.join(bad)); return len(bad)
if __name__ == '__main__': sys.exit(main())
