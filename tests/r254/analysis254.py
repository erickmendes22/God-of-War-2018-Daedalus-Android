import numpy as np,csv
a=np.genfromtxt('windows.csv',delimiter=',',names=True)
m=np.median
for res in (480,360):
 z=a[(a['res']==res)&(a['comp']==0)]
 s=z[(z['draw']>=1400)&(z['window']>=3)]
 l=s[(s['draw']<=2000)&(s['fps']>=55)]
 h=s[s['draw']>6000]
 for d in (l,l[l['window']<=6],l[l['window']>6],h):
  print(res,d['window'].astype(int),sum(d['frames']),*[round(m(d[i]),3) for i in 'draw DrawRec_ms inline_wall inline_calls miss kept depth mrt5 GpuComm_ms'.split()])
 print('delta/1000',(m(h['DrawRec_ms'])-m(l['DrawRec_ms']))*1000/(m(h['draw'])-m(l['draw'])))
 for v in (s,s[s['draw']<=6000],s[s['window']!=9]):
  p=np.polyfit(v['draw']/1000,v['DrawRec_ms'],1)
  print(len(v),p,np.mean(abs(np.polyval(p,v['draw']/1000)-v['DrawRec_ms'])),np.polyval(p,6.656))
 for base in (0,z['DrawRec_ms'][z['draw'].argmin()],1.889):
  if base==0 and res==480:continue
  b=l[l['window']<=6]
  unit=m((b['DrawRec_ms']-b['inline_wall']-base)/b['draw'])
  print('anchor',base,unit*1000,unit*m(h['draw']),m(h['DrawRec_ms'])-base-unit*m(h['draw'])-m(h['inline_wall']))
 for d in h:
  print(int(d['window']),*[round(d[i],3) for i in 'draw DrawRec_ms inline_wall miss kept'.split()],round(d['DrawRec_ms']-m(l['DrawRec_ms']),2))
t=np.loadtxt('timings.txt');b=np.loadtxt('stats.txt')
with open('results.csv','w') as out:
 w=csv.writer(out);w.writerow('draw boundary eligible calls individual_ms grouped_ms reuse_ms gain_total_ms gain_reuse_ms p10_reuse p90_reuse gain_material_ms gain_matrix_ms cost_matrix_ms cost_material_ms fewer_materials_pct fewer_views_pct fewer_checks_pct'.split())
 for j in [1,0,8]:
  for n in [6918,6907,6656,6442,6218,6505,8395,0]:
   x=t[(t[:,2]==j)&((t[:,0]==n) if n else ((t[:,0]<8000)&(t[:,0]!=6505)))]
   y=b[(b[:,2]==j)&((b[:,0]==n) if n else ((b[:,0]<8000)&(b[:,0]!=6505)))]
   assert np.array_equal(x[::21,:3],y[:,:3])
   z=x[:,9]-x[:,11]
   row=[n,j,*m(x[:,[3,4,8,9,11]],axis=0),m(x[:,8]-x[:,11]),m(z),*np.percentile(z,[10,90]),*m(x[:,9,None]-x[:,[10,12,13,14]],axis=0),*m(100*(1-y[:,3:]/x[::21,5:8]),axis=0)]
   row=[round(k,4) for k in row];w.writerow(row)
   if not n or j==1:print(*row)
with open('comparison.csv','w') as out:
 w=csv.writer(out);w.writerow('res window frames draws real_ms anchor_ms simple_scaled_ms inline_proxy_ms residual_ms gain_synthetic_ms gain_matrix_only_ms gain_material_only_ms gain_with_batching_ms'.split())
 for r in (480,360):
  z=a[(a['res']==r)&(a['comp']==0)]
  l=z[(z['window']>=3)&(z['window']<=6)]
  base=z['DrawRec_ms'][z['draw'].argmin()]
  unit=m((l['DrawRec_ms']-l['inline_wall']-base)/l['draw'])
  for d in z[z['draw']>6000]:
   x=t[(t[:,0]==d['draw'])&(t[:,2]==1)]
   w.writerow([int(r),int(d['window']),int(d['frames']),int(d['draw']),*[round(v,4) for v in (d['DrawRec_ms'],base,unit*d['draw'],d['inline_wall'],d['DrawRec_ms']-base-unit*d['draw']-d['inline_wall'],m(x[:,9]-x[:,11]),m(x[:,9]-x[:,12]),m(x[:,9]-x[:,10]),m(x[:,8]-x[:,11]))]])
