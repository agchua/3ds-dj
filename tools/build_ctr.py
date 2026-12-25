"""python tools/cc.py --run python tools/build_ctr.py [--certs FILE] [--clean]     Builds the normal 3DS application.

  out/ctr/dj3.3dsx   for the Homebrew Launcher: copy to sdmc:/3ds/dj3/dj3.3dsx
  out/ctr/dj3.cxi    the same program as an installable title: GodMode9 -> A on the file -> NCCH image options -> install, or build a CIA from it
  out/ctr/dj3.cia    only with --certs: 0xA00 bytes of public certificates (CA, XS, CP) that we cannot generate; FILE = any .cia the owner has, or the raw 0xA00 bytes
File formats: docs/facts-app.md sections 1 and 14. Relocations are found twice, from the linker's own list and by linking at two addresses; both must agree."""
import sys,os,re,struct,subprocess,pathlib,hashlib,math
R=pathlib.Path(__file__).resolve().parent.parent; T=R.parent/'pico-scope/.toolchain/arm/bin'; P=R/'platform/ctr'; O=R/'build/ctr'; OUT=R/'out/ctr'
CC=str(T/'arm-none-eabi-gcc.exe'); NAME,LONG,WHO='DJ3','DJ player, synth and visualizer','homebrew'; TID=0x000400000FD30100; CODE=b'CTR-P-CDJ3'
F=['-O2','-ffreestanding','-march=armv6k','-mtune=mpcore','-mfloat-abi=hard','-mfpu=vfp','-mtp=soft','-marm','-ffunction-sections','-fdata-sections','-fno-tree-loop-distribute-patterns','-fno-unwind-tables','-fno-asynchronous-unwind-tables','-fno-common','-DVIZ_N3DS','-DVIZ_SLOTS']
W=['-Wall','-Wextra','-Wdouble-promotion','-Wno-misleading-indentation','-Werror=implicit-function-declaration','-Werror=int-conversion','-Werror=incompatible-pointer-types','-fstack-usage','-std=gnu11']
BASE=0x100000; PAGE=4096
up=lambda v,a:(v+a-1)//a*a
pad=lambda b,a:b+b'\0'*(-len(b)%a)
sha=lambda b:hashlib.sha256(b).digest()

def run(c,stop=True):
    r=subprocess.run([str(x) for x in c],capture_output=True,text=True)
    if r.stdout+r.stderr: print((r.stdout+r.stderr)[-6000:])
    if r.returncode and stop: sys.exit(f'failed: {" ".join(map(str,c[-3:]))}')
    return r.returncode==0

def compile_all():
    O.mkdir(parents=True,exist_ok=True); heads=max(p.stat().st_mtime for d in (R/'core',P) for p in d.iterdir() if p.suffix in ('.h','.inc')); heads=max(heads,pathlib.Path(__file__).stat().st_mtime); objs=[]; bad=[]
    for s in sorted((R/'core').glob('*.c'))+sorted(P.glob('*.c'))+sorted(P.glob('*.S')):
        o=O/f'{s.parent.name}_{s.stem}{s.suffix[1:]}.o'; objs.append(o)
        if not o.exists() or o.stat().st_mtime<max(heads,s.stat().st_mtime): run([CC,*F,*(W if s.suffix=='.c' else []),'-I',R/'core','-I',P,'-c',s,'-o',o],False) or bad.append(s.name)
    if bad: sys.exit(f'did not compile: {bad}')
    return objs

def link(objs,base,name):
    e=O/name; run([CC,*F,'-nostdlib','-static','-Wl,--build-id=none','-Wl,--gc-sections','-Wl,--emit-relocs','-Wl,--orphan-handling=error','-Wl,--no-warn-rwx-segments',f'-Wl,--defsym=__base={base}',f'-Wl,-Map={e}.map','-T',P/'ctr.ld',*objs,'-lgcc','-o',e]); return ELF(e.read_bytes(),base)

class ELF:
    def __init__(s,b,base):
        assert b[:4]==b'\x7fELF' and struct.unpack_from('<HH',b,16)==(2,40); s.entry,ph,sh=struct.unpack_from('<III',b,24); pe,pn,se,sn,si=struct.unpack_from('<HHHHH',b,42); assert s.entry==base
        s.seg=[]
        for i in range(pn):
            t,off,va,_,fs,ms,fl,_=struct.unpack_from('<8I',b,ph+i*pe)
            if t==1: s.seg.append((va,b[off:off+fs],ms,fl))
        assert [x[3] for x in s.seg]==[5,4,6],'segments'; c,r,d=s.seg; assert c[0]==base and r[0]==base+up(len(c[1]),PAGE) and d[0]==r[0]+up(len(r[1]),PAGE) and c[2]==len(c[1]) and r[2]==len(r[1]),'layout'
        H=[struct.unpack_from('<10I',b,sh+i*se) for i in range(sn)]; s.rel=set(); s.bad=[]; s.names={}
        for h in H:
            if h[1]==2:   # symbols
                for o in range(h[4],h[4]+h[5],16):
                    n,v,z,inf,_,sx=struct.unpack_from('<IIIBBH',b,o)
                    if inf&15==2 and v&1: s.bad.append(('thumb',b[H[h[6]][4]+n:].split(b'\0',1)[0].decode()))
            if h[1] not in (4,9) or not H[h[7]][2]&2: continue
            sym=H[h[6]]
            for o in range(h[4],h[4]+h[5],8 if h[1]==9 else 12):
                a,inf=struct.unpack_from('<II',b,o); t=inf&255; v,_,_,sx=struct.unpack_from('<IIBxH',b,sym[4]+(inf>>8)*16+4)
                if t in (2,38):
                    if sx==0 and v==0: continue          # undefined weak: stays 0
                    if a&3: s.bad.append(('unaligned',hex(a)))
                    s.rel.add(a-base)
                elif t in (3,41,42,108):                 # relative: only a problem between different parts
                    g=lambda x:next((i for i,q in enumerate(s.seg) if q[0]<=x<q[0]+max(q[2],1)),-1)
                    if g(a)!=g(v): s.bad.append(('relative across parts',hex(a)))
                elif t not in (0,1,28,29,40): s.bad.append(('type',t))
    def word(s,o,base):
        for va,b,_,_ in s.seg:
            if va<=base+o<va+len(b): return struct.unpack_from('<I',b,base+o-va)[0]

def relocs(a,b):
    d=set()
    for (va,x,_,_),(vb,y,_,_) in zip(a.seg,b.seg):
        assert len(x)==len(y) and va-BASE==vb-2*BASE
        for o in range(0,len(x)&~3,4):
            p,q=struct.unpack_from('<I',x,o)[0],struct.unpack_from('<I',y,o)[0]
            if p!=q: assert q-p==BASE,f'word at {va+o:#x}: {p:#x} {q:#x}'; d.add(va+o-BASE)
    return d

def table(words):      # list of word positions in one part -> {skip, patch} entries
    out=[]; pos=0; i=0; words=sorted(words)
    while i<len(words):
        skip=words[i]-pos; n=1
        while i+n<len(words) and words[i+n]==words[i]+n: n+=1
        pos=words[i]+n; i+=n
        while skip>0xFFFF: out.append((0xFFFF,0)); skip-=0xFFFF
        while n>0xFFFF: out.append((skip,0xFFFF)); skip=0; n-=0xFFFF
        out.append((skip,n))
    return out

def icon(n):           # a record, half orange, half cyan, with a waveform; 4x4 samples per pixel
    px=[]
    for y in range(n):
        for x in range(n):
            c=[0,0,0]
            for k in range(16):
                u=(x+(k%4+.5)/4)/n*2-1; v=(y+(k//4+.5)/4)/n*2-1; r=math.hypot(u,v); q=(14,15,22)
                if r<.92: q=(30,32,42) if int(r*26)%2 else (22,24,32)
                if .86<r<.92: q=(255,140,24) if u<0 else (32,200,240)
                if r<.42: q=(255,140,24) if u<0 else (32,200,240)
                h=[.12,.3,.55,.2,.7,.42,.85,.35,.62,.25,.5,.15][min(11,int((u+.9)/1.8*12))] if abs(u)<.9 else 0
                if h and abs(v)<h*.42 and (u+.9)/1.8*12%1<.62: q=(245,245,250)
                if r<.07: q=(14,15,22)
                c=[a+b for a,b in zip(c,q)]
            px.append([a/16 for a in c])
    b=bytearray()
    for ty in range(0,n,8):
        for tx in range(0,n,8):
            for m in range(64):
                x=(m&1)|(m>>1&2)|(m>>2&4); y=(m>>1&1)|(m>>2&2)|(m>>3&4); r,g,bl=(int(v) for v in px[(ty+y)*n+tx+x]); b+=struct.pack('<H',r>>3<<11|g>>2<<5|bl>>3)
    return bytes(b)
def smdh():
    t=lambda s,n:pad(s.encode('utf-16le')[:n-2],n) if s else b'\0'*n
    b=b'SMDH'+bytes(4)+(t(NAME,0x80)+t(LONG,0x100)+t(WHO,0x80))*16; assert len(b)==0x2008
    b+=bytes(16)+struct.pack('<II',0x7FFFFFFF,0)+bytes(8)+struct.pack('<IHHfI',1|4,0,0,0.0,0)+bytes(8); assert len(b)==0x2040
    b+=icon(24)+icon(48); assert len(b)==0x36C0; return b

def make_3dsx(e,rel,ico):
    parts=[(va-BASE,b) for va,b,_,_ in e.seg]; bss=e.seg[2][2]-len(e.seg[2][1]); body=b''; tabs=[]
    for off,b in parts:
        b=bytearray(b); mine=[o for o in rel if off<=o<off+len(b)]
        for o in mine: v=struct.unpack_from('<I',b,o-off)[0]-BASE; assert 0<=v<=sum(up(m,PAGE) for _,_,m,_ in e.seg)+4,hex(v); struct.pack_into('<I',b,o-off,v)
        body+=b; tabs.append(table([(o-off)//4 for o in mine]))
    sz=[len(b) for _,b in parts]; assert all(s%4==0 for s in sz) and bss%4==0 and sum(len([o for o in rel if off<=o<off+len(b)]) for off,b in parts)==len(rel)
    h=b''.join(struct.pack('<II',len(t),0) for t in tabs)+body+b''.join(struct.pack('<HH',*x) for t in tabs for x in t); at=up(0x2C+len(h),4)
    return pad(struct.pack('<IHHII4I3I',0x58534433,0x2C,8,0,0,sz[0],sz[1],sz[2]+bss,bss,at,len(ico),0)+h,4)+ico
def check_3dsx(f,e):   # an independent loader: place it at another address and compare with the program linked for that address
    m,hs,rs,_,_,cs,rs_,ds,bs,_,_,_=struct.unpack_from('<IHHII4I3I',f); assert m==0x58534433 and rs==8; n=[struct.unpack_from('<II',f,hs+i*8) for i in range(3)]; p=hs+24; sizes=[cs,rs_,ds-bs]; seg=[]
    for s in sizes: seg.append(bytearray(f[p:p+s])); p+=s
    base=2*BASE
    for i in range(3):
        w=0
        for _ in range(n[i][0]):
            a,b=struct.unpack_from('<HH',f,p); p+=4; w+=a
            for _ in range(b): v=struct.unpack_from('<I',seg[i],w*4)[0]; struct.pack_into('<I',seg[i],w*4,v+base); w+=1
    assert all(bytes(x)==y[1] for x,y in zip(seg,e.seg)),'the .3dsx does not load to the linked program'

def svc_mask():
    n=sorted({int(x,16) for f in ('svc.S','start.S') for x in re.findall(r'^\s*(?:svc\s+|(?:PLAIN|OUT1)\s+\w+,\s*)0x([0-9A-Fa-f]+)',(P/f).read_text(),re.M)}); d={}
    for x in n: d[x//24]=d.get(x//24,0)|1<<x%24
    return n,[0xF0000000|k<<24|v for k,v in sorted(d.items())]
def make_cxi(e,ico):
    c,r,d=e.seg; bss=d[2]-len(d[1]); x=bytearray(0x400); x[0:8]=pad(NAME.encode(),8); x[0xD]=2
    for o,(va,b,_,_) in zip((0x10,0x20,0x30),e.seg): struct.pack_into('<III',x,o,va,up(len(b),PAGE)//PAGE,len(b))
    struct.pack_into('<I',x,0x1C,0x4000); struct.pack_into('<I',x,0x3C,bss)
    mods=(0x15,0x17,0x18,0x27,0x1A,0x1B,0x1C,0x1D,0x1E,0x1F,0x20,0x21,0x22,0x23,0x33); struct.pack_into(f'<{len(mods)}Q',x,0x40,*(0x0004013000000002|m<<8 for m in mods))
    struct.pack_into('<QQ',x,0x1C0,0,TID); struct.pack_into('<QI4B',x,0x200,TID,2,3,1,4,0x30); x[0x210]=0x9E; x[0x248]=0x80; x[0x24F]=1
    for i,s in enumerate('APT:U gsp::Gpu hid:USER ir:rst fs:USER csnd:SND mic:u ptm:u ptm:sysm am:net mcu::HWC'.split()): x[0x250+i*8:0x258+i*8]=pad(s.encode(),8)
    n,m=svc_mask(); k=m+[0xFC000221,0xFE000200,0xFF002100]; k+=[0xFFFFFFFF]*(28-len(k)); struct.pack_into('<28I',x,0x370,*k); struct.pack_into('<I',x,0x3F0,0x300); x[0x3FF]=2
    a=bytearray(x[0x200:0x400]); a[0xE]=0x05; a[0xF]=0x18; ad=b'\xff'*0x100+bytes(0x100)+bytes(a)
    files=[(b'.code',b''.join(pad(b,PAGE) for _,b,_,_ in e.seg)),(b'icon',ico)]; eh=b''; body=b''
    for nm,b in files: eh+=pad(nm,8)+struct.pack('<II',len(body),len(b)); body+=pad(b,0x200)
    eh=pad(eh,0xA0)+bytes(0x20)+bytes(0x20*(10-len(files)))+b''.join(sha(b) for _,b in reversed(files)); assert len(eh)==0x200
    ex=eh+body; total=0xA00+len(ex); h=bytearray(0x200); h[0:0x100]=b'\xff'*0x100; h[0x100:0x104]=b'NCCH'
    struct.pack_into('<IQ2sHIQ',h,0x104,total//0x200,TID,b'00',2,0,TID); h[0x150:0x160]=pad(CODE,16); h[0x160:0x180]=sha(bytes(x)); struct.pack_into('<I',h,0x180,0x400)
    h[0x188+4]=1; h[0x188+5]=2; h[0x188+7]=7; struct.pack_into('<III',h,0x1A0,0xA00//0x200,len(ex)//0x200,1); h[0x1C0:0x1E0]=sha(eh); print(f'svc in use: {" ".join(f"{q:02X}" for q in n)} -> {" ".join(f"{q:08X}" for q in m)}'); return bytes(h)+bytes(x)+ad+ex
def make_cia(cxi,ico,cert):
    assert len(cert)==0xA00; sig=struct.pack('>I',0x10004)+b'\xff'*0x100+bytes(0x3C); z=lambda s,n:pad(s,n)
    t=bytearray(0x210); t[0:0x40]=z(b'Root-CA00000003-XS0000000c',0x40); t[0x7C]=1; struct.pack_into('>Q',t,0x90,0x0004000000000000|TID&0xFFFFFFFF); struct.pack_into('>Q',t,0x9C,TID); t=bytes(t[:0x164])+struct.pack('>10I',0x10014,0xAC,0x14,0x10014,0,0x28,1,0x84,0x84,0x30000)+bytes(4)+b'\x01'+bytes(0x7F); tik=sig+t; assert len(tik)==0x350,hex(len(tik))
    ch=struct.pack('>IHHQ',0,0,0,len(cxi))+sha(cxi); info=struct.pack('>HH',0,1)+sha(ch); info=pad(info,0x24*64)
    m=bytearray(0xC4); m[0:0x40]=z(b'Root-CA00000003-CP0000000b',0x40); m[0x40]=1; struct.pack_into('>QI',m,0x4C,TID,0x40); struct.pack_into('>HH',m,0x9C,0,1); m[0xA4:0xC4]=sha(info); tmd=sig+bytes(m)+info+ch; assert len(tmd)==0xB34,hex(len(tmd))
    meta=cxi[0x240:0x3C0]+bytes(0x180)+struct.pack('<I',2)+bytes(0xFC)+ico; assert len(meta)==0x3AC0
    return b''.join(pad(x,0x40) for x in (struct.pack('<IHHIIIIQ',0x2020,0,0,0xA00,len(tik),len(tmd),len(meta),len(cxi))+b'\x80'+bytes(0x1FFF),cert,tik,tmd,cxi))+meta

def main():
    a=sys.argv[1:]
    if '--clean' in a: [p.unlink() for p in O.glob('*.o')]
    objs=compile_all(); e1=link(objs,BASE,'dj3.elf'); e2=link(objs,2*BASE,'dj3_b.elf'); assert not e1.bad,e1.bad[:10]; rel=relocs(e1,e2); have={o for o in e1.rel if o<sum(up(len(b),PAGE) for _,b,_,_ in e1.seg)}
    assert rel==have,f'the two relocation lists differ: only in the diff {[hex(x) for x in sorted(rel-have)[:8]]}, only in the list {[hex(x) for x in sorted(have-rel)[:8]]}'
    ico=smdh(); f=make_3dsx(e1,rel,ico); check_3dsx(f,e2); OUT.mkdir(parents=True,exist_ok=True); (OUT/'dj3.3dsx').write_bytes(f); cxi=make_cxi(e1,ico); (OUT/'dj3.cxi').write_bytes(cxi); (OUT/'dj3.smdh').write_bytes(ico)
    print(f'code {len(e1.seg[0][1])}, constants {len(e1.seg[1][1])}, data {len(e1.seg[2][1])}, bss {e1.seg[2][2]-len(e1.seg[2][1])}, {len(rel)} relocations (two methods agree), loader check ok'); print(f'out/ctr/dj3.3dsx {len(f)}  out/ctr/dj3.cxi {len(cxi)}')
    if '--certs' in a:
        c=pathlib.Path(a[a.index('--certs')+1]).read_bytes()
        if len(c)!=0xA00:
            assert struct.unpack_from('<IHHI',c)==(0x2020,0,0,0xA00),'not a .cia with the usual certificates'; c=c[0x2040:0x2A40]
        (OUT/'dj3.cia').write_bytes(make_cia(cxi,ico,c)); print('out/ctr/dj3.cia')
    big=[]
    for s in O.glob('*.su'):
        for l in s.read_text().splitlines():
            q=l.split('\t'); int(q[1])>4000 and big.append((int(q[1]),q[0].rsplit(':',1)[-1]))
    print('largest stack frames:',sorted(big,reverse=True)[:8])
if __name__=='__main__': main()
