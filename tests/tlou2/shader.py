"""Compile the real dispatch and compare body against a CPU model of one lane."""
from pathlib import Path
import re,subprocess,sys,tempfile
root=Path(sys.argv[1])/'gpu/shadps4/shader_recompiler/frontend'
ops=re.findall(r'    (V_CMPX?_\w+_[IU]64) = (\d+) .*OpcodeMap',(root/'opcodes.h').read_text())
s=(root/'translate/vector_alu.cpp').read_text()
dispatch=''.join(re.findall(r'    case Opcode::V_CMPX?_\w+_[IU]64:\n        return V_CMP_U64\(.*?;\n',s))
body=s[s.index('void Translator::V_CMP_U64('):]
body=body[:body.index('\n}')+2]
cpp=r'''
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <bit>
namespace IR {using U64=uint64_t; using U1=bool;}
using U=uint64_t;
enum class Opcode { OPS };
enum class ConditionOp {F,LT,EQ,LE,GT,LG,GE,TRU};
struct GcnInst { U src[2]; int dst[2]; };
#define UNREACHABLE() std::abort()
struct Model {
 bool exec;
 bool GetExec(){return exec;}
 void SetExec(bool x){exec=x;}
 bool LogicalAnd(bool a,bool b){return a&&b;}
 bool Ballot(bool x){return x;}
 bool Imm1(bool x){return x;}
 bool IEqual(U a,U b){return a==b;}
 bool INotEqual(U a,U b){return a!=b;}
 U key(U a,bool sign){return sign?a^(U(1)<<63):a;}
 bool ILessThan(U a,U b,bool s){return key(a,s)<key(b,s);}
 bool IGreaterThan(U a,U b,bool s){return key(a,s)>key(b,s);}
 bool ILessThanEqual(U a,U b,bool s){return key(a,s)<=key(b,s);}
 bool IGreaterThanEqual(U a,U b,bool s){return key(a,s)>=key(b,s);}
};
struct Translator {
 Model ir; bool result;
 U GetSrc64(U a){return a;}
 void SetDst64(int,bool v){result=v;}
 void V_CMP_U64(ConditionOp,bool,bool,const GcnInst&);
 void run(Opcode op,const GcnInst& inst){switch(op){
 DISPATCH
 default: std::fprintf(stderr,"Missing opcode %d\n",int(op)); std::exit(2);
 }}
};
BODY
int main(){
 U vals[]={0,1,0xffffffff,0x100000000,0x7fffffffffffffff,0x8000000000000000,~U(0)};
 int count=0;
 for(int i=160;i<248;i++){
 if((i&15)>=8 || (i>=192 && i<224))continue;
 for(U a:vals)for(U b:vals)for(int active=0;active<2;active++){
 bool lt=i<192?std::bit_cast<int64_t>(a)<std::bit_cast<int64_t>(b):a<b;
 bool eq=a==b; bool table[]={false,lt,eq,lt||eq,!lt&&!eq,!eq,!lt,true};
 bool x=i&16, expected=table[i&7] && (!x||active);
 Translator t{};t.ir.exec=active;t.run(Opcode(i),{{a,b},{0,1}});
 if(t.result!=expected || t.ir.exec!=(x?expected:bool(active)))return 1;
 count++;
 }}
 std::printf("32 opcodes, %d lane checks OK\n",count);
}
'''.replace('OPS',','.join(k+'='+n for k,n in ops)).replace('DISPATCH',dispatch).replace('BODY',body)
with tempfile.TemporaryDirectory() as tmp:
    exe=tmp+'/shader'
    subprocess.run(['c++','-std=c++20','-O2','-x','c++','-','-o',exe],text=True,input=cpp,check=True)
    subprocess.run([exe],check=True)

# Exercise the real decision with two metadata outputs and a non-metadata buffer.
raster=(root.parent.parent/'video_core/renderer_vulkan/vk_rasterizer.cpp').read_text()
body=raster.split('bool Rasterizer::IsComputeMetaClear',1)[1].split('\n}',1)[0]
test=r"""
#include <cassert>
#include <vector>
#include <cstring>
#include "video_core/renderer_vulkan/tlou2_transfer.h"
#include "video_core/renderer_vulkan/tlou2_color_owner.h"
#include <optional>
using namespace Vulkan;
using u64=uint64_t;
using u32=unsigned;
namespace AmdGpu {
enum class DataFormat {Format32, Format32_32, Format32_32_32_32};
struct Buffer {
    uint64_t base_address;
    uint32_t num_records;
    uint32_t stride:16,swizzle_enable:1,add_tid_enable:1;
    unsigned GetStride() const {return stride;}
    unsigned GetSize() const {return stride*num_records;}
};
}
struct Regs { u32 dim_x=1,dim_y=1,dim_z=1; struct {u32 full=64;} num_thread_x; } regs_mock;
const auto& CsRegs() {return regs_mock;}
#include "shader_recompiler/tlou2_gpu.h"
namespace Shader { enum class SwStage { Compute }; }
using VAddr=unsigned long;
using u32=unsigned;
struct Info;
struct Desc {
    VAddr base_address;
    unsigned width=15, height=7;
    unsigned GetSize() const {return 512;}
    unsigned num_records=64,swizzle_enable=0,add_tid_enable=0;
    AmdGpu::DataFormat GetDataFmt() const {return channels==4 ? AmdGpu::DataFormat::Format32_32_32_32 : AmdGpu::DataFormat::Format32_32;}
    unsigned channels=2; unsigned GetStride() const {return 4*channels;}
    explicit operator bool() const {return base_address!=0;}
    bool is_written=true;
    bool IsSpecial() const {return false;}
    Desc GetSharp(const Info&) const {return *this;}
};
struct Info {std::vector<Desc> buffers; bool has_bitwise_xor=false; unsigned long long pgm_hash=1; std::vector<Desc> images;
    std::array<u32,16> ud{};
    const auto& UserData() const {return ud;}
};
struct Pipeline {
    Info info;
    bool IsCompute() const {return true;}
    const Info& GetStage(Shader::SwStage) const {return info;}
};
struct {
    unsigned forgotten=0;
    unsigned copied=0,cleared=0;
    bool CopyHtile(VAddr from,VAddr to,u64 bytes) {
        assert(from==128 && to==256 && bytes==512);
        ++copied; return true;
    }
    void ForgetCopiedMeta(VAddr) {}
    unsigned TrackHtileWrite(VAddr a,u64 bytes,bool depth,bool){
        if(a!=4) return 0;
        if(depth){assert(bytes==512);++cleared;return 1;}
        ++forgotten;return 2;
    }
    unsigned slices=0;
    bool ClearHtileSlice(VAddr a,unsigned n,unsigned x,unsigned y){
        assert(a==4 && n==512 && x==16 && y==8); ++slices; return true;
    }
    std::optional<u32> CmaskWord(VAddr a) {
        return a==1 ? std::optional<u32>{0xffffffffu} : std::nullopt;
    }
    int hits=0;
    bool IsMeta(VAddr a){return a==1||a==2||a==4;}
    bool ClearMeta(VAddr a){if(!IsMeta(a)) return false; ++hits; return true;}
} texture_cache;
#define LOG_TRACE(...)
bool skip""" + body + r"""
}
int main(int argc,char**) {
    Pipeline p{{{{3},{1},{2}}}};
    bool active=argc>1;
    assert(skip(&p)==!active);
    assert(texture_cache.hits==(active?2:1));
    texture_cache.hits=0;
    p.info.buffers[2].is_written=false;
    assert(!skip(&p) && !texture_cache.hits);
    p.info.buffers[2].is_written=true;
    p.info.buffers[0]={4};
    p.info.has_bitwise_xor=true;
    assert(!skip(&p) && !texture_cache.hits);
    assert(texture_cache.forgotten==unsigned(active));
    if(active) {
        p.info.buffers={{4}}; p.info.images={{5}};
        assert(!skip(&p) && texture_cache.forgotten==1);
        p.info.pgm_hash=0x62739333669232afULL;
        assert(!skip(&p) && texture_cache.slices==1 && texture_cache.forgotten==1);
        p.info.images.clear();
        for (auto hash : {0x627393333f83e122ULL,0x62739333d86617c5ULL}) {
            p.info.pgm_hash=hash;
            p.info.buffers[0].channels=TlouTransfer::FillWords(hash);
            p.info.buffers[0].num_records=128/p.info.buffers[0].channels;
            auto& ud=p.info.ud;
            ud.fill(0);
            assert(!skip(&p) && texture_cache.forgotten==1+texture_cache.cleared);
            ud[4+TlouTransfer::FillWords(hash)]=64;
            ud[4]=ud[5]=0xfffffff0u;
            if (TlouTransfer::FillWords(hash)==4) ud[6]=ud[7]=ud[4];
            const auto c=texture_cache.cleared;
            assert(!skip(&p) && texture_cache.cleared==c+1);
            ud[4]=0;
            assert(!skip(&p) && texture_cache.forgotten==c+2);
        }
        p.info.buffers[0]={1};
        p.info.pgm_hash=0x627393333f83e122ULL;
        p.info.ud.fill(0);
        p.info.ud[6]=63;
        assert(!skip(&p) && texture_cache.hits==0);
        p.info.ud[6]=64;
        assert(!skip(&p) && texture_cache.hits==1);
        p.info.ud[5]=0xffffffffu;
        assert(!skip(&p) && texture_cache.hits==1);
        p.info.pgm_hash=0x62739333245fd8c5ULL;
        AmdGpu::Buffer pair[]={{128,64,8},{256,64,8}};
        std::memcpy(p.info.ud.data(),pair,sizeof(pair));
        p.info.ud[8]=64;
        assert(!skip(&p) && texture_cache.copied==1);
        p.info.ud[8]=63;
        assert(!skip(&p) && texture_cache.copied==1);
    }
}
"""
import os
with tempfile.TemporaryDirectory() as folder:
    exe=Path(folder)/'metadata'
    subprocess.run(['c++','-std=c++20','-I'+str(root.parent.parent),'-x','c++','-','-o',exe],input=test,text=True,check=True)
    for mode in ('0','1'):
        subprocess.run([exe]+(['active'] if mode=='1' else []),env=dict(os.environ,DAEDALUS_TLOU2_GPU=mode),check=True)
