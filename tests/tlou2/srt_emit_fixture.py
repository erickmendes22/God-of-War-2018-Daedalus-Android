"""Use the production ARM operand emitter even when the test host is x86."""
from pathlib import Path
s = Path('shadps4/shader_recompiler/ir/passes/flatten_extended_userdata_pass.cpp').read_text()
start = s.index('using SrtProgram = std::vector<u32>;')
end = s.index('static bool ComputeOffset(SrtProgram& p, PassInfo& pass_info, const IR::Value& off_dw) {', start)
print('#include "shader_recompiler/ir/passes/srt_arm64.h"')
print('''namespace ArmFixture { using namespace Shader; using namespace Shader::Arm64Srt; struct PassInfo {
    u32 dst_off_dw=16;
    std::unordered_set<IR::Inst*> non_scalar_reads;
    std::vector<Info::ScalarTable> scalar_tables;
    void* GetUsesAsPointer(IR::Inst*) { return nullptr; }
};''')
print(s[start:end])
print('''
#undef ABORT_ON_FAILURE
static bool ComputeOffset(SrtProgram& p, PassInfo&, const IR::Value& value) {
    if (value.Inst()->GetOpcode()!=IR::Opcode::GetUserData) return false;
    p.insert(p.end(), {OpUserData, static_cast<u32>(value.Inst()->Arg(0).ScalarReg())});
    return true;
}
static u16 GetFlatbufOffset(const IR::Inst* inst) { return inst->Flags<u16>(); }
static void SetFlatbufOffset(IR::Inst* inst,u16 offset) { inst->SetFlags(offset); }
static void VisitPointer(const IR::Value&, IR::Inst*, PassInfo&, SrtProgram&, SrtProgress&) { std::abort(); }
''')
begin=s.index('static bool SnapshotBoundedScalar(')
end=s.index('static void VisitPointer(',begin)
print(s[begin:end])
begin=s.index('static bool VisitComputedPointer(')
end=s.index('static void GenerateSrtProgram(',begin)
print(s[begin:end])
print('}')
s=Path('shadps4/shader_recompiler/ir/passes/resource_patching_pass.cpp').read_text()
begin=s.index('struct TableMatch {')
end=s.index('static void DescribeTableValue(',begin)
print('#include "shader_recompiler/ir/passes/resource_pass.h"')
print('#include "shader_recompiler/ir/srt_gvn_table.h"')
print('namespace TableFixture { using namespace Shader; using namespace Shader::Optimization;')
print(s[begin:end])
print('}')

s=Path('shadps4/shader_recompiler/ir/passes/resource_patching_pass.cpp').read_text()
begin=s.index('SharpLocation SharpLocationFromSource(')
end=s.index('template <typename T>',begin)
print('namespace SharpFixture { using namespace Shader;')
print(s[begin:end])
print('}')
import subprocess
baseline = 'cfa6c9d'
def previous(path):
    r=subprocess.run(['git','show',f'{baseline}:gpu/{path}'],capture_output=True,text=True)
    return r.stdout if r.returncode==0 else None
prior = previous('shadps4/shader_recompiler/ir/passes/tlou2_buffer_phi.h')
prior_sharp = previous('shadps4/shader_recompiler/ir/passes/resource_patching_pass.cpp')
if prior and prior_sharp:
    print('#define TLOU2_BASELINE_R55 1')
    print('namespace BaselineR55 { using namespace Shader; using Shader::Tlou2::Enabled;')
    print(prior[prior.index('inline IR::Value SelectBufferValue('):prior.index('// Bachata')])
    start = prior_sharp.index('SharpLocation SharpLocationFromSource(')
    print(prior_sharp[start:prior_sharp.index('template <typename T>',start)])
    print('}')

# Previous public source, available in a normal repository checkout.
raw = subprocess.run(['git','show','f3c0bda066cead4ff6830d93e776eadccfede8c9:gpu/shadps4/shader_recompiler/ir/passes/tlou2_raw_srt.h'],
                     capture_output=True,text=True)
if raw.returncode==0:
    print('#define TLOU2_BASELINE_R56 1')
    print('namespace RawR56 { using namespace Shader; using Shader::Tlou2::Enabled; using Shader::Tlou2::BoundScalarTable;')
    print(raw.stdout.split('namespace Shader::Tlou2 {',1)[1].rsplit('} // namespace Shader::Tlou2',1)[0])
    print('}')

raw = subprocess.run(['git','show','3f5076e8c196edfbc5a3139f15cffc2911f2e783:gpu/shadps4/shader_recompiler/ir/passes/tlou2_raw_srt.h'],
                     capture_output=True,text=True)
if raw.returncode==0:
    print('#define TLOU2_BASELINE_R57 1')
    print('namespace RawR57 { using namespace Shader; using Shader::Tlou2::Enabled; using Shader::Tlou2::BoundScalarTable;')
    print(raw.stdout.split('namespace Shader::Tlou2 {',1)[1].rsplit('} // namespace Shader::Tlou2',1)[0])
    print('}')

raw = subprocess.run(['git','show','6d8ac3370dc1a66105875f4eca17a2b9d3070d56:gpu/shadps4/shader_recompiler/ir/passes/tlou2_raw_srt.h'],
                     capture_output=True,text=True)
if raw.returncode==0:
    print('#define TLOU2_BASELINE_R58 1')
    print('namespace RawR58 { using namespace Shader; using Shader::Tlou2::Enabled; using Shader::Tlou2::BoundScalarTable;')
    print(raw.stdout.split('namespace Shader::Tlou2 {',1)[1].rsplit('} // namespace Shader::Tlou2',1)[0])
    print('}')

raw = subprocess.run(['git','show','2ddc854f8c374f88dc09bd6977d1e5f27b38ef3b:gpu/shadps4/shader_recompiler/ir/passes/tlou2_raw_srt.h'],
                     capture_output=True,text=True)
if raw.returncode==0:
    print('#define TLOU2_BASELINE_R59 1')
    print('namespace RawR59 { using namespace Shader; using Shader::Tlou2::Enabled; using Shader::Tlou2::BoundScalarTable;')
    print(raw.stdout.split('namespace Shader::Tlou2 {',1)[1].rsplit('} // namespace Shader::Tlou2',1)[0])
    print('}')
