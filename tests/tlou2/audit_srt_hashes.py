"""Inventory historical SRT diagnostics against local frame trace and reference source.
No game binaries or user logs are added to the repository. The CSV goes to stdout.
"""
import argparse
import collections
import csv
from pathlib import Path
import re
import sys

parser=argparse.ArgumentParser()
parser.add_argument('log',type=Path)
parser.add_argument('--passes',type=Path)
parser.add_argument('--linux-patch',type=Path)
args=parser.parse_args()
rows=collections.defaultdict(lambda:[0]*5)
pattern=re.compile(r'TLOU2 SRT: hash=(0x[\da-f]+) indexed=\d+ unresolved=(\d+) retries=\d+ '
                   r'phiResolved=\d+ phiBlocked=(\d+) cause=\S+ flatBlocked=(\d+) unsupported=(\d+)')
for h,u,p,f,o in pattern.findall(args.log.read_text(errors='replace')):
    if int(u):
        target=rows[int(h,16)]
        for i,n in enumerate((1,int(u),int(p),int(f),int(o))):target[i]+=n
events=collections.defaultdict(collections.Counter)
if args.passes:
    for stage,h,vs in re.findall(r'^#\d+ flip=\d+ (\w+) indirect=\d+ shader=([\da-f]+) vs=([\da-f]+)',
                                  args.passes.read_text(),re.M):
        events[int(h,16)][stage]+=1
        if int(vs,16):events[int(vs,16)]['vertex']+=1
refs=collections.defaultdict(set)
if args.linux_patch:
    for literal in re.findall(r'0x([\da-fA-F]{8,16})(?![\da-fA-F])',args.linux_patch.read_text()):
        h=int(literal,16)
        if h>0xffffffff:refs[h&0xffffffff].add(h)
out=csv.writer(sys.stdout)
out.writerow(('hash','occurrences','unresolved','phi','flat','unsupported','trace_fragment_or_compute','trace_vertex','linux_full_hash','linux_suffix_candidates'))
for h,r in sorted(rows.items()):
    trace=events.get(h&0xffffffff,{})
    candidates=refs[h&0xffffffff]
    out.writerow((f'{h:016x}',*r,sum(trace.get(k,0) for k in ('graphics','compute')),trace.get('vertex',0),
                  int(h in candidates),' '.join(f'{x:016x}' for x in sorted(candidates))))
print(f'{len(rows)} unique hashes, {sum(r[1] for r in rows.values())} pre-DCE reads; '
      '32-bit trace suffixes and Linux suffix candidates are not full-hash proof.',file=sys.stderr)
