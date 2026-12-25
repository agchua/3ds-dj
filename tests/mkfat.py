"""python tests/mkfat.py outdir   Own FAT formatter for tests/test_fat.c: writes <name>.img and <name>.lst (F size crc path / D path). Everything is random data from a fixed seed."""
import sys, struct, random, zlib, pathlib
out = pathlib.Path(sys.argv[1]); out.mkdir(parents=True, exist_ok=True)
FILES = [ # path, size
    ('/boot.firm', 30000), ('/luma/payloads/dj3.firm', 9000), ('/Nintendo 3DS/Private/00020400/phtcache.bin', 5000),
    ('/music/01 A rather long title, with commas & more (extended mix).mp3', 70000), ('/music/Übergröße – Straße.wav', 41000), ('/music/\U0001F3B5 emoji and 日本語.mp3', 12345),
    ('/music/SHORT.WAV', 512), ('/music/empty.wav', 0), ('/music/sub folder/deep/x.djt', 2049), ('/music/' + 'n' * 251 + '.mp3', 777), ('/music/' + '語' * 100 + '.mp3', 99),
    ('/3ds/other app/save.dat', 6000), ('/3ds/dj3/config.bin', 3000), ('/3ds/dj3/log of things.txt', 5000), ('/3ds/dj3/locked.bin', 100), ('/3ds/dj3/samples/01.wav', 20000), ('/3ds/dj3/KEEP.DAT', 8192)]
def sfn_sum(n):
    s = 0
    for c in n: s = ((s & 1) << 7) + (s >> 1) + c & 255
    return s
class Vol:
    def __init__(v, name, bits, spc, clusters, mbr, nfat=2, frag=False, free=None, info='ok', active=None, badmark=False):
        v.r = random.Random(name); v.name, v.bits, v.spc, v.n, v.frag = name, bits, spc, clusters, frag
        eb = 4 if bits == 32 else 2; v.fs = ((clusters + 2) * eb + 511) // 512 + 1; v.res = 32 if bits == 32 else 1; v.part = 2048 if mbr else 0
        v.re = 0 if bits == 32 else 512; v.fat0 = v.part + v.res; v.root = v.fat0 + nfat * v.fs; v.data = v.root + v.re * 32 // 512; v.tot = v.data - v.part + clusters * spc + spc // 2
        v.img = bytearray(v.r.randbytes(1 << 20) * ((v.part + v.tot) * 512 // (1 << 20) + 1))[:(v.part + v.tot) * 512]  # free space holds rubbish on purpose
        v.fat = [0] * (clusters + 2); v.fat[0] = 0x0FFFFFF8 if bits == 32 else 0xFFF8; v.fat[1] = 0x0FFFFFFF if bits == 32 else 0xFFFF; v.nfat = nfat; v.active = active
        v.img[0:v.data * 512 if False else 0] = b''
        for s in range(v.part and 0, v.data): v.img[s * 512:s * 512 + 512] = bytes(512)
        v.nextc = 2; v.sfn = {}; v.list = []
        tree = {}
        for p, size in FILES:
            d = tree; parts = p.strip('/').split('/')
            for q in parts[:-1]: d = d.setdefault(q, {})
            d[parts[-1]] = v.r.randbytes(size); v.list.append(f'F {size} {zlib.crc32(d[parts[-1]]):08x} {p}')
        for i in range(3): tree['3ds']['dj3'][f'filler file {i}.tmp'] = None       # becomes deleted entries
        rootc = v.alloc(1)[0] if bits == 32 else 0
        v.write_dir(tree, rootc, None, '')
        if free is not None:                                                       # fill the card: one file per many clusters, listed too
            left = [c for c in range(2, clusters + 2) if not v.fat[c]][free:]
            for a, b in zip(left, left[1:] + [None]): v.fat[a] = b if b else v.eoc()     # lost chain: allocated, no owner
        if badmark: v.fat[next(c for c in range(v.nextc + 3, clusters) if not v.fat[c])] = 0x0FFFFFF7 if bits == 32 else 0xFFF7
        b = bytearray(512); b[0:3] = b'\xEB\x58\x90'; b[3:11] = b'DJTEST  '
        struct.pack_into('<HBHBHHBHHHII', b, 11, 512, spc, v.res, nfat, v.re, 0, 0xF8, v.fs if bits == 16 else 0, 63, 255, v.part, v.tot)
        if bits == 32:
            struct.pack_into('<IHHIHH', b, 36, v.fs, 0 if active is None else 0x80 | active, 0, rootc, 1, 6)
            i = bytearray(512); used = sum(1 for x in v.fat[2:] if x); struct.pack_into('<I', i, 0, 0x41615252)
            struct.pack_into('<III', i, 484, 0x61417272, clusters - used if info == 'ok' else 0xFFFFFFFF, v.nextc if info == 'ok' else 0xFFFFFFFF); struct.pack_into('<I', i, 508, 0xAA550000)
            v.put(v.part + 1, i)
        b[510:] = b'\x55\xAA'; v.put(v.part, b)
        if mbr:
            m = bytearray(512); m[446 + 16 + 4] = 0x0C if bits == 32 else 0x06; struct.pack_into('<II', m, 446 + 16 + 8, v.part, v.tot); m[510:] = b'\x55\xAA'; v.put(0, m)   # second entry on purpose
        f = b''.join(struct.pack('<I' if bits == 32 else '<H', x) for x in v.fat)
        for k in range(nfat):
            if active is None or k == active: v.put(v.fat0 + k * v.fs, f)
            else: v.put(v.fat0 + k * v.fs, v.r.randbytes(len(f)))                  # mirroring off: the other copy is stale
        (out / f'{name}.img').write_bytes(v.img); (out / f'{name}.lst').write_text('\n'.join(v.list) + '\n', encoding='utf-8', newline='\n'); print(name, len(v.img) >> 20, 'MiB', clusters, 'clusters of', spc * 512)
    def eoc(v): return 0x0FFFFFFF if v.bits == 32 else 0xFFFF
    def put(v, s, b): v.img[s * 512:s * 512 + len(b)] = b
    def alloc(v, n):
        c = []
        while len(c) < n:
            if v.frag: v.nextc += v.r.choice([0, 0, 1, 2, 5])
            c.append(v.nextc); v.nextc += 1
        if v.frag and n > 3: k = n // 2; c = c[k:] + c[:k]                          # chains that jump backwards too
        for a, b in zip(c, c[1:] + [None]): v.fat[a] = b if b else v.eoc()
        return c
    def store(v, c, data):
        cb = v.spc * 512
        for i, x in enumerate(c): d = data[i * cb:i * cb + cb]; v.put(v.data + (x - 2) * v.spc, d)
    def entry(v, used, name, attr, clus, size, deleted=False):
        up = name.upper(); base, _, ext = up.rpartition('.') if '.' in up else (up, '', '')
        ok = all(ch in 'ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-' for ch in base + ext) and 0 < len(base) <= 8 and len(ext) <= 3; ls = b''
        if ok: s = base.ljust(8).encode() + ext.ljust(3).encode()
        if not ok:
            cl = lambda t: ''.join(ch for ch in t if ch in 'ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789'); i = 1
            while True:
                t = f'~{i}'; s = ((cl(base) or 'X')[:8 - len(t)] + t).ljust(8).encode() + cl(ext)[:3].ljust(3).encode()
                if s not in used: break
                i += 1
        used.add(s)
        if not ok or name != up:
            u = name.encode('utf-16le'); n = len(u) // 2; parts = (n + 12) // 13
            if n % 13: u += b'\0\0'
            u = u.ljust(parts * 26, b'\xff')
            for p in range(parts, 0, -1):
                w = u[(p - 1) * 26:p * 26]; e = bytearray(32); e[0] = p | (0x40 if p == parts else 0); e[1:11] = w[:10]; e[11] = 15; e[13] = sfn_sum(s); e[14:26] = w[10:22]; e[28:32] = w[22:26]
                if deleted: e[0] = 0xE5
                ls += e
        e = bytearray(32); e[:11] = s; e[11] = attr; struct.pack_into('<HHHHHHI', e, 18, 0x5A21, clus >> 16, 0, 0x5A21, clus & 0xFFFF, size & 0xFFFF, size >> 16) if False else None
        struct.pack_into('<H', e, 20, clus >> 16); struct.pack_into('<HHHI', e, 22, 0, 0x5A21, clus & 0xFFFF, size)
        if deleted: e[0] = 0xE5
        return ls + bytes(e)
    def write_dir(v, tree, me, parent, path):
        used = set(); d = b''
        if parent is not None: d += v.dot(b'.', me) + v.dot(b'..', parent)
        else: d += b'DJTEST     ' + bytes([8]) + bytes(20)
        for name, x in tree.items():
            if isinstance(x, dict):
                c = v.alloc(1)[0]; v.list.append(f'D 0 0 {path}/{name}'); d += v.entry(used, name, 0x10, c, 0); v.write_dir(x, c, me if parent is not None else 0, path + '/' + name)
            elif x is None: d += v.entry(used, name, 0x20, 0, 0, True)
            else:
                c = v.alloc((len(x) + v.spc * 512 - 1) // (v.spc * 512)) if x else []; v.store(c, x); d += v.entry(used, name, 0x21 if name == 'locked.bin' else 0x20, c[0] if c else 0, len(x))
        cb = v.spc * 512
        if me == 0: v.put(v.root, d); return
        c = [me]; need = (len(d) + 32 + cb - 1) // cb
        while len(c) < need: k = v.alloc(1)[0]; v.fat[c[-1]] = k; c.append(k)
        d += bytes(32); d += v.r.randbytes(len(c) * cb - len(d)); v.store(c, d)     # rubbish behind the end marker
    def dot(v, n, c): e = bytearray(n.ljust(11) + bytes([16]) + bytes(20)); struct.pack_into('<H', e, 20, c >> 16); struct.pack_into('<H', e, 26, c & 0xFFFF); return bytes(e)
Vol('fat16', 16, 4, 6000, True)
Vol('fat16one', 16, 1, 9000, False, nfat=1, frag=True)
Vol('fat32', 32, 1, 65600, True, badmark=True)
Vol('fat32frag', 32, 2, 65600, False, frag=True, info='unknown')
Vol('fat32full', 32, 1, 65530, True, frag=True, free=150)
Vol('fat32act', 32, 1, 65600, True, active=1)
