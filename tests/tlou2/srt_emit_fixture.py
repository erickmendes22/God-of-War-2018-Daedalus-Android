"""Use the production ARM operand emitter even when the test host is x86."""
from pathlib import Path
s = Path('shadps4/shader_recompiler/ir/passes/flatten_extended_userdata_pass.cpp').read_text()
start = s.index('using SrtProgram = std::vector<u32>;')
end = s.index('static bool ComputeOffset(SrtProgram& p, PassInfo& pass_info, const IR::Value& off_dw) {', start)
print('#include "shader_recompiler/ir/passes/srt_arm64.h"')
print('namespace ArmFixture { using namespace Shader; using namespace Shader::Arm64Srt; struct PassInfo {};')
print(s[start:end])
print('''
#undef ABORT_ON_FAILURE
static bool ComputeOffset(SrtProgram& p, PassInfo&, const IR::Value& value) {
    if (value.Inst()->GetOpcode()!=IR::Opcode::GetUserData) return false;
    p.insert(p.end(), {OpUserData, static_cast<u32>(value.Inst()->Arg(0).ScalarReg())});
    return true;
}
}
''')
