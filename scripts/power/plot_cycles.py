#!/usr/bin/env python3
"""Figures for a cycles.py capture (run in ~/ngm, numpy + matplotlib).

  plot_cycles.py TAG   ->  TAG_cycles.png, TAG_battery_life.png

Sleep level = mean of the sleep segments; charge per wake = integral above
the sleep level, so the range offset cancels. Battery life assumes 800 mAh
and nothing awake between wakes. Titles name the 2026-12-10 setup: edit them
for another run. On a host whose ~/.local numpy is 2.x but matplotlib was
built for 1.x, run with PYTHONNOUSERSITE=1.
"""
import numpy as np, json, matplotlib
matplotlib.use('Agg')
import matplotlib.pyplot as plt
FS=50e3; C='#257de0'; INK='#0b0b0b'; INK2='#666666'; GRID='#e7e7e7'; AX='#c2c2c2'; REF='#c2c2c2'
plt.rcParams.update({'font.size':10,'axes.edgecolor':AX,'axes.labelcolor':INK2,'xtick.color':INK2,'ytick.color':INK2,'axes.spines.top':False,'axes.spines.right':False})
import sys; tag=sys.argv[1] if len(sys.argv)>1 else 'cyc1a'
raw=np.memmap(tag+'.bin',dtype='<f4',mode='r'); i=np.asarray(raw[1::2])*1e3; n=len(i)
b=500; k=n//b; im=i[:k*b].reshape(k,b); m,lo,hi=im.mean(1),im.min(1),im.max(1); low=m<8
E=[(x/100,'S' if low[x+1] else 'W') for x in np.flatnonzero(np.diff(low.astype(int)))]
wakes=[t for t,s in E if s=='W']; sleeps=[(t,t2) for (t,s),(t2,_) in zip(E,E[1:]) if s=='S']
slp=np.mean([i[int((a+2)*FS):int((b2-2)*FS)].mean() for a,b2 in sleeps])

fig,ax=plt.subplots(4,1,figsize=(12,15),gridspec_kw={'height_ratios':[1.1,0.9,1,0.9]})
fig.subplots_adjust(hspace=0.5,top=0.9,left=0.08,right=0.97,bottom=0.04)
fig.suptitle('Kit2 deep-sleep cycles on the R&S NGM201: FastLog 50 kS/s, 1 A range, 24.7 M samples in 495 s',x=0.08,ha='left',fontsize=14,color=INK,fontweight='bold')
fig.text(0.08,0.925,f'Five cycles of 60 s deep sleep and a timer wake, battery connector at 4.07 V. hello_eink 0.3.2, Zephyr 4.6 (image r2). Sleep level {slp:.2f} mA.',color=INK2,ha='left')
t=np.arange(len(m))*0.01
a=ax[0]; a.fill_between(t,np.clip(lo,0.1,None),hi,color=C,alpha=0.25,lw=0); a.plot(t,np.clip(m,0.1,None),color=C,lw=0.9)
a.set_yscale('log'); a.set_ylim(0.3,1500); a.set_xlim(0,t[-1])
a.set_title('A. The whole capture: 10 ms mean (line) and min–max (band), log scale',loc='left',color=INK,fontsize=11)
a.set_ylabel('Current (mA)'); a.set_xlabel('Time (s)'); a.grid(axis='y',color=GRID,lw=0.6)
for s0,s1 in sleeps: a.text((s0+s1)/2,600,'sleep',ha='center',color=INK2,fontsize=9)
for w in wakes: a.text(w+1,600,'wake',ha='left',color=INK2,fontsize=9)
c0=int(30*FS); tt=np.arange(int(0.002*FS))/FS*1e3
a=ax[1]; a.plot(tt,i[c0:c0+len(tt)],color=C,lw=1,marker='o',ms=3)
a.axhline(slp,color=INK2,lw=0.8,ls='--'); a.text(tt[-1],slp+0.3,f'mean {slp:.2f} mA',ha='right',color=INK2,fontsize=9)
a.set_xlim(0,tt[-1]); a.set_ylim(0,10)
a.set_title('B. Deep sleep at full resolution, 2 ms (one dot per sample, 20 µs apart): pulses at 7.25 kHz, 0.6 to 8.3 mA',loc='left',color=INK,fontsize=11)
a.set_ylabel('Current (mA)'); a.set_xlabel('Time (ms)'); a.grid(axis='y',color=GRID,lw=0.6)
T=12; bb=int(FS*0.01); W=[]
for w in wakes:
    seg=i[int((w-0.5)*FS):int((w+T)*FS)]; kk=len(seg)//bb; W.append(seg[:kk*bb].reshape(kk,bb).mean(1))
L=min(len(x) for x in W); W=np.array([x[:L] for x in W]); tw=np.arange(L)*0.01-0.5
a=ax[2]; a.fill_between(tw,W.min(0),W.max(0),color=C,alpha=0.25,lw=0); a.plot(tw,np.median(W,0),color=C,lw=1)
a.set_xlim(-0.5,T); a.set_ylim(0,max(250,W.max()*1.05))
a.set_title(f'C. The {len(wakes)} wakes on top of each other: median of 10 ms means (line), range across wakes (band)',loc='left',color=INK,fontsize=11)
a.set_ylabel('Current (mA)'); a.set_xlabel('Time since wake (s)'); a.grid(axis='y',color=GRID,lw=0.6)
a=ax[3]; Q=[]
for w in wakes:
    seg=i[int(w*FS):int((w+T)*FS)]-slp; q=np.cumsum(seg)/FS/3600; Q.append(q[::500])
Q=np.array([x[:min(len(y) for y in Q)] for x in Q]); tq=np.arange(Q.shape[1])*0.01
for q in Q: a.plot(tq,q,color=C,lw=0.9,alpha=0.8)
q9=Q[:,int(9/0.01)]
a.axvline(9,color=REF,lw=0.8,ls='--'); a.text(9.1,0.02,'frame on the glass (≈8–9 s)',color=INK2,fontsize=9)
a.set_xlim(0,T); a.set_ylim(0,Q.max()*1.1)
a.set_title(f'D. Charge per wake above the sleep level, one line per wake: {q9.mean():.3f} mAh at 9 s (range {q9.min():.3f}–{q9.max():.3f})',loc='left',color=INK,fontsize=11)
a.set_ylabel('Charge (mAh)'); a.set_xlabel('Time since wake (s)'); a.grid(axis='y',color=GRID,lw=0.6)
fig.savefig(tag+'_cycles.png',dpi=120,facecolor='white')

# battery life
cap=800.0; qw=q9.mean(); N=np.linspace(1,60,300)
life=lambda c,q: c/(slp+q*60/N)/24
fig2,a=plt.subplots(figsize=(11,6.2)); fig2.subplots_adjust(top=0.84,left=0.08,right=0.95,bottom=0.1)
fig2.suptitle('Kit2 battery life on 800 mAh, from the measured sleep current and charge per wake',x=0.08,ha='left',fontsize=14,color=INK,fontweight='bold')
fig2.text(0.08,0.875,f'Sleep {slp:.2f} mA, wake to frame {qw:.3f} mAh. Band: 90–100 % of the capacity usable. Awake time between wakes not included.',color=INK2,ha='left')
a.fill_between(N,life(0.9*cap,qw),life(cap,qw),color=C,alpha=0.2,lw=0); a.plot(N,life(cap,qw),color=C,lw=2)
a.axhline(cap/slp/24,color=INK2,lw=0.8,ls='--'); a.text(60,cap/slp/24+0.3,f'sleep alone: {cap/slp/24:.1f} days',ha='right',color=INK2,fontsize=9)
a.axhline(3,color=INK2,lw=0.8,ls=':'); a.text(60,3.3,'target: 3 days',ha='right',color=INK2,fontsize=9)
for n_ in (1,2,5,10,15,30):
    d=cap/(slp+qw*60/n_)/24; a.plot([n_],[d],'o',color=C,ms=8,mec='white',mew=2)
    a.text(n_+0.8,d-0.9,f'{n_} min: {d:.1f} d',color=INK,fontsize=9)
a.set_xlim(0,61); a.set_ylim(0,16); a.set_xlabel('Wake interval (minutes)'); a.set_ylabel('Battery life (days)'); a.grid(axis='y',color=GRID,lw=0.6)
fig2.savefig(tag+'_battery_life.png',dpi=120,facecolor='white')
print('slp %.3f qw %.4f'%(slp,qw)); print([ (n_, round(cap/(slp+qw*60/n_)/24,1)) for n_ in (1,2,5,10,15,30)])
