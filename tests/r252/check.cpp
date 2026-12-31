#include "stubs.h"
#include "gow252_direct.h"
#define ASSERT assert
namespace vk {
using DescriptorImageInfo=Image;
using DescriptorBufferInfo=Buffer;
struct CommandBuffer {
    unsigned* count;
    void pushDescriptorSetKHR(int,int,int,std::span<const W> p) {
        for(auto& w:p)*count+=w.descriptorCount;
    }
};
}
struct GpuProfiler {
 static GpuProfiler* Get(){return nullptr;}
 bool Sampling(){return false;}
};
struct Host : Scheduler {
 unsigned count=0;
 bool fail=false;
 void Record(auto f){f(vk::CommandBuffer{&count});}
 void* AllocatePacket125(size_t n,size_t a){
    return fail ? nullptr : Scheduler::AllocatePacket125(n,a);
 }
};
struct Test {
 Host scheduler;
 Desc61 dc61;
 Gow252::Plan plan252;
 std::vector<W> set_writes;
 uint64_t joins208;
 bool direct252=true,enable61=true;
 void call(const std::span<const Binding61> defs,
           std::span<const vk::Buffer> buffers252,std::span<const vk::Image> images252){
    int bind_point=0,layout=0;
#include "direct.inc"
 }
};
int main(){
 Test t{};
 std::array<Binding61,64> defs{};
 std::array<vk::Buffer,64> b{};
 std::array<vk::Image,64> im{};
 for(unsigned i=0;i<64;i++){
    defs[i]={i,i<32?7u:2u,1,1};
    b[i]={1,i,8};im[i]={0,i,1};
 }
 assert(t.plan252.init(defs));
 t.joins208=Gow208::Joins(defs);
 auto call=[&](){t.call(defs,{b.data(),32},{im.data(),32});};
 call();assert(t.scheduler.count==64);
 call();assert(t.scheduler.count==64);
 im[31].imageView++;call();assert(t.scheduler.count==65);
 b[0].offset++;t.scheduler.fail=true;call();
 assert(!t.dc61.old_count && t.set_writes.size()==64);
 for(int i=0;i<32;i++){
    assert(t.set_writes[i].pBufferInfo==&b[i] && t.set_writes[i+32].pImageInfo==&im[i]);
 }
 t.scheduler.fail=false;call();assert(t.scheduler.count==129);
 defs[10][2]=2;assert(!t.plan252.init(defs));
 defs[10][2]=1;defs[10][1]=3;assert(!t.plan252.init(defs));
 defs[10][1]=2;defs[10][0]=11;assert(!t.plan252.init(defs));
}
