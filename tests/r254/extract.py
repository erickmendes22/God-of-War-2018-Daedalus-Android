import re,csv,sys,statistics as s
from pathlib import Path
def match(p,t):
 m=re.search(p,t)
 return float(m[1]) if m else 0.
def parse(p,res):
 a=Path(p).read_text().split("Frame stats: ")
 prev=[0]*5
 for j in range(1,len(a)):
  w=a[j-1];after=a[j];f=after.splitlines()[0]
  frames=match(r'GOW copy wait frames=(\d+)',w)
  if not frames:continue
  dr=match(r'gow3:DrawRec cpu=([\d.]+)ms',after)
  gc=match(r'GpuComm cpu=([\d.]+)ms',after)
  draw=match(r'(\d+) draws/frame',f)
  vals=re.findall(r'GOW61_DESC calls=(\d+) writes=(\d+) possible=(\d+) omitted=(\d+) partial=(\d+)',w)
  last=list(map(int,vals[-1])) if vals else prev
  calls,writes,_,omit,partial=[(x-y)/frames for x,y in zip(last,prev)];prev=last
  sam=re.findall(r'texture sets: (\d+) hits, (\d+) misses',w)
  hits=sum(int(x) for x,y in sam);miss=sum(int(y) for x,y in sam)
  rate=hits/(hits+miss) if hits+miss else 0
  sets=(hits+miss)/(262144*len(sam))*draw if sam else 0
  binds=re.findall(r'GOW45 binds draws=(\d+) saved=(\d+) depth=(\d+) mrt5=(\d+)',w)
  def norm(i):return sum(int(x[i]) for x in binds)/max(1,sum(int(x[0]) for x in binds))*draw
  vs=re.findall(r'GOW131 descriptor stage=(VS|FS) frames=120 stages=(\d+) buffers=(\d+)',w)
  bufs=sum(int(x[2]) for x in vs)/max(1,sum(int(x[1]) for x in vs if x[0]=='VS'))*draw
  fps=float(f.split()[0]);inline=match('sampled-wall=([0-9.]+)ms',after)/frames
  yield dict(res=res,window=j,frames=frames,fps=fps,comp=match(r'(\d+) shader/pipeline compiles',f),draw=draw,DrawRec_ms=dr/frames,GpuComm_ms=gc/frames,inline_wall=inline,inline_calls=match(r'inline-constant-copies=(\d+)',after)/frames,sets=sets,hit=rate,miss=sets*(1-rate),buffers=bufs,desc_calls=calls,writes=writes,kept=writes-omit,depth=norm(2),mrt5=norm(3),binds=draw-norm(1),packets=match(r'Draw pipe: (\d+) draws/s',w)/fps,drains=match(r'(\d+) drains/s that waited',w)/fps,wallB=match(r'stage B busy ([\d.]+)%',w)*10/fps,waitA=match(r'stage A waited ([\d.]+)%',w)*10/fps,sync=match(r'(\d+) recorder syncs',f)/frames)
if __name__=='__main__':
 data=[d for p,r in zip(sys.argv[1:],[480,360]) for d in parse(p,r)]
 with open('windows.csv','w') as f:
  w=csv.DictWriter(f,data[0]);w.writeheader();w.writerows(data)
 for x in data:
  print('%d %2d %2d %4d %5.2f %4.2f %4d %4d %5d %6d %5d %5d %4d %4d %4d %4d'%tuple(x[k] for k in 'res window comp draw DrawRec_ms inline_wall sets miss buffers writes kept depth mrt5 binds packets drains'.split()))
