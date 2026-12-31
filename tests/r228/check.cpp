// SPDX-License-Identifier: GPL-2.0-or-later
// Provide the original classifier SPIR-V at runtime. No shader in the repository.
#include <cassert>
#include <fstream>
#include "gpu/shadps4/video_core/renderer_vulkan/gow57_schedule.h"
int main(int argc,char** argv) {
    if (argc!=3) return 2;
    std::ifstream in(argv[1],std::ios::binary);
    std::vector<uint32_t> code(28825);
    if (!in.read(reinterpret_cast<char*>(code.data()),code.size()*4) || in.peek()!=EOF) return 3;
    auto other=code;
    other.back()^=1;
    auto saved=other;
    assert(!Gow57::guardLightingRows(other) && other==saved);
    assert(Gow57::candidate(0x1c4a6ec1));
    Gow57::prepare(code,0x1c4a6ec1);
    assert(code.size()==28839 && code[3]==4488);
    auto once=code;
    Gow57::prepare(code,0x1c4a6ec1);
    assert(once==code);
    std::ofstream out(argv[2],std::ios::binary);
    return out.write(reinterpret_cast<const char*>(code.data()),code.size()*4) ? 0 : 4;
}
