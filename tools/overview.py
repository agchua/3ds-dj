"""python tools/overview.py [seconds]   Pictures of every finished visual (out/overview_*.png) and the flash safety test. Run tools/build_web.py first."""
import subprocess,sys,pathlib
R=pathlib.Path(__file__).resolve().parent.parent; W=R/'build/web'; S=[f'core/viz_{l[2:-1]}.c' for l in (W/'viz_sets.inc').read_text().split()]; C=['platform/demo/demo.c',str(W/'viz.c'),'core/gfx.c','core/mathx.c',*S]; cc=[sys.executable,'tools/cc.py']
a=subprocess.run([*cc,'overview.exe','tests/overview.c',*C,'-w','--',*sys.argv[1:]],cwd=R).returncode; b=subprocess.run([*cc,'flash.exe','tests/flash.c',*C,'-w','--'],cwd=R).returncode; sys.exit(a|b)
