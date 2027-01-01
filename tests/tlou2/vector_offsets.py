"""Test the portable walker's exact composite-extract cases with small IR stand-ins."""
from pathlib import Path
import tempfile, subprocess, re

root = Path(__file__).resolve().parents[2]
source = (root/'gpu/shadps4/shader_recompiler/ir/passes/flatten_extended_userdata_pass.cpp').read_text()
a = source.index('    case IR::Opcode::CompositeExtractU32x2:', source.index('static bool ComputeOffset(SrtProgram& p,'))
cases = source[a:source.index('    case IR::Opcode::ConvertF32F16:', a)]
ops = list(dict.fromkeys(re.findall(r'IR::Opcode::(\w+)',cases)))
assert len(ops)==12
code = r"""
#include <cassert>
#include <cstdio>
#include <cstdint>
namespace Shader::Tlou2 {bool active=true; bool Enabled(){return active;}}
namespace IR {
enum class Opcode {""" + ','.join(ops) + r""",LoadBuffer};
enum class Type {U32};
struct Inst;
struct Value {
    Inst* ptr{}; unsigned bits{};
    bool IsImmediate()const{return !ptr;}
    unsigned U32()const{assert(!ptr);return bits;}
    IR::Type Type()const{return IR::Type::U32;}
    Inst* TryInst()const{return ptr;}
};
struct Inst {
    Opcode op; unsigned n; Value args[4]{};
    Value Arg(unsigned i){assert(i<n);return args[i];}
    Opcode GetOpcode(){return op;}
    unsigned NumArgs(){return n;}
};
}
struct Pass {unsigned opBlocked{};};
bool EmitOperand(unsigned& p,Pass&,IR::Value v){p=v.U32();return true;}
bool walk(IR::Inst* inst,unsigned& p,Pass& pass_info){
    switch(inst->GetOpcode()){
""" + cases + r"""
    default:return false;
    }
}
int main(){
    unsigned p=0,count=0;
    Pass pass;
    for(unsigned op=0;op<6;op++){
        unsigned width=2+op%3;
        IR::Inst producer{IR::Opcode(op+6),width};
        for(unsigned i=0;i<width;i++) producer.args[i].bits=0xabc0+i;
        IR::Inst extract{IR::Opcode(op),2,{{&producer},{}}};
        for(unsigned i=0;i<width;i++){
            extract.args[1].bits=i;
            assert(walk(&extract,p,pass)&&p==0xabc0+i);
            count++;
        }
        extract.args[1].bits=width;
        assert(!walk(&extract,p,pass));
        extract.args[1]={&producer};
        assert(!walk(&extract,p,pass));
        extract.args[1]={};
        Shader::Tlou2::active=false;
        assert(!walk(&extract,p,pass));
        Shader::Tlou2::active=true;
        producer.op=IR::Opcode::LoadBuffer;
        assert(!walk(&extract,p,pass));
    }
    assert(count==18 && pass.opBlocked==6);
    puts("18 vector components and 24 negative cases OK");
}
"""
with tempfile.TemporaryDirectory() as tmp:
    exe=Path(tmp)/'vector'
    subprocess.run(['c++','-std=c++20','-O2','-x','c++','-','-o',str(exe)],input=code,text=True,check=True)
    subprocess.run([exe],check=True)
