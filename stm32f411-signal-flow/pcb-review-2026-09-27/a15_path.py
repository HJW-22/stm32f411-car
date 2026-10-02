# -*- coding: utf-8 -*-
"""v7: min width of the VIN_12V / VCC_+5V feed using seed/target REGIONS."""
import sys, os, io, json, math
import numpy as np
from scipy import ndimage
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from gb import Drill
R = r"C:\Users\16117\Desktop\stm32f411-signal-flow\pcb-review-2026-09-27"
G27 = os.path.join(R, 'g27'); RES = 0.02; MIL = 0.0254
out = io.StringIO()
def P(*a):
    print(*a); print(*a, file=out)
MT = np.load(os.path.join(R, '_MT2.npy')); MB = np.load(os.path.join(R, '_MB2.npy'))
labT = np.load(os.path.join(R, '_labT2.npy')); labB = np.load(os.path.join(R, '_labB2.npy'))
NY, NX = MT.shape; XMIN, YMIN = -7.0, -1.0
dpth = Drill(os.path.join(G27, 'Drill_PTH_Through.DRL'))
pins = [dict(zip(json.load(open(os.path.join(G27,'FlyingProbeTesting.json'),encoding='utf-8'))['pins']['fields'], r))
        for r in json.load(open(os.path.join(G27,'FlyingProbeTesting.json'),encoding='utf-8'))['pins']['rows']]
def pxi(x,y):
    i=int((x-XMIN)/RES); j=int((y-YMIN)/RES)
    return (i,j) if 0<=i<NX and 0<=j<NY else None
parent={}
def find(a):
    r=a
    while parent.get(r,r)!=r: r=parent[r]
    while parent.get(a,a)!=a: parent[a],a=r,parent[a]
    return r
def union(a,b):
    ra,rb=find(a),find(b)
    if ra!=rb: parent[rb]=ra
for i in range(1,int(labT.max())+1): parent[('T',i)]=('T',i)
for i in range(1,int(labB.max())+1): parent[('B',i)]=('B',i)
for (x,y,dia,t) in dpth.holes:
    q=pxi(x,y)
    if not q: continue
    i,j=q; a,b=int(labT[j,i]),int(labB[j,i])
    if a>0 and b>0: union(('T',a),('B',b))
lab2net={}
for p in pins:
    x=p['PIN_X']*MIL; y=p['PIN_Y']*MIL
    lab=labT if p['LAYER']=='T' else labB
    q=pxi(x,y)
    if not q: continue
    i,j=q; c=int(lab[j,i])
    if c>0 and p['NET_NAME']: lab2net.setdefault(find((p['LAYER'],c)),p['NET_NAME'])
def netmask(net):
    m=np.zeros_like(MT)
    for tagx,lab,M,n in (('T',labT,MT,int(labT.max())),('B',labB,MB,int(labB.max()))):
        sel=np.zeros(n+1,dtype=bool)
        for i in range(1,n+1):
            if lab2net.get(find((tagx,i)))==net: sel[i]=True
        if sel.any(): m|=sel[lab]
    return m
padpos={}
for p in pins: padpos.setdefault(p['PIN_NAME'],(p['PIN_X']*MIL,p['PIN_Y']*MIL))
st=np.array([[0,1,0],[1,1,1],[0,1,0]],dtype=bool)

def region(px,py,rad=1.1):
    i,j=pxi(px,py); r=int(rad/RES)
    z=np.zeros_like(MT); z[max(0,j-r):j+r+1,max(0,i-r):i+r+1]=True; return z

P("="*100); P("MIN CONTINUOUS CONDUCTOR WIDTH ALONG EACH POWER PATH"); P("="*100)
test={
 'VIN_12V':   (['U1_2'],['U6_5','U7_5']),
 'VCC_+5V':   (['U2_5'],['U9_6','CN1_6','U3_1','U8_1']),
 'VCC_+3.3V': (['U3_5'],['U5_20','U5_38','CN3_2','CN4_2','CN2_1']),
 'PWM_OUT_L1':(['U6_6'],['CN3_1']),
 'PWM_OUT_L2':(['U6_8'],['CN3_6']),
 'PWM_OUT_R1':(['U7_6'],['CN4_1']),
 'PWM_OUT_R2':(['U7_8'],['CN4_6']),
}
for net,(srcs,dsts) in test.items():
    m=netmask(net)
    if not m.any(): P("  %-12s no copper found"%net); continue
    S=np.zeros_like(m); T=np.zeros_like(m)
    for s in srcs:
        if s in padpos: S|=region(*padpos[s])
    for d in dsts:
        if d in padpos: T|=region(*padpos[d])
    S&=m; T&=m
    if not S.any() or not T.any():
        P("  %-12s seed/target not on net (S=%d T=%d)"%(net,S.sum(),T.sum())); continue
    best=0
    for k in range(0,80):
        er=ndimage.binary_erosion(m,structure=st,iterations=k) if k else m
        if not er.any(): break
        l2,_=ndimage.label(er,structure=st)
        ss=set(np.unique(l2[S]))-{0}
        tt=set(np.unique(l2[T]))-{0}
        if ss & tt: best=k
        elif k>best+3: break
    P("  %-12s  min width = %6.3f mm ( %5.1f mil )   copper area = %7.2f mm^2"%(net,2*best*RES,2*best*RES/MIL,m.sum()*RES*RES))

P("\n"+"="*100); P("WHERE THE 8 mil (0.2032) VIN_12V SEGMENTS ARE"); P("="*100)
from gb import Gerber
gtl=Gerber(os.path.join(G27,'Gerber_TopLayer.GTL')); gbl=Gerber(os.path.join(G27,'Gerber_BottomLayer.GBL'))
segs=[]
for tag,G,lab in (('T',gtl,labT),('B',gbl,labB)):
    for (x1,y1,x2,y2,w) in G.draws:
        if abs(w-0.2032)>1e-6: continue
        mx,my=(x1+x2)/2,(y1+y2)/2
        q=pxi(mx,my)
        if not q: continue
        i,j=q; c=int(lab[j,i])
        if c<=0: continue
        if lab2net.get(find((tag,c)))!='VIN_12V': continue
        L=math.hypot(x2-x1,y2-y1)
        segs.append((L,x1,y1,x2,y2,tag))
segs.sort(reverse=True)
P("  count=%d  total=%.1f mm"%(len(segs),sum(s[0] for s in segs)))
near=0
for (L,x1,y1,x2,y2,tag) in segs:
    for nm in ('U6_5','U7_5','U1_2','Q1_1','Q1_5','Q1_6','Q1_7','Q1_8','C14_1','C17_1','U4_1'):
        if nm in padpos:
            px,py=padpos[nm]
            if math.hypot((x1+x2)/2-px,(y1+y2)/2-py)<1.6: near+=1; break
P("  of these, %d segments are within 1.6 mm of a power pad (thermal-relief spokes)"%near)
P("  longest 10:")
for s in segs[:10]:
    P("     %6.2f mm  (%7.2f,%7.2f)->(%7.2f,%7.2f) %s"%s)

with open(os.path.join(R,'a15_path.txt'),'w',encoding='utf-8') as f: f.write(out.getvalue())
P("\n[saved a15_path.txt]")
