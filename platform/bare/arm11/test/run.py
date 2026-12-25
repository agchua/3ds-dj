"""Turns the simulator's .raw pictures into .png: python platform/bare/arm11/test/run.py PREFIX"""
import sys,glob,struct,zlib,array
def png(path,w,h,rows):
    c=lambda t,d:struct.pack('>I',len(d))+t+d+struct.pack('>I',zlib.crc32(t+d))
    open(path,'wb').write(b'\x89PNG\r\n\x1a\n'+c(b'IHDR',struct.pack('>IIBBBBB',w,h,8,2,0,0,0))+c(b'IDAT',zlib.compress(b''.join(b'\0'+bytes(x) for x in rows),6))+c(b'IEND',b''))
for f in glob.glob(sys.argv[1]+'*.raw'):
    d=open(f,'rb').read(); d3=struct.unpack_from('<I',d)[0]; a=array.array('H'); a.frombytes(d[8:]); T=400*240; B=320*240; W=800 if d3 else 400
    rows=[bytearray(b'\x30'*(W*3)) for _ in range(480)]
    def put(o,w,x0,y0):
        for x in range(w):
            for y in range(240):
                c=a[o+x*240+239-y]; p=(x0+x)*3; rows[y0+y][p:p+3]=bytes(((c>>11)*255//31,(c>>5&63)*255//63,(c&31)*255//31))
    put(0,400,0,0)
    if d3: put(T,400,400,0)
    put(2*T,320,40,240); png(f[:-4]+'.png',W,480,rows); print(f[:-4]+'.png')
