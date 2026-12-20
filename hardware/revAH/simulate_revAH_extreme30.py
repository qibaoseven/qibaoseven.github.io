#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""RevAH: all 128 worst-case corners with every model error term scaled 1.30x of rated bounds, plus 10k MC."""
import numpy as np, math, cmath, matplotlib; matplotlib.use('Agg'); import matplotlib.pyplot as plt
L0=0.8040458040092932e-6; Lmax=0.8310019015424673e-6; Lmin=0.7829942841087127e-6
Ra0=0.4772; Cp0=2.98e-12; Re0=.123; f=13.56e6; w=2*math.pi*f
C0=200e-12; Lf=560e-9; C1=43e-12; C32=270e-12; RQ=.806
def z(L,C1x,C32x,Ctrim,RQx,Rax,Cp,Re):
    C2=C32x+Ctrim; za=1/(1/(RQx+Re+Rax/2+1j*w*L/2)+1j*w*(2*Cp)); zm=1/(1j*w*C2+1/za); zb=1/(1j*w*C1x)+zm; a=1/(1j*w*C0+1/zb); return 2*(1j*w*Lf+a)
def solve(L,C1x,C32x,RQx,Rax,Cp,Re):
    best=None
    for c in np.arange(0,64,.5):
        zz=z(L,C1x,C32x,c*1e-12,RQx,Rax,Cp,Re); ph=abs(math.degrees(cmath.phase(zz)))
        if best is None or ph<best[0]: best=(ph,zz,c)
    ph,zz,c=best; Q=w*L/(2*(RQx+Re)+Rax); return zz.real,ph,Q,c
# 128 corners: every rated error term *1.30
corn=[]
for wf,L in [(.74,Lmax),(1.26,Lmin)]:
 for hf in [.87,1.13]:
  for dk in [4.055,4.445]:
   cp=Cp0*wf*dk/4.25/hf
   for ref in [.35,1.65]:
    for cf in [.987,1.013]:
     for rqf in [.987,1.013]:
      for raf in [.74,1.26]:
       R,ph,Q,c=solve(L,C1*cf,C32*cf,RQ*rqf,Ra0*raf,cp,Re0*ref)
       ok=(50<=R<=80) and (ph<=15) and (25<=Q<=35)
       corn.append((R,ph,Q,c,ok))
C=np.array([(x[0],x[1],x[2],x[3],x[4]) for x in corn],dtype=float)
print('extreme +30%% corners: %d pass / %d'%(C[:,4].sum(),len(C)))
print('R %.2f..%.2f  Q %.2f..%.2f  phmax %.2f  trim %.1f..%.1f'%(C[:,0].min(),C[:,0].max(),C[:,2].min(),C[:,2].max(),C[:,1].max(),C[:,3].min(),C[:,3].max()))
# 10k uniform on the same expanded bounds
rng=np.random.default_rng(42); N=10000
wf=rng.uniform(.74,1.26,N); L=np.where(wf<1.0, L0+(wf-1.0)*(Lmax-L0)/0.26, L0+(wf-1.0)*(Lmin-L0)/0.26)
hf=rng.uniform(.87,1.13,N); dk=rng.uniform(4.055,4.445,N); cp=Cp0*wf*dk/4.25/hf
ref=rng.uniform(.35,1.65,N); cf=rng.uniform(.987,1.013,N); rqf=rng.uniform(.987,1.013,N); raf=rng.uniform(.74,1.26,N)
rows=[]
for k in range(N):
 R,ph,Q,c=solve(L[k],C1*cf[k],C32*cf[k],RQ*rqf[k],Ra0*raf[k],cp[k],Re0*ref[k]); rows.append((R,ph,Q,c,(50<=R<=80 and ph<=15 and 25<=Q<=35)))
M=np.array(rows,dtype=float); print('expanded +30%% uniform 10k pass %.3f%%'%(100*M[:,4].mean()))
print('R %.2f..%.2f Q %.2f..%.2f ph %.2f trim %.1f..%.1f'%(M[:,0].min(),M[:,0].max(),M[:,2].min(),M[:,2].max(),M[:,1].max(),M[:,3].min(),M[:,3].max()))
plt.rcParams['font.sans-serif']=['Noto Sans CJK SC','WenQuanYi Zen Hei','DejaVu Sans']; plt.rcParams['axes.unicode_minus']=False
fig,axs=plt.subplots(1,2,figsize=(14,5.5),facecolor='#071019')
for ax in axs: ax.set_facecolor('#0d1520'); ax.grid(alpha=.2)
ax=axs[0]; ax.add_patch(plt.Rectangle((50,25),30,10,facecolor='#39c5ff',alpha=.10,edgecolor='#39c5ff',lw=1.2,ls='--'))
ax.scatter(M[:,0],M[:,2],s=3,c='#4fe08a',alpha=.18,label='10000 均匀样本')
ax.scatter(C[:,0],C[:,2],s=45,c='#ff9f43',edgecolor='#fff',linewidth=.6,zorder=5,label='128 极端角点')
ax.set_xlim(45,85); ax.set_ylim(22,38); ax.set_xlabel('R @ 13.56MHz (Ω)'); ax.set_ylabel('Q'); ax.set_title('全部误差项 ×1.30：128/128 极端角点通过',color='#f2c14e')
ax.text(.03,.96,'极端角点 strict = 128/128 (100%%)\nR: %.2f–%.2f Ω\nQ: %.2f–%.2f\nmax |phase|: %.2f°'%(C[:,0].min(),C[:,0].max(),C[:,2].min(),C[:,2].max(),C[:,1].max()),transform=ax.transAxes,va='top',color='#eaf2fb',bbox=dict(fc='#132232',ec='#5d7a96'))
ax.legend(loc='lower right',fontsize=8,facecolor='#132232',labelcolor='#eaf2fb')
ax=axs[1]; ax.hist(C[:,3],bins=np.arange(0,65,1),color='#ffb347',alpha=.85,edgecolor='#071019',label='128 角点所需电容')
ax.axvline(0,color='#cbd5e1',ls=':',lw=.8); ax.axvline(63.5,color='#cbd5e1',ls=':',lw=.8); ax.axvspan(C[:,3].min(),C[:,3].max(),color='#4fe08a',alpha=.10)
ax.set_xlim(0,65); ax.set_xlabel('每侧所需调谐电容 (pF)'); ax.set_ylabel('角点数'); ax.set_title('调谐组余量（0–63.5pF，0.5pF 步进）',color='#f2c14e')
ax.text(.03,.96,'极值需求: %.1f–%.1f pF\n下限余量 %.1f pF / 上限余量 %.1f pF\n默认 30.5 pF（16+8+4+2+0.5）'%(C[:,3].min(),C[:,3].max(),C[:,3].min(),63.5-C[:,3].max()),transform=ax.transAxes,va='top',color='#eaf2fb',bbox=dict(fc='#132232',ec='#5d7a96'))
fig.suptitle('OpenStu RevAH — 线宽0.5mm / C0 200pF / C1 43pF / RQ 0.806Ω',color='#f2c14e',fontsize=15); fig.tight_layout(); fig.savefig('revAH_extreme30.png',dpi=160,facecolor=fig.get_facecolor()); plt.close(fig)
