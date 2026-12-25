"""python tools/film.py [seconds per piece] [index ...]   Draws the demo film with the real drawing code: out/demo.mp4 (1920x1080, 30 fps, with sound). Without indexes: all visuals."""
import subprocess,sys,pathlib,os
R=pathlib.Path(__file__).resolve().parent.parent; B=R/'build'; FF=os.environ.get('FFMPEG') or str(pathlib.Path.home()/'.stacher/ffmpeg.exe')
inc=B/'web'; D=os.environ.get('SETDIR') or 'core'; sets=[l[2:-1] for l in (inc/'viz_sets.inc').read_text().split()]
src=['tests/film.c','platform/demo/demo.c',str(inc/'viz.c'),'core/gfx.c','core/mathx.c',*[f'{D}/viz_{s}.c' for s in sets]]
if subprocess.run([sys.executable,'tools/cc.py','film.exe',*src],cwd=R).returncode: sys.exit(1)
if subprocess.run([sys.executable,'tools/cc.py','filmsound.exe','tests/film_sound.c','platform/demo/demo.c','core/mathx.c'],cwd=R).returncode: sys.exit(1)
al=[l.split('|') for l in subprocess.run([str(B/'film.exe'),'list'],capture_output=True,text=True).stdout.splitlines()]
per=float(sys.argv[1]) if len(sys.argv)>1 else 60*8/124; ids=sys.argv[2:] or [a[0] for a in al]; dur=per*len(ids); print(len(ids),'pieces',round(dur,1),'s')
subprocess.run([str(B/'filmsound.exe'),str(dur)],cwd=R,check=True)
p=subprocess.Popen([str(B/'film.exe'),str(per),*ids],stdout=subprocess.PIPE,cwd=R)
r=subprocess.run([FF,'-v','error','-y','-f','rawvideo','-pix_fmt','rgb24','-s','480x270','-r','30','-i','-','-f','s16le','-ar','32728','-ac','2','-i','out/film.raw','-vf','scale=1920:1080:flags=neighbor,format=yuv420p','-af',f'afade=t=out:st={dur-2}:d=2','-c:v','libx264','-preset','veryfast','-crf','21','-threads','3','-c:a','aac','-b:a','192k','-shortest','-movflags','+faststart','out/demo.mp4'],stdin=p.stdout,cwd=R).returncode
print('film',p.wait(),'ffmpeg',r,(R/'out/demo.mp4').stat().st_size); (R/'out/film.raw').unlink(missing_ok=True)
