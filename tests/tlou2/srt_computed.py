"""Replay the production portable SRT interpreter on synthetic guest addresses."""
from pathlib import Path
import subprocess
import tempfile

root=Path(__file__).resolve().parents[2]
source=(root/'gpu/shadps4/shader_recompiler/ir/passes/flatten_extended_userdata_pass.cpp').read_text()
start=source.index('void RunSrtProgram(const u32* code,')
end=source.index('\n} // namespace Shader',start)
body=source[start:end]
fixture=r'''
#include <algorithm>
#include <atomic>
#include <cassert>
#include <cstring>
#include <unordered_map>
#include "shader_recompiler/ir/passes/srt_arm64.h"
using namespace Shader::Arm64Srt;
using u8=uint8_t; using u32=uint32_t; using u64=uint64_t;
namespace GowGraphicsLog { std::atomic_uint srtRuns{}; }
namespace Shader::Tlou2 {
bool Enabled(){return true;}
struct SrtScope { static constexpr bool current=false; };
}
std::unordered_map<u64,u32> guest;
template<class T> T ReadSrtWord(const u8* base,u32 offset,bool root) {
    if (!base) return 0;
    if(root){T value; std::memcpy(&value,base+offset,sizeof(value)); return value;}
    const u64 address=reinterpret_cast<u64>(base)+offset;
    u64 result=guest[address];
    if(sizeof(T)==8) result|=u64(guest[address+4])<<32;
    return T(result);
}
bool ReadSrtLine(const u8*,u32,u32*,u32){return false;}
#define UNREACHABLE_MSG(...) std::abort()
'''
checks=r'''
int main(){
    u32 root[16]{0xfffffffc,0xdeadbeef,8,0x12};
    u32 flat[64]{};
    std::copy_n(root,16,flat);
    flat[63]=0x13579bdf;
    guest[0x1300000004ull]=0x1234;
    guest[0x1300000008ull]=0x41;
    guest[0x4100001234ull]=0x8675309;
    // Nonadjacent SGPR pair, byte carry into the high word, and a dependent
    // pointer made from two earlier loads. The adjacent SGPR contains junk.
    std::vector<u32> code{
        SrtMagic,
        OpUserData,0,OpUserData,2,OpAdd,
        OpUserData,3,OpUserData,0,OpUserData,2,OpAdd,OpUserData,0,
        OpULessThan32,OpImm,1,OpImm,0,OpSelectU32,OpAdd,
        OpPushComputed,OpCopyImm,0,16,OpCopyImm,1,17,OpPop,
        OpFlat,16,OpFlat,17,OpPushComputed,OpCopyImm,0,18,OpPop,
        OpImm,0,OpImm,0,OpPushComputed,OpCopyImm,0,19,OpPop,
        OpEnd};
    assert(Compile(code).empty()); // portable-only; never run invalid native code
    RunSrtProgram(code.data(),root,flat);
    assert(flat[16]==0x1234 && flat[17]==0x41 && flat[18]==0x8675309);
    assert(flat[19]==0 && flat[63]==0x13579bdf);
    // Distinct per-draw user data must not reuse the previous addresses.
    root[3]=0x22; flat[3]=root[3];
    guest[0x2300000004ull]=0x4321; guest[0x2300000008ull]=0x42;
    guest[0x4200004321ull]=0x456;
    RunSrtProgram(code.data(),root,flat);
    assert(flat[18]==0x456 && flat[63]==0x13579bdf);
    const u32 malformed[]={SrtMagic,OpImm,1,OpPushComputed,OpEnd};
    RunSrtProgram(malformed,root,flat);
    assert(flat[63]==0x13579bdf);
}
'''
with tempfile.TemporaryDirectory() as tmp:
    cpp=Path(tmp)/'srt.cpp'; exe=Path(tmp)/'srt'
    cpp.write_text(fixture+body+checks)
    subprocess.run(['c++','-std=c++20','-O2','-I',str(root/'gpu/shadps4'),str(cpp),'-o',str(exe)],check=True)
    subprocess.run([str(exe)],check=True)
print('Computed SRT: nonadjacent words, carry, dependent pointer, null, redraw and native fallback OK')
