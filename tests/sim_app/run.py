"""Simulated console: build, interpreter test and scenarios.  python tests/sim_app/run.py [cpu|all|<scenario> ...] [-b]
Every job goes through tools/cc.py (one small job at a time). Output: build/sim_app/<scenario>/ (pictures, sound.wav, log.txt).
A scenario is scripts/<name>.txt (actions: head of main.c). The simulator runs the real out/ctr/dj3.3dsx, built by tools/build_ctr.py; -b builds the simulator again.

What stops a run with a message: wrong IPC header, size, descriptor or handle; unknown kernel call; memory access without permission or misaligned; priority or core
an application may not have; a picture buffer that is not flushed, not linear memory, wrong format or stride; screens used without the right to them; sound memory not
flushed, freed or released while a channel still reads it; files outside /3ds/dj3 written or left open; anything of the internal memory opened.
What is only counted: late sound blocks, drawing into the visible picture, a full GSP queue (normal in the background and during very long pictures).
Written from 3dbrew, libctru and emulator sources and not from platform/ctr. It is a model: real modules may still differ.

Load figures: rough ARM11 model (instruction latencies, dependent results, VFP, taken branches). Cache misses, memory waits and the work of the system modules are NOT
counted, so the console is slower than these figures, most of all for pictures that read or write much memory. "picture x ms" = work of the main thread for one picture."""
import os, subprocess, sys, shutil
root = os.path.abspath(os.path.join(os.path.dirname(__file__), '..', '..')); os.chdir(root); cc = [sys.executable, 'tools/cc.py']; out = os.environ.get('SIM_OUT', 'build/sim_app'); os.makedirs(out, exist_ok=True) # SIM_OUT: another folder, so that two runs can go on at the same time
GCC = os.path.abspath('../pico-scope/.toolchain/arm/bin/arm-none-eabi-gcc.exe'); SRC = ['tests/sim_app/' + f for f in ('main.c', 'cpu.c', 'kernel.c', 'services.c')]
def build(): return subprocess.run(cc + ['sim_app.exe'] + SRC + ['-O3', '-fno-sanitize=undefined', '-ffp-contract=off']).returncode
def cpu():
    r = subprocess.run(cc + ['sim_cross.exe', 'tests/sim_app/cross.c', '-DHOST', '-O2', '-fno-sanitize=undefined', '-ffp-contract=off', '-w', '--', out + '/cross.bin']).returncode
    r = r or subprocess.run(cc + ['--run', sys.executable, 'tests/sim_app/cputest.py', GCC, out]).returncode
    return r or subprocess.run(cc + ['--run', os.path.abspath('build/sim_app.exe'), '-cpu', out + '/cputest.bin', out + '/expected.bin', out + '/names.txt']).returncode
def card(): # every scenario starts with the same card: only the test music, nothing left from the run before
    sd = out + '/sd'; shutil.rmtree(sd + '/3ds', ignore_errors=True); os.makedirs(sd + '/3ds/dj3', exist_ok=True); os.makedirs(sd + '/music', exist_ok=True)
    if not os.listdir(sd + '/music'):
        if os.path.isdir('build/sd/music'): shutil.copytree('build/sd/music', sd + '/music', dirs_exist_ok=True)
        else: print('no test music in', sd + '/music: a .djt, a .wav, a .mp3 and a .wav in alphabetical order are expected by "tracks" and the visuals')
def scenario(name):
    card()
    p = f'tests/sim_app/scripts/{name}.txt'; opts = [w for l in open(p) if l.startswith('#!') for w in l[2:].split()]; d = f'{out}/{name}'; os.makedirs(d, exist_ok=True)
    r = subprocess.run(cc + ['--run', os.path.abspath('build/sim_app.exe'), 'out/ctr/dj3.3dsx', '-script', p, '-out', d, '-sd', out + '/sd'] + opts, capture_output=True, text=True, errors='replace'); open(d + '/log.txt', 'w').write(r.stdout + r.stderr); print(f'==== {name}: exit {r.returncode}'); return r.returncode, r.stdout + r.stderr
if __name__ == '__main__':
    a = sys.argv[1:] or ['all']; bad = 0
    if '-b' in a or not os.path.exists('build/sim_app.exe'): a = [x for x in a if x != '-b']; bad = build()
    if not bad and 'cpu' in a: bad = cpu()
    names = sorted(f[:-4] for f in os.listdir('tests/sim_app/scripts')) if 'all' in a else [x for x in a if x != 'cpu']
    for n in names if not bad else []:
        c, log = scenario(n); bad |= c
        if len(names) == 1 or c: print(log)
    sys.exit(bad)
