"""python bridge/esp32c3/test/run.py   compile dongle.ino with the stand-in core for this PC and run it (through tools/cc.py, one light job)."""
import pathlib, re, subprocess, sys
H = pathlib.Path(__file__).resolve().parent; R = H.parents[2]; D = H.parent / 'dongle'; B = R / 'build'; Z = [str(R.parent / 'pico-scope/.venv/Scripts/python.exe'), '-m', 'ziglang', 'cc']
for f in ('decode.c', 'decode.h'):
    if (D / f).read_bytes() != (R / 'bridge' / f).read_bytes(): sys.exit(f'dongle/{f} differs from bridge/{f}: copy the file again')
# like the Arduino IDE: prototypes of all functions in front of the first one. Catches types that are declared too late.
src = (D / 'dongle.ino').read_text(encoding='utf-8'); fn = [m for m in re.finditer(r'^((?:static )?[\w ]+[ *&]+\w+\([^;{}]*\)) \{', src, re.M)]
ino = src[:fn[0].start()] + ''.join(m[1] + ';\n' for m in fn) + src[fn[0].start():]
(B / 'dongle_ino.cpp').write_text(f'#include <Arduino.h>\n#line 1 "dongle.ino"\n' + ino, encoding='utf-8')
test = (H / 'test_dongle.cpp').read_text(encoding='utf-8').replace('"../dongle/dongle.ino"', '"dongle_ino.cpp"').replace('"sim.h"', f'"{(H / "sim.h").as_posix()}"')
(B / 'dongle_test.cpp').write_text(test, encoding='utf-8')
cc = [sys.executable, str(R / 'tools/cc.py'), '--run']; out = str(B / 'test_dongle.exe'); w = ['-O2', '-g', '-Wall', '-Wextra', '-fno-sanitize=alignment', '-fsanitize=undefined', '-fno-sanitize-recover=all']
objs = []
for name, args in (('sim', [str(H / 'sim.c')]), ('midi', [str(R / 'core/midi.c')]), ('mathx', [str(R / 'core/mathx.c')]), ('decode', [str(D / 'decode.c')]), ('front', [str(D / 'front.c')]),
                   ('test', ['-x', 'c++', '-std=gnu++20', '-fno-exceptions', '-fno-rtti', '-fno-threadsafe-statics', '-Wno-unused-function', '-I', str(H / 'mock'), '-I', str(D), str(B / 'dongle_test.cpp')])):
    o = str(B / f'dongle_{name}.o'); objs.append(o)
    if name != 'test' and pathlib.Path(o).exists() and pathlib.Path(o).stat().st_mtime > max(f.stat().st_mtime for f in (pathlib.Path(args[-1]), R / 'core/dj.h', H / 'sim.h', D / 'decode.h', D / 'front.h')): continue
    if subprocess.run([*cc, *Z, *w, '-c', *args, '-o', o]).returncode: sys.exit(1)
if subprocess.run([*cc, *Z, *w, *objs, '-o', out]).returncode: sys.exit(1)
sys.exit(subprocess.run([*cc, out]).returncode)
