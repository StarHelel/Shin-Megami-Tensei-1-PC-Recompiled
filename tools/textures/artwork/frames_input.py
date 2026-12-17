"""Frame 1 of every battle sprite on a flat magenta square, without the ground line: the input of the frame 2 edit.
Run in the repository root, after `NOBAR=1` batch.py wrote the figures without the line to cache/artwork/nobar.
  frames_input.py [index ...]     (default: every sheet; FINAL=<folder of the approved sheets>)"""
import sys,json,os,numpy as np; sys.path.insert(0,os.path.dirname(os.path.abspath(__file__)))
from PIL import Image,ImageDraw
from scipy import ndimage as nd
from shadow import shadow_mask
from concurrent.futures import ProcessPoolExecutor
A=json.load(open(os.path.join(sys.path[0],'data','frames_sheets.json')))['pairs']; K={'magenta':(255,0,255),'green':(0,255,0),'blue':(0,0,255),'yellow':(255,255,0),'cyan':(0,255,255)}
FINAL=os.environ.get('FINAL','cache/artwork/final')
def one(i):
    n=A[i]; f=np.array(Image.open(f'{FINAL}/{n}.png').convert('RGBA')); nat=np.array(Image.open(f'cache/artwork/native/{n}.png').convert('RGBA')).astype(np.float32)/255
    S=f.shape[0]/nat.shape[0]; f=np.array(Image.fromarray(f).resize((nat.shape[1]*9,nat.shape[0]*9),Image.LANCZOS)) if S!=9 else f
    a=f[...,3]>20; iou=None; p=f'cache/artwork/nobar/{n}.png'
    if os.path.exists(p):
        m=np.array(Image.open(p).convert('RGBA'))[...,3]>20; iou=(a&m).sum()/(a|m).sum()
    if iou is not None and iou>.8 and (m&~a).sum()<.02*m.sum(): bar=a&~nd.binary_dilation(m); way='arte'
    else:
        sm=np.kron(nd.binary_dilation(shadow_mask(nat),np.ones((1,9))),np.ones((9,9)))>0; bar=a&sm&(f[...,:3].max(2)<70); way='mascara'
    f[bar]=0
    tall=nat.shape[0]==256
    g=f[:128*9] if tall else f[:,:f.shape[1]//2]
    lab,c=nd.label(g[...,3]>20); sz=nd.sum(g[...,3]>20,lab,range(1,c+1)); 
    bad=[k+1 for k in range(c) if sz[k]<.01*sz.max()]
    for k,sl in enumerate(nd.find_objects(lab)):   # detached flat shadow lines under floating figures
        hh,ww=sl[0].stop-sl[0].start,sl[1].stop-sl[1].start
        if hh<=40 and ww>=4*hh and sl[0].stop>=.85*g.shape[0] and g[sl][lab[sl]==k+1][:,:3].max(1).mean()<70: bad.append(k+1)
    g[np.isin(lab,bad)|(lab==0)]=0
    y,x=np.nonzero(g[...,3]>60); bb=(x.min(),y.min(),x.max()+1,y.max()+1); g=Image.fromarray(g).crop(bb)
    q=np.array(g); px=q[q[...,3]>200][:,:3].astype(int)
    sc={k:np.percentile(np.abs(px-np.array(v)).sum(1),.5) for k,v in K.items()}; key='magenta' if sc['magenta']>150 else max(sc,key=sc.get)
    z=min(760/g.width,760/g.height); w,h=round(g.width*z),round(g.height*z); pm=np.array(g).astype(np.float32); al=pm[...,3:]/255; pm[...,:3]*=al
    r=np.dstack([np.array(Image.fromarray(pm[...,k]).resize((w,h),Image.LANCZOS)) for k in range(4)]); al=np.clip(r[...,3:]/255,0,1)
    C=np.zeros((1024,1024,3),np.float32)+np.array(K[key],np.float32); x0,y0=(1024-w)//2,(1024-h)//2
    C[y0:y0+h,x0:x0+w]=np.clip(r[...,:3],0,255)+C[y0:y0+h,x0:x0+w]*(1-al)
    Image.fromarray(np.clip(C,0,255).astype(np.uint8)).save(f'cache/artwork/frames/in/{i}.png')
    return i,dict(name=n,key=key,way=way,iou=None if iou is None else round(float(iou),3),sep=float(sc[key]))
if __name__=='__main__':
    os.makedirs('cache/artwork/frames/in',exist_ok=True)
    with ProcessPoolExecutor(8) as ex: J=dict(ex.map(one,[int(x) for x in sys.argv[1:]] or range(len(A))))
    M='cache/artwork/frames/meta.json'; old=json.load(open(M)) if os.path.exists(M) and sys.argv[1:] else {}
    json.dump({**old,**{str(k):v for k,v in J.items()}},open('cache/artwork/frames/meta.json','w'),indent=0)
    import collections; print(collections.Counter((v['key'],v['way']) for v in J.values()),[(i,v['iou']) for i,v in J.items() if v['way']=='mascara'],[(i,v['sep']) for i,v in J.items() if v['sep']<150])
    if sys.argv[1:]: sys.exit()
    P=json.load(open('tools/textures/artwork/data/plan.json'))['plan']
    for pg in range(0,len(A),36):
        S=Image.new('RGB',(1980,960)); d=ImageDraw.Draw(S)
        for k,i in enumerate(range(pg,min(pg+36,len(A)))):
            x,y=k%9*220,k//9*240; S.paste(Image.open(f'cache/artwork/frames/in/{i}.png').crop((112,112,912,912)).resize((220,220)),(x,y+18)); d.text((x+2,y+2),f"{i} {','.join(P.get(A[i],{}).get('names',[]))[:26]}",fill='yellow')
        S=S.crop((0,0,1980,960)); S.save(f'cache/artwork/frames/inputs_{pg//36}.png')
