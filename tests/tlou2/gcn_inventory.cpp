// SPDX-License-Identifier: GPL-2.0-or-later
// Local-only inventory of user-supplied captures. No shader bytes are emitted.
#include "shader_recompiler/frontend/decode.h"
#include <fstream>
#include <vector>
#include <cstdio>
using namespace Shader::Gcn;
int main(int argc,char**argv){
    for(int i=1;i<argc;++i){
        std::ifstream in(argv[i],std::ios::binary|std::ios::ate);
        if(!in)return 2;
        const auto len=in.tellg();
        if(len<8||len%4||len>262144)return 3;
        std::vector<u32> words(size_t(len)/4);
        in.seekg(0);in.read(reinterpret_cast<char*>(words.data()),len);
        const auto* end=words.data()+words.size();
        GcnCodeSlice slice(words.data(),end);
        GcnDecodeContext decoder;
        unsigned total=0,scalar=0,scalarbuf=0,raw=0,addr64=0;
        while(slice.position()<end){
            auto op=decoder.decodeInstruction(slice);
            ++total;
            switch(op.opcode){
            case Opcode::S_LOAD_DWORD:case Opcode::S_LOAD_DWORDX2:case Opcode::S_LOAD_DWORDX4:
            case Opcode::S_LOAD_DWORDX8:case Opcode::S_LOAD_DWORDX16:++scalar;break;
            case Opcode::S_BUFFER_LOAD_DWORD:case Opcode::S_BUFFER_LOAD_DWORDX2:
            case Opcode::S_BUFFER_LOAD_DWORDX4:case Opcode::S_BUFFER_LOAD_DWORDX8:
            case Opcode::S_BUFFER_LOAD_DWORDX16:++scalarbuf;break;
            case Opcode::BUFFER_LOAD_DWORD:case Opcode::BUFFER_LOAD_DWORDX2:
            case Opcode::BUFFER_LOAD_DWORDX3:case Opcode::BUFFER_LOAD_DWORDX4:
                ++raw;addr64+=op.control.mubuf.addr64;break;
            default:break;
            }
        }
        if(slice.position()!=end)return 4;
        std::printf("%s,%u,%u,%u,%u,%u\n",argv[i],total,scalar,scalarbuf,raw,addr64);
    }
}
