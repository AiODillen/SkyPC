#!/usr/bin/env python3
# Wide-picture edge check: frames whose side band (beyond the 4:3 edge) is much darker than the strip just inside it.
# Usage: tools/edge_band_scan.py SHOTS_DIR  (1280x720 side-by-side shots: --layout side --window-size 1280x720 --shots DIR A B 1)
import sys,glob
from PIL import Image
# side layout 1280x720: top view x 0..640, bottom 640..1280, rows 180..540; the DS picture spans 342 px -> 1.871 px/DS px, extra 43 DS = ~80 px
def lum(im,x0,x1):
    t=0;n=0
    for y in range(190,530,6):
        for x in range(x0,x1,2):
            p=im.getpixel((x,y));t+=p[0]+p[1]+p[2];n+=1
    return t/n/3
bad=[]
for f in sorted(glob.glob(sys.argv[1]+'/frame_*.png')):
    im=Image.open(f).convert('RGB');fr=int(f[-10:-4])
    for name,o in (('T',0),('B',640)):
        for side,(a,b) in (('L',(o+2,o+70)),('R',(o+570,o+638))):
            inner=(o+90,o+160) if side=='L' else (o+480,o+550)
            li,lo=lum(im,*inner),lum(im,a,b)
            if li>40 and lo<li*0.6: bad.append((fr,name+side,int(lo),int(li)))
fr=sorted(set(b[0] for b in bad));runs=[];s=None
for x in fr:
    if s and x<=s[1]+1: s[1]=x
    else: s=[x,x];runs.append(s)
print(len(bad),runs[:40]);print(bad[:12])
