"""Run the renderer's capture state machine without an Android device."""
from pathlib import Path
import subprocess,tempfile
base=Path(__file__).resolve().parents[2]
s=(base/'gpu/shadps4/video_core/renderer_vulkan/vk_rasterizer.cpp').read_text()
kt=(base/'android-launcher/app/src/main/java/com/gow3/android/data/LogManager.kt').read_text()
assert 'token.isNullOrBlank() || File(dir, "passes.txt").length() == 0L' in kt
direct=s[s.index('void Rasterizer::DispatchDirect()'):s.index('void Rasterizer::DispatchRecord(')]
assert 'return "capture"' not in direct
assert direct.index('const char* why=run();')<direct.index('CaptureSimulation(')<direct.index('cpu-simulation hash=')
assert s.count('p.Landmark(flip101)')==3 and 'probe17.Landmark(FrameCapture::FlipCount())' in s
code="""
#include <chrono>
#include <cassert>
#include <cstdio>
#include <cstring>
#include <dirent.h>
#include <filesystem>
#include <functional>
#include <fstream>
using u32=unsigned; using u64=unsigned long long;
struct FrameCapture { static inline u64 flip=859; static u64 FlipCount(){return flip;} };
struct Capture106 { static void Begin(){} static void End(){} };
struct Scheduler {
    std::function<void()> pending;
    void DeferPriorityOperation(std::function<void()> op){pending=op;}
};
"""+s[s.index('struct Probe17 {'):s.index('    void Grid(')]+"""
};
int main(){
    setenv("GOW2018_CAPTURE_DIR",".",1);
    for(int mode=0;mode<3;mode++) {
        Scheduler scheduler;
        Probe17 p;
        p.Poll(scheduler);
        assert(!p.trace);
        std::ofstream("request").close();
        std::ofstream("0123456789abcdef.gcn").close();
        std::ofstream("unrelated.gcn").close();
        ++FrameCapture::flip;
        p.Poll(scheduler);
        namespace fs=std::filesystem;
        assert(p.trace && fs::file_size("passes.txt")>0 && !fs::exists("complete.txt"));
        assert(!fs::exists("0123456789abcdef.gcn") && fs::exists("unrelated.gcn"));
        p.event=12019;
        p.count=60;
        FrameCapture::flip+=2;
        p.Poll(scheduler);
        assert(p.temporal && !p.done);
        if(mode==0) {
            for (unsigned i=2;i<6;i++) {
                FrameCapture::flip=p.start+i;
                p.Poll(scheduler);
                assert(p.trace && p.Landmark(FrameCapture::flip));
                p.flipBase=p.count;
                for(int n=0;n<5;n++) {assert(p.Room("lighting-color")); ++p.count;}
                assert(!p.Room("lighting-color"));
                for(auto key:{"tlou-packed-before","tlou-resolve","tlou-resolve","tlou-compute-display"}) {
                    assert(p.Room(key));++p.count;
                }
                assert(!p.Room("tlou-display"));
            }
            assert(p.count==96 && !p.Landmark(p.start+6));
            ++FrameCapture::flip;
        }
        if(mode==1) {
            p.started-=std::chrono::seconds(7);
            p.event=12288;
        }
        if(mode==2) p.event=500000;
        p.Poll(scheduler);
        assert(p.done && !p.trace && scheduler.pending && !fs::exists("complete.txt"));
        scheduler.pending();
        assert(fs::file_size("complete.txt")>0);
        fs::remove("complete.txt");
    }
}
"""
with tempfile.TemporaryDirectory() as d:
    subprocess.run(['c++','-std=c++20','-x','c++','-','-o','poll'],input=code,text=True,cwd=d,check=True)
    subprocess.run(['./poll'],cwd=d,check=True)
print('Partial trace, stale GCN, frame, time and event limits and completion ordering OK')
