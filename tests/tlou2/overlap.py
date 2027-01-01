"""Run the actual overlap resolver with a mock scheduler and no Vulkan device."""
import subprocess as sp
import tempfile
from pathlib import Path

root = Path(__file__).resolve().parents[2]

def read(f):
    return (root / f).read_text()

with tempfile.TemporaryDirectory() as tmp:
 s=read('gpu/shadps4/video_core/texture_cache/texture_cache.cpp')
 body=s[s.index('std::tuple<ImageId, int, int> TextureCache::ResolveOverlap'):s.index('ImageId TextureCache::ExpandImage')].replace('TextureCache::','')
 if 'static bool AcceptLayout57(' in s:
     pos=s.index('static bool AcceptLayout57(')
     body=s[pos:s.index('\n}',pos)+2]+'\n'+body
 decl=read('tests/tlou2/display.cpp').split('struct Surface {')[1].split('int main()')[0]
 decl=decl.replace('layers=1;', 'layers=1; auto operator<=>(const Resources&) const=default;').replace('bool alt_tile=false;', '''bool alt_tile=false;
 int BlockDim()const{return 0;} int MipOf(const Surface&)const{return -1;}
 int SliceOf(const Surface&,int)const{return -1;}''')
 Path(tmp, 'replay19.cpp').write_text('#include "gpu/shadps4/shader_recompiler/tlou2_gpu.h"'+'''
#include <tuple>
#include <cassert>
#include <string_view>
struct Surface {'''+decl+'''
using ImageInfo=Surface;using ImageId=int;using u32=unsigned;using u64=uint64_t;
namespace AmdGpu {using ImageType=Surface::Type; unsigned GetMicroTileThickness(unsigned mode){return mode==4?1:4;}}
namespace vk {using Format=unsigned;const char* componentNumericFormat(unsigned,int){return "FLOAT";}}
namespace Vulkan::WaitDiagnostics {bool Enabled(){return false;}}
namespace Gow3Toggle {int PartialHeightViews;bool Disabled(int){return false;}}
struct Img {Surface info; bool SafeToDownload(){return true;} unsigned tick_accessed_last=28127,lru_touched_tick=1;struct {int is_target,needs_rebind;} binding;} slot_images[4];
Img& GetImage(int i){return slot_images[i];}
struct {void CopyMip(Img*,Img*,int,int){abort();}} runtime;
struct {unsigned CurrentTick(){return 28635;}} scheduler;
int gc_tick=3,NumFramesBeforeRemoval=10,freed=0;
enum class BindingType{Texture,Storage,RenderTarget};
void NotePartialView(...){}
bool IsVulkanFormatCompatible(unsigned a,unsigned b){return a==b;}
bool IsViewTypeCompatible(Surface::Type a,Surface::Type b){return a==b;}
int ResolveDepthOverlap(...){return 0;}
int ExpandImage(...){return 3;}
void FreeImage(int i){freed=i;}
#define LOG_ERROR(...)
#define UNREACHABLE_MSG(...) throw 23
'''+body+'''
int main(){
setenv("DAEDALUS_TLOU2_GPU","1",1);
Surface x; x.guest_address=0x1301000000ULL;x.guest_size=0x1cc0000;x.num_bits=64;x.tile_mode=Surface::Tile::Thin2DThin;
auto y=x;y.guest_size=0x1e00000;
auto run=[&](Surface prev,Surface req,int merged=0){
slot_images[1].info=prev;freed=0;
return std::get<0>(ResolveOverlap(req,BindingType::RenderTarget,1,merged,false));};
try{
assert(run(x,y)==1 && !freed);
assert(run(y,x)==1 && !freed);
assert(run(x,y,2)==2 && !freed);
auto z=y;z.bank_swizzle=1;assert(run(x,z)==0 && freed==1);
slot_images[1].tick_accessed_last=28635;
assert(run(z,x)==0 && !freed);
z=y;z.size.height=1536;assert(run(x,z)==0 && !freed);
z=y;z.resources.layers=2;assert(run(x,z)==3);
auto vol=x;vol.props.is_volume=true;vol.type=Surface::Type::Color3D;
vol.size.depth=4;vol.guest_size=x.guest_size*4;
slot_images[1].info=vol;
for(int i=0;i<4;++i){
 auto slice=x;slice.guest_address+=i*x.guest_size;
 auto [id,mip,layer]=ResolveOverlap(slice,BindingType::RenderTarget,1,0,false);
 assert(id==1 && mip==0 && layer==i);
}
puts("reuse, reverse, merged, stale/live, pool and expansion passed");
}catch(int code){return code;}
}''')
 sp.run(['c++','-std=c++20','-I',str(root),'replay19.cpp','-o','replay19'],cwd=tmp,check=True)
 sp.run(['./replay19'],cwd=tmp,check=True)
