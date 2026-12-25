"""python tools/djprep.py <file or folder> <out folder> [--force] [--jobs N]     Convert any audio to .djt for the console (copy the result to sdmc:/music).
Keeps the folder structure, skips tracks that are already done, one track at a time by default. ffmpeg: FFMPEG environment variable, else PATH, else ~/.stacher.
python tools/djprep.py --selftest  convert small generated files and check the results.
python tools/djprep.py --build     only compile the converter (done by itself when its sources are newer)."""
import argparse,concurrent.futures as cf,json,os,shutil,struct,subprocess,sys,tempfile
from pathlib import Path
R=Path(__file__).resolve().parent.parent; EXE=R/'build'/'djprep.exe'; SRC=[R/'tools/djprep.c',*(R/'core'/n for n in('analyze.c','adpcm.c','mathx.c'))]
SR=32728; EXT=set('.mp3 .m4a .aac .flac .wav .aif .aiff .ogg .oga .opus .wma .ape .wv .mka .mp4 .webm .m4b .ac3 .tta .caf'.split())
KEYS=[f'{n}{m}' for m in('','m') for n in 'C Db D Eb E F F# G Ab A Bb B'.split()]
class Bad(Exception): pass

def build():
    if EXE.exists() and EXE.stat().st_mtime>=max(p.stat().st_mtime for p in [*SRC,R/'core/dj.h']): return
    r=subprocess.run([sys.executable,str(R/'tools/cc.py'),EXE.name,*map(str,SRC)])
    if r.returncode or not EXE.exists(): sys.exit('djprep: the converter does not compile (messages above)')
def tools():
    want=os.environ.get('FFMPEG'); exe='.exe' if os.name=='nt' else ''
    if want:
        f=shutil.which(want)
        if not f: sys.exit(f'djprep: FFMPEG is set to "{want}", but there is no program there')
    else: f=shutil.which('ffmpeg') or shutil.which(str(Path.home()/'.stacher'/('ffmpeg'+exe)))
    if not f: sys.exit('djprep: ffmpeg not found. Put it on the PATH or set FFMPEG to its full path')
    p=Path(f).with_name('ffprobe'+exe); return f,str(p) if p.exists() else shutil.which('ffprobe')
def tags(probe,src):
    t={}
    if probe:
        r=subprocess.run([probe,'-v','error','-select_streams','a:0','-show_entries','format_tags=title,artist,album_artist:stream_tags=title,artist','-of','json',str(src)],capture_output=True)
        try: j=json.loads(r.stdout or b'{}')
        except ValueError: j={}
        for d in [*(s.get('tags',{}) for s in j.get('streams',[])),j.get('format',{}).get('tags',{})]: t.update({k.lower():v for k,v in d.items()})
    one=lambda s:' '.join(str(s).split())
    title,artist=one(t.get('title','')),one(t.get('artist') or t.get('album_artist') or '')
    if not title: # "Artist - Title" file names
        a,dash,b=src.stem.partition(' - '); title,artist=(b,artist or a) if dash else (src.stem,artist)
    return title,artist
def done(out,src): # complete file, not older than the source
    try:
        st=out.stat()
        with out.open('rb') as f: h=struct.unpack('<8I',f.read(32))
        return h[0]==0x31544A44 and h[1]==1 and h[3]==SR and st.st_size==h[7]+h[5]*264 and st.st_mtime>=src.stat().st_mtime
    except (OSError,struct.error): return False
def convert(src,out,ff,probe):
    out.parent.mkdir(parents=True,exist_ok=True)
    with tempfile.TemporaryDirectory(prefix='.djprep',dir=out.parent,ignore_cleanup_errors=True) as d: # plain names inside, so any file name works
        title,artist=tags(probe,src); Path(d,'tags.txt').write_text(f'{title}\n{artist}\n',encoding='utf-8',errors='replace',newline='\n')
        with open(Path(d,'err.txt'),'w+b') as err:
            a=subprocess.Popen([ff,'-nostdin','-v','error','-i',str(src),'-map','0:a:0','-vn','-ac','2','-ar',str(SR),'-f','s16le','-'],stdout=subprocess.PIPE,stderr=err)
            b=subprocess.Popen([str(EXE),'out.djt','tags.txt'],stdin=a.stdout,stdout=subprocess.PIPE,stderr=subprocess.PIPE,cwd=d); a.stdout.close()
            so,se=b.communicate(); a.wait(); err.seek(0); fe=err.read().decode('utf-8','replace').strip().splitlines()
        why=se.decode('utf-8','replace').strip()
        if b.returncode and 'no audio' not in why: raise Bad(why or f'converter stopped with code {b.returncode}') # first: ffmpeg then only complains about the closed pipe
        if a.returncode and fe: raise Bad('ffmpeg: '+fe[-1])
        if b.returncode: raise Bad(why)
        if a.returncode: raise Bad(f'ffmpeg stopped with code {a.returncode}')
        os.replace(Path(d,'out.djt'),out)
    bpm,_,key,energy,_,sec=so.split(); k=int(key)
    return f'{float(bpm):.2f} bpm, key {KEYS[k] if k<24 else "?"}, energy {int(energy)}, {int(float(sec))//60}:{int(float(sec))%60:02d}'+(f' (damaged file, decoded with errors: {fe[-1]})' if fe else '')
def plan(src,dst):
    if src.is_file(): return [(src,dst/(src.stem+'.djt'))]
    files=sorted(p for p in src.rglob('*') if p.is_file() and p.suffix.lower() in EXT and not p.name.startswith('._')); seen={}; out=[]
    for p in files: seen.setdefault(str(p.with_suffix('')).lower(),[]).append(p)
    for p in files: out.append((p,dst/p.relative_to(src).parent/((p.name if len(seen[str(p.with_suffix('')).lower()])>1 else p.stem)+'.djt'))) # a.mp3 next to a.flac: keep both
    return out
def selftest():
    ff,probe=tools(); build(); ok=True
    def check(what,good):
        nonlocal ok; ok&=bool(good); print(('ok    ' if good else 'FAIL  ')+what)
    def run(*a): return subprocess.run([sys.executable,__file__,*map(str,a)],capture_output=True,encoding='utf-8')
    def text(p,at): return p.read_bytes()[at:at+64].split(b'\0')[0].decode('utf-8') if p.exists() else None
    with tempfile.TemporaryDirectory() as d:
        m=Path(d,'music'); sub=m/'sub'; sub.mkdir(parents=True); gen=lambda *a: subprocess.run([ff,'-nostdin','-v','error','-f','lavfi','-i','sine=440:duration=3',*map(str,a)],check=True)
        gen('-metadata','title='+'T'*1500,'-metadata','artist=Real Artist',sub/'long.flac'); gen(m/'plain name.wav')
        gen('-f','lavfi','-i','color=red:size=64x64:rate=1:duration=1','-map','0:a','-map','1:v','-frames:v','1','-c:v','mjpeg','-disposition:v','attached_pic','-metadata:s:v','title=Album cover','-id3v2_version','3',m/'Someone - Song.mp3')
        r=run(m,m); check('output into the music folder itself',r.returncode==0 and (m/'plain name.djt').exists()); r=run(sub,m); check('output into the parent folder',r.returncode==0 and (m/'long.djt').exists())
        check('title of the cover picture is not the title of the track',text(m/'Someone - Song.djt',80)=='Song' and text(m/'Someone - Song.djt',144)=='Someone')
        check('very long title does not spill into the artist',text(m/'long.djt',80)=='T'*63 and text(m/'long.djt',144)=='Real Artist')
        r=run(m,m); check('second run skips everything','0 converted, 3 already done, 0 failed' in r.stdout); (m/'bad.mp3').write_bytes(b'not audio'*99); r=run(m,m,'--jobs','2'); check('a broken file fails alone, with exit code 1',r.returncode==1 and '3 already done, 1 failed' in r.stdout)
        check('no temporary folders left',not list(m.rglob('.djprep*')))
        real=globals()['tags']; globals()['tags']=lambda *a:('bad \ud800 name','x')
        try: convert(m/'plain name.wav',Path(d,'o','x.djt'),ff,probe); check('file name with half a surrogate pair',True)
        except ValueError as e: check(f'file name with half a surrogate pair ({type(e).__name__})',False)
        finally: globals()['tags']=real
    return 0 if ok else 1
def main():
    for s in(sys.stdout,sys.stderr): s.reconfigure(encoding='utf-8',errors='replace')
    if sys.argv[1:]==['--build']: build(); return 0
    if sys.argv[1:]==['--selftest']: return selftest()
    ap=argparse.ArgumentParser(prog='djprep.py',description='Convert music to .djt files.'); ap.add_argument('src',type=Path); ap.add_argument('out',type=Path)
    ap.add_argument('--force',action='store_true',help='convert again even when done'); ap.add_argument('--jobs',type=int,default=1,help='tracks at the same time (default 1)'); o=ap.parse_args()
    src,dst=o.src.resolve(),o.out.resolve()
    if not src.exists(): sys.exit(f'djprep: {src} does not exist')
    if dst.is_file(): sys.exit(f'djprep: {dst} is a file, a folder is needed')
    todo=plan(src,dst)
    if not todo: sys.exit(f'djprep: no audio files in {src}')
    ff,probe=tools(); build(); n=len(todo); bad=[]; skipped=made=0
    if not probe: print('ffprobe not found: titles come from the file names')
    def one(t): return 'already done' if not o.force and done(t[1],t[0]) else convert(*t,ff,probe)
    with cf.ThreadPoolExecutor(max(1,o.jobs)) as ex:
        jobs=[(t,ex.submit(one,t)) for t in todo]
        try:
            for i,(t,j) in enumerate(jobs,1):
                name=t[0].name if src.is_file() else t[0].relative_to(src)
                try: m=j.result(); skipped+=m=='already done'; made+=m!='already done'
                except Exception as e: bad.append(name); m=f'FAILED: {e}' if isinstance(e,(Bad,OSError)) else f'FAILED: {type(e).__name__}: {e}' # one bad file never stops the rest
                print(f'[{i}/{n}] {name}: {m}',flush=True)
        except KeyboardInterrupt: ex.shutdown(wait=True,cancel_futures=True); print('stopped; run the same command again to go on'); return 130
    print(f'{made} converted, {skipped} already done, {len(bad)} failed'); return 1 if bad else 0
if __name__=='__main__': sys.exit(main())
