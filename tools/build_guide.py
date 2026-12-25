"""Packs the animated guide (platform/web/guide.html, guide.js and build/device.wasm) into one page: out/guide.html. Build the wasm first with tools/build_page.py."""
import pathlib,base64
R=pathlib.Path(__file__).resolve().parent.parent; t=(R/'platform/web/guide.html').read_text(encoding='utf8')
t=t.replace('@@GUIDE@@',(R/'platform/web/guide.js').read_text(encoding='utf8')).replace('@@WASM@@',base64.b64encode((R/'build/device.wasm').read_bytes()).decode())
(R/'out/guide.html').write_text(t,encoding='utf8',newline='\n'); print('out/guide.html',(R/'out/guide.html').stat().st_size)
