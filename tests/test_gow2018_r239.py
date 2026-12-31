import subprocess
import tempfile
import unittest
from pathlib import Path

ROOT=Path(__file__).resolve().parents[1]

class InlineReports(unittest.TestCase):
    def test_actual_inline_path(self):
        with tempfile.TemporaryDirectory() as tmp:
            exe=Path(tmp)/'test'
            patch=(ROOT/'tools/android/bionic/gow2018-parallel.patch').read_text()
            section=patch[patch.index('         static thread_local u32 sample_count'):patch.index('+    // A large staging memcpy')]
            body='\n'.join(line[1:] for line in section.splitlines() if line.startswith((' ','+')))
            code=r'''
#include <atomic>
#include <cassert>
#include <chrono>
#include <thread>
#include "gow3_copy.h"
using u32=unsigned;
using u64=unsigned long long;
struct Counter {
    std::atomic<u64> calls{}, value{};
    void fetch_add(u64 n, std::memory_order) {++calls; value+=n;}
};
namespace GowGraphicsLog {Counter inlineCopies,extendedCopies;}
namespace Gow3Stats {
bool enabled=true;
Counter inline_copy_calls, inline_copy_sampled_ns, inline_copy_sampled_bytes, inline_copy_samples;
}
thread_local int copied=0;
void RunGuestCopy(const Gow3Copy::Item&){++copied;}
void other(const Gow3Copy::Item&){copied+=2;}
void execute(const Gow3Copy::Item& item){
    if(true){
''' + body + r'''
}
int main(){
    constexpr int n=1263402;
    std::thread worker([]{
        for(int i=0;i<n;++i){
            execute({i==0?other:RunGuestCopy,nullptr,0,0,128,0});
            assert(copied==i+2);
        }
        assert(Gow3Stats::inline_copy_calls.value==n/64*64);
    });
    worker.join();
    assert(Gow3Stats::inline_copy_calls.value==n && GowGraphicsLog::inlineCopies.value==n);
    assert(Gow3Stats::inline_copy_calls.calls==(n+63)/64);
    assert(Gow3Stats::inline_copy_samples.value==n/256);
}
'''
            subprocess.run(['c++','-pthread','-O2','-std=c++20','-I',ROOT/'gpu/shim','-x','c++','-','-o',exe],input=code,text=True,check=True)
            subprocess.run([exe],check=True)
