"""Exercise the patched Android producer/consumer ring with host thread stubs."""
import re
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
HEADER = Path("gpu/shadps4/video_core/renderer_vulkan/vk_draw_pipe.h")


class DrawPipe(unittest.TestCase):
    def test_isolation_and_order(self):
        with tempfile.TemporaryDirectory() as tmp:
            dest = Path(tmp)/HEADER
            dest.parent.mkdir(parents=True)
            shutil.copy(ROOT/HEADER, dest)
            build = (ROOT/"tools/android/bionic/build_gpu.sh").read_text()
            for path in re.findall(r'^    \w+=(tools/android/bionic/gow2018-.*?\.patch)$', build, re.M):
                if HEADER.name in (ROOT/path).read_text():
                    subprocess.run(["git", "apply", *(["--recount"] if "parallel" in path else []), "--include="+str(HEADER), ROOT/path],
                                   cwd=tmp, check=True)
            body = re.sub(r'^#include ".*"$', '', dest.read_text().replace('#pragma once', ''), flags=re.M)
            code = r"""
#include <cassert>
#include <cstdint>
#include <chrono>
using u8=uint8_t; using u32=uint32_t; using u64=uint64_t;
#define ASSERT assert
#define COMMON_CPU_RELAX() ((void)0)
namespace Common {
void SetCurrentThreadName(const char*) {}
u64 FencedRDTSC(){return std::chrono::steady_clock::now().time_since_epoch().count();}
}
namespace Gow3Affinity { enum class Worker {DrawRec}; void Apply(Worker){} }
namespace Gow3Threads {int Available(){return 8;}}
""" + body + r"""
int main(){
    unsigned seen=0;
    Vulkan::DrawPipe pipe([](void* data,const u8* packet,u32 size){
        unsigned seq;
        memcpy(&seq,packet,sizeof(seq));
        assert(size==4+seq%87);
        assert(seq==(*static_cast<unsigned*>(data))++);
    },&seen);
    auto line=[](auto& field){return uintptr_t(&field)/128;};
    assert(line(pipe.packets)!=line(pipe.busy_cycles));
    assert(line(pipe.drain_cycles)!=line(pipe.busy_cycles));
    for(unsigned i=0;i<300000;i++){
        auto* p=pipe.Begin(128);
        memcpy(p,&i,sizeof(i));
        pipe.Commit(4+i%87);
        if(i%97==0) pipe.Drain();
    }
    pipe.Drain();
    assert(seen==300000 && pipe.Idle());
}
"""
            subprocess.run(["c++", "-O2", "-pthread", "-std=c++20", "-x", "c++", "-", "-o", "pipe"],
                           cwd=tmp, text=True, input=code, check=True)
            subprocess.run(["./pipe"], cwd=tmp, check=True, timeout=30)
