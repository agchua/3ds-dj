"""python tools/cc.py --run python tools/build_firm.py [--all]   Builds both processors' programs and packs out/dj3.firm. Start it with a loader from the SD card
(Luma3DS: copy to /luma/payloads/, hold START at power on). Never write it to the console's internal memory: it is not made for that and has no signature.
Format and limits: docs/facts-bare-arm9.md section 1. Refuses to build when the rules about the internal eMMC are broken."""
import sys, re, struct, hashlib, subprocess, pathlib
R = pathlib.Path(__file__).resolve().parent.parent; H = R / 'platform/bare/arm9'; B = R / 'build/bare9'; B.mkdir(parents=True, exist_ok=True); T = str(R.parent / 'pico-scope/.toolchain/arm/bin/arm-none-eabi-')
CF = '-c -std=gnu11 -O2 -Wall -Wextra -Werror -Wno-misleading-indentation -ffreestanding -fno-common -fno-tree-loop-distribute-patterns -fno-strict-aliasing -fno-unwind-tables -fno-asynchronous-unwind-tables -mcpu=arm946e-s -marm -mfloat-abi=soft'.split()
def sh(*c):
    r = subprocess.run(c, capture_output=True, text=True)
    if r.returncode: sys.exit((r.stdout + r.stderr).strip()[:6000])
    if r.stderr.strip(): print(r.stderr.strip()[:3000])
    return r.stdout
def need(ok, why):
    if not ok: sys.exit('build_firm: ' + why)

# ---- 1. rules that the sources must keep
src = {f.name: re.sub(r'//.*|(?m:^\s*@.*$)|/\*.*?\*/', '', f.read_text(encoding='utf-8')) for f in sorted(H.iterdir()) if f.suffix in ('.c', '.h', '.S')}; every = '\n'.join(src.values())
need(len(re.findall(r'SD_PORTSEL\)\s*=(?!=)', every)) == 1 and re.search(r'port_sd\(void\) \{ R16\(SD_PORTSEL\) = 0; return slot_is_sd\(\); \}', src['sd.c']), 'the port-select register must be written in exactly one place, port_sd(), with 0')
need(re.findall(r'0x100[06]6[0-9A-Fa-f]{3}\b|0x1000[67]002', every) == ['0x10006017'], 'an address of SD/MMC controller 1 (the eMMC) in the sources')      # the one allowed word takes the access rights away
need('#define SDC 0x10007000u' in src['sd.c'] and len(re.findall(r'\bSDC\b\s*(?:=|\|)', every)) <= 1, 'SD controller base changed')
need(every.count('blk_write(') == 3 and src['fat.c'].count('blk_write(') == 1, 'blk_write may be called in one place only (put() in fat.c)')

# ---- 2. ARM9
objs = []
for f in ['start.S', 'main.c', 'sd.c', 'fat.c']: o = str(B / (f[:-2] + '.o')); sh(T + 'gcc.exe', *(CF if f.endswith('.c') else ['-c', '-mcpu=arm946e-s']), str(H / f), '-o', o); objs.append(o)
elf9 = B / 'arm9.elf'; sh(T + 'gcc.exe', '-nostdlib', '-nostartfiles', '-mcpu=arm946e-s', '-marm', '-mfloat-abi=soft', '-Wl,--no-warn-rwx-segments', '-Wl,--fatal-warnings', '-Wl,-Map=' + str(B / 'arm9.map'), '-T', str(H / 'arm9.ld'), *objs, '-lgcc', '-o', str(elf9))
def load(p):
    d = p.read_bytes(); need(d[:4] == b'\x7fELF', str(p)); entry, ph = struct.unpack_from('<II', d, 24); out = []
    for i in range(struct.unpack_from('<H', d, 44)[0]):
        ty, off, va, pa, fs, ms = struct.unpack_from('<6I', d, ph + 32 * i)
        if ty == 1 and fs: need(va == pa, 'load address'); out.append((va, d[off:off + fs]))
    return entry, out
e9, s9 = load(elf9); need(len(s9) == 1, 'ARM9: one segment expected')

# ---- 3. the same rules, looked up in the finished ARM9 program
img = s9[0][1]; dis = sh(T + 'objdump.exe', '-d', '--no-show-raw-insn', str(elf9)); fn = ''; port = []; seen = []
MPU = [0x1000001F, 0x10012017, 0x10006017]      # start.S mpu_table: the first 64 KiB of the I/O region, and the two pages without access
for off in range(0, len(img) - 3, 4):
    w = struct.unpack_from('<I', img, off)[0]
    if 0x10006000 <= w < 0x10007000 or 0x10010000 <= w < 0x10013000 or 0x10000000 <= w < 0x10000020 or 0x10000022 <= w < 0x10001000 or 0x10009000 <= w < 0x1000C000: seen.append(w); need(w in MPU, f'forbidden address {w:08X} in the ARM9 program at +{off:X}')
need(seen == MPU, 'the MPU table no longer locks the eMMC controller and the OTP')
for l in dis.splitlines():
    m = re.match(r'[0-9a-f]+ <([^>]+)>:', l); fn = m[1] if m else fn
    if re.search(r'\t(add|orr|mov|sub|eor)\w*\t.*#(24576|73728|65536)\b', l): need(False, 'suspicious constant (eMMC controller or OTP): ' + l)
    if fn in ('port_sd', 'send', 'app', 'settled', 'card_init', 'sd_start', 'sd_stop', 'blk_read', 'blk_write', 'slot_power') and re.search(r'\tstrh\w*\t.*, #2\]', l): port.append(fn)
need(port == ['port_sd'], f'port-select register written in {port}')

# ---- 4. ARM11
sh(sys.executable, str(R / 'platform/bare/arm11/build.py'), *(['--all'] if '--all' in sys.argv else [])); e11, s11 = load(R / 'build/bare11/arm11.elf')

# ---- 5. pack
secs = sorted(s11) + s9; need(len(secs) <= 4, 'more than 4 sections')
ok9, okaxi, okfc = (0x08000040, 0x08100000), (0x1FF80000, 0x1FFFFC00), (0x21000000, 0x27E00000); head = bytearray(0x200); body = b''
head[0:4] = b'FIRM'; struct.pack_into('<III', head, 4, 0, e11, e9); head[0x10] = 1                                  # bit 0: loader, please switch the screens on
span = []
for i, (va, d) in enumerate(secs):
    d += b'\xff' * (-len(d) % 0x200); a, z = va, va + len(d); need(va % 4 == 0 and any(lo <= a and z <= hi for lo, hi in ((ok9,) if d is s9 else (ok9, okaxi, okfc))), f'section {va:08X}+{len(d):X} is outside the allowed memory')
    need(all(z <= p or a >= q for p, q in span), 'sections overlap'); span.append((a, z)); struct.pack_into('<IIII', head, 0x40 + 0x30 * i, 0x200 + len(body), va, len(d), 2); head[0x50 + 0x30 * i:0x70 + 0x30 * i] = hashlib.sha256(d).digest(); body += d
need(any(a <= e9 < z for a, z in span if a < 0x08100000) and any(a <= e11 < z for a, z in span if a >= 0x1FF80000) and not (e9 | e11) & 3, 'entry points')
firm = bytes(head) + body; need(len(firm) <= 0x400000, f'file too large: {len(firm)} bytes, fastboot3DS takes 4 MiB'); out = R / 'out/dj3.firm'; out.parent.mkdir(exist_ok=True); out.write_bytes(firm)

# ---- 6. read the file again the way a loader does
f = out.read_bytes(); need(f[:4] == b'FIRM' and f[0x100:0x200] == bytes(0x100) and f[0x10:0x40] == b'\1' + bytes(47), 'header')
for i in range(4):
    o, va, n, how = struct.unpack_from('<4I', f, 0x40 + 0x30 * i)
    if n: need(o >= 0x200 and o % 512 == 0 and n % 512 == 0 and o + n <= len(f) and how == 2 and hashlib.sha256(f[o:o + n]).digest() == f[0x50 + 0x30 * i:0x70 + 0x30 * i], f'section {i}'); print(f'section {i}: {va:08X} {n:7d} bytes')
    else: need(f[0x40 + 0x30 * i:0x70 + 0x30 * i] == bytes(0x30), 'unused section')
print(f'{out.relative_to(R)}: {len(f)} bytes, ARM9 entry {e9:08X}, ARM11 entry {e11:08X}, SHA-256 {hashlib.sha256(f).hexdigest()[:16]}; eMMC checks passed')
