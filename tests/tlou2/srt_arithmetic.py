"""Compare exact scalar descriptor operations to an optional Git baseline."""
import argparse
import ast
from pathlib import Path
import subprocess
import tempfile

root=Path(__file__).resolve().parents[2]
parser=argparse.ArgumentParser()
parser.add_argument('--baseline',help='Git revision for the old production walker')
args=parser.parse_args()
header='gpu/shadps4/shader_recompiler/ir/passes/srt_arm64.h'
source='gpu/shadps4/shader_recompiler/ir/passes/flatten_extended_userdata_pass.cpp'
fixture=next(ast.literal_eval(node.value) for node in ast.parse(
    (root/'tests/tlou2/srt_computed.py').read_text()).body
    if isinstance(node,ast.Assign) and any(isinstance(t,ast.Name) and t.id=='fixture'
    for t in node.targets))
checks=r'''
int main() {
    u32 root[16]{10,20,30,40,50,60,70,80};
    u32 flat[64]{};
    std::copy_n(root,16,flat);
    // R54's old OpBitFieldUExtract masks width 32 to 0, giving root[0]
    // instead of root[3]. R55 routes this operation through the exact walker.
    const std::vector<u32> full{SrtMagic,OpImm,3,OpImm,0,OpImm,32,
#ifdef BASELINE
        OpBitFieldUExtract,
#else
        OpBitFieldExactU,
#endif
        OpCopyDyn,16,OpEnd};
    RunSrtProgram(full.data(),root,flat);
    std::printf("full_width_result=%u expected=40\n",flat[16]);
#ifdef BASELINE
    assert(flat[16]==10);
    return 0;
#else
    assert(flat[16]==40);
    assert(Compile(full).empty());
    // Signed field -1 plus 4 is offset 3; arithmetic right shift of -4
    // plus 4 is offset 3. Boolean XOR selects offset 3.
    const std::vector<u32> code{SrtMagic,
        OpImm,15,OpImm,0,OpImm,4,OpBitFieldExactS,OpImm,4,OpAdd,OpCopyDyn,17,
        OpImm,0xfffffffcu,OpImm,2,OpArithmeticShift,OpImm,4,OpAdd,OpCopyDyn,18,
        OpImm,1,OpImm,0,OpLogicalXor,OpImm,3,OpImm,1,OpSelectU32,OpCopyDyn,19,OpEnd};
    RunSrtProgram(code.data(),root,flat);
    assert(flat[17]==40 && flat[18]==40 && flat[19]==40);
    assert(Compile(code).empty());
    // Exhaust all legal field widths/offsets for representative bit patterns.
    unsigned comparisons=0;
    for(u32 word: {0u,1u,0xffffffffu,0x80000000u,0x12345678u,0x87654321u}) {
        for(u32 offset=0;offset<32;++offset) for(u32 width=0;width<=32-offset;++width) {
            const u64 base=u64(word) >> offset;
            const u64 mod=u64(1)<<width;
            const u64 expected=base%mod;
            for(auto op:{OpBitFieldExactU,OpBitFieldExactS}) {
                u32 vals[]{word,offset,width};u32 n=3;
                assert(EvaluateOffset(op,vals,n) && n==1);
                int64_t number=int64_t(expected);
                if(op==OpBitFieldExactS && width && expected>=mod/2)
                    number-=int64_t(mod);
                assert(vals[0]==u32(number));++comparisons;
            }
        }
    }
    std::printf("exact_field_comparisons=%u mismatches=0\n",comparisons);
#endif
}
'''
def run(revision=None):
    with tempfile.TemporaryDirectory() as tmp:
        d=Path(tmp)
        def read(path):
            if revision:
                return subprocess.check_output(['git','-C',str(root),'show',revision+':'+path],text=True)
            return (root/path).read_text()
        src=read(source)
        start=src.index('void RunSrtProgram(const u32* code,')
        end=src.index('\n} // namespace Shader',start)
        h=d/'shader_recompiler/ir/passes/srt_arm64.h'
        h.parent.mkdir(parents=True)
        h.write_text(read(header))
        cpp=d/'fixture.cpp'
        cpp.write_text('#include <cstdio>\n'+fixture+src[start:end]+checks)
        exe=d/'fixture'
        cmd=['c++','-std=c++20','-O2','-I',str(d),str(cpp),'-o',str(exe)]
        if revision:cmd.insert(1,'-DBASELINE')
        subprocess.run(cmd,check=True)
        subprocess.run([str(exe)],check=True)
if args.baseline:run(args.baseline)
run()
