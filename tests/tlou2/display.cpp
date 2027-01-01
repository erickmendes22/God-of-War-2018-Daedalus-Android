#include "gpu/shadps4/shader_recompiler/tlou2_gpu.h"
#include <cassert>
#include <cstdio>
using Shader::Tlou2::SurfacePaddingAlias;

struct Surface {
    enum class Type { Color2D=9, Color3D=10 } type=Type::Color2D;
    enum class Tile { Linear=8, Display1DThin=9, Display2DThin=10, Thin1DThin=13, Thin2DThin=14 } tile_mode=Tile::Display2DThin;
    struct Properties {bool is_volume{}, is_block{}, is_depth{}, has_stencil{}, is_pow2{};} props;
    struct Extent {
        unsigned width=2560,height=1440,depth=1;
        bool operator==(const Extent&) const = default;
    } size;
    struct Resources {unsigned levels=1,layers=1;} resources;
    uint64_t guest_address=0x1301000000ULL;
    unsigned guest_size=0xe60000, pitch=2560, num_bits=32, num_samples=1;
    unsigned pixel_format=64,bank_swizzle=0,array_mode=4;
    bool alt_tile=false;
};

int main(){
    Surface video, target;
    target.guest_size=0xf00000;
    assert(SurfacePaddingAlias(video,target));
    assert(SurfacePaddingAlias(target,video));
    assert(!SurfacePaddingAlias(video,video));
    auto reject=[&](auto change){
        auto x=target;
        change(x);
        assert(!SurfacePaddingAlias(x,video));
        assert(!SurfacePaddingAlias(video,x));
    };
    reject([](auto& x){x.guest_address+=4096;});
    reject([](auto& x){x.guest_size++;});
    reject([](auto& x){x.guest_size=0x1000000;});
    reject([](auto& x){x.guest_size=2560*4*1432;});
    reject([](auto& x){x.size.width--;});
    reject([](auto& x){x.size.height--;});
    reject([](auto& x){x.pitch=0;});
    reject([](auto& x){x.num_samples=2;});
    reject([](auto& x){x.num_bits=64;});
    reject([](auto& x){x.resources.levels++;});
    reject([](auto& x){x.resources.layers++;});
    reject([](auto& x){x.props.is_depth=true;});
    reject([](auto& x){x.props.has_stencil=true;});
    reject([](auto& x){x.props.is_block=true;});
    reject([](auto& x){x.props.is_volume=true;});
    reject([](auto& x){x.props.is_pow2=true;});
    reject([](auto& x){x.pixel_format++;});
    reject([](auto& x){x.bank_swizzle++;});
    reject([](auto& x){x.alt_tile=true;});
    reject([](auto& x){x.array_mode++;});
    reject([](auto& x){x.tile_mode=Surface::Tile::Linear;});
    reject([](auto& x){x.type=Surface::Type::Color3D;});
    for(unsigned rows=0;rows<4096;++rows) {
        target.guest_size=rows*2560*4;
        assert(SurfacePaddingAlias(video,target)==(rows==1440 || rows==1536));
    }
    Surface hdr;
    hdr.guest_address=0x1301000000ULL;
    hdr.tile_mode=Surface::Tile::Thin2DThin;
    hdr.num_bits=64;
    hdr.guest_size=0x1cc0000;
    auto cb=hdr;
    cb.guest_size=0x1e00000;
    assert(SurfacePaddingAlias(hdr,cb) && SurfacePaddingAlias(cb,hdr));
    for(auto mode : {9,10,13,14}) for(auto bits : {8,16,32,64,128}) {
        hdr.tile_mode=static_cast<Surface::Tile>(mode);
        hdr.num_bits=bits;
        hdr.guest_size=1472*2560*(bits/8);
        cb=hdr;
        cb.guest_size=1536*2560*(bits/8);
        assert(SurfacePaddingAlias(hdr,cb) && SurfacePaddingAlias(cb,hdr));
        cb.tile_mode=static_cast<Surface::Tile>(mode==10?14:10);
        assert(!SurfacePaddingAlias(hdr,cb) && !SurfacePaddingAlias(cb,hdr));
    }
    puts("R18 HDR overlap and 20 tiled surface combinations OK");
    puts("TLOU2 display alias: both binding orders, 22 conflicts and 4096 heights OK");
}
