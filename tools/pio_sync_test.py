"""Simulates the PIO programs sync.pio, text_line.pio and vbi on a made-up sync signal
(sampled in 0.1 us steps) with disturbances from the color burst and chroma.
Usage: python3 pio_sync_test.py"""
import random
from collections import Counter
random.seed(5)
H=63.556
def build(glitch=True, fields=6):
    sig=[1]*500; truth=[]   # truth: (start_us, kind)
    for f in range(fields):
        seg=[('eq',H/2)]*6+[('br',H/2)]*6+[('eq',H/2)]*6+[('hs',H)]*253+([('hs',H/2)] if f%2 else [])
        for kind,dur in seg:
            n=int(round(dur*10)); low={'eq':23,'br':int((H/2-4.7)*10),'hs':47}[kind]
            s=[0]*low+[1]*(n-low)
            truth.append((len(sig)/10,kind))
            if kind=='hs' and glitch:
                # color burst: a train of short low peaks (0.1 us every 0.28 us) 5.3-7.8 us after the sync
                if random.random()<0.5:
                    q=53.0
                    while q<78: s[int(q)]=0; q+=2.8
                # chroma in the picture: a train of 1-8 us somewhere in the picture
                if random.random()<0.3:
                    q=random.uniform(110,n-120); e=q+random.uniform(10,80)
                    while q<e: s[int(q)]=0; q+=2.8
            sig.extend(s)
    return sig,truth
def pio(prog, wrap_from, sig, step):   # step = number of 0.1 us steps per cycle (float)
    pc=0;x=0;y=0;isr=0;fifo=[];t=0.0;n=len(sig);M=0xFFFFFFFF;ev=[]
    def p(): return sig[min(int(t),n-1)]
    while t<n-2:
        op,a,d=prog[pc]; nxt=pc+1
        if op=='jp':
            if p(): nxt=a
        elif op=='jx':
            if x: nxt=a
            x=(x-1)&M
        elif op=='j': nxt=a
        elif op=='mov':
            dst,src=a; v={'~null':M,'x':x,'y':y,'~x':(~x)&M,'~y':(~y)&M}[src]
            if dst=='x': x=v
            else: y=v
        elif op=='in': isr=((isr<<16)|(x&0xFFFF))&M
        elif op=='push': fifo.append((isr,t/10)); isr=0
        elif op=='w':
            while p()!=a and t<n-2: t+=step
        elif op=='ev': ev.append(t/10)
        t+=step*(1+d)
        if pc==wrap_from and nxt==pc+1: nxt=0
        pc=nxt
    return fifo,ev
sig,truth=build()
# sync.pio (10 MHz = 1 step/cycle)
S=[('mov',('x','~null'),0),('jp',3,0),('j',4,0),('jx',1,0),
   ('mov',('y','x'),0),('jp',16,3),('jp',16,3),('jp',16,0),('mov',('x','~null'),0),
   ('jp',11,0),('jx',9,0),
   ('mov',('x','~x'),0),('in',16,0),('mov',('x','~y'),0),('in',16,0),('push',None,0),
   ('push',None,0),('mov',('x','y'),0),('j',1,0)]
fifo,_=pio(S,15,sig,1.0)
# calibration: end-to-end time against loops
import statistics as st
rows=[];prev=None;gl=0
for v,t in fifo:
    if v==0: gl+=1; continue
    l=v>>16;h=v&0xFFFF
    if prev is not None: rows.append(((t-prev[0])*10-2*(h+l), gl))
    prev=(t,); gl=0
clean=[r for r,g in rows if g==0]
print('fixed time per pulse without disturbance (cycles): median %.1f min %.1f max %.1f'%(st.median(clean),min(clean),max(clean)))
med=[(r-st.median(clean))/g for r,g in rows if g>0]
print('extra cycles per disturbance: median %.1f'%st.median(med))
# width: compare with the true low times
hs_w=[ (v>>16)*0.2 for v,t in fifo if v and (v>>16)*0.2>3]
print('hs low loops*0.2: median %.2f -> offset %.2f'%(st.median(hs_w),4.7-st.median(hs_w)))
print('words',len(fifo),'disturbances',sum(1 for v,t in fifo if v==0),'real',sum(1 for v,t in fifo if v))
print('true pulses',len(truth))
# text_line 150 MHz: 1/15 steps/cycle
T=[('w',1,0),('w',0,5),('jp',0,31),('nop',None,15),('jp',0,31),('nop',None,15),('jp',0,31),('nop',None,15),('jp',0,0),('ev',None,0),('j',0,0)]
_,ev=pio(T,99,sig,1/15)
print('text_line: accepted edges',len(ev),'(true',len(truth),')')
Vb=[('w',1,0),('w',0,0),('jp',0,2),('jp',0,2),('jp',0,2),('ev',None,0),('j',0,0)]
_,ev2=pio(Vb,99,sig,10/8.056)
print('vbi: accepted edges',len(ev2))
# check that text_line's edges are at true starts (+1.0 us)
st_s=[a for a,k in truth]
import bisect
wrong=0
for e in ev:
    i=bisect.bisect_right(st_s,e)-1
    if not (0<=e-st_s[i]<2.0): wrong+=1
print('text_line edges that are not at a true sync:',wrong)
