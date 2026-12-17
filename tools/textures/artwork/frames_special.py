"""Battle sprites that stay out of frames.py: one-picture enemies, the 4-frame Phantoms and the flames sheets.
Only the size changes; Aquans, Erthys and Aeros (one shared artwork) get their own colours back.
  frames_special.py <out dir>     (run in the repository root)"""
import sys,json,os; sys.path.insert(0,os.path.dirname(os.path.abspath(__file__)))
import numpy as np, cv2
from PIL import Image,ImageDraw
from scipy import ndimage as nd
import frames as F
from shadow import shadow_mask
L=json.load(open(os.path.join(sys.path[0],'data','frames_sheets.json'))); K=(5,11,12,13,18,19,22,27,37,38,41,42,43,44,47); R=dict(zip(K,L['single'])); R[3],R[46]=L['four']; out=sys.argv[1]; os.makedirs(out,exist_ok=True)
def load(n):
    f=np.array(Image.open(f'cache/artwork/final/{n}.png').convert('RGBA')); nat=F.native(n); s=(nat.shape[1]*9,nat.shape[0]*9)
    if f.shape[1]!=s[0]: f=np.array(Image.fromarray(f).resize(s,Image.LANCZOS))
    return f,nat
def recolour(q,nat,body):
    """art shading, original hue: the colour ramp of the native sprite by brightness rank"""
    px=nat[body][:,:3]; l=px@[.3,.59,.11]; ramp=px[np.argsort(l)]; ramp=np.stack([nd.gaussian_filter1d(ramp[:,k],len(ramp)*.03,mode='nearest') for k in range(3)],1)
    a=q[...,3]>0; v=q[...,:3].astype(np.float32)/255@[.35,.6,.05]; v=np.asarray(v,np.float32); s=np.sort(v[q[...,3]>200]); r=np.searchsorted(s,v[a])/len(s)
    c=np.stack([np.interp(r,np.linspace(0,1,len(ramp)),ramp[:,k]) for k in range(3)],1); o=q.copy(); o[a,:3]=np.clip(c*255,0,255); return o
for k in (5,11,12,13,18,19,22,27,37,38,41,42,43,44,47,3,46):
    n=R[k]; f,nat=load(n); sm=shadow_mask(nat); body=(nat[...,3]>.5)&~sm
    b=body[:98,:100]; s=sm[:98,:100]; g=f.copy()
    cells=[(0,0)] if k not in (3,46) else [(0,0),(0,1),(1,0),(1,1)]
    figs=[]
    for r,c in cells:
        q=g[r*882:r*882+882,c*900:c*900+900].copy()
        rows=np.zeros(882,bool); rows[86*9:]=True        # the ground line only
        lab,m=nd.label(q[...,3]>20)
        for j,sl in enumerate(nd.find_objects(lab)):
            if sl[0].start>=85*9 and sl[0].stop-sl[0].start<=30: q[lab==j+1]=0
        if k in (18,19):      # the line touches the ghost's tail: keep only what the line-free render has
            m=load(R[13])[0][r*882:r*882+882,c*900:c*900+900,3]>20; print(k,(m&(q[...,3]>20)).sum()/(m|(q[...,3]>20)).sum()); q[~nd.binary_dilation(m)]=0
        figs.append(q)
    if k in (42,43,44): figs=[recolour(q,nat[:98,:100],b) for q in figs]
    own=F.own_shadow(figs[0]) if k in (5,27,47,41,42,43,44) else False
    o,info=F.layout(figs,b,s,own,F.SMALL)
    sheet=np.zeros_like(f)
    for (r,c),q in zip(cells,o): sheet[r*882:r*882+882,c*900:c*900+900]=q
    Image.fromarray(sheet).save(f'{out}/{n}.png'); print(k,info)
# flames, then the demon: two different pictures by design, each only resized
A=L['pairs']
for j,i in enumerate((49,151)):
    n=A[i]; f,nat=load(n); sheet=np.zeros_like(f)
    for c in (0,1):
        q=f[:,c*900:c*900+900].copy(); b=nat[:,c*100:c*100+100,3]>.5; z=np.zeros_like(b)
        o,info=F.layout([q],b,z,False,F.SMALL); sheet[:,c*900:c*900+900]=o[0]; print(i,c,info)
    Image.fromarray(sheet).save(f'{out}/{n}.png')
