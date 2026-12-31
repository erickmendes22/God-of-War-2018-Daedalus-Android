"""Host unit of the native slot resolver. Uses capture metadata, no GPU timing."""
import sys,subprocess, tempfile,struct
from pathlib import Path
root=Path(__file__).resolve().parents[2]
sys.path.insert(0,str(root/'scripts'))
import pipelines174 as p
src=(root/'gpu/shadps4/video_core/renderer_vulkan/gow175_offline.inc').read_text()
test=r'''
#include <format>
#include <filesystem>
#include <fstream>
#include <vector>
#include <type_traits>
#include <cstring>
#include <unordered_map>
#include <cassert>
#include <cstdint>
using u32=uint32_t;using u8=uint8_t;using u64=uint64_t;
namespace fmt {using std::format;}
namespace Serialization {constexpr u32 ShaderMetaVersion=12;u32 GowShaderVersion(){return 142;}}
u64 HashCombine(u64 seed,u64 perm){return seed^(perm+0x9e3779b9ULL+(seed<<12)+(seed>>4));}
''' +src[src.index('struct Stage {'):src.index('inline bool RebuildBank229')]+r'''
int main(int argc,char**argv) {
    Slots230 s;assert(s.Index(argv[1]));
    std::ofstream report(std::string(argv[3])+".out");
    unsigned count=0,reused=0,newslot=0,blocked=0;
    std::ifstream list(argv[3]);
    u64 seed,id;u32 perm;size_t len;
    while(list>>seed>>perm>>len) {
        id=HashCombine(seed,perm);
        auto base=std::filesystem::path(argv[2]);
        auto bin=base/fmt::format("{:#018x}_{}.spv",seed,perm);
        auto meta=base/fmt::format("{:#018x}.meta",id);
        std::vector<u32> data(std::filesystem::file_size(bin)/4);
        std::vector<u8> spec(len);
        std::ifstream m(meta,std::ios::binary),b(bin,std::ios::binary);
        m.seekg(24);
        assert(m.read((char*)spec.data(),spec.size()));
        assert(b.read((char*)data.data(),data.size()*4));
        u32 chosen=perm;u64 out=id;bool reuse=false;
        ++count;
        if(!s.Resolve(seed,id,spec,data,chosen,out,reuse)){++blocked;continue;}
        report<<id<<" "<<out<<"\n";
        assert(chosen!=perm && out==HashCombine(seed,chosen));
        if(reuse){
            ++reused;
            data[0]^=1;
            assert(!s.Resolve(seed,id,spec,data,chosen,out,reuse));
        } else {
            ++newslot;
            for(auto slot:s.slots.at(seed))assert(chosen!=slot.perm);
        }
    }
    std::printf("conflicts=%u identical=%u free=%u deferred=%u\n",count,reused,newslot,blocked);
}
'''
with tempfile.TemporaryDirectory() as td:
 d=Path(td)
 (d/'host.cpp').write_text(test)
 subprocess.run(['g++','-std=c++20','-O2',d/'host.cpp','-o',d/'host'],check=True)
 import zipfile,json
 folders=[]
 for z in map(Path,sys.argv[1:]):
  with zipfile.ZipFile(z) as archive:
   m=json.loads(archive.read('recipes174.json'))
  count,key=p.install(z,d,m['title'],m['version'])
  folders.append(p.pending(d/key,m['title'],m['version']))
 for dst,source in [(folders[0],folders[1]),(folders[0],folders[2]),(folders[1],folders[0])]:
  tasks=[]
  for mod in source.glob('*.spv'):
   seed,perm=mod.stem.split('_')
   seed,perm=int(seed,16),int(perm)
   name=f'0x{p.stage_id(seed,perm):016x}.meta'
   if not (dst/name).exists():continue
   a,b=(x.joinpath(name).read_bytes() for x in (dst,source))
   if a[36:316]!=b[36:316] or a[24:36]==b[24:36] or struct.unpack_from('<I',b,40)[0]!=1:continue
   assert not any(b[452:468])
   n=468
   for stride in [16,24,8,1]:
    size=struct.unpack_from('<Q',b,n)[0];n+=8+size*stride
   assert n<len(b)-10336
   tasks.append(f'{seed} {perm} {n-24}')
  (d/'list').write_text('\n'.join(tasks))
  subprocess.run([d/'host',dst,source,d/'list'],check=True)
  passed={int(line.split()[0]) for line in (d/'list.out').read_text().splitlines()}
  collisions={p.stage_id(*map(int,t.split()[:2])) for t in tasks}
  before=after=0
  for k in p.index(source).keys()-p.index(dst).keys():
   ids=set(struct.unpack_from('<Q' if k.startswith('c_') else '<6Q',(source/k).read_bytes(),8))
   before+=not bool(ids&collisions)
   after+=not bool(ids&(collisions-passed))
  print('pairwise binding-only pass',before,after,'delta',after-before,flush=True)
