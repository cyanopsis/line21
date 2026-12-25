#!/usr/bin/env python3
"""magic_sync_sim.py - simulates Magic Sync: how long the box has to
read CC before an SRT file finds the right place. Start times are compared with a likelihood ratio
that takes into account how close together the CC captions are; CC with ♪ or [sound] does not count.
Usage: python3 magic_sync_sim.py cc-log.srt text.srt shift [A B]
Result (A=8, B=4) on two film sides: median 163 s and 98 s, 90 % within 239 s and 176 s, none wrong and
one nearly right (2.3 s). A whole film as a decoy: more wrong."""
import re, random, sys
import numpy as np
def starts(fn,filt=False):
    if filt:
        txt=open(fn,encoding='utf-8-sig',errors='replace').read()
        r=[]
        for blk in re.split(r'\n\s*\n',txt):
            m=re.search(r'(\d+):(\d+):(\d+),(\d+) -->',blk)
            if not m: continue
            body=blk[m.end():].split('\n',1)[1] if '\n' in blk[m.end():] else ''
            b=body.strip()
            if b.startswith('[') or '\u266a' in b: continue
            h,mi,s,ms=m.groups(); r.append(int(h)*3600+int(mi)*60+int(s)+int(ms)/1000)
        r=sorted(r); out=[]
        for x in r:
            if not out or x-out[-1]>0.3: out.append(x)
        return np.array(out)
    t=open(fn,encoding='utf-8-sig',errors='replace').read()
    r=sorted(int(h)*3600+int(m)*60+int(s)+int(ms)/1000 for h,m,s,ms in re.findall(r'(\d+):(\d+):(\d+),(\d+) -->',t))
    out=[]
    for x in r:
        if not out or x-out[-1]>0.3: out.append(x)
    return np.array(out)
BINS=np.array([0,0.15,0.3,0.5,1.0,2.0,1e9])
G=np.array([0.33,0.20,0.19,0.21,0.05,0.02])   # distribution of distances at the right shift (roughly, both films)
def p0loc(lam):
    e=np.exp(-2*lam[:,None]*BINS[None,:])
    return np.clip(e[:,:-1]-e[:,1:],1e-4,1)
def llr(live,sv,d,now,q=0.7):
    m=sv[(sv>=d)&(sv<=d+now)]-d
    if len(m)==0: return 0.0
    i=np.clip(np.searchsorted(live,m),1,len(live)-1)
    dist=np.minimum(abs(live[i]-m),abs(live[i-1]-m))
    lo=np.searchsorted(live,m-5); hi=np.searchsorted(live,m+5)
    lam=np.maximum(hi-lo,0.5)/10.0           # CC captions per second around the place
    p0=p0loc(lam); b=np.digitize(dist,BINS)-1
    r=np.arange(len(m))
    p1=q*G[b]+(1-q)*p0[r,b]
    return float(np.log(p1/p0[r,b]).sum())
def search(live,sv,now):
    diff=(sv[None,:]-live[:,None]).ravel()
    b=np.round(diff/0.2).astype(np.int64)
    u,c=np.unique(b,return_counts=True)
    cand=u[np.argsort(-c)[:150]]*0.2
    cand=np.unique(np.round(np.concatenate([cand+k for k in np.arange(-0.3,0.31,0.1)]),2))
    sc=np.array([llr(live,sv,d,now) for d in cand])
    j=int(np.argmax(sc)); d=cand[j]
    far=np.abs(cand-d)>3
    return d,sc[j],(sc[far].max() if far.any() else -99)
def run(ccf,svf,offset,A,B,trials=150,seed=2,step=10):
    cc=starts(ccf,True); sv=np.sort(starts(svf)+offset)
    rng=random.Random(seed); res=[];wrong=0;never=0;wrongs=[]
    for _ in range(trials):
        P=rng.uniform(cc[0]-30,cc[-1]-400)
        locked=None
        for now in range(step,900,step):
            live=cc[(cc>=P)&(cc<=P+now)]-P
            if len(live)<3: continue
            d,b,s2=search(live,sv,now)
            if b>=A and b-s2>=B:
                locked=(now,len(live),d);break
        if not locked: never+=1;continue
        now,k,d=locked
        first=cc[cc>=P][0]-P
        ok=abs(d-(P+offset))<=1.0
        if not ok: wrong+=1; wrongs.append((round(P),now,round(d-P-offset,1)))
        res.append((now-first,k,now))
    res.sort()
    q=lambda p: res[int(p*(len(res)-1))]
    print(f"  {ccf[:2]} A={A} B={B}: locked {len(res)}/{trials}, never {never}, WRONG {wrong} {wrongs[:4]} | "+
          ' | '.join(f"{int(p*100)}%: {q(p)[0]:.0f} s ({q(p)[1]} CC)" for p in (0.5,0.9,0.95,1.0)),flush=True)
if __name__=='__main__':
    a=sys.argv
    A,B=(float(a[4]),float(a[5])) if len(a)>5 else (8,4)
    run(a[1],a[2],float(a[3]),A,B)
