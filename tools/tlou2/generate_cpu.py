"""Compile local GCN captures to a private header, for the next native build."""
from pathlib import Path
import re, sys, tempfile, subprocess
tools=Path(__file__).resolve().parent
target=tools.parents[1]/'gpu/shadps4/video_core/cpu_shaders/generated'
suffixes={'8989f8c7','83ee2788','d04cad4c','3b7d8946','707feedc','9a12474b'}
sources={}
with tempfile.TemporaryDirectory() as temp:
    for f in sorted(Path(sys.argv[1]).glob('*.gcn')):
        if not re.fullmatch('[0-9a-f]{16}',f.stem) or f.stem[-8:] not in suffixes: continue
        if not (8<=f.stat().st_size<=262144 and f.stat().st_size%4==0): raise ValueError(f.name)
        dst=Path(temp)/f.name
        dst.write_bytes(f.read_bytes())
        subprocess.run([sys.executable,tools/'gdis.py',dst],check=True)
        r=subprocess.run([sys.executable,tools/'gcn2cpp.py',dst.with_suffix('.s'),'Local_'+f.stem],
                         check=True,capture_output=True,text=True)
        if '0 unknown kinds' not in r.stderr or re.search(r'^unknown ',r.stderr,re.M):
            raise ValueError(r.stderr[:500])
        # Bound both branch loops and loops fused by the translator.
        check='if (w.group->is_lost || !w.group->budget--) { w.group->is_lost=true; return; }'
        sources[f.stem]=re.sub(r'(?m)^( *L[0-9]+:;| *do \{) *$',r'\1 '+check,r.stdout)
if not sources: raise SystemExit('No supported local compute captures')
target.mkdir(exist_ok=True)
out=target/'kernels.inc'
with out.with_suffix('.tmp').open('w') as stream:
    for source in sources.values(): print(source,file=stream)
    print('namespace Gcn { inline auto LookupLocal(u64 h) -> void (*)(Wave&) { switch(h){',file=stream)
    for name in sources: print('case 0x'+name+'ULL: return Local_'+name+';',file=stream)
    print('default: return nullptr;} } }',file=stream)
out.with_suffix('.tmp').replace(out)
print('Local kernels:',len(sources))
