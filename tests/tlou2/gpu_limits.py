"""Exercise the actual R23 dispatch checks, portable SRT math and boot guard."""
from pathlib import Path
import subprocess, tempfile
root=Path(__file__).resolve().parents[2]
src=(root/'src/tlou2_progress.inc').read_text()
guard=src[src.index('static int tlou_adreno_stuck'):src.index('static int tlou_driver_waits')]
cpp=r'''
#include <cassert>
#include <limits>
#include "shader_recompiler/ir/passes/srt_arm64.h"
#include "shader_recompiler/tlou2_gpu.h"
using namespace Shader::Arm64Srt;
using namespace Shader::Tlou2;
using U=uint32_t;
U bits(float x){return std::bit_cast<U>(x);}
''' + guard + r'''
int main(){
    for (U x : {0u,1u,0x7fffffffu,0x80000000u,0xffffffffu}) for (U y : {0u,1u,0x7fffffffu,0x80000000u,0xffffffffu}) {
        auto cmp=[&](U op,bool expected) {
            U v[]={x,y}, n=1;
            assert(!EvaluateOffset(op,v,n) && n==1);
            n=2;assert(EvaluateOffset(op,v,n) && n==1 && v[0]==U(expected));
        };
        int32_t a=std::bit_cast<int32_t>(x), b=std::bit_cast<int32_t>(y);
        cmp(OpSLessThan32,a<b);cmp(OpSLessThanEqual32,a<=b);
        cmp(OpSGreaterThan32,a>b);cmp(OpSGreaterThanEqual32,a>=b);
    }
    for(float f : {-INFINITY,-1.f,0.f,7.9f,2147483648.f,4294967040.f,4294967296.f,INFINITY,NAN}) {
        U v=bits(f),n=1;
        assert(EvaluateOffset(OpFloatToUnsigned,&v,n) && n==1);
        assert(v==(!(f>0.f)?0u:f>=4294967296.f?0xffffffffu:U(f)));
    }
    for(U h=0;h<=65535;++h){
        U v[]={0xabcdu,h}, count=2;
        assert(EvaluateOffset(OpHalfToFloat,v,count) && count==2 && v[0]==0xabcdu);
        const float f=std::bit_cast<float>(v[1]);
        const unsigned e=(h>>10)&31u, m=h&1023u;
        if(e==31) assert(m?std::isnan(f):std::isinf(f));
        else {
            float expected=std::ldexp(float(e?1024+m:m),e?int(e)-25:-24);
            if(h&32768u) expected=-expected;
            assert(v[1]==bits(expected));
        }
        U clamped=v[1], n=1;
        assert(EvaluateOffset(OpSaturate,&clamped,n) && n==1);
        float val=std::bit_cast<float>(clamped);
        assert(val==(std::isnan(f)||f<0.f?0.f:f>1.f?1.f:f));
        assert(EvaluateOffset(OpFloatToHalf,v,count) && count==2);
        if(!std::isnan(f)) assert(v[1]==h);
    }
    puts("All 65536 half encodings, saturate and non-NaN round trips OK");
    assert(SafeDispatch(12288,1,1) && SafeDispatch(65535,1,1));
    assert(SafeDispatch(256,256,64) && !SafeDispatch(256,256,65));
    assert(!SafeDispatch(0,1,1) && !SafeDispatch(1,1,65536));
    assert(!SafeDispatch(~0u,~0u,~0u));
    assert(!SafeDispatch(FullDepth>>6,1,1));
    for(U x=1;x<=65536;++x){
        assert(SafeDispatch(x,1,1)==(x<=65535));
        for(bool flag:{false,true}){
            U v[]={123, U(flag), bits(float(x)+0.75f), bits(-1.2f)};
            U count=4;
            assert(EvaluateOffset(OpSelectF32,v,count) && count==2);
            assert(EvaluateOffset(OpFPFloor32,v,count) && count==2);
            assert(v[0]==123 && v[1]==bits(flag?float(x):-2.f));
        }
    }
    U v[]={bits(1.5f),bits(4.f),bits(-2.f)};
    U count=3;
    assert(EvaluateOffset(OpFPFma32,v,count) && count==1 && v[0]==bits(4.f));
    assert(!EvaluateOffset(OpSelectU32,v,count) && count==1);
    assert(!EvaluateOffset(0xffff,v,count));
    U predicate[]={5,7,42,11};
    count=2;
    assert(EvaluateOffset(OpULessThan32,predicate,count) && predicate[0]==1);
    predicate[1]=42;predicate[2]=11;count=3;
    assert(EvaluateOffset(OpSelectU32,predicate,count) && predicate[0]==42);
    unsigned long long last=0;
    unsigned seconds=0;
    for(U i=0;i<150;++i) assert(!tlou_adreno_stuck(i,1,&last,&seconds));
    for(U i=0;i<150;++i) assert(!tlou_adreno_stuck(45,0,&last,&seconds));
    for(U i=0;i<5;++i) assert(!tlou_adreno_stuck(45,1,&last,&seconds));
    assert(!tlou_adreno_stuck(45,0,&last,&seconds));
    for(U i=0;i<5;++i) assert(!tlou_adreno_stuck(45,1,&last,&seconds));
    assert(tlou_adreno_stuck(45,1,&last,&seconds));
    for(U i=0;i<150;++i)assert(!tlou_adreno_stuck(0,1,&last,&seconds));
}
'''
with tempfile.TemporaryDirectory() as folder:
    exe=folder+'/limits'
    subprocess.run(['c++','-std=c++20','-O2','-fsanitize=undefined','-fno-sanitize-recover=all','-I'+str(root/'gpu/shadps4'),'-x','c++','-','-o',exe],input=cpp,text=True,check=True)
    subprocess.run([exe],check=True)
print('Indirect dispatch bounds, 131072 select/floor expressions and dual Adreno wait guard OK')
