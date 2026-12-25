"""Builds the wasm and packs it into one page: out/viewer.html"""
import subprocess,sys,pathlib,base64
R=pathlib.Path(__file__).resolve().parent.parent
if subprocess.run([sys.executable,str(R/'tools/cc.py'),'--run',sys.executable,str(R/'tools/build_web.py'),'--device']).returncode: sys.exit(1)
w=base64.b64encode((R/'build/viz.wasm').read_bytes()).decode(); (R/'out/viewer.html').write_text((R/'platform/web/page.html').read_text(encoding='utf8').replace('@@WASM@@',w),encoding='utf8'); print('out/viewer.html',(R/'out/viewer.html').stat().st_size)
w=base64.b64encode((R/'build/device.wasm').read_bytes()).decode(); (R/'out/player.html').write_text((R/'platform/web/player.html').read_text(encoding='utf8').replace('@@WASM@@',w),encoding='utf8'); print('out/player.html',(R/'out/player.html').stat().st_size)
