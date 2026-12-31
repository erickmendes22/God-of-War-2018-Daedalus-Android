"""Read paired host trial outputs in the supplied directory."""
import csv,sys,statistics as s
from pathlib import Path
root=Path(sys.argv[1])
def samples(name):
 return [list(map(float,line.split())) for line in (root/name).read_text().splitlines()]
def stats(rows):
 delta=[r[-2]-r[-1] for r in rows]
 q=s.quantiles(delta,n=10,method='inclusive')
 return [len(delta),*[round(v,5) for v in (s.median(r[-2] for r in rows),s.median(r[-1] for r in rows),s.median(delta),q[0],q[-1])],sum(x>0 for x in delta)]
with (root/'R252-CPU.csv').open('w',encoding='utf-8-sig') as f:
 w=csv.writer(f)
 w.writerow(['Perfil','Janela','Desenhos','Teste de CPU','Pares','Antes_ms','Depois_ms','Redução_mediana_pareada_ms','p10_ms','p90_ms','Pares melhores','Descritores por desenho no log','Descritores por desenho simulados','Omitidos log %','Omitidos simulação %'])
 for device,label in [('807b','8 Elite'),('9cd2','8 Gen 3')]:
  data=samples(device+'.run')
  for n,repeat,change,avg,j in samples(device+'.in'):
   rows=[x for x in data if x[0]==j]
   assert len(rows)==55
   w.writerow([label,int(j),int(n),'B - montagem de descritores',*stats(rows),round(avg,2),round(s.mean(x[2] for x in rows),2),round(100*repeat*(1-change),2),round(100*s.mean(x[3] for x in rows),2)])
   if device=='807b':
    for b in (1,48):
     rows=[x for x in samples('wait') if x[0]==j and x[1]==b]
     assert len(rows)==21
     w.writerow([label,int(j),int(n),f'A - espera com {b} pacote(s)',*stats(rows)])
