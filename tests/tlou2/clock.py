"""Exercise guest and VideoOut timestamps against the same simulated ARM counter."""
from pathlib import Path
import subprocess,tempfile
root=Path(__file__).resolve().parents[2]
kernel=(root/'src/runtime_kernel.c').read_text()
shim=(root/'gpu/shim/gow3gpu.cpp').read_text()
event=(root/'gpu/shadps4/core/libraries/kernel/equeue.h').read_text()
assert 'auto time = sceKernelReadTsc();' in event
def line(s,prefix):
 return next(l for l in s.splitlines() if l.startswith(prefix))
src=r'''
#include <cassert>
#include <cstdint>
#include <cstdio>
using u64=uint64_t;
#define ABI
#define PS4_SYSV_ABI
uint64_t counter=1234, factor=1;
uint64_t guest_cpu_tsc(){return counter*factor;}
uint64_t guest_cpu_tsc_frequency(){return 19200000ull*factor;}
'''+ '\n'.join([line(kernel,'static ABI uint64_t read_tsc('),line(kernel,'static ABI uint64_t tsc_frequency('),
 line(kernel,'uint64_t runtime_guest_tsc('),line(kernel,'uint64_t runtime_tsc_frequency('),
 line(shim,'u64 PS4_SYSV_ABI sceKernelReadTsc('),line(shim,'u64 PS4_SYSV_ABI sceKernelGetTscFrequency(')])+r'''
int main(){
 for(factor=1;factor<=128;factor*=2){
    const auto start=read_tsc();
    counter+=640000;
    const auto end=sceKernelReadTsc();
    assert(end==read_tsc() && end>start);
    assert((end-start)*30==sceKernelGetTscFrequency());
 }
 puts("Guest and display clocks: 1/30 second preserved at x1 through x128");
}
'''
with tempfile.TemporaryDirectory() as td:
 exe=Path(td)/'clock'
 subprocess.run(['c++','-std=c++20','-x','c++','-','-o',exe],input=src,text=True,check=True)
 subprocess.run([exe],check=True)
