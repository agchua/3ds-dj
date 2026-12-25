"""python tools/cc.py out.exe a.c b.c [-DX] [-- args]   Compile for this PC and, after --, run it. Holds a machine-wide lock: only one job at a time (keep this PC's load low).
python tools/cc.py --arm a.c ...   compile-check for the console's ARM11 with gcc (no link).   python tools/cc.py --run cmd ...   any other calculating job under the lock."""
import sys,os,time,subprocess,pathlib
R=pathlib.Path(__file__).resolve().parent.parent; S=R.parent/'pico-scope'; B=R/'build'; B.mkdir(exist_ok=True); L=B/'lock'
A=[str(S/'.toolchain/arm/bin/arm-none-eabi-gcc.exe'),'-c','-std=gnu11','-O2','-Wall','-Wextra','-ffreestanding','-march=armv6k','-mtune=mpcore','-mfloat-abi=hard','-mfpu=vfp','-mtp=soft','-Wdouble-promotion','-I',str(R/'core')]
def calm(i):   # children inherit this: two threads per slot, low priority. The compiler would otherwise use every core at once
    try:
        import ctypes; k=ctypes.WinDLL('kernel32'); k.GetCurrentProcess.restype=ctypes.c_void_p; h=ctypes.c_void_p(k.GetCurrentProcess()); n=os.cpu_count() or 4
        if n>=8: k.SetProcessAffinityMask(h,ctypes.c_size_t(3<<(n-2-2*i)))
        k.SetPriorityClass(h,0x4000)
    except Exception: pass
def lock():   # three light single-thread jobs at most, together about 15 % of this PC
    global L
    while True:
        for i in range(3):
            q=B/f'lock{i}'
            try: f=os.open(q,os.O_CREAT|os.O_EXCL); os.close(f); L=q; calm(i); return
            except (FileExistsError,PermissionError):
                try:
                    if time.time()-q.stat().st_mtime>600: q.unlink()
                except OSError: pass
        time.sleep(.15+os.getpid()%7*.05)
a=sys.argv[1:]; lock(); r=1
try:
    env=dict(os.environ,ZIG_GLOBAL_CACHE_DIR=str(B/'zc'),ZIG_LOCAL_CACHE_DIR=str(B/'zc'))
    if a[0]=='--run': r=subprocess.run(a[1:],timeout=180).returncode
    elif a[0]=='--arm':
        r=0
        for f in [x for x in a[1:] if x.endswith('.c')]: r|=subprocess.run(A+[x for x in a[1:] if not x.endswith('.c')]+[f,'-o',str(B/(pathlib.Path(f).stem+f'.{os.getpid()}.o'))]).returncode; (B/(pathlib.Path(f).stem+f'.{os.getpid()}.o')).unlink(missing_ok=True)
    else:
        i=a.index('--') if '--' in a else len(a); out=str(B/a[0])
        r=subprocess.run([str(S/'.venv/Scripts/python.exe'),'-m','ziglang','cc','-std=gnu11','-O2','-g','-Wall','-Wextra','-Wdouble-promotion','-fno-sanitize=alignment','-fsanitize=undefined','-fno-sanitize-recover=all','-I',str(R/'core'),'-I',str(R/'tests'),*a[1:i],'-o',out],env=env).returncode
        if r==0 and i<len(a): r=subprocess.run([out,*a[i+1:]],timeout=180).returncode
finally: L.unlink(missing_ok=True)
sys.exit(r)
