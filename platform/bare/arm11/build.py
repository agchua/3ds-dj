"""Builds the ARM11 program. Run: python tools/cc.py --run python platform/bare/arm11/build.py [--all]
Result: build/bare11/arm11.elf and one flat file per FIRM section: arm11_axi.bin, arm11_fcram.bin (padded to 0x200), arm11_sections.txt ("address size file" per line, first line "entry address").
Compiles only what changed. --all: everything again."""
import sys,subprocess,pathlib,glob,re,struct
R=pathlib.Path(__file__).resolve().parents[3]; H=R/'platform/bare/arm11'; B=R/'build/bare11'; B.mkdir(parents=True,exist_ok=True); T=str(R.parent/'pico-scope/.toolchain/arm/bin/arm-none-eabi-')
F='-c -std=gnu11 -O2 -Wall -Wextra -Wdouble-promotion -Wno-misleading-indentation -ffreestanding -fno-common -march=armv6k -mtune=mpcore -marm -mfloat-abi=hard -mfpu=vfp -mtp=soft'.split()+['-I'+str(R/'core'),'-I'+str(H)]
def sh(c,quiet=False):
    r=subprocess.run(c,capture_output=True,text=True)
    if not quiet and (r.stdout.strip() or r.stderr.strip()): print((r.stdout+r.stderr).strip()[:6000])
    if r.returncode: sys.exit(r.returncode)
    return r.stdout
hd=max(p.stat().st_mtime for p in [*(R/'core').glob('*.h'),*(R/'core').glob('*.inc'),*H.glob('*.h'),R/'platform/bare/pxi_proto.h',pathlib.Path(__file__)])
objs=[]
for f in sorted((R/'core').glob('*.c'))+sorted(H.glob('*.c'))+sorted(H.glob('*.S')):
    o=B/(('core_' if f.parent.name=='core' else 'bare_')+f.stem+'.o'); objs.append(str(o))
    if '--all' in sys.argv or not o.exists() or o.stat().st_mtime<max(f.stat().st_mtime,hd): sh([T+'gcc.exe',*F,*(['-mgeneral-regs-only'] if f.name=='sys.c' else []),str(f),'-o',str(o)])
vf=[l for l in sh([T+'objdump.exe','-d','--no-show-raw-insn',str(B/'bare_sys.o')],True).splitlines() if re.search(r'\t(v[a-z]+[\d.]*|f[a-z]+)\b',l) and '\tv' in l]
assert not vf,('VFP instruction in interrupt code',vf[:5])
elf=B/'arm11.elf'; sh([T+'gcc.exe','-nostdlib','-nostartfiles','-march=armv6k','-marm','-mfloat-abi=hard','-mfpu=vfp','-Wl,--no-warn-rwx-segments','-Wl,--fatal-warnings','-Wl,-Map='+str(B/'arm11.map'),'-T',str(H/'link.ld'),*objs,'-lgcc','-o',str(elf)])
d=elf.read_bytes(); entry,ph=struct.unpack_from('<II',d,24); n=struct.unpack_from('<H',d,44)[0]; out=[f'entry {entry:08X}']
for i in range(n):
    ty,off,va,pa,fs,ms,fl,al=struct.unpack_from('<8I',d,ph+32*i); name=['arm11_axi.bin','arm11_fcram.bin'][i]
    assert ty==1 and fs==ms and va==pa,(ty,hex(fs),hex(ms)); b=d[off:off+fs]; b+=b'\0'*(-len(b)%512); assert va%512==0 and (0x1FF80000<=va and va+len(b)<=0x1FFFFC00 or 0x21000000<=va and va+len(b)<=0x22000000),hex(va)
    (B/name).write_bytes(b); out.append(f'{va:08X} {len(b):08X} {name}')
(B/'arm11_sections.txt').write_text('\n'.join(out)+'\n'); print('\n'.join(out)); sym={l.split()[2]:int(l.split()[0],16) for l in sh([T+'nm.exe',str(elf)],True).splitlines() if len(l.split())==3} if '-v' in sys.argv else {}
