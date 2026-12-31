import re,sys
idx=0
report=None
for line in open(sys.argv[1]):
 if 'drains by reason/s:' in line:
  report=re.search(r'ReleaseMem=(\d+) \(([\d.]+)%\)',line)
 if line.startswith('Frame stats: '):
  idx+=1
  if report and '; 0 shader/pipeline compiles' in line and int(re.search(r'(\d+) draws/frame',line)[1])>6000:
   freq=int(report[1])
   print(idx,round(freq/float(line.split()[2])),round(10000*float(report[2])/freq))
  report=None
