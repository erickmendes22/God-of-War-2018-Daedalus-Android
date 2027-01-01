"""Exercise SMRD table and the actual cache-op branches without an Android device."""
from pathlib import Path
import subprocess,tempfile
d=Path(__file__).resolve().parents[2]/'gpu/shadps4/shader_recompiler/frontend'
def part(path,a,b):
 s=(d/path).read_text()
 i=s.index(a)
 return s[i:s.index(b,i)]
table=part('format.cpp','constexpr std::array<InstFormat, 32> InstructionFormatSMRD','constexpr std::array<InstFormat, 59>')
src=r'''
#include <array>
#include <cassert>
#include <cstdio>
using u32=unsigned;
enum class InstClass {Undefined,ScalarMemUt,ScalarMemRd};
enum class InstCategory {Undefined,ScalarMemory};
enum class ScalarType {Undefined,Any,Float32,Uint32,Uint64};
enum class OpcodeMap {OP_MAP_SMRD=1586};
enum class Opcode {S_DCACHE_INV_VOL=1615,S_DCACHE_INV=1617};
'''+part('decode.h','struct InstFormat {','InstEncoding GetInstructionEncoding')+table+r'''
struct {int count{}; void DeviceMemoryBarrier(){count++;}} ir;
struct Inst {Opcode opcode;u32 src_count=1,dst_count=1;};
void decode(Inst& m_instruction,u32 op){
'''+part('decode.cpp','    m_instruction.opcode = static_cast<Opcode>(op + static_cast<u32>(OpcodeMap::OP_MAP_SMRD));','    m_instruction.src[0].field')+'''
    assert(false);
}
void emit(Inst inst){
    switch(inst.opcode){
'''+part('translate/scalar_memory.cpp','    case Opcode::S_DCACHE_INV:', '    case Opcode::S_MEMTIME:')+'''
    default: assert(false);
    }
}
int main(){
    for(u32 op : {29u,31u}){
        const auto fmt=InstructionFormatSMRD[op];
        assert(fmt.src_type!=ScalarType::Undefined && fmt.dst_type!=ScalarType::Undefined);
        assert(!fmt.src_count && !fmt.dst_count && fmt.inst_category==InstCategory::ScalarMemory);
        for(unsigned bits=0;bits<256;bits++){
            Inst i{};
            decode(i,((0xc0000000u|(op<<22)|bits)>>22)&31);
            assert(!i.src_count && !i.dst_count && u32(i.opcode)==1586+op);
            emit(i);
        }
    }
    assert(ir.count==512 && InstructionFormatSMRD[30].dst_type==ScalarType::Uint64);
    puts("SMRD 29/31: 512 decodes, no literal or fake register, device barriers OK");
}
'''
with tempfile.TemporaryDirectory() as td:
 exe=Path(td)/'test'
 subprocess.run(['c++','-std=c++20','-x','c++','-','-o',exe],input=src,text=True,check=True)
 subprocess.run([exe],check=True)
