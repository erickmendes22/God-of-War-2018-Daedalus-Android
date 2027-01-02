"""Compile the exact prior per-vertex load body against the current helper."""
import subprocess
import tempfile
from pathlib import Path

root = Path(__file__).resolve().parents[2]
path = 'gpu/shadps4/shader_recompiler/backend/spirv/emit_spirv_context_get_set.cpp'
old = subprocess.check_output(['git', 'show', '2001c4b96440b0aeb7de8f4c36c1d9a9a7cb7fac:' + path],
                              cwd=root, text=True)
start = old.index('            if (param.is_array) {', old.index('Id EmitGetAttribute('))
end = old.index('            } else {\n                ASSERT(!param.is_loaded);', start)
body = old[start:].split('{', 1)[1].split('            } else {\n                ASSERT(!param.is_loaded);',1)[0]
assert end > start
header = (root/'gpu/shadps4/shader_recompiler/backend/spirv/tlou2_per_vertex.h').read_text()
helper = header[header.index('template <typename Context'):header.rindex('} // namespace')]
fixture = r'''
#include <cassert>
#include <array>
#include <cstdint>
#include <cstdlib>
using u32=uint32_t;
#define ASSERT(x) assert(x)
struct Param {
    u32 id=100,pointer_type=1,component_type=2,num_components=1;
    std::array<u32,3> id_array{200,300,400}; bool is_loaded=false;
};
struct Ctx {
    u32 indices=0,extracts=0;
    u32 ConstU32(u32 n){return n;}
    u32 OpCompositeExtract(u32,u32 id,u32 c){++extracts;return id+c;}
    u32 OpAccessChain(u32,u32 id,u32 v){indices=1;return id+v;}
    u32 OpAccessChain(u32,u32 id,u32 v,u32 c){indices=2;return id+v+c;}
    u32 OpLoad(u32,u32 ptr){return ptr;}
};
'''
fixture += 'u32 prior(Ctx& ctx,const Param& param,u32 comp,u32 index){\n' + body + '\n}\n'
fixture += helper
fixture += r'''
int main(int argc,char** argv) {
    Param p{};Ctx ctx{};
    p.num_components=atoi(argv[1]);p.is_loaded=atoi(argv[2]);
    const bool old=atoi(argv[3]);
    auto value=old?prior(ctx,p,0,1):ReadPerVertexParam(ctx,p,0,1);
    assert(value==(p.is_loaded?300u:101u));
    assert(ctx.indices==(p.is_loaded?0u:p.num_components==1?1u:2u));
    assert(ctx.extracts==u32(p.is_loaded&&p.num_components>1));
}
'''
with tempfile.TemporaryDirectory() as tmp:
    c=Path(tmp)/'test.cpp'; exe=Path(tmp)/'test'
    c.write_text(fixture)
    subprocess.run(['c++','-std=c++20',str(c),'-o',str(exe)],check=True)
    for loaded in (0,1):
        assert subprocess.run([str(exe),'1',str(loaded),'1'],capture_output=True,cwd=tmp).returncode!=0
        subprocess.run([str(exe),'1',str(loaded),'0'],check=True,cwd=tmp)
        for comps in (2,3,4):
            subprocess.run([str(exe),str(comps),str(loaded),'1'],check=True,cwd=tmp)
            subprocess.run([str(exe),str(comps),str(loaded),'0'],check=True,cwd=tmp)
print('R60 scalar KHR and AMD paths abort; R61 both pass; six vector controls preserved')
