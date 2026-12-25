"""python tools/overview.py   Pictures of every finished visual (out/overview_*.png) and the flash safety test, three light jobs side by side. Run tools/build_web.py first."""
import subprocess,sys,pathlib,concurrent.futures as cf
R=pathlib.Path(__file__).resolve().parent.parent; W=R/'build/web'; L=(W/'viz_sets.inc').read_text().split(); S=[f'core/viz_{l[2:-1]}.c' for l in L]; C=['platform/demo/demo.c',str(W/'viz.c'),'core/gfx.c','core/mathx.c',*S]; cc=[sys.executable,'tools/cc.py']
def run(a): r=subprocess.run([*cc,*a],cwd=R,capture_output=True,text=True,errors='replace'); return r.returncode,r.stdout,r.stderr
with cf.ThreadPoolExecutor(6) as x:
    b=list(x.map(run,[['overview.exe','tests/overview.c',*C,'-w'],['flash.exe','tests/flash.c',*C,'-w']])); [print(e[-1500:]) for r,o,e in b if r]
    jobs=[['--run',str(R/'build/overview.exe'),'7',str(i)] for i in range(8)]+[['--run',str(R/'build/flash.exe'),str(i),'6'] for i in range(6)]; res=list(x.map(run,jobs)); bad=0; lines=[]
    for j,(r,o,e) in zip(jobs,res):
        lines+=[l for l in o.splitlines() if 'over the' not in l]
        if r: bad=1
        if r and 'over the' not in o: print('STOPPED',j[1:],'\n'.join(e.splitlines()[-6:]))
print('\n'.join(sorted(lines))); sys.exit(bad)
