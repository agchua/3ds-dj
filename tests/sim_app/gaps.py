"""Breaks in the sound of a simulated run: silence of 30 ms and more after the first sound.  python tests/sim_app/gaps.py <sound.wav>"""
import sys,wave,array
w=wave.open(sys.argv[1]); r=w.getframerate(); a=array.array('h',w.readframes(w.getnframes()))[::2]; n=r//100
q=[max(map(abs,a[i:i+n:3]))<12 for i in range(0,len(a)-n,n)]; t0=q.index(False); g=[]; i=t0
while i<len(q):
    if q[i]:
        j=i
        while j<len(q) and q[j]: j+=1
        if j-i>=3 and j<len(q): g.append((i/100,(j-i)/100))
        i=j
    else: i+=1
print('first sound %.2f s, %d breaks, %.2f s of silence:'%(t0/100,len(g),sum(x[1] for x in g)),' '.join('%.1f(%.2f)'%x for x in g[:14]))
