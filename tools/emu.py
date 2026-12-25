"""Run a 3DS program in the Azahar emulator, take pictures, feed input, print the interesting log lines.

  python tools/cc.py --run python tools/emu.py out/app.3dsx --seconds 20 --shot 5,10,18 --do "6:touch 160,120" --do "8:key A" --do "9:key L+UP 1.0"

  --seconds N     run time after the program has started (at most 150; cc.py stops a job at 180)
  --shot a,b,..   times of the pictures (default: one, 1 s before the end); written to build/emu/<name>_<time>.png
  --do "t:what"   touch x,y [hold] | drag x0,y0,x1,y1 [time] | key A+B [hold]   (keys: A B X Y L R UP DOWN LEFT RIGHT START
                  SELECT, circle pad: CUP CDOWN CLEFT CRIGHT)
                  (touch in bottom-screen pixels, 320x240; hold in seconds, default 0.25)
  --sd DIR        copy the contents of DIR into the root of the virtual SD card first
  --tones         put three generated test tracks into /music of the virtual SD card
  --gl            OpenGL instead of the software renderer (pictures come out black)      --sound   audible sound (default: none)
  --all           print the whole log                            --new3ds  New 3DS instead of Old 3DS
  --window        also save a picture of the whole emulator window (its status bar shows the speed)

Input and pictures use messages to the emulator's own window, which stays behind the others. The emulator's scripting
interface is left off on purpose: it listens on every network interface and makes Windows show a firewall question.
Everything the emulator stores stays in the "user" folder beside azahar.exe (its portable mode). Only the process started
here is ever closed; it lives in a job object, so it also dies if this script is killed. Exit code: 0 = ran, no fatal line in the log."""
import sys,os,time,re,struct,zlib,subprocess,pathlib,shutil,argparse,ctypes as C
from ctypes import wintypes as W
R=pathlib.Path(__file__).resolve().parent.parent; OUT=R/'build/emu'; EXE=next((R/'.tools/azahar').glob('*/azahar.exe'),None)
k32=C.WinDLL('kernel32',use_last_error=True); u32=C.WinDLL('user32',use_last_error=True); g32=C.WinDLL('gdi32')
for f,t in {'GetWindowThreadProcessId':[W.HWND,C.c_void_p],'IsWindowVisible':[W.HWND],'GetWindowTextW':[W.HWND,W.LPWSTR,C.c_int],'SetForegroundWindow':[W.HWND],'GetWindowRect':[W.HWND,C.c_void_p]}.items(): getattr(u32,f).argtypes=t   # handles can be 64 bits wide
u32.GetForegroundWindow.restype=W.HWND

SVC='SRV FRD FS ERR APT BOSS GSP AC AM PTM LDR MIC NDM NFC NIM NS NWM CAM CECD CFG CSND DSP DLP HID HTTP SOC IR Y2R PS NEWS'.split()
FILTER=' '.join(['*:Info','Kernel.SVC:Debug','Debug.Emulated:Debug','Service:Debug','Loader:Debug']+[f'Service.{s}:Debug' for s in SVC])

def config(a):
    core={'Core':{'use_cpu_jit':'true','cpu_clock_percentage':100},
     'Renderer':{'graphics_api':1 if a.gl else 0,'use_vsync':'false','use_vsync_new':'false','resolution_factor':1,'frame_limit':100,'use_disk_shader_cache':'false','async_presentation':'false','use_display_refresh_rate_detection':'false'},
     'Layout':{'layout_option':0,'swap_screen':'false','upright_screen':'false','render_3d':0},
     'Audio':{'audio_emulation':0,'output_type':0 if a.sound else 1,'input_type':1,'enable_audio_stretching':'false'},
     'Data%20Storage':{'use_virtual_sd':'true','use_custom_storage':'false'},
     'System':{'is_new_3ds':'true' if a.new3ds else 'false','region_value':2,'plugin_loader':'false','allow_plugin_loader':'false','enable_required_online_lle_modules':'false'},
     'Debugging':{'enable_rpc_server':'false','instant_debug_log':'true','use_gdbstub':'false'},
     'Miscellaneous':{'log_filter':FILTER,'log_regex_filter':'','check_for_update_on_start':'false','enable_gamemode':'false'},
     'UI':{'Updater\\check_for_update_on_start':'false','check_for_update_on_start':'false','enable_discord_presence':'false','firstStart':'false','confirmClose':'false','singleWindowMode':'true','fullscreen':'false','pauseWhenInBackground':'false','muteWhenInBackground':'false','saveStateWarning':'false','calloutFlags':1,'showConsole':'false','displayTitleBars':'false','showFilterBar':'false','showStatusBar':'true'}}
    t=''
    for s,kv in core.items():
        t+=f'[{s}]\n'
        for k,v in kv.items():
            v=f'"{v}"' if isinstance(v,str) and (' ' in v or v=='') else v
            t+=f'{k}\\default=false\n{k}={v}\n'
    p=EXE.parent/'user/config'; p.mkdir(parents=True,exist_ok=True); (p/'qt-config.ini').write_text(t,encoding='utf-8')   # written anew each time: default keys

def png(path,w,h,rgb):
    c=lambda t,d:struct.pack('>I',len(d))+t+d+struct.pack('>I',zlib.crc32(t+d))
    raw=b''.join(b'\0'+rgb[y*w*3:(y+1)*w*3] for y in range(h))
    pathlib.Path(path).write_bytes(b'\x89PNG\r\n\x1a\n'+c(b'IHDR',struct.pack('>IIBBBBB',w,h,8,2,0,0,0))+c(b'IDAT',zlib.compress(raw,6))+c(b'IEND',b''))

# default keyboard layout of the emulator: (virtual key, extended)
KEY={'A':(65,0),'B':(83,0),'X':(90,0),'Y':(88,0),'UP':(84,0),'DOWN':(71,0),'LEFT':(70,0),'RIGHT':(72,0),'L':(81,0),'R':(87,0),'START':(77,0),'SELECT':(78,0),'CUP':(0x26,1),'CDOWN':(0x28,1),'CLEFT':(0x25,1),'CRIGHT':(0x27,1)}

def tones(dst):     # generated test music: kick, hat, bass and chord, one bar repeated, a break in the middle
    import math,random,wave,array
    dst.mkdir(parents=True,exist_ok=True); rnd=random.Random(3)
    for name,sr,bpm,root,bars in (('Test A 128',44100,128,55.0,24),('Test B 124',32728,124,65.406,20),('Test C 140 48k',48000,140,49.0,16)):
        f=dst/(name+'.wav')
        if f.exists(): continue
        n=round(sr*240/bpm); full=array.array('h'); part=array.array('h'); tau=2*math.pi
        for i in range(n):
            t=i/sr; b=t*bpm/60; k=(b%1)*60/bpm; h=((b+.5)%1)*60/bpm; e=(b*2%1)*30/bpm
            kick=math.sin(tau*(45*k+6*(1-math.exp(-k*30))))*math.exp(-k*9); hat=rnd.uniform(-1,1)*math.exp(-h*60); c=int(b)//2
            bass=math.copysign(1,math.sin(tau*root*(1 if c<1 else 1.5)*t))*math.exp(-e*8); pad=[sum(math.sin(tau*round(root*4*r*n/sr)*i/n+q) for r in (1,1.2,1.5))/3 for q in (0,.6)]
            for x in pad: full.append(int(9000*x*.6+13000*kick+3500*hat+3000*bass)); part.append(int(9000*x+1500*hat))
        with wave.open(str(f),'wb') as w: w.setnchannels(2); w.setsampwidth(2); w.setframerate(sr); [w.writeframes((part if bars//2-2<=j<bars//2+2 else full).tobytes()) for j in range(bars)]

def windows(pid):   # visible top-level windows of our own process only
    got=[]
    @C.WINFUNCTYPE(W.BOOL,W.HWND,W.LPARAM)
    def f(h,_):
        p=W.DWORD(); u32.GetWindowThreadProcessId(h,C.byref(p))
        if p.value==pid and u32.IsWindowVisible(h):
            b=C.create_unicode_buffer(300); u32.GetWindowTextW(h,b,300); got.append((h,b.value))
        return True
    u32.EnumWindows(f,0); return got

def rect(h): r=W.RECT(); u32.GetWindowRect(W.HWND(h),C.byref(r)); return r.left,r.top,r.right-r.left,r.bottom-r.top

def picture(h):     # (width, height, RGB) of one window, also when it is covered
    for f in (u32.GetWindowDC,g32.CreateCompatibleDC,g32.CreateCompatibleBitmap,g32.SelectObject): f.restype=C.c_void_p
    _,_,w,ht=rect(h)
    if w<=0 or ht<=0: raise RuntimeError('window has no size')
    dc=C.c_void_p(u32.GetWindowDC(W.HWND(h))); m=C.c_void_p(g32.CreateCompatibleDC(dc)); b=C.c_void_p(g32.CreateCompatibleBitmap(dc,w,ht)); old=C.c_void_p(g32.SelectObject(m,b))
    ok=u32.PrintWindow(W.HWND(h),m,2); g32.SelectObject(m,old); hd=struct.pack('<IiiHHIIiiII',40,w,-ht,1,32,0,0,0,0,0,0); buf=C.create_string_buffer(w*ht*4)
    g32.GetDIBits(m,b,0,ht,buf,C.create_string_buffer(hd,len(hd)),0); g32.DeleteObject(b); g32.DeleteDC(m); u32.ReleaseDC(W.HWND(h),dc)
    if not ok: raise RuntimeError('PrintWindow failed')
    a=buf.raw; o=bytearray(w*ht*3); o[0::3]=a[2::4]; o[1::3]=a[1::4]; o[2::3]=a[0::4]; return w,ht,bytes(o)

class View:         # the window that shows both screens (400x240 above 320x240) and takes the input
    def __init__(s,pid):
        for _ in range(60):
            w=windows(pid)
            if w: break
            time.sleep(.05)
        if not w: raise RuntimeError('the emulator has no window')
        s.main=max(w,key=lambda x:rect(x[0])[2]*rect(x[0])[3])[0]; MENU,STATUS=22,30    # heights of the menu and status bars at 100 % display scale
        for _ in range(3):   # make the picture area 400x480, so that pixels are 1:1
            c=W.RECT(); u32.GetClientRect(W.HWND(s.main),C.byref(c)); o=W.POINT(0,0); u32.ClientToScreen(W.HWND(s.main),C.byref(o)); x,y,w,h=rect(s.main)
            s.size=(c.right,c.bottom-MENU-STATUS); s.x0,s.y0=o.x-x,o.y-y+MENU; s.menu=MENU
            if s.size==(400,480): break
            u32.SetWindowPos(W.HWND(s.main),W.HWND(1),0,0,w+400-s.size[0],h+480-s.size[1],0x12); time.sleep(.3)
        else: print(f'warning: picture area is {s.size}, touch positions and pictures will be off')
    def shot(s):     # both screens, 400x480
        w,h,d=picture(s.main); return 400,480,b''.join(d[((s.y0+y)*w+s.x0)*3:((s.y0+y)*w+s.x0+400)*3].ljust(1200,b'\0') for y in range(480))
    def post(s,m,wp,lp): u32.PostMessageW(W.HWND(s.main),m,W.WPARAM(wp),W.LPARAM(lp))
    def touch(s,kind,x,y):
        px=40+x; py=s.menu+240+y; s.post({'down':0x201,'move':0x200,'up':0x202}[kind],0 if kind=='up' else 1,py<<16|px)
    def key(s,down,names):
        for n in names:
            v,e=KEY[n]; sc=u32.MapVirtualKeyW(v,0); s.post(0x100 if down else 0x101,v,1|sc<<16|e<<24|(0 if down else 0xC0000000)-(0 if down else 1<<32))

def job(handle):    # closes the emulator when this script ends for any reason
    k32.CreateJobObjectW.restype=C.c_void_p; j=C.c_void_p(k32.CreateJobObjectW(None,None)); info=C.create_string_buffer(144); struct.pack_into('<I',info,16,0x2000)
    ok=k32.SetInformationJobObject(j,9,info,144) and k32.AssignProcessToJobObject(j,W.HANDLE(handle)); return j if ok else None

def running(): return 'azahar.exe' in subprocess.run(['tasklist','/FI','IMAGENAME eq azahar.exe','/NH'],capture_output=True,text=True).stdout.lower()

def change(a,b):    # share of pixels that differ, top screen and bottom screen (the picture has the top one above)
    (w,h,p),(w2,h2,q)=a,b
    if (w,h)!=(w2,h2): return None
    def part(y0,y1):
        i,j=y0*w*3,y1*w*3; x,y=p[i:j],q[i:j]; return 100*sum(x[k:k+3]!=y[k:k+3] for k in range(0,len(x),3))/max(1,len(x)//3)
    return part(0,h//2),part(h//2,h)

BAD=re.compile(r'<(Error|Critical)>|unimplemented|not implemented|STUBBED|svcBreak|Break reason|[Ee]xception|[Ff]atal|unknown|Unmapped|unmapped')
OURS=re.compile(r'Process .*exiting|Debug\.Emulated|OutputDebugString|ExitProcess|ExitThread|Break|ConnectToPort|GetServiceHandle|Loader|CSND|Core .*(Shutdown|Load)')
FATAL=re.compile(r'<Critical>|Break reason|unmapped (Read|Write)|unmapped memory|Failed to load|Undefined instruction|data abort',re.I)

def report(txt,full):
    seen={}; order=[]
    for l in txt.splitlines():
        if not full and not (BAD.search(l) or OURS.search(l)): continue
        k=re.sub(r'^\[[^\]]*\]\s*','',l); k=re.sub(r'0x[0-9A-Fa-f]+|\b[0-9A-F]{6,8}\b|\d+','#',k) if 'Debug.Emulated' not in k else k
        if k in seen: seen[k][1]+=1
        else: seen[k]=[l,1]; order.append(k)
    print(f'--- log: {len(txt.splitlines())} lines, {len(order)} kinds shown')
    for k in order[:400 if full else 160]: l,n=seen[k]; print(l[:260]+(f'   (x{n})' if n>1 else ''))
    calls={}
    for m in re.finditer(r'(Service\.\w+) <\w+> [^:]*:([\w~]+)',txt): calls[m.groups()]=calls.get(m.groups(),0)+1
    if calls: print('--- service functions: '+', '.join(f'{s[8:]}.{f} {n}' for (s,f),n in sorted(calls.items())))
    return [seen[k][0] for k in order if FATAL.search(seen[k][0])]

def main():
    p=argparse.ArgumentParser(description=__doc__,formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument('app'); p.add_argument('--seconds',type=float,default=15); p.add_argument('--shot',default=''); p.add_argument('--do',action='append',default=[]); p.add_argument('--sd')
    for f in ('tones','gl','sound','all','new3ds','window'): p.add_argument('--'+f,action='store_true')
    a=p.parse_args(); app=pathlib.Path(a.app).resolve(); a.seconds=min(a.seconds,150); OUT.mkdir(parents=True,exist_ok=True)
    if not EXE: sys.exit('no emulator in .tools/azahar')
    if not app.is_file(): sys.exit(f'no such file: {app}')
    for _ in range(40):      # another run is in progress: wait up to 40 s for it
        if not running(): break
        time.sleep(1)
    else: sys.exit('an azahar.exe is already running; not started a second one')
    user=EXE.parent/'user'; config(a); (user/'sdmc').mkdir(exist_ok=True); shutil.rmtree(user/'log',ignore_errors=True)
    if a.tones: tones(user/'sdmc/music')
    if a.sd: shutil.copytree(a.sd,user/'sdmc',dirs_exist_ok=True)
    ev=[(float(t),'shot','') for t in a.shot.split(',') if t] or [(max(0.5,a.seconds-1),'shot','')]
    for d in a.do:
        t,_,w=d.partition(':'); v=w.split(); t=float(t); c=v[0]
        if c=='touch': x,y=map(int,v[1].split(',')); h=float(v[2]) if len(v)>2 else .25; ev+=[(t,'touch',('down',x,y)),(t+h,'touch',('up',x,y))]
        elif c=='drag':
            x0,y0,x1,y1=map(int,v[1].split(',')); h=float(v[2]) if len(v)>2 else .5; n=max(2,int(h*30))
            ev+=[(t,'touch',('down',x0,y0))]+[(t+h*i/n,'touch',('move',x0+(x1-x0)*i//n,y0+(y1-y0)*i//n)) for i in range(1,n+1)]+[(t+h+.1,'touch',('up',x1,y1))]
        elif c=='key':
            m=v[1].upper().split('+'); h=float(v[2]) if len(v)>2 else .25
            if any(k not in KEY for k in m): sys.exit(f'unknown key in: {w}')
            ev+=[(t,'key',(True,m)),(t+h,'key',(False,m))]
        else: sys.exit(f'unknown action: {w}')
    ev.sort(key=lambda e:e[0])
    si=subprocess.STARTUPINFO(); si.dwFlags|=1; si.wShowWindow=4       # shown without taking the focus
    front=u32.GetForegroundWindow(); pr=subprocess.Popen([str(EXE),'-w',str(app)],cwd=EXE.parent,startupinfo=si,stdout=subprocess.DEVNULL,stderr=subprocess.DEVNULL,creationflags=0x4000)  # below normal priority
    jb=job(int(pr._handle)); print(f'started azahar, process {pr.pid}{"" if jb else " (no job object!)"}'); shots=[]; logf=user/'log/azahar_log.txt'; t0=None; view=None; how='?'; stolen=0
    def focus():     # give the focus back to the window that had it, if ours took it
        nonlocal stolen
        if front and u32.GetForegroundWindow() in [h for h,_ in windows(pr.pid)]: stolen+=1; u32.SetForegroundWindow(W.HWND(front))
    try:
        end=time.time()+25; down=False
        while time.time()<end and pr.poll() is None:
            w=windows(pr.pid)
            if w and not down:
                for h,_ in w: u32.SetWindowPos(W.HWND(h),W.HWND(1),0,0,0,0,0x13)   # behind the user's windows, not activated
                down=True
            if w: focus()
            if w and logf.exists() and re.search(r'Core::System::Load|Load3DSXFile|Kernel::Process::Run',logf.read_text('utf-8','replace')): t0=time.time(); break
            time.sleep(.03)
        if t0 is None: print('the program did not start'); t0=time.time(); ev=[]; a.seconds=min(a.seconds,3)
        elif pr.poll() is None:
            time.sleep(.5)
            try: view=View(pr.pid)
            except (RuntimeError,ValueError) as e: print(f'{e}'); ev=[]; time.sleep(1)
        if view: print('windows: '+' | '.join(t for _,t in windows(pr.pid))+f'; screens drawn at {view.size[0]}x{view.size[1]}')
        while pr.poll() is None and time.time()-t0<a.seconds:
            now=time.time()-t0
            if ev and ev[0][0]<=now:
                t,c,v=ev.pop(0)
                try:
                    if c=='touch': view.touch(*v)
                    elif c=='key': view.key(*v)
                    else:
                        s=view.shot(); n=OUT/f'{app.stem}_{t:05.1f}.png'; png(n,*s); d=change(shots[-1],s) if shots else None; shots.append(s)
                        print(f'{now:5.1f} s  {n.relative_to(R)}  {s[0]}x{s[1]}'+(f', changed since the last picture: top {d[0]:.1f} %, bottom {d[1]:.1f} %' if d else ''))
                except RuntimeError as e: print(f'{now:5.1f} s  {c}: {e}')
            else: focus(); time.sleep(.01)
        if a.window:
            for i,(h,t) in enumerate(windows(pr.pid)): n=OUT/f'{app.stem}_window{i}.png'; png(n,*picture(h)); print(f'window "{t}": {n.relative_to(R)}')
        how='closed by itself' if pr.poll() is not None else 'closed by this script'
        if stolen: print(f'note: the emulator took the focus {stolen} time(s); it was given back')
    finally:
        if pr.poll() is None:
            for h,_ in windows(pr.pid): u32.PostMessageW(W.HWND(h),0x10,W.WPARAM(0),W.LPARAM(0))
            try: pr.wait(8)
            except subprocess.TimeoutExpired: pr.kill(); pr.wait(5); how='did not close, killed'
    print(f'emulator {how}, exit code {pr.returncode}')
    txt=logf.read_text('utf-8','replace') if logf.exists() else ''; (OUT/f'{app.stem}.log').write_text(txt,encoding='utf-8')
    bad=report(txt,a.all)
    if pr.returncode not in (0,1) and 'killed' not in how: bad.append(f'the emulator itself crashed ({pr.returncode:#x})')
    print('RESULT: '+('FATAL: '+' || '.join(x[:200] for x in bad[:5]) if bad else 'no fatal line')); return 1 if bad or not txt else 0
if __name__=='__main__': sys.exit(main())
