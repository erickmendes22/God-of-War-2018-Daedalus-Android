from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]


class LiveFg(unittest.TestCase):
    def test_switch_during_game(self):
        src = r"""
#include "gow242_live_fg.h"
#include <cassert>
#include <fstream>
using namespace std::chrono_literals;
int main(){
    setenv("GOW3_CONFIG","game.ini",1);
    setenv("GOW208_ZEROFG","2",1);
    Vulkan::LiveFg242 live;
    auto now=Vulkan::LiveFg242::Clock::now();
    assert(live.Read(now)==2);
    for(int mult:{3,4,1,2,4,0,5,1}){
        std::ofstream("game.tmp")<<"test=1\ngow2018_zerofg="<<mult<<"\r\n";
        assert(!rename("game.tmp","game.ini"));
        const auto old=live.value; assert(live.Read(now+1ms)==old);
        now+=250ms;
        assert(live.Read(now)==(mult>=2 && mult<=4 ? unsigned(mult):1u));
    }
    setenv("GOW3_PRECOMPILE_ONLY","1",1);
    std::ofstream("game.ini")<<"gow2018_zerofg=4\n";
    assert(live.Read(now+250ms)==1);
}
"""
        with tempfile.TemporaryDirectory() as tmp:
            subprocess.run(["c++", "-std=c++20", "-Wall", "-Wextra", "-Werror",
                            "-I", ROOT/"gpu/shadps4/video_core/renderer_vulkan",
                            "-x", "c++", "-", "-o", "live"], input=src, text=True,
                           cwd=tmp, check=True)
            subprocess.run(["./live"], cwd=tmp, check=True)
