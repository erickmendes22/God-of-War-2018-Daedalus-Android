// Host control of the production replay and profile gates. Compiler output is simulated.
#include <bits/stdc++.h>
#include "common/hash.h"
#include "shader_recompiler/gow203_atlas.h"
#include "common/scope_exit.h"
#include "shader_recompiler/backend/bindings.h"
#include "shader_recompiler/profile.h"
#include "shader_recompiler/params.h"
extern "C" u64 XXH3_64bits(const void*,size_t);
namespace fs=std::filesystem;
struct Settings {
 bool IsPipelineCacheArchived(){return false;}
 bool IsDumpShaders(){return false;}
 bool IsPatchShaders(){return false;}
} EmulatorSettings;
namespace Common {
struct ElfInfo {
 static ElfInfo Instance(){return {};}
 std::string GameSerial(){return "CUSA07410";}
};}
namespace fmt {
std::string format(const char*,u64 n){char s[64];sprintf(s,"0x%016lx.meta",n);return s;}
std::string format(const char*,char c,u64 n){char s[64];sprintf(s,"%c_0x%016lx.key",c,n);return s;}
std::string format(const char*,u64 n,u32 i){char s[64];sprintf(s,"0x%016lx_%u.spv",n,i);return s;}
}
namespace Serialization {
constexpr u32 ShaderMetaVersion=12;
u32 GowShaderVersion(){return 142;}
struct Archive{std::vector<u8> v;auto TakeOff(){return v;}};
struct Writer{Archive&a;template<class T>void Write(T t){auto*s=(u8*)&t;a.v.insert(a.v.end(),s,s+sizeof(T));}};
}
namespace Shader {
struct Pools{};
enum class HwStage:u32 {Fragment,Vertex,Compute=6};
struct HwFragmentRuntimeInfo{u32 num_inputs;};
struct RuntimeInfo{u32 sw_stage;HwStage hw_stage;char pad[268];union {struct{bool motion_vectors;}vs;HwFragmentRuntimeInfo fs;}hw;};
struct Desc{bool Atlas203(const auto&,int)const{return false;}int GetSharp(const auto&)const{return 1;}};
struct Info{std::array<Desc,0> images{};void Serialize(auto&){} Info(HwStage,u32,ShaderParams){} std::span<u32> replay175;bool translation_failed{},has_fetch_shader{},invalid175{};std::array<Desc,2> buffers;};
int UniformBufferSizeLog2(const Profile& p,auto&,auto&,int,u32 i){return p.uniform_buffer_level && i==unsigned(!p.uniform_adreno840)?12:0;}
namespace Gcn {struct FetchShaderSnapshot{Info*info;};struct ScopedFetchShaderSnapshot{FetchShaderSnapshot&x;};}
struct StageSpecialization{std::bitset<128> bitset{};Backend::Bindings b;RuntimeInfo rt;StageSpecialization(Info&,RuntimeInfo r,auto&,Backend::Bindings a):b(a),rt(r){}void Serialize(Serialization::Archive&a){Serialization::Writer w{a};w.Write(b);w.Write(rt);}};
namespace Wad137 {std::span<const u32> Code175(u64){static u32 data[]={123};return data;}}
auto TranslateProgram(auto&&,Pools&,Info&,RuntimeInfo&,const Profile&p){return p.uniform_adreno840;}
namespace Backend::SPIRV{
enum class AuxShaderType {RectListTCS,QuadListTCS,PassthroughTES};
std::vector<u32> EmitAuxilaryTessShader(AuxShaderType,const HwFragmentRuntimeInfo&){return {};}
std::vector<u32> EmitSPIRV(const Profile& p,auto&,bool reference,auto&){
 assert(reference==p.uniform_adreno840);
 return {0x07230203u,reference?840u:p.subgroup_size};
}
}}
namespace Vulkan {
#include "../../gpu/shadps4/video_core/renderer_vulkan/gow175_offline.inc"
}
int main(int argc,char**argv){
 assert(argc==2);
 fs::path dir(argv[1]);
 setenv("GOW175_MODEL",(dir/"state").c_str(),1);
 setenv("GOW3_GPU_USER_DIR",argv[1],1);
 setenv("GOW3_PRECOMPILE_ONLY","1",1);
 setenv("GOW137_WAD","fixture",1);
 Shader::Pools pools;
 Shader::Profile src{};
 src.uniform_adreno840=true;src.uniform_buffer_level=2;src.uniform_buffer_slots=12;
 auto active=src;active.uniform_adreno840=false;
 auto save=[&](bool valid){
   std::ofstream out(dir/"state",std::ios::binary);
   auto put=[&](const auto&x){out.write((const char*)&x,sizeof x);};
   put(176u);put(1u);put(1u);put(src);
   u64 seed=123,key=HashCombine(seed,u64{0});
   u32 code=123,expected[]={0x07230203,840};
   put(Vulkan::Learned175::Stage{key,seed,XXH3_64bits(&code,4),XXH3_64bits(expected,8)+!valid,0,16});
   put(Shader::Backend::Bindings{});put(Shader::RuntimeInfo{});put(std::array<u32,16>{});
   put(u64{5});put(1612u);
   std::array<u8,1612> data{};data[0]=13;data[1600]=1;memcpy(data.data()+8,&key,8);put(data);
 };
 auto replay=[&]{return Vulkan::Learned175::Rebuild(active,pools,{});};
 save(false);assert(!replay());
 save(true);
 auto folder=dir/"cache/CUSA07410";
 for(u32 level : {2u,1u,0u}) {
   active.uniform_buffer_level=level;
   active.uniform_buffer_slots=level?12:0;
   active.uniform_buffer_alignment=64;
   active.subgroup_size=32u<<level;
   active.support_int8=level!=2;
   assert(replay());
   assert(!fs::exists(dir/"cache/CUSA07408"));
   std::ifstream key(folder/"g_0x0000000000000005.key");key.seekg(1600);
   assert(key.get()==(level?2:0));
   std::ifstream bin(folder/"0x000000000000007b_0.spv");u32 result[2]{};
   bin.read((char*)result,8);assert(result[1]==active.subgroup_size);
   Shader::Profile saved{};
   std::ifstream prior(folder/"profile.bin");
   prior.read((char*)&saved,sizeof saved);assert(saved==active);
   active.subgroup_size++;
   assert(!replay());
   fs::remove_all(folder);
 }
 active=src;
 assert(replay());
}
