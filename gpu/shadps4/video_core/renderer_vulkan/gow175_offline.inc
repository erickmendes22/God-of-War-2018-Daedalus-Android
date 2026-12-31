// SPDX-License-Identifier: GPL-2.0-or-later
// Included in namespace Vulkan. No input to this path comes from SAF archives.
// All transient machine code and SPIR-V are generated on the user's device.
namespace Learned175 {
struct Stage {
    u64 key, seed, code_digest, output_digest;
    u32 permutation, words;
};
template<class T>
bool Read(std::ifstream& in, T& data) {
    static_assert(std::is_trivially_copyable_v<T>);
    return bool(in.read(reinterpret_cast<char*>(&data),sizeof(data)));
}
inline bool Publish(const std::filesystem::path& file,const void* data,size_t bytes) {
    std::error_code ec;
    if (std::filesystem::exists(file,ec) || ec) return false;
    auto temp=file;
    temp+=".new175";
    std::ofstream out(temp,std::ios::binary|std::ios::trunc);
    out.write(static_cast<const char*>(data),bytes);
    out.close();
    if (!out) { std::filesystem::remove(temp,ec); return false; }
    std::ifstream verify(temp,std::ios::binary);
    std::vector<char> check(bytes);
    if(!verify.read(check.data(),bytes) || std::memcmp(check.data(),data,bytes) ||
       verify.peek()!=std::char_traits<char>::eof()) {
        std::filesystem::remove(temp,ec);
        return false;
    }
    std::filesystem::rename(temp,file,ec);
    return !ec;
}
// R195: only operate on the locked, uncommitted generation. Android may
// deny link(2) even inside app-private storage. Move completed files on the
// same filesystem, with dependencies first and no replacement of donors.
template<class Stop>
bool Merge195(const std::filesystem::path& scratch,const std::filesystem::path& dest,
              bool has_profile,unsigned expected,Stop stop,bool locked=true) {
    namespace fs=std::filesystem;
    std::vector<fs::path> deps,keys;
    std::error_code ec;
    for(fs::directory_iterator it(scratch,ec),end; !ec && it!=end; it.increment(ec)) {
        const auto name=it->path().filename();
        if(has_profile && name=="profile.bin") continue;
        if(!fs::is_regular_file(it->symlink_status(ec)) || ec) return false;
        const auto status=fs::symlink_status(dest/name,ec);
        if(status.type()!=fs::file_type::not_found) return false;
        ec.clear();
        (name.extension()==".key" ? keys : deps).push_back(name);
    }
    if(ec || keys.size()!=expected) return false;
    deps.insert(deps.end(),keys.begin(),keys.end());
    size_t done=0;
    for(const auto& name:deps) {
        if(stop()) break;
        // The per-generation lock excludes other writers during this move.
        if(locked) {
            fs::rename(scratch/name,dest/name,ec);
        } else {
            // Standard offline preparation has no private generation lock.
            // copy_file with no overwrite option refuses existing targets.
            if(!fs::copy_file(scratch/name,dest/name,fs::copy_options::none,ec)) break;
        }
        if(ec) break;
        ++done;
    }
    if(done==deps.size()) return true;
    std::fprintf(stderr,"GOW195 transfer failed code=%d moved=%zu\n",ec.value(),done);
    while(done) {
        const auto& name=deps[--done];
        if(locked) fs::rename(dest/name,scratch/name,ec);
        else fs::remove(dest/name,ec);
        if(ec) std::fprintf(stderr,"GOW195 rollback error=%d\n",ec.value());
    }
    return false;
}
// Compare complete serialized active specializations, never just the seed.
// Return a new slot only for provably disjoint binding layouts. Existing
// metadata, a conflicting live program and the reference bank stay immutable.
struct Slots230 {
    struct Slot { u32 perm; std::filesystem::path folder; };
    std::unordered_map<u64,std::vector<Slot>> slots;
    std::unordered_map<u64,u64> remap;
    std::unordered_map<u64,u32> reserved;
    bool Reserve(std::ifstream& in,u32 count) {
        const auto pos=in.tellg();
        for(u32 i=0;i<count;++i) {
            Stage row{};
            if(!Read(in,row) || row.words<16 || row.words>65536 || row.permutation>65535) return false;
            reserved[row.seed]=std::max(reserved[row.seed],row.permutation+1);
            in.seekg(292+4*row.words,std::ios::cur);
        }
        in.seekg(pos);
        return bool(in);
    }
    bool indexed=false;
    bool Index(const std::filesystem::path& dest) {
        if(indexed) return true;
        std::error_code ec;

        for(std::filesystem::directory_iterator it(dest,ec),end; !ec && it!=end; it.increment(ec)) {
            const auto n=it->path().filename().string();
            if(n.size()<24 || !n.ends_with(".spv") || n[18]!='_') continue;
            if(!n.starts_with("0x") || n.size()>28) continue;
            u64 seed=0; u32 perm=0;
            bool valid=true;
            for(size_t j=2;j<18;++j) {
                const char ch=n[j];
                if(ch>='0' && ch<='9') seed=seed*16+(ch-'0');
                else if(ch>='a' && ch<='f') seed=seed*16+(ch-'a'+10);
                else valid=false;
            }
            for(size_t j=19;j<n.size()-4;++j) {
                if(n[j]<'0'||n[j]>'9') valid=false;
                else perm=perm*10+n[j]-'0';
            }
            if(!valid || perm>65535) continue;
            slots[seed].push_back({perm,dest});
        }
        indexed=!ec;
        if(ec) slots.clear();
        return indexed;
    }
    // v12 LP64, no fetch data and no vertex attributes. The first 17 bits
    // (stride, formatting, swizzle, tid) always participate in buffer equality.
    // Both bindings must be active because the draw matcher is asymmetric.
    template<class A,class B>
    static bool Disjoint(const A& a,const B& b) {
        if(a.size()<452 || b.size()<452) return false;
        auto field=[](const auto& bytes,size_t offset) {
            u64 n{};
            std::memcpy(&n,bytes.data()+offset,8);
            return n;
        };
        if(field(a,292)!=128 || field(b,292)!=128 ||
           field(a,428) || field(b,428) || field(a,436) || field(b,436)) return false;
        const auto count=field(a,444);
        if(count>40 || field(b,444)!=count || 452+16*count>std::min(a.size(),b.size())) return false;
        for(size_t i=0;i<count;++i) {
            if(a[427-i]!='1' || b[427-i]!='1') continue;
            if((field(a,452+16*i)^field(b,452+16*i))&0x1ffffu) return true;
        }
        return false;
    }
    // Resolve with the actual target-profile serialization, including all
    // descriptors. An equal specialization with different code fails closed.
    template<class Bytes,class Words>
    bool Resolve(u64 seed,u64 original,const Bytes& spec,const Words& spv,
                 u32& perm,u64& id,bool& reuse) {
        if(spec.size()<428 || spv.empty()) return false;
        u32 next=reserved[seed];
        bool ambiguous=false;
        for(const auto& entry:slots[seed]) {
            next=std::max(next,entry.perm+1);
            const auto key=HashCombine(seed,u64(entry.perm));
            const auto file=entry.folder/fmt::format("{:#018x}.meta",key);
            std::ifstream meta(file,std::ios::binary);
            u32 ver{},abi{};u64 recorded{},idx{};
            if(!Read(meta,ver)||ver!=Serialization::ShaderMetaVersion||
               !Read(meta,abi)||abi!=Serialization::GowShaderVersion()||
               !Read(meta,recorded)||recorded!=key||!Read(meta,idx)||idx!=entry.perm) return false;
            std::vector<u8> prefix(spec.size());
            if(!meta.read(reinterpret_cast<char*>(prefix.data()),prefix.size())) return false;
            if(std::memcmp(prefix.data(),spec.data(),spec.size())==0) {
                std::ifstream binary(entry.folder/fmt::format("{:#018x}_{}.spv",seed,entry.perm),
                                     std::ios::binary);
                std::vector<u32> code(spv.size());
                if(!binary.read(reinterpret_cast<char*>(code.data()),code.size()*4) ||
                   binary.peek()!=std::char_traits<char>::eof() ||
                   std::memcmp(code.data(),spv.data(),code.size()*4)) return false;
                perm=entry.perm;
                id=key;
                reuse=true;
                remap[original]=id;
                return true;
            }
            // Same bindings could compare equal at draw time when a descriptor
            // is unbound. Never install another slot in this ambiguous case.
            if(!std::memcmp(prefix.data(),spec.data(),12) && !Disjoint(prefix,spec)) ambiguous=true;
        }
        if(ambiguous || !next || next>65535) return false;
        perm=next;
        id=HashCombine(seed,u64(next));
        return true;
    }
};
inline bool RebuildBank229(std::ifstream& in,bool& consumed,const Shader::Profile& profile,Shader::Pools& pools,
                    const std::function<void(u32,u32)>& progress) {
    const auto title=std::string(Common::ElfInfo::Instance().GameSerial());
    if(title!="CUSA07408" && title!="CUSA07410" && title!="CUSA07411" && title!="CUSA07412")return false;
    const auto* model=std::getenv("GOW175_MODEL");
    const auto* root=std::getenv("GOW3_GPU_USER_DIR");
    if (!model || !root || !std::getenv("GOW3_PRECOMPILE_ONLY") ||
        !std::getenv("GOW137_WAD") || EmulatorSettings.IsPipelineCacheArchived() ||
        EmulatorSettings.IsDumpShaders() || EmulatorSettings.IsPatchShaders() || Serialization::GowShaderVersion()!=142) {
        std::fprintf(stderr,"GOW179 replay disabled ABI=%u title=%s\n",Serialization::GowShaderVersion(),title.c_str());
        return false;
    }
    const auto dest=std::filesystem::path(root)/"cache"/title;
    std::error_code ec;
    bool shell=false, has_profile=false, existing=false;
    if (std::filesystem::exists(dest,ec)) {
        if (std::filesystem::is_symlink(dest,ec) || ec) return false;
        for(std::filesystem::directory_iterator it(dest,ec),end; !ec && it!=end; it.increment(ec)) {
            if(it->is_symlink(ec) || ec) return false;
            shell=true;
            if(it->path().filename()=="driver-v1" && it->is_directory(ec)) continue;
            const auto ext=it->path().extension();
            if((ext==".meta"||ext==".spv"||ext==".key") && it->is_regular_file(ec)) {
                existing=true;
                continue;
            }
            if(it->path().filename()!="profile.bin" || !it->is_regular_file(ec) ||
               it->file_size(ec)!=sizeof(profile) || ec) return false;
            Shader::Profile saved{};
            std::ifstream previous(it->path(),std::ios::binary);
            if(!Read(previous,saved) || saved!=profile) return false;
            has_profile=true;
        }
    }
    if (ec || (existing && !has_profile)) return false;

    u32 magic{},stages{},keys{};
    Shader::Profile src{};
    if (!Read(in,magic)||magic!=176||!Read(in,stages)||!Read(in,keys)||
        stages>183500||keys>183500||!Read(in,src)||sizeof(src)!=144||
        sizeof(Shader::RuntimeInfo)!=280||sizeof(Shader::Backend::Bindings)!=12) return false;
    src.gow_cache_identity=profile.gow_cache_identity;
    // A different compiler profile requires independent fingerprint verification
    // and new descriptor masks. Only the active profile produces cached modules.
    const bool adapt=src!=profile;
    // These are raw translator outputs, before Gow57::prepare applies the
    // active viewport fixes. Never restore a foreign VkPipelineCache or
    // overwrite an occupied local permutation.
    std::vector<std::filesystem::path> sources229;
    if(const char* generation=std::getenv("GOW123_ROOT"); generation && !adapt) {
        std::ifstream paths(std::filesystem::path(generation)/"sources229");
        std::string path;
        while(std::getline(paths,path)) {
            std::filesystem::path folder(path);
            if(folder.filename()!=title || folder==dest) continue;
            std::ifstream file(folder/"profile.bin",std::ios::binary);
            Shader::Profile other{};
            if(!Read(file,other)) continue;
            other.gow_cache_identity=profile.gow_cache_identity;
            if(other==profile) sources229.push_back(folder);
        }
    }
    u32 shared229=0;
    Slots230 slots230;
    if(existing && !slots230.Reserve(in,stages)) return false;
    u32 conflicts230=0,created230=0,reused230=0;

    std::fprintf(stderr,"GOW179 title=%s adapt=%d slots=%u align=%u\n",title.c_str(),
                 int(adapt),profile.uniform_buffer_slots,profile.uniform_buffer_alignment);
    auto scratch=dest;
    scratch+=".rebuild175";
    std::filesystem::remove_all(scratch,ec);
    if (ec || !std::filesystem::create_directories(scratch,ec)) return false;
    SCOPE_EXIT { std::filesystem::remove_all(scratch,ec); };
    const auto* cancel=std::getenv("GOW111_CANCEL");
    auto cancelled=[&]{return cancel && std::filesystem::exists(cancel,ec);};
    std::unordered_map<u64,bool> ready;
    std::unordered_map<u64,u16> masks;
    u32 changed179=0,donors195=0,reused195=0;
    std::unordered_map<u64,Shader::HwFragmentRuntimeInfo> fragments;
    u32 eligible=0,compiled=0,published=0,blocked195=0;
    for(u32 i=0;i<stages;++i) {
        if(cancelled()) return false;
        if(progress && i%16==0) progress(i,stages+keys);
        Stage row{};
        Shader::RuntimeInfo rt{};
        Shader::Backend::Bindings start{};
        if(!Read(in,row)||!Read(in,start)||!Read(in,rt)||row.words<16||row.words>65536||
            row.permutation>65535||HashCombine(row.seed,u64(row.permutation))!=row.key) return false;
        std::vector<u32> flat(row.words);
        if(!in.read(reinterpret_cast<char*>(flat.data()),row.words*4))return false;
        if(rt.hw_stage==Shader::HwStage::Fragment)fragments.emplace(row.key,rt.hw.fs);
        auto binary=fmt::format("{:#018x}_{}.spv",row.seed,row.permutation);
        auto metadata=fmt::format("{:#018x}.meta",row.key);
        // A donor may already contain this permutation. Never replace it or
        // use it for a different specialization, even if the filename matches.
        const bool donor=existing && (std::filesystem::exists(dest/binary,ec) ||
                                      std::filesystem::exists(dest/metadata,ec));
        u64 previousDigest{};
        bool conflict230=false;
        if(donor) {
            ++donors195;
            std::ifstream prior(dest/metadata,std::ios::binary);
            u32 ver{},abi{};u64 id{},perm{};
            Shader::Backend::Bindings old{};
            Shader::RuntimeInfo state{};
            if(!Read(prior,ver)||ver!=Serialization::ShaderMetaVersion||
               !Read(prior,abi)||abi!=Serialization::GowShaderVersion()||
               !Read(prior,id)||id!=row.key||!Read(prior,perm)||perm!=row.permutation||
               !Read(prior,old)||!Read(prior,state)||
               std::memcmp(&state,&rt,sizeof(rt)))continue;
            if(old!=start) {
                if(rt.hw_stage!=Shader::HwStage::Vertex || !row.code_digest) continue;
                conflict230=true;
                ++conflicts230;
            }
            const auto size=std::filesystem::file_size(dest/binary,ec);
            if(ec||!size||size>(16u<<20)||size%4)continue;
            std::vector<u8> previous(size);
            std::ifstream file(dest/binary,std::ios::binary);
            if(!file.read(reinterpret_cast<char*>(previous.data()),size))continue;
            previousDigest=XXH3_64bits(previous.data(),size);
            if(!adapt && !conflict230){
                if(previousDigest==row.output_digest) { ready[row.key]=true; ++reused195; }
                continue;
            }
        }
        if(!donor && !sources229.empty()) {
            for(const auto& folder:sources229) {
                auto bytes229=[&](const auto& file,size_t minimum) {
                    std::error_code err;
                    std::vector<u8> result;
                    if(!std::filesystem::is_regular_file(std::filesystem::symlink_status(file,err))) return result;
                    const auto size=std::filesystem::file_size(file,err);
                    if(err || size<minimum || size>(16u<<20)) return result;
                    result.resize(size);
                    std::ifstream stream(file,std::ios::binary);
                    if(!stream.read(reinterpret_cast<char*>(result.data()),size)) result.clear();
                    return result;
                };
                auto data=bytes229(folder/binary,20);
                if(data.empty() || data.size()%4 || XXH3_64bits(data.data(),data.size())!=row.output_digest) continue;
                auto meta=bytes229(folder/metadata,10652);
                if(meta.empty()) continue;
                u32 ver{},abi{};u64 id{},perm{};
                std::memcpy(&ver,meta.data(),4);
                std::memcpy(&abi,meta.data()+4,4);
                std::memcpy(&id,meta.data()+8,8);
                std::memcpy(&perm,meta.data()+16,8);
                if(ver!=Serialization::ShaderMetaVersion || abi!=Serialization::GowShaderVersion() ||
                   id!=row.key || perm!=row.permutation ||
                   std::memcmp(meta.data()+24,&start,sizeof(start)) ||
                   std::memcmp(meta.data()+36,&rt,sizeof(rt))) continue;
                if(!Publish(scratch/binary,data.data(),data.size())) continue;
                if(!Publish(scratch/metadata,meta.data(),meta.size())) {
                    std::filesystem::remove(scratch/binary,ec);
                    ec.clear();
                    continue;
                }
                if(rt.hw_stage==Shader::HwStage::Vertex)
                    slots230.slots[row.seed].push_back({row.permutation,scratch});
                ++shared229;
                ready[row.key]=true;
                break;
            }
            if(ready.contains(row.key)) continue;
        }
        auto code=Shader::Wad137::Code175(row.seed);
        if(code.empty() || (row.code_digest && XXH3_64bits(code.data(),code.size_bytes())!=row.code_digest))continue;
        ++eligible;
        if(rt.hw_stage==Shader::HwStage::Vertex && rt.hw.vs.motion_vectors)continue;
        Shader::ShaderParams params{std::span<const u32,16>(flat.data(),16),code,row.seed};
        auto verifyOriginal203=[&] {
            Gow203::Original original;
            // Check the original fingerprint without submitting the reference
            // module or copying its descriptor set.
            auto referenceRuntime=rt;
            Shader::Info reference(rt.hw_stage,rt.sw_stage,params);
            reference.replay175=flat;
            Shader::Gcn::FetchShaderSnapshot emptyRef{};
            emptyRef.info=&reference;
            Shader::Gcn::ScopedFetchShaderSnapshot snapshot(emptyRef);
            auto bindings=start;
            const auto irRef=Shader::TranslateProgram(code,pools,reference,referenceRuntime,src);
            if(reference.translation_failed || reference.has_fetch_shader || reference.invalid175)return false;
            const auto check=Shader::Backend::SPIRV::EmitSPIRV(src,referenceRuntime,irRef,bindings);
            return !check.empty() && XXH3_64bits(check.data(),check.size()*4)==row.output_digest;
        };
        if(adapt && !verifyOriginal203())continue;
        Shader::Info info(rt.hw_stage,rt.sw_stage,params);
        info.replay175=flat;
        Shader::Gcn::FetchShaderSnapshot empty{};
        empty.info=&info;
        Shader::Gcn::ScopedFetchShaderSnapshot guard(empty);
        auto binding=start;
        const auto ir=Shader::TranslateProgram(code,pools,info,rt,profile);
        if(info.translation_failed || info.has_fetch_shader || info.invalid175) continue;
        auto spv=Shader::Backend::SPIRV::EmitSPIRV(profile,rt,ir,binding);
        ++compiled;
        if(spv.empty() || spv.front()!=0x07230203u)continue;
        const auto emitted=XXH3_64bits(spv.data(),spv.size()*4);
        if(!adapt && emitted!=row.output_digest) {
            const bool atlas=std::any_of(info.images.begin(),info.images.end(),
                [&](const auto& d){ return d.Atlas203(info,d.GetSharp(info)); });
            if(!atlas || !verifyOriginal203())continue;
        }
        if(adapt) {
            u16 mask=0;
            const auto slots=std::min<u32>(profile.uniform_buffer_slots,info.buffers.size());
            for(u32 j=0;j<slots;++j) {
                const auto& desc=info.buffers[j];
                if(Shader::UniformBufferSizeLog2(profile,info,desc,desc.GetSharp(info),j))
                    mask|=u16(1u<<j);
            }
            masks.emplace(row.key,mask);
            changed179+=emitted!=row.output_digest;
            if(donor && !conflict230) {
                if(previousDigest==emitted) { ready[row.key]=true; ++reused195; }
                continue;
            }
        }
        Shader::StageSpecialization spec(info,rt,profile,start);
        u64 outKey=row.key;
        u32 outPerm=row.permutation;
        if(conflict230) {
            if(spec.bitset.none() || !slots230.Index(dest)) continue;
            Serialization::Archive check230;
            spec.Serialize(check230);
            bool reuse=false;
            if(!slots230.Resolve(row.seed,row.key,check230.TakeOff(),spv,outPerm,outKey,reuse))
                continue;
            if(reuse) {
                ready[row.key]=true;
                ++reused230;
                continue;
            }
            binary=fmt::format("{:#018x}_{}.spv",row.seed,outPerm);
            metadata=fmt::format("{:#018x}.meta",outKey);
            if(std::filesystem::exists(dest/binary,ec)||ec||
               std::filesystem::exists(dest/metadata,ec)||ec) continue;
        }
        Serialization::Archive ar;
        Serialization::Writer meta{ar};
        meta.Write(Serialization::ShaderMetaVersion);
        meta.Write(Serialization::GowShaderVersion());
        meta.Write(outKey);
        meta.Write(size_t(outPerm));
        spec.Serialize(ar);
        info.Serialize(ar);
        auto bytes=ar.TakeOff();
        if(!Publish(scratch/binary,spv.data(),spv.size()*4)||
           !Publish(scratch/metadata,bytes.data(),bytes.size())) {
            std::fprintf(stderr,"GOW229 stage write rejected id=%llx\n",(unsigned long long)row.key);
            std::filesystem::remove(scratch/binary,ec);
            ec.clear();
            continue;
        }
        ready[row.key]=true;
        if(conflict230) {
            slots230.remap[row.key]=outKey;
            ++created230;
        }
        if(rt.hw_stage==Shader::HwStage::Vertex)
            slots230.slots[row.seed].push_back({outPerm,scratch});
    }
    u32 rekeyed230=0;
    for(u32 i=0;i<keys;++i) {
        if(cancelled()) return false;
        u64 name{};
        u32 len{};
        if(!Read(in,name)||!Read(in,len)||(len!=16 && len!=1604 && len!=1612))return false;
        std::vector<u8> data(len);
        if(!in.read(reinterpret_cast<char*>(data.data()),len))return false;
        const bool compute=len==16;
        bool ok=true,moved230=false;
        for(unsigned j=0;j<(compute?1u:6u);++j) {
            u64 id{};
            std::memcpy(&id,data.data()+8+j*8,8);
            if(id&&!ready.contains(id))ok=false;
            if(!compute && id && slots230.remap.contains(id)) {
                const u64 changed=slots230.remap.at(id);
                std::memcpy(data.data()+8+j*8,&changed,8);
                moved230=true;
            }
            if(adapt && !compute && id && ready.contains(id)) {
                const auto mask=masks.at(id);
                std::memcpy(data.data()+len-12+j*2,&mask,2);
            }
        }
        if(!ok) { ++blocked195; continue; }
        if(moved230) name=XXH3_64bits(data.data()+8,352);
        const auto filename=fmt::format("{}_{:#018x}.key",compute?'c':'g',name);
        if(existing && std::filesystem::exists(dest/filename,ec))continue;
        if(len==1604) {
            // Recreate RectList/QuadList support exactly as the graphics pipeline does.
            using namespace Shader::Backend::SPIRV;
            u64 fs{},expected{};
            std::memcpy(&fs,data.data()+8,8);
            std::memcpy(&expected,data.data()+1584,8);
            if(fs && !fragments.contains(fs))continue;
            const auto inputs=fs?fragments.at(fs):Shader::HwFragmentRuntimeInfo{};
            const auto primitive=data[352]&31;
            if((primitive!=17 && primitive!=19)||inputs.num_inputs>32)continue;
            const auto type=primitive==17?AuxShaderType::RectListTCS:AuxShaderType::QuadListTCS;
            Serialization::Archive ar;
            Serialization::Writer writer{ar};
            writer.Write(EmitAuxilaryTessShader(type,inputs));
            writer.Write(EmitAuxilaryTessShader(AuxShaderType::PassthroughTES,inputs));
            auto support=ar.TakeOff();
            if(XXH3_64bits(support.data(),support.size())!=expected)continue;
            data.erase(data.begin()+1584,data.begin()+1592);
            data.insert(data.begin()+1584,support.begin(),support.end());
            len=data.size();
        }
        if(!Publish(scratch/filename,
                    data.data(),len)) {
            std::fprintf(stderr,"GOW229 key write rejected %s\n",filename.c_str());
            ++blocked195;
            continue;
        }
        ++published;
        rekeyed230+=moved230;
    }
    consumed=true;
    std::fprintf(stderr,"GOW230 vsConflicts=%u vsNew=%u vsReused=%u rekeyed=%u\n",
                 conflicts230,created230,reused230,rekeyed230);
    std::fprintf(stderr,"GOW229 compatibleSources=%zu exactModules=%u\n",sources229.size(),shared229);
    std::fprintf(stderr,"GOW179 active profile modules changed=%u\n",changed179);
    std::fprintf(stderr,"GOW195 donorStages=%u exactDonors=%u rejectedDonors=%u\n",
                 donors195,reused195,donors195-reused195);
    std::fprintf(stderr,"GOW195 stages=%u eligible=%u emitted=%u ready=%zu blockedKeys=%u staged=%u/%u\n",
                 stages,eligible,compiled,ready.size(),blocked195,published,keys);
    if(!published || cancelled()) return false;
    // Abort on a generation-wide transfer failure, never parse an uncommitted
    // donor as if it were the successful result of a previous bank.
    consumed=false;
    const auto* generation=std::getenv("GOW123_ROOT");
    const auto marker=generation ? std::filesystem::path(generation)/"expected195" : std::filesystem::path{};
    if(generation) {
        unsigned count=0;
        if(existing) {
            for(std::filesystem::directory_iterator it(dest,ec),end; !ec && it!=end; it.increment(ec))
                count+=it->path().extension()==".key";
        }
        if(ec) return false;
        const auto total=std::to_string(count+published);
        auto next=marker;
        next+=".next229";
        if(!Publish(next,total.data(),total.size())) return false;
        std::filesystem::rename(next,marker,ec);
        if(ec) return false;
    }
    bool committed=false;
    if(has_profile || Publish(scratch/"profile.bin",&profile,sizeof(profile))) {
        if(shell) {
            committed=Merge195(scratch,dest,has_profile,published,cancelled,generation!=nullptr);
        } else {
            std::filesystem::rename(scratch,dest,ec);
            committed=!ec;
        }
    }
    if(!committed) {
        std::fprintf(stderr,"GOW195 publish failed staged=%u code=%d\n",published,ec.value());
        return false;
    }
    consumed=true;
    std::fprintf(stderr,"GOW176 WAD=%u emitted=%u exactIncludingReuse=%zu newKeys=%u/%u\n",
                 eligible,compiled,ready.size(),published,keys);
    return true;
}
// Each trusted bank has its own compiler profile. Never alias slots or combine
// support state across captures. Retry missing keys in subsequent banks.
inline bool Rebuild(const Shader::Profile& profile,Shader::Pools& pools,
                    const std::function<void(u32,u32)>& progress) {
    const auto* path=std::getenv("GOW175_MODEL");
    if(!path) return false;
    std::ifstream in(path,std::ios::binary);
    bool any=false;
    while(in && in.peek()!=std::char_traits<char>::eof()) {
        if(const auto* cancel=std::getenv("GOW111_CANCEL"); cancel && std::filesystem::exists(cancel))
            return false;
        bool consumed=false;
        any|=RebuildBank229(in,consumed,profile,pools,progress);
        if(!consumed) break;
    }
    return any;
}
} // namespace Learned175
