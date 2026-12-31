"""Generate paired C++ fixtures from the two revisions. No device binary required."""
import subprocess as sp
from pathlib import Path
import sys
root=Path(__file__).resolve().parents[2]
v=Path('gpu/shadps4/video_core')
out=Path(sys.argv[1])
out.mkdir(exist_ok=True,parents=True)
def src(name,old=False):
    if old:return sp.check_output(['git','show','577b34e:'+str(v/name)],cwd=root,text=True)
    return (root/v/name).read_text()

def stream(old):
    b=src('buffer_cache/buffer.cpp',old)
    body=b[b.index('bool StreamBuffer::PrepareMap'):b.index('std::pair<u8*, u64> StreamBuffer::Map')]
    body+=b[b.index('std::optional<u64> StreamBuffer::Reserve'):b.index('} // namespace VideoCore')]
    return body.replace('StreamBuffer::','Before::' if old else 'After::')
(out/'streams.inc').write_text(stream(True)+stream(False))
(out/'before.h').write_text(src('renderer_vulkan/gow208_descriptor.h',True).replace('namespace Gow208','namespace Before'))
stubs=(root/'tests/r208/work.cpp.in').read_text()
(out/'stubs.h').write_text(stubs.split('#include "run.inc"')[0])

# Use the final Desc61 from the actual Android patch chain.
rel=v/'renderer_vulkan/gow61_desc.h'
if (out/rel).exists(): raise ValueError('Use an empty fixture directory')
for line in (root/'tools/android/bionic/build_gpu.sh').read_text().splitlines():
    if '=tools/android/bionic/gow2018-' in line and line.strip().endswith('.patch'):
        path=root/line.split('=')[-1]
        if str(rel) in path.read_text():
            sp.run(['git','apply','--include='+str(rel),path],cwd=out,check=True)
(out/'gow61_desc.h').write_text((out/rel).read_text())
for name in ['stream','draw']:
    sp.run(['g++','-std=c++20','-O3','-I',out,'-I',root/v/'renderer_vulkan',root/f'tests/r249/{name}.cpp','-o',out/name],check=True)
