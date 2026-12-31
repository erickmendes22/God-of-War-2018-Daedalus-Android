import sys,collections
rows=[];active=False;ids={}
for l in open(sys.argv[1]):
 if l.startswith('#'):
  active='flip=1 graphics' in l
  if active:rows.append([])
 elif active and l.startswith('  input '):
  rows[-1].append(ids.setdefault(l.strip(),len(ids)+1))
assert len(rows)==8395
with open('inputs.txt','w') as f:
 for r in rows:print(len(r),*r,file=f)
