#include "driver_cache_file.h"
#include <cassert>
#include <array>
using namespace Gow197;
constexpr Memory device{11429508ull*1024,74020ull*1024,true};
struct Buffer {
    Bytes tick, size;
    Bytes LastTick() const {return tick;}
    Bytes SizeBytes() const {return size;}
};
struct Block {Buffer* buffer; Bytes last_used_frame;};
struct Ring {std::vector<Block> blocks; std::size_t current{};};
struct Entry {Buffer* buffer; Bytes tick,last_used_frame; bool held;};
struct Scheduler {mutable unsigned queries{}; bool IsFree(Bytes tick) const {++queries; return tick<10;}};
int main() {
    static_assert(Packed(960,540,1,1,1,1,4)==2073600);
    static_assert(Packed(1920,1080,1,2,1,1,4)==16588800);
    static_assert(Packed(17,9,1,1,4,4,16)==240);
    static_assert(Packed(8192,8192,1,1,1,1,4)==256*MiB);
    namespace D=Vulkan::DriverCacheFile;
    int reads=0;
    auto query=[&](std::size_t* size,void* dst){
        if (!dst) *size=156888638;
        else ++reads;
        return 0;
    };
    assert(D::Capture(query,true,[]{return device;}).empty() && reads==0);
    // Last observed system memory before each R196 gameplay snapshot on NX789J.
    for (auto available:{568192,1118544,1514844,445724,274544,164120,87704,152348,146796,208480}) {
        Memory sample{device.total,Bytes(available)*1024,true};
        assert(sample.defer(150012302));
    }
    auto small=[&](std::size_t* size,void* dst){
        if (!dst) *size=64;
        else ++reads;
        return 0;
    };
    assert(D::Capture(small,false,[]{return device;}).size()==64);
    assert(D::Capture(small,true,[]{return Memory{device.total,2048*MiB,true};}).size()==64);
    assert(reads==2);
    Pressure p;
    p.update(device,1000,1);
    lowRam=p.active;
    assert(p.urgent() && QueueDepth(2)==1 && QueueDepth(0)==0);
    Scheduler scheduler;
    Buffer ready{1,16*MiB}, busy{11,16*MiB}, big{1,32*MiB};
    std::array<Ring,3> rings{};
    std::array<std::vector<Entry>,3> caches{};
    auto& ring=rings[1];
    ring.blocks.assign(64,{&ready,0});
    ring.current=60;
    ring.blocks[2].buffer=&busy;
    auto& uploads=caches[1];
    uploads.assign(39,{&big,1,0,false});
    uploads[0].held=true;
    uploads[1].tick=12;
    uploads[2].last_used_frame=5;
    auto collect=[&](Bytes frame,Bytes now){
        return p.reclaim(rings,caches,scheduler,1,16,16*MiB,frame,now);
    };
    assert(!collect(3,1600) && !collect(9,1499));
    Bytes released=0;
    for (unsigned i=0;i<150;++i) {
        auto n=collect(10+i,1600+i*16);
        assert(n<=32*MiB);
        released+=n;
        assert(ring.current<ring.blocks.size());
        assert(ring.blocks[2].buffer==&busy);
        assert(uploads[0].held && uploads[1].tick==12 && uploads[2].last_used_frame==5);
    }
    const auto blocks=Compact()?4u:18u;
    assert(uploads.size()==3 && ring.blocks.size()==blocks);
    assert(released==(36*32+(64-blocks)*16)*MiB);
    std::printf("urgent ring=%zu releasedMiB=%llu\n",ring.blocks.size(),
                (unsigned long long)(released/MiB));
    // A 224 MiB idle upload ring with four other protected 16 MiB allocations.
    ring.blocks.assign(14,{&ready,0});
    ring.current=13;
    uploads.assign(4,{&ready,1,0,true});
    p.update({device.total,1100*MiB,true},2000,60);
    for (unsigned i=0;i<20;++i) collect(180+i,3700+i);
    assert(ring.blocks.size()==(Compact()?8u:14u) && uploads.size()==4);
    assert(ring.current+1==ring.blocks.size());
    std::printf("moderate ringMiB=%zu\n",ring.blocks.size()*16);
    p.update({device.total,1500*MiB,true},5000,170);
    assert(p.active && !p.urgent());
    p.update({device.total,2048*MiB,true},5250,186);
    lowRam=p.active;
    assert(!p.active && QueueDepth(2)==2 && !collect(200,6000));
    // Replay an extended 12 GB session near 1.1 GiB available.
    ring.blocks.assign(10,{&ready,0});
    ring.current=9;
    uploads.assign(1,{&ready,1,0,false});
    for (unsigned i=0;i<8;++i) p.update({device.total,1100*MiB,true},6000+250*i,200+i);
    Bytes reclaimed=0;
    for (unsigned i=0;i<12;++i) reclaimed+=collect(220+i,9500+i);
    assert(reclaimed==(Compact()?32:0)*MiB);
    if (Compact()) assert(ring.blocks.size()==9 && ring.current==8);
    uploads.assign(1,{&ready,1,0,false});
    ring.blocks.resize(8);
    ring.current=7;
    scheduler.queries=0;
    assert(!collect(250,10000) && !scheduler.queries);
    p.update({},10250,260);
    assert(!p.belowReserve && !collect(270,13000));
    assert(!Memory{}.defer(200*MiB));
}
