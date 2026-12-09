#!/usr/bin/env python3
from pathlib import Path
import csv
import hashlib
import json
import numpy as np
import matplotlib
matplotlib.use('Agg')
import matplotlib.pyplot as plt
from matplotlib.colors import LinearSegmentedColormap, Normalize
from matplotlib.ticker import FixedLocator, FixedFormatter, NullLocator
from matplotlib.lines import Line2D

out=Path(__file__).resolve().parent
source=out.parent/'all-results.csv'
rows=list(csv.DictReader(source.open()))
lookup={(r['variant'],int(r['m']),int(r['k'])):int(r['cycles']) for r in rows if r['driver']=='rtlsim'}
shapes=[(int(r['m']),int(r['k'])) for r in rows if r['driver']=='rtlsim' and r['variant']=='baseline']
variants=['write-window','prefetch','epilogue','combined']
labels=['Output pipelining','Operand prefetch','Local activation / FP16','All three']
colors=['#4777b3','#c47b20','#8b5ba8','#008575']
markers=['s','^','o','D']
ratio=lambda v,m,k:lookup['baseline',m,k]/lookup[v,m,k]
plt.rcParams.update({'font.family':'DejaVu Sans','font.size':12,'axes.labelcolor':'#223944','text.color':'#223944','xtick.color':'#435b67','ytick.color':'#435b67'})
fig,axes=plt.subplots(1,2,figsize=(14.4,8.1),dpi=180)
fig.patch.set_facecolor('white')
fig.suptitle('Where each CMU optimization helps',x=.055,y=.96,ha='left',fontsize=23,fontweight='bold')
fig.text(.055,.9,'Speedup = original CMU cycles ÷ variant cycles · RTL simulation · four cores · whole device launch',fontsize=12,color='#49606d')
slices=[[(m,256) for m in [1,4,16,64,128]],[(1,k) for k in [64,256,1024,4096]]]
for panel,(ax,points) in enumerate(zip(axes,slices)):
 xs=[p[panel] for p in points]
 ax.set_xscale('log',base=2)
 ax.xaxis.set_major_locator(FixedLocator(xs));ax.xaxis.set_major_formatter(FixedFormatter([str(x) for x in xs]));ax.xaxis.set_minor_locator(NullLocator())
 ax.axhline(1,color='#6b7880',linestyle=(0,(4,3)),linewidth=1.4,zorder=1)
 for v,label,color,marker in zip(variants,labels,colors,markers):
  values=[ratio(v,*p) for p in points]
  ax.plot(xs,values,color=color,marker=marker,markersize=7,linewidth=3 if v=='combined' else 1.9,label=label,zorder=3 if v=='combined' else 2)
 ax.spines[['top','right']].set_visible(False)
 ax.spines[['bottom','left']].set_color('#b8c4ca')
 ax.grid(axis='y',color='#dfe6ea',linewidth=.75)
 ax.set_axisbelow(True)
 ax.set_ylabel('Speedup over original CMU (×)',labelpad=10)
 ax.tick_params(axis='both',length=0,pad=9)
 ax.set_xlabel('M · rows / batch size' if panel==0 else 'K · input width',labelpad=12)
 ax.set_title('Vary M, hold K = 256' if panel==0 else 'Vary K, hold M = 1',loc='left',fontsize=16,fontweight='bold',pad=20)
 if panel==0:
  ax.set_xlim(.8,220);ax.set_ylim(.94,4.25);ax.set_yticks([1,1.5,2,2.5,3,3.5,4])
  for v in ['combined','epilogue']:
   ax.annotate(f'{ratio(v,128,256):.2f}×',(128,ratio(v,128,256)),xytext=(9,0),textcoords='offset points',va='center',color=colors[variants.index(v)],fontweight='bold')
 else:
  ax.set_xlim(50,6900);ax.set_ylim(.98,1.64);ax.set_yticks([1,1.1,1.2,1.3,1.4,1.5,1.6])
  ax.annotate(f'{ratio("combined",1,4096):.2f}×',(4096,ratio('combined',1,4096)),xytext=(7,10),textcoords='offset points',color=colors[3],fontweight='bold')
  ax.annotate(f'{ratio("prefetch",1,4096):.2f}×',(4096,ratio('prefetch',1,4096)),xytext=(7,-16),textcoords='offset points',color=colors[1],fontweight='bold')
  ax.annotate('*',(64,ratio('epilogue',1,64)),xytext=(-12,8),textcoords='offset points',color=colors[2],fontsize=16)
handles,_=axes[0].get_legend_handles_labels()
handles.append(Line2D([],[],color='#6b7880',linestyle=(0,(4,3)),linewidth=1.4))
fig.legend(handles,labels+['Original CMU = 1×'],loc='upper left',bbox_to_anchor=(.05,.865),ncol=5,frameon=False,fontsize=11,handlelength=2.2,columnspacing=1.5)
fig.subplots_adjust(left=.075,right=.955,top=.72,bottom=.22,wspace=.28)
fig.text(.055,.125,'Markers are measured; lines guide the eye. Log-spaced x axes; separate y ranges. Slices cover 8 of 10 tested shapes.',fontsize=10.5,color='#49606d')
fig.text(.055,.085,'* Local activation at M=1, K=64: outputs pass; SimX/RTL timing gap is 5.40% (5% limit). Hidden/output widths = 64.',fontsize=10.5,color='#49606d')
fig.savefig(out/'ablation-slices-rtl.png',dpi=180)
fig.savefig(out/'ablation-slices-rtl.svg')
plt.close(fig)

fig,ax=plt.subplots(figsize=(11,7.8),dpi=180)
cmap=LinearSegmentedColormap.from_list('gain',['#eff8f5','#b4dfd4','#5ab5a0','#087865'])
norm=Normalize(1,4)
for i,(m,k) in enumerate(shapes):
 for j,v in enumerate(variants):
  value=ratio(v,m,k)
  color='#f7dec9' if value<1 else cmap(norm(value))
  ax.add_patch(plt.Rectangle((j-.48,i-.45),.96,.9,color=color,linewidth=0))
  label=f'{value:.3f}×' if value<1 else f'{value:.2f}×'
  if (m,k,v)==(1,64,'epilogue'):label+='*'
  ax.text(j,i,label,ha='center',va='center',fontsize=13,fontweight='bold' if v=='combined' else 'normal',color='white' if value>3 else '#193740')
ax.set_xlim(-.5,3.5);ax.set_ylim(9.5,-.5)
ax.set_xticks(range(4),['Output\npipelining','Operand\nprefetch','Local activation\n/ FP16','All three'],fontsize=12)
ax.xaxis.tick_top();ax.tick_params(length=0,pad=12)
ax.set_yticks(range(10),[f'{m} × {k}' for m,k in shapes]);ax.set_ylabel('M × K',labelpad=16)
for s in ax.spines.values():s.set_visible(False)
fig.suptitle('All measured CMU ablations',x=.055,y=.97,ha='left',fontsize=21,fontweight='bold')
fig.text(.055,.91,'RTL speedup over original CMU · baseline = 1× · four cores · whole launch',fontsize=11,color='#49606d')
fig.subplots_adjust(left=.16,right=.97,top=.79,bottom=.14)
fig.text(.055,.065,'Each column adds only the named feature, except “All three.” Orange marks a slowdown.',fontsize=10.5,color='#49606d')
fig.text(.055,.03,'* Correct output; epilogue-only M1/K64 misses the SimX/RTL timing-parity limit (5.40% versus 5%).',fontsize=10.5,color='#49606d')
fig.savefig(out/'ablation-all-shapes-rtl.png',dpi=180)
fig.savefig(out/'ablation-all-shapes-rtl.svg')

records=[]
for m,k in shapes:
 r={'m':m,'k':k,'driver':'rtlsim','original_cmu_cycles':lookup['baseline',m,k]}
 for v in variants:
  r[v+'_cycles']=lookup[v,m,k];r[v+'_speedup']=ratio(v,m,k)
 records.append(r)
with (out/'ablation-rtl.csv').open('w',newline='') as f:
 w=csv.DictWriter(f,fieldnames=records[0],lineterminator='\n');w.writeheader();w.writerows(records)
(out/'ablation-plot-provenance.json').write_text(json.dumps({'source':str(source.relative_to(out.parents[3])),'source_sha256':hashlib.sha256(source.read_bytes()).hexdigest(),'driver':'rtlsim','ratio':'original CMU cycles / variant cycles','slice_pairs':slices,'pairs_not_in_slices':[[33,192],[128,4096]],'independent_panel_y_axes':True,'pairwise_optimization_combinations_measured':False},indent=2)+'\n')
print('Created RTL slice figure, all-shape heatmap, CSV, and provenance.')
