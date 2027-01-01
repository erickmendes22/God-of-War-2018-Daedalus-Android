"""Compile the actual metadata cache methods with a small host map."""
from pathlib import Path
import subprocess, tempfile
s = Path('../../gpu/shadps4/video_core/texture_cache/texture_cache.h').read_text()
def section(begin, end):
    start = s.index(begin)
    return s[start:s.index(end,start)].replace('it.value()', 'it->second').replace(
        'dst.value()', 'dst->second').replace('tsl::robin_map','std::map')
program = """
#include <map>
#include <cassert>
#include <cstdint>
using VAddr=uint64_t; using u64=uint64_t; using u32=uint32_t; using s32=int;
namespace Vulkan {struct FrameCapture { static inline u32 flip=0; static u32 FlipCount(){return flip;} };}
struct Cache {
enum class MetaType { HTile, CMask };
""" + section('    struct MetaDataInfo {','\n};') + section(
    '    void ForgetCopiedMeta(', '    /// Clears all slices') + section(
    '    bool TouchMeta(', '\n    }') + """
    }
};
int main(){
    Cache c;
    auto meta=Cache::MetaDataInfo{Cache::MetaType::HTile,5,1,17,128,64,3};
    {
        Cache live;
        auto one=meta; one.layers=1; one.clear_mask=-1;
        live.RegisterMeta(16,one,true);
        assert(live.TrackHtileWrite(16,256,true,true)==3);
        assert(live.surface_metas.at(16).clear_mask==-1);
        assert(live.TrackHtileWrite(16,1024,true,true)==5);
        assert(live.surface_metas.at(16).clear_mask==0);
        auto rebound=one; rebound.owner_uid+=100; rebound.clear_mask=-1;
        live.RegisterMeta(16,rebound,true);
        assert(live.surface_metas.at(16).clear_mask==0);
        assert(live.surface_metas.at(16).owner_uid==rebound.owner_uid);
        assert(live.TrackHtileWrite(16,1024,true,true)==5);
        live.ReleaseMeta(16,rebound.owner_uid,true);
        rebound.owner_uid++;
        live.RegisterMeta(16,rebound,true);
        assert(live.surface_metas.at(16).clear_mask==0);
        assert(live.TrackHtileWrite(16,1024,true,false)==1);
        assert(live.surface_metas.at(16).clear_mask==-1);
        assert(live.TrackHtileWrite(32,16384,true,true)==4);
        live.RegisterMeta(32,one,true);
        assert(live.surface_metas.at(32).clear_mask==0);
        assert(live.TrackHtileWrite(48,16384,true,true)==4);
        live.RegisterMeta(48,meta,true);
        assert(live.surface_metas.at(48).clear_mask==-1);
        assert(live.TrackHtileWrite(48,16384,true,true)==1);
        assert(live.TrackHtileWrite(64,16384,true,true)==4);
        Vulkan::FrameCapture::flip+=2;
        live.RegisterMeta(64,one,true);
        assert(live.surface_metas.at(64).clear_mask==-1);
    }
    c.RegisterMeta(100,meta,true);
    assert(c.ExpandedHtile(100)==0xfffc000fu);
    auto stencil=meta;
    stencil.htile_stencil=true;
    c.RegisterMeta(100,stencil,true);
    assert(c.ExpandedHtile(100)==0xfffff3ffu);
    c.RegisterMeta(100,meta,true);
    assert(c.ExpandedHtile(100)==0xfffc000fu);
    meta.owner_uid=18; meta.clear_mask=0;
    assert(!c.CopyHtile(100,200,512));
    assert(c.CopyHtile(100,200,1536));
    c.RegisterMeta(200,meta,true);
    auto& dst=c.surface_metas.at(200);
    assert(dst.clear_mask==5 && dst.owner_uid==18);
    assert(c.TouchMeta(200,0,false));
    c.RegisterMeta(200,meta,true);
    assert(dst.clear_mask==4 && !c.TouchMeta(200,32,true));
    assert(c.CopyHtile(100,200,1536) && dst.clear_mask==5);
    assert(c.TouchMeta(200,2,false));
    c.RegisterMeta(200,meta,true);
    assert(dst.clear_mask==1);
    assert(c.TrackHtileWrite(200,512,true)==3 && dst.clear_mask==1);
    assert(c.TrackHtileWrite(200,1536,true)==1 && dst.clear_mask==-1);
    assert(c.TrackHtileWrite(200,1536,false)==2 && !c.surface_metas.count(200));
    assert(c.CopyHtile(100,300,1536));
    c.ForgetCopiedMeta(300);
    c.RegisterMeta(300,meta,true);
    assert(c.surface_metas.at(300).clear_mask==0);
    assert(c.CopyHtile(100,400,1536));
    meta.width=64;
    c.RegisterMeta(400,meta,true);
    assert(c.surface_metas.at(400).clear_mask==0);
    assert(!c.CopyHtile(100,100,1536));
    assert(!c.CopyHtile(100,500,65537));
    auto& flip=Vulkan::FrameCapture::flip;
    meta.width=128;
    for (u32 age : {0u,1u,2u,3u,0xffffffffu}) {
        for (u32 old : {0u,1u,99u,0xffffffffu}) {
            for (u32 size : {1023u,1024u,1535u,1536u,2048u}) {
                Cache delayed;
                flip=old;
                assert(delayed.TrackHtileWrite(8,size,true)==(size>=1024 ? 4u : 0u));
                flip=old+age;
                delayed.RegisterMeta(8,meta,true);
                assert(delayed.surface_metas.at(8).clear_mask==
                       ((size>=1536 && age<2) ? -1 : 0));
            }
            Cache retired;
            flip=old;
            retired.RegisterMeta(16,meta,true);
            retired.ReleaseMeta(16,meta.owner_uid+1,true);
            assert(retired.surface_metas.count(16));
            retired.ReleaseMeta(16,meta.owner_uid,true);
            assert(!retired.surface_metas.count(16));
            flip=old+age;
            assert(retired.CopyHtile(16,24,1536)==(age<2));
            retired.ForgetCopiedMeta(16);
            assert(!retired.CopyHtile(16,32,1536));
            flip=old;
            retired.RegisterMeta(40,meta,true);
            retired.TouchMeta(40,1,true);
            assert(retired.CopyHtile(40,48,1536));
            flip=old+age;
            retired.RegisterMeta(48,meta,true);
            assert(retired.surface_metas.at(48).clear_mask==(age<2 ? 2 : 0));
        }
    }
}
"""
with tempfile.TemporaryDirectory() as d:
    exe=d+'/test'
    subprocess.run(['c++','-std=c++20','-x','c++','-','-o',exe],input=program,text=True,check=True)
    subprocess.run([exe],check=True)
print('HTile copy, delayed binding, invalidation and reuse OK')
