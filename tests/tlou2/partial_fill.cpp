// SPDX-License-Identifier: GPL-2.0-or-later
#include "video_core/texture_cache/tlou2_partial_fill.h"
#include <array>
#include <cassert>
using namespace VideoCore::Tlou2;
struct Mip { uint32_t size, offset; };
int main() {
    const std::array<Mip,2> mips{{{64,0},{32,64}}};
    const auto run = [&](uint64_t fill, uint64_t bytes) {
        return WholeLayers(100,96,std::span<const Mip>{mips},4,fill,bytes);
    };
    assert((run(116,32)==std::vector<LayerClear>{{0,1,2}}));
    assert((run(148,24)==std::vector<LayerClear>{{0,3,1},{1,0,1}}));
    assert((run(90,26)==std::vector<LayerClear>{{0,0,1}}));
    assert((run(100,96)==std::vector<LayerClear>{{0,0,4},{1,0,4}}));
    assert(run(117,31).empty());
    assert(run(116,33).empty());
    assert(run(200,8).empty());
    assert(run(UINT64_MAX-8,16).empty());
    const std::array<Mip,2> gap{{{64,0},{16,80}}};
    assert(WholeLayers(100,96,std::span<const Mip>{gap},4,148,40).empty());
    const std::array<Mip,2> overlap{{{64,0},{32,48}}};
    assert(WholeLayers(100,96,std::span<const Mip>{overlap},4,100,64).empty());
}
