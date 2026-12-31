# Compare original and guarded modules passed as arguments. Requires NumPy.
import sys
import numpy as np
def run(file,w,h):
 a=np.fromfile(file,'<u4').tolist();i=5;ops=[]
 while i<len(a):
  n=a[i]>>16;op=a[i]&65535;assert n and i+n<=len(a)
  if op in (167,168,172,178,166):ops.append((op,a[i+2],a[i+3:i+n]))
  i+=n
 y,x=np.indices(((h+7)//8*8,(w+7)//8*8));valid=(x<w)&(y<h);even=(x%2==0)&(y%2==0)
 d={318:w,321:h,301:x,302:y,334:w*h*4,338:((w+1)//2)*((h+1)//2)*3,401:even,4437:even,4317:True}
 for o,k,args in ops:
  if k in (341,342,352):d[k]={178:np.less_equal,166:np.logical_or}[o](*(d[j] for j in args))
 assert np.array_equal(d[352],~valid)
 for fast in [True,False]:
  d[365]=fast;d[432]=not fast
  for j in (380,384,389,395,4394,4398,4407,4414):d[j]=(y*w+x)<w*h
  for o,k,args in ops:
   if k in (4485,4486,4487,381,385,390,396,402,4327,4395,4399,4408,4415,4438):d[k]={167:np.logical_and,168:np.logical_not}[o](*(d[j] for j in args))
  full=d[381] if fast else d[4395]
  half=d[402] if fast else d[4438]
  if file==sys.argv[2]:
   assert all(np.array_equal(d[j],valid) for j in ((381,385,390,396) if fast else (4327,4395,4399,4408,4415)))
   assert np.array_equal(half,valid&even)
  if fast:print(file,w,h,'collisions',int((full&~valid).sum()), 'valid',int((full&valid).sum()))
assert len(sys.argv)==3
for wh in [(107,60),(80,45),(95,53),(120,68),(160,90),(240,135),(128,72)]:
 for f in sys.argv[1:3]:run(f,*wh)
