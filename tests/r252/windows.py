"""Create per-window benchmark inputs from private cumulative descriptor totals."""
import re,sys
previous=None
base=None
index=0
for line in open(sys.argv[1]):
    if line.startswith("GOW61_DESC "):
        previous=tuple(map(int,re.findall(r'(?:calls|writes|omitted|partial)=(\d+)',line)))
    if not line.startswith('Frame stats: '): continue
    index+=1
    first=base
    base=previous
    if '; 0 shader/pipeline compiles' not in line or float(line.split()[2])>=30: continue
    draws=int(re.search(r'(\d+) draws/frame',line)[1])
    if not first or previous==first:
        print('No descriptor delta',index,file=sys.stderr)
        continue
    calls,writes,omitted,partial=[a-b for a,b in zip(previous,first)]
    reuse=max(partial/calls,omitted/writes)
    print(draws,reuse,1-omitted/writes/reuse,writes/calls,index)
