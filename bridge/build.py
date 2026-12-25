"""Builds the bridge firmware for Pico and Pico 2 without any download.
python tools/cc.py --run python bridge/build.py [pico] [pico2]     -> bridge/out/midi-bridge-pico.uf2, -pico2.uf2
Uses the compiler and pico-sdk of the neighbour project pico-scope (only reads them); PICO_SDK_PATH, PICO_TOOLCHAIN_PATH override."""
import os, pathlib, shutil, struct, subprocess, sys
HERE = pathlib.Path(__file__).resolve().parent; ROOT = HERE.parent; S = ROOT.parent/'pico-scope'; V = S/'.venv/Scripts'
SDK = pathlib.Path(os.environ.get('PICO_SDK_PATH', S/'.toolchain/pico-sdk')); ARM = pathlib.Path(os.environ.get('PICO_TOOLCHAIN_PATH', S/'.toolchain/arm'))
CMAKE = shutil.which('cmake', path=str(V)) or 'cmake'; NINJA = shutil.which('ninja', path=str(V)) or shutil.which('ninja')
FAMILY = {'pico': 0xe48bff56, 'pico2': 0xe48bff59}; ABSOLUTE = 0xe48bff57   # boot/uf2.h: RP2040, RP2350 Arm secure, absolute
env = dict(os.environ, PATH=str(V)+os.pathsep+os.environ['PATH'], PYTHONDONTWRITEBYTECODE='1')

def block(addr, data, no, total, family):
    return struct.pack('<8I', 0x0A324655, 0x9E5D5157, 0x2000, addr, 256, no, total, family)+bytes(data).ljust(476, b'\0')+struct.pack('<I', 0x0AB16F30)

def uf2(elf, board):
    e = elf.read_bytes(); assert e[:6] == b'\x7fELF\x01\x01'
    ph, = struct.unpack_from('<I', e, 28); size, num = struct.unpack_from('<HH', e, 42); pages = {}
    for i in range(num):
        t, off, va, pa, fs, ms, fl, al = struct.unpack_from('<8I', e, ph+i*size)
        if t != 1 or not fs: continue
        assert 0x10000000 <= pa and pa+fs <= 0x10200000, f'segment at {pa:#x} is not in the first 2 MB of flash'
        for k, b in enumerate(e[off:off+fs]): pages.setdefault((pa+k) & ~255, bytearray(256))[(pa+k) & 255] = b
    for s in {a & ~4095 for a in pages}:            # whole flash sectors, the boot ROM erases sector by sector
        for a in range(s, s+4096, 256): pages.setdefault(a, bytearray(256))
    a = sorted(pages); assert a[0] == 0x10000000
    if board == 'pico': assert crc(pages[a[0]][:252]) == struct.unpack_from('<I', pages[a[0]], 252)[0], 'second stage boot checksum'
    else: assert struct.pack('<I', 0xffffded3) in b''.join(bytes(pages[x]) for x in a[:16]), 'no image definition in the first 4 kB'
    out = block(0x10ffff00, b'\xef'*256, 0, 2, ABSOLUTE) if board == 'pico2' else b''   # against erratum RP2350-E10, as picotool does
    return out+b''.join(block(x, pages[x], i, len(a), FAMILY[board]) for i, x in enumerate(a)), len(a)

def crc(d):                                         # CRC-32/MPEG-2, checked by the RP2040 boot ROM
    c = 0xffffffff
    for b in d:
        c ^= b << 24
        for _ in range(8): c = (c << 1 ^ (0x04C11DB7 if c >> 31 else 0)) & 0xffffffff
    return c

for board in [b for b in sys.argv[1:] if b in FAMILY] or FAMILY:
    B = ROOT/'build'/f'bridge-{board}'
    if not (B/'build.ninja').exists():
        subprocess.run([CMAKE, '-S', str(HERE), '-B', str(B), '-G', 'Ninja', f'-DBRIDGE_BOARD={board}', f'-DPICO_SDK_PATH={SDK.as_posix()}', f'-DPICO_TOOLCHAIN_PATH={ARM.as_posix()}',
                        f'-DCMAKE_MAKE_PROGRAM={pathlib.Path(NINJA).as_posix()}', f'-DPython3_EXECUTABLE={pathlib.Path(sys.executable).as_posix()}'], check=True, env=env, stdout=subprocess.DEVNULL)
    subprocess.run([CMAKE, '--build', str(B), '-j', '1'], check=True, env=env)
    data, n = uf2(B/'midi-bridge.elf', board); (HERE/'out').mkdir(exist_ok=True); f = HERE/'out'/f'midi-bridge-{board}.uf2'; f.write_bytes(data)
    print(f'{f.name}: {n} pages, {len(data)} bytes')
