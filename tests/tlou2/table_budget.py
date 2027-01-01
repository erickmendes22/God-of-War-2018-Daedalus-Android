"""Exercise the production image-table allocation policy with synthetic limits."""
import argparse
from pathlib import Path
import subprocess
import tempfile

root=Path(__file__).resolve().parents[2]
parser=argparse.ArgumentParser()
parser.add_argument('--baseline')
args=parser.parse_args()
resource='gpu/shadps4/shader_recompiler/resource.h'
patch='gpu/shadps4/shader_recompiler/ir/passes/resource_patching_pass.cpp'
limits='gpu/shadps4/shader_recompiler/tlou2_table_limits.h'
pre=r'''
#include <algorithm>
#include <array>
#include <atomic>
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <string_view>
#include <vector>
using u8=uint8_t; using u16=uint16_t; using u32=uint32_t; using u64=uint64_t;
constexpr u16 UNKNOWN_LOCATION=0xffff;
'''
fixture=r'''
namespace Tlou2 { bool Enabled(){return true;} }
enum class SwStage {Compute,Fragment};
struct ImageResource {
    GowImageTable table{};
    bool is_written{},is_atomic{},is_depth{},is_r128{},is_cube_table{},is_array{};
    unsigned sharp_fetch{},post_op{},post_op_dw1_mask{};
};
struct Info {
    SwStage sw_stage=SwStage::Compute;
    u64 pgm_hash=0x306c42603ba4ae00ULL;
    std::vector<ImageResource> images;
    struct {u32 flattened_bufsize_dw=16;} srt_info;
    std::vector<u32> flattened_ud_buf;
    void RefreshGowTable(const ImageResource&){}
};
struct TableMatch {GowImageTable layout{};};
struct {bool tlou_storage_tables=true;u32 gow_compute_tables=3;} EmulatorSettings;
'''
checks=r'''
int main(){
    TableMatch m{};m.layout.stride=32;m.layout.count=32;
    Info info;ImageResource image;
    auto result=std::string_view(PrepareImageTable(info,image,m));
    assert(result=="new");
    printf("table_count=%u expected=64 words=%u\n",image.table.count,info.srt_info.flattened_bufsize_dw);
#ifdef BASELINE
    assert(image.table.count==32);
#else
    assert(image.table.count==64 && info.srt_info.flattened_bufsize_dw==528);
    Info constrained;ImageResource other;
    EmulatorSettings.gow_compute_tables=2;
    assert(std::string_view(PrepareImageTable(constrained,other,m))=="device-budget");
    assert(constrained.srt_info.flattened_bufsize_dw==16 && !other.table.count);
    constrained.pgm_hash=0x1234;
    assert(std::string_view(PrepareImageTable(constrained,other,m))=="new");
    assert(other.table.count==32);
    Info near_limit;near_limit.srt_info.flattened_bufsize_dw=65535-300;
    EmulatorSettings.gow_compute_tables=3;
    assert(std::string_view(PrepareImageTable(near_limit,other,m))=="snapshot-limit");
    Info reuse;reuse.images.push_back(image);
    assert(std::string_view(PrepareImageTable(reuse,other,m))=="reuse");
    assert(other.table.count==64 && reuse.srt_info.flattened_bufsize_dw==16);
#endif
}
'''
def run(revision=None):
    def read(p):
        if revision:return subprocess.check_output(['git','-C',str(root),'show',revision+':'+p],text=True)
        return (root/p).read_text()
    r=read(resource);r=r[r.index('struct GowImageTable {'):r.index('// Renderer installs a read-only')]
    p=read(patch);p=p[p.index('static const char* PrepareImageTable('):p.index('void PatchImageSharp(')]
    l=read(limits);l=l[l.index('namespace Shader::Tlou2 {'):].replace('namespace Shader::Tlou2 {','namespace Tlou2 {',1)
    with tempfile.TemporaryDirectory() as tmp:
        cpp=Path(tmp)/'fixture.cpp';exe=Path(tmp)/'fixture'
        cpp.write_text(pre+r+l+fixture+p+checks)
        cmd=['c++','-std=c++20','-O2',str(cpp),'-o',str(exe)]
        if revision:cmd.insert(1,'-DBASELINE')
        subprocess.run(cmd,check=True)
        subprocess.run([str(exe)],check=True)
if args.baseline:run(args.baseline)
run()
