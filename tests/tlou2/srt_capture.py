"""Exercise the exact local SRT capture path without game data."""
from pathlib import Path
import subprocess
import tempfile

root=Path(__file__).resolve().parents[2]
src=(root/'gpu/shadps4/video_core/renderer_vulkan/vk_rasterizer.cpp').read_text()
begin=src.index('static void CaptureReplayShader(u64 hash,VAddr addr) {')
end=src.index('\nstatic void CaptureSimulation',begin)
regs=(root/'gpu/shadps4/video_core/amdgpu/regs_shader.h').read_text()
bi=regs[regs.index('struct BinaryInfo {'):regs.index('enum class FpRoundMode')]
pre=r'''
#include <algorithm>
#include <array>
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <string>
#include <vector>
using u8=uint8_t; using u32=uint32_t; using u64=uint64_t; using VAddr=uintptr_t;
namespace AmdGpu {
'''+bi+r'''
}
struct { bool trace=true; u64 start=1; std::string dir; } probe17;
namespace Shader::Tlou2 { bool Enabled(){return true;} }
namespace Core {
struct Memory {
    VAddr address{}; u64 size{};
    static Memory* Instance(){static Memory m;return &m;}
    u64 ClampRangeSize(VAddr a,u64 requested){
        return a==address?std::min(requested,size):0;
    }
};
}
namespace fmt {
std::string format(const char*,u64 hash){
    char result[40];std::snprintf(result,sizeof(result),"/%016llx.gcn",(unsigned long long)hash);
    return result;
}
}
'''
post=r'''
int main(int argc,char** argv){
    assert(argc==2); probe17.dir=argv[1];
    std::array<u32,128> code{};
    auto* memory=Core::Memory::Instance();
    memory->address=reinterpret_cast<VAddr>(code.data());memory->size=sizeof(code);
    AmdGpu::BinaryInfo bi{};
    bi.signature=bi.signature_ref;bi.length=32;bi.shader_hash=0x12345678;
    code[0]=0xbeeb03ff;code[1]=3;
    std::memcpy(code.data()+8,&bi,sizeof(bi));
    const auto path=[&](u64 hash){return probe17.dir+fmt::format("",hash);};
    CaptureReplayShader(bi.shader_hash,memory->address);
    assert(std::filesystem::file_size(path(bi.shader_hash))==32);
    // A wrong metadata hash or a truncated mapping must not produce output.
    CaptureReplayShader(0x99,memory->address);
    assert(!std::filesystem::exists(path(0x99)));
    bi.shader_hash=0x87654321;
    std::memcpy(code.data()+8,&bi,sizeof(bi));
    memory->size=24;
    CaptureReplayShader(bi.shader_hash,memory->address);
    assert(!std::filesystem::exists(path(bi.shader_hash)));
    memory->size=sizeof(code);
    // Nonstandard length token: scan a bounded mapping for exact metadata.
    code[0]=0;
    CaptureReplayShader(bi.shader_hash,memory->address);
    assert(std::filesystem::file_size(path(bi.shader_hash))==32);
    // No capture unless explicitly requested.
    probe17.trace=false;bi.shader_hash=0x77;
    std::memcpy(code.data()+8,&bi,sizeof(bi));
    CaptureReplayShader(bi.shader_hash,memory->address);
    assert(!std::filesystem::exists(path(bi.shader_hash)));
}
'''
with tempfile.TemporaryDirectory() as tmp:
    cpp=Path(tmp)/'capture.cpp';exe=Path(tmp)/'capture'
    cpp.write_text(pre+src[begin:end]+post)
    subprocess.run(['c++','-std=c++20','-O2',str(cpp),'-o',str(exe)],check=True)
    subprocess.run([str(exe),tmp],check=True)
print('SRT capture: exact metadata, bounded fallback, truncated mapping and opt-in OK')
