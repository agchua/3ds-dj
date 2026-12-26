"""python tests/run_all.py [part of a name ...]   Runs every module test and then the integration test, three at a time at most (each through tools/cc.py: lock, low priority).
One line per test; the full output goes to build/tests/<name>.txt. The exit code is the number of failed tests. A test whose input is missing is reported as SKIP, never as passed."""
import sys, re, time, subprocess, pathlib
from concurrent.futures import ThreadPoolExecutor
R = pathlib.Path(__file__).resolve().parent.parent; LOG = R / 'build/tests'; LOG.mkdir(parents=True, exist_ok=True); PY = sys.executable; CC = [PY, 'tools/cc.py']
M = 'core/mathx.c'; UI = ['core/ui.c', 'core/ui_w.c', 'core/ui_dj.c', 'core/ui_play.c', 'core/ui_sys.c', 'core/gfx.c', 'core/kits.c']
CORE = sorted(p.relative_to(R).as_posix() for p in (R / 'core').glob('*.c') if p.name != 'engine.c')   # spy_engine.c contains engine.c
fat = lambda: sorted(p.with_suffix('').relative_to(R).as_posix() for p in (R / 'build/fat').glob('*.img'))
def cc(exe, *src, args=()): return CC + [exe, *src, '--', *args]
def run(*cmd): return CC + ['--run', *cmd]
# name, command (or a function that gives it when its turn comes), files that must be there
T = [
    ('loader, stand-ins', cc('test_loader.exe', 'core/adpcm.c', 'core/loader.c', 'tests/test_loader.c')),
    ('loader, converting ahead', cc('test_loader_a.exe', 'core/adpcm.c', 'core/loader.c', 'tests/test_loader.c', args=['ahead'])),
    ('loader, real maths', cc('test_loader_m.exe', 'core/adpcm.c', 'core/loader.c', M, 'tests/test_loader.c', '-DREALMATH')),
    ('loader, real decoder and analysis', cc('test_loader_r.exe', 'core/adpcm.c', 'core/loader.c', M, 'core/analyze.c', 'core/mp3.c', 'tests/test_loader.c', '-DREAL')),
    ('mp3', cc('mp3t.exe', 'tests/test_mp3.c')),
    ('analyze', cc('test_analyze.exe', 'tests/test_analyze.c', 'core/analyze.c', M, args=['all'])),
    ('deck', cc('test_deck.exe', 'tests/test_deck.c', 'core/deck.c')),
    ('deck, real maths', cc('test_deck_m.exe', 'tests/test_deck.c', 'core/deck.c', M, '-DREAL_MATH')),
    ('mixer', cc('test_mixer.exe', 'tests/test_mixer.c', 'core/mixer.c', M)),
    ('fx', cc('test_fx.exe', 'tests/test_fx.c', 'core/fx.c', M, '-Wno-double-promotion')),
    ('synth', cc('test_synth.exe', 'core/synth.c', M, 'tests/test_synth.c', '-DSYN_TEST')),
    ('sampler', cc('test_sampler.exe', 'tests/test_sampler.c', 'core/kits.c', M)),
    ('kits', cc('test_kits.exe', 'tests/test_kits.c', 'core/kits.c', M)),
    ('seq', cc('test_seq.exe', 'tests/test_seq.c', 'core/seq.c', M)),
    ('midi', cc('test_midi.exe', 'tests/test_midi.c', 'bridge/decode.c', M)),
    ('punch', cc('test_punch.exe', 'tests/test_punch.c', 'core/punch.c', 'core/listen.c', M)),
    ('engine', cc('test_engine.exe', 'tests/test_engine.c', 'core/engine.c', 'core/punch.c', 'core/listen.c', 'core/autodj.c', 'core/app.c', M)),
    ('ui', cc('ui_sheet.exe', 'tests/ui_sheet.c', *UI, M, args=['build/ui_test', '200000'])),
    ('user, first ten minutes', cc('test_user.exe', 'tests/test_user.c', 'platform/host/hal_host.c', 'bridge/decode.c', *sorted([*CORE, 'core/engine.c']), '-Wno-double-promotion', '-Wno-unused-function')),
    ('two decks at once', cc('test_two.exe', 'tests/test_two.c', 'platform/host/hal_host.c', 'bridge/decode.c', *sorted([*CORE, 'core/engine.c']), '-Wno-double-promotion', '-Wno-unused-function')),
    ('djprep', run(PY, 'tools/djprep.py', '--selftest')),
    ('fat images', run(PY, 'tests/mkfat.py', 'build/fat')),
    ('fat', lambda: cc('test_fat.exe', 'tests/test_fat.c', 'platform/bare/arm9/fat.c', args=fat())),
    ('arm9 program', cc('test_arm9.exe', 'tests/test_arm9.c', args=['build/bare9/arm9.elf', 'build/fat/fat32.img']), 'build/bare9/arm9.elf'),
    ('midi dongle', [PY, 'bridge/esp32c3/test/run.py']),
    ('everything together', cc('test_all.exe', 'tests/test_all.c', 'tests/spy_engine.c', 'platform/host/hal_host.c', 'bridge/decode.c', *CORE, '-Wno-double-promotion')),
]
(R / 'build/ui_test').mkdir(exist_ok=True); want = [a.lower() for a in sys.argv[1:]]; bad = skipped = n = 0
def one(t3):
    name, cmd, *need = t3; miss = [f for f in need if not (R / f).exists()]
    if miss: print(f'SKIP  {name}: {miss[0]} has not been built', flush=True); return None
    t = time.time(); r = subprocess.run(cmd() if callable(cmd) else cmd, cwd=R, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.STDOUT); out = r.stdout.decode('utf8', 'replace')
    (LOG / (re.sub(r'\W+', '_', name) + '.txt')).write_text(out, encoding='utf8'); f = [l.strip() for l in out.splitlines() if re.match(r'\s*FAIL', l)]; ok = r.returncode == 0 and not f
    last = next((l.strip() for l in reversed(out.splitlines()) if l.strip()), ''); text = f'{"ok  " if ok else "FAIL"}  {name:36}{time.time() - t:6.1f} s   {last[:110]}'
    if not ok: text += f'\n      exit code {r.returncode}' + ''.join('\n      ' + l[:200] for l in (f or out.splitlines()[-6:])[:8])
    print(text, flush=True); return ok
T = [t for t in T if not want or any(w in t[0] for w in want)]; first = [t for t in T if t[0] == 'fat images']; res = [one(t) for t in first]   # the images are the input of two others
with ThreadPoolExecutor(3) as pool: res += pool.map(one, [t for t in T if t not in first])
n = sum(r is not None for r in res); bad = sum(r is False for r in res); skipped = sum(r is None for r in res)
print(f'{n - bad} of {n} passed, {bad} failed, {skipped} skipped'); sys.exit(bad)
