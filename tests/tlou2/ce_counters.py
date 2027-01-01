"""Check CE/DE predicates from the command processor, including absent CE."""
from pathlib import Path
import subprocess, tempfile
s=(Path(__file__).resolve().parents[2]/'gpu/shadps4/video_core/amdgpu/liverpool.cpp').read_text()
def condition(case):
    start=s.index('while (',s.index('case PM4ItOpcode::'+case+': {'))+7
    return s[start:s.index(') {',start)]
program=r'''
#include <cassert>
struct Counters {unsigned ce_count,de_count;} cblock;
struct Task {
    struct Handle {
        bool valid,finished;
        explicit operator bool()const{return valid;}
        bool done()const{assert(valid);return finished;}
    } handle;
} ce_task;
bool wait_de(unsigned diff){return '''+condition('WaitOnDeCounterDiff')+''';}
bool wait_ce(){return '''+condition('WaitOnCeCounter')+''';}
int main(){
    for(unsigned ce=0;ce<64;++ce)for(unsigned de=0;de<64;++de){
        cblock={ce,de};
        for(unsigned diff=1;diff<=64;++diff)
            assert(wait_de(diff)==(int(ce)-int(de)>=int(diff)));
        ce_task={{false,false}};assert(!wait_ce());
        ce_task={{true,true}};assert(!wait_ce());
        ce_task={{true,false}};assert(wait_ce()==(ce<=de));
    }
}
'''
with tempfile.TemporaryDirectory() as t:
    subprocess.run(['c++','-std=c++20','-x','c++','-','-o',t+'/ce'],input=program,text=True,check=True)
    subprocess.run([t+'/ce'],check=True)
print('CE/DE 262144 counter comparisons and 12288 task states OK')
