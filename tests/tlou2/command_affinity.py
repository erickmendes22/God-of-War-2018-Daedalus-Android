"""Compile the real NX809J affinity path against a simulated Android cpuset."""
from pathlib import Path
import subprocess,sys,tempfile
src=(Path(sys.argv[1])/'gpu/shadps4/video_core/amdgpu/liverpool.cpp').read_text()
block=src[src.index('    const auto* fast='):src.index('    } else if (affinity_profile == 0) {')]+'}'
prefix=r'''
#include <cassert>
#include <sched.h>
#include <cstdio>
#include <cstdlib>
#include <initializer_list>
namespace Shader::Tlou2 {bool Enabled(){return true;}}
unsigned mask, set;
int get(int,size_t,cpu_set_t* cs){
 for(unsigned i=0;i<8;i++) if (mask&(1u<<i)) CPU_SET(i,cs);
 return 0;
}
int put(int,size_t,const cpu_set_t* cs){
 for(unsigned i=0;i<8;i++) if(CPU_ISSET(i,cs)) set|=1u<<i;
 return 0;
}
#define sched_getaffinity get
#define sched_setaffinity put
void run(int affinity_profile){
'''
suffix=r'''
}
int main(){
 for(mask=0;mask<256;mask++){
  set=0;
  setenv("TLOU2_FAST_COMMAND","0",1);run(0);assert(!set);
  setenv("TLOU2_FAST_COMMAND","1",1);run(3);assert(!set);
  run(0);assert(set==(mask&192));
 }
}
'''
with tempfile.TemporaryDirectory() as td:
    subprocess.run(['c++','-std=c++20','-x','c++','-','-o',td+'/test'],input=prefix+block+suffix,text=True,check=True)
    subprocess.run([td+'/test'],stderr=subprocess.DEVNULL,check=True)
print('NX809J command CPU selection: 256 allowed masks and override paths OK')
