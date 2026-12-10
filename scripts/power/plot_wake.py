#!/usr/bin/env python3
"""Figure for one sleep/wake FastLog capture (wake1, 2026-12-10, 10 A range):
whole capture, the wake at 1 ms, 300 ms around the highest peak. Run in ~/ngm."""
import numpy as np, matplotlib
matplotlib.use('Agg')
import matplotlib.pyplot as plt
FS=50e3
raw=np.fromfile('wake1.bin',dtype='<f4'); i=raw[1::2]*1e3; n=len(i); t=np.arange(n)/FS
C='#257de0'; INK='#0b0b0b'; INK2='#666666'; GRID='#e7e7e7'; AX='#c2c2c2'
def env(x,b):
    k=len(x)//b; r=x[:k*b].reshape(k,b); return r.mean(1),r.min(1),r.max(1)
s0,s1=10.57,70.08; w=int(s1*FS)
plt.rcParams.update({'font.size':10,'axes.edgecolor':AX,'axes.labelcolor':INK2,'xtick.color':INK2,'ytick.color':INK2,'axes.spines.top':False,'axes.spines.right':False})
fig,ax=plt.subplots(3,1,figsize=(12,11),gridspec_kw={'height_ratios':[1.1,1,1]})
fig.subplots_adjust(hspace=0.55,top=0.86,left=0.08,right=0.97,bottom=0.06)
fig.suptitle('Kit2, one deep-sleep cycle on the R&S NGM201: FastLog at 50 kS/s, 7.5 M samples in 150 s',x=0.08,ha='left',fontsize=14,color=INK,fontweight='bold')
fig.text(0.08,0.915,'Battery connector at 4.15 V, 10 A range. hello_eink 0.3.2, Zephyr 4.6 (image r2). Same trace at three zoom levels.',color=INK2,ha='left')
b=int(FS*0.01); m,lo,hi=env(i,b); tb=np.arange(len(m))*0.01
a=ax[0]; a.fill_between(tb,np.clip(lo,0.1,None),hi,color=C,alpha=0.25,lw=0); a.plot(tb,np.clip(m,0.1,None),color=C,lw=1)
a.set_yscale('log'); a.set_ylim(0.1,1500); a.set_xlim(0,t[-1])
a.set_title('A. The whole capture: 10 ms mean (line) and min–max (band), log scale',loc='left',color=INK,fontsize=11)
a.set_ylabel('Current (mA)'); a.set_xlabel('Time (s)'); a.grid(axis='y',color=GRID,lw=0.6)
pre=i[:int(s0*FS)].mean(); slp=i[int((s0+2)*FS):int((s1-2)*FS)].mean(); post=i[w+int(40*FS):].mean()
for x0,x1,txt in ((0,s0,f'awake\n{pre:.0f} mA avg'),(s0,s1,f'deep sleep 60 s\n{slp:.1f} mA avg (10 A range: too coarse here)'),(s1+12,t[-1],f'awake again\n{post:.0f} mA avg')):
    a.text((x0+x1)/2,600,txt,ha='center',va='center',color=INK,fontsize=9)
a.axvline(s1,color=INK2,lw=0.8,ls='--'); a.text(s1+0.5,0.15,'timer wake',color=INK2,fontsize=9)
T=14; seg=i[w-int(0.5*FS):w+int(T*FS)]; b=int(FS*0.001); m,lo,hi=env(seg,b); tb=np.arange(len(m))*0.001-0.5
a=ax[1]; a.fill_between(tb,lo,hi,color=C,alpha=0.25,lw=0); a.plot(tb,m,color=C,lw=0.8)
a.set_xlim(-0.5,T); a.set_ylim(0,700)
q8=i[w:w+int(8*FS)].sum()/FS/3600
a.set_title(f'B. The wake, first {T} s: 1 ms mean and min–max. Charge to the first frame (≈8 s): {q8:.2f} mAh',loc='left',color=INK,fontsize=11)
a.set_ylabel('Current (mA)'); a.set_xlabel('Time since wake (s)'); a.grid(axis='y',color=GRID,lw=0.6)
pk=w+int(np.argmax(i[w:w+int(T*FS)])); c0=pk-int(0.15*FS); c1=pk+int(0.15*FS)
tc=(np.arange(c0,c1)-pk)/FS*1e3
a=ax[2]; a.plot(tc,i[c0:c1],color=C,lw=0.7)
a.set_xlim(tc[0],tc[-1]); a.set_ylim(0,max(700,i[c0:c1].max()*1.08))
a.set_title(f'C. 300 ms around the highest peak ({i[pk]:.0f} mA, {(pk-w)/FS:.2f} s after wake): every sample, 20 µs apart',loc='left',color=INK,fontsize=11)
a.set_ylabel('Current (mA)'); a.set_xlabel('Time from the peak (ms)'); a.grid(axis='y',color=GRID,lw=0.6)
fig.savefig('wake1.png',dpi=130,facecolor='white')
print('peak at', (pk-w)/FS, 's', i[pk], 'mA; q8', q8)
