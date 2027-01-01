"""Replay the R41 rejected BC4 table slot before shader specialization."""
from pathlib import Path
import subprocess,tempfile
root=Path(__file__).resolve().parents[2]
s=(root/'gpu/shadps4/shader_recompiler/resource.h').read_text()
start=s.index('    AmdGpu::Image GetTableSharp(')
end=s.index('    AmdGpu::Image FinishSharp(',start)
func=s[start:end]
source=r'''
#include <cassert>
#include <cstdint>
#include <cstring>
#include <span>
#include <cstdio>
#include <array>
#include <atomic>
#include <algorithm>
#include <bit>
using u64=uint64_t;
using u32=uint32_t;
using std::size_t;
namespace Tlou2 { constexpr u64 ResolveHash=0x62739333b205bedf; bool enabled=true; bool Enabled(){return enabled;} }
namespace AmdGpu {
enum class DataFormat:u32 {FormatInvalid,Format32_32_32,FormatBc4};
enum class NumberFormat:u32 {Unorm,Ubscaled=13};
enum class ImageType {Color3D,Color2D,Color2DArray};
bool IsInteger(NumberFormat){return false;}
struct Image {
    u32 pitch,width,base_array,last_array,tiled,format,address,pad;
    u32 Pitch()const{return pitch+1;}
    bool IsTiled()const{return tiled;}
    DataFormat GetDataFmt()const{return DataFormat(format);}
    NumberFormat GetNumberFmt()const{return NumberFormat(pad);}
    static Image Null(bool){return {};}
    bool Valid()const{return address!=0;}
    explicit operator bool()const{return Valid();}
    bool IsCube()const{return false;}
    ImageType GetViewType(bool)const{return ImageType::Color2D;}
    u32 NumLayers()const{return 1;}
    u32 NumLevels()const{return 1;}
    enum : u32 {height=63,depth=0};
};
}
using TableImageValidator=bool(*)(const AmdGpu::Image&,bool);
std::atomic<TableImageValidator> g_tlou2_table_image_valid{nullptr};
struct Resource {
    struct {size_t flat=0,count=32;} table;
    bool is_depth{},is_written{},is_array{},is_cube_table{};
    bool Fetch(std::span<const u32> src,AmdGpu::Image* out)const{std::memcpy(out,src.data(),sizeof(*out));return true;}
    AmdGpu::Image FinishSharp(AmdGpu::Image image)const{return image;}
'''+func+r'''
};
struct Info {
  std::array<u32,32*8> words{};
  u64 pgm_hash=Tlou2::ResolveHash;
  const auto& FlatUserData()const{return words;}
};
int main(){
  Resource r; Info info;
  AmdGpu::Image good{63,63,0,0,1,2,1234,0};
  auto set=[&](unsigned slot, AmdGpu::Image im){std::memcpy(info.words.data()+8*slot,&im,sizeof(im));};
  set(0,good);
  auto bad=good; bad.pitch=6168;
  set(21,bad);
  assert(r.GetTableSharp(info,0).address==1234 && r.GetTableSharp(info,21).address==0);
  assert(r.GetTableSharp(info,32).address==0);
  for (int type=0;type<5;type++) {
    bad=good;
    if(type==0)bad.pitch=31;
    if(type==1)bad.base_array=1;
    if(type==2)bad.format=0;
    if(type==3)bad.format=1;
    if(type==4)bad.pad=13;
    set(21,bad);assert(r.GetTableSharp(info,21).address==0);
  }
  bad=good;bad.tiled=0;bad.pitch=6168;
  set(21,bad);assert(r.GetTableSharp(info,21).address==1234);
  Tlou2::enabled=false;bad.tiled=1;
  set(21,bad);assert(r.GetTableSharp(info,21).address==1234);
  Tlou2::enabled=true;r.table.count=0;
  // R42 direct read-only temporal input, invalid nfmt=13 with otherwise plausible pitch.
  bad=good;bad.pitch=7695;bad.width=3727;bad.tiled=0;bad.pad=13;
  set(0,bad);assert(r.GetSharp(info).address==0);
  bad.pad=0;set(0,bad);assert(r.GetSharp(info).address==1234);
  bad.pad=13;set(0,bad);r.is_written=true;assert(r.GetSharp(info).address==1234);
  r.is_written=false;info.pgm_hash=0;assert(r.GetSharp(info).address==1234);
  std::puts("R41 BC4 pitch 6169 and R42 temporal nfmt=13 rejected before specialization; valid slots and generic path unchanged");
}
'''
with tempfile.TemporaryDirectory() as d:
    subprocess.run(['c++','-std=c++20','-x','c++','-','-o',d+'/shape'],input=source,text=True,check=True)
    subprocess.run([d+'/shape'],check=True)
