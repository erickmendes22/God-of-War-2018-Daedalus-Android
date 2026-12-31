// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "driver_cache_file.h"
#include <unordered_set>
#include <array>
#include "gow234_sizes.h"
#include <cstring>

namespace Gow196 {
namespace fs = std::filesystem;
using Tag = std::uint64_t;
using Vulkan::DriverCacheFile::Checksum;

// Only used by the serial offline process. Never skip creation of live handles.
struct Progress {
    std::unordered_set<Tag> prior, done;
    Tag profile{};
    bool enabled{};

    static Tag Mix(Tag state, Tag key) { return (state ^ key) * 1099511628211ull; }

    void Restore(const fs::path& dir, Tag snapshot, Tag active) {
        enabled = true;
        profile = active;
        prior.clear();
        done.clear();
        if (!snapshot) return;
        std::ifstream in(dir/"completed196");
        Tag saved{}, signature{}, count{}, key{}, check{};
        if (!(in >> saved >> signature >> count) || saved != snapshot || signature != profile) return;
        Tag sum = Mix(snapshot, profile);
        std::unordered_set<Tag> keys;
        for (Tag i=0; i<count; ++i) {
            if (!(in >> key) || !keys.insert(key).second) return;
            sum = Mix(sum,key);
        }
        if (!(in >> check) || check != sum || !(in >> std::ws).eof()) return;
        prior.swap(keys);
        std::fprintf(stderr,"GOW196 restored keys=%zu\n", prior.size());
    }

    // LP64 v13 only. The three fixed-capacity vertex arrays serialize
    // uninitialized tails. Never hash those bytes into a resume decision.
    static Tag BaseStable(std::span<const std::uint8_t> data) {
        Tag version{};
        if (data.size()!=1612) return Checksum(data);
        std::memcpy(&version,data.data(),8);
        if (version!=13) return Checksum(data);
        std::array<std::uint8_t,1612> copy;
        std::memcpy(copy.data(),data.data(),copy.size());
        auto clear=[&](unsigned base,unsigned end,unsigned stride){
            Tag n{};
            std::memcpy(&n,copy.data()+end,8);
            if (n>32) return false;
            std::memset(copy.data()+base+n*stride,0,(32-n)*stride);
            return true;
        };
        if (!clear(360,872,16) || !clear(880,1264,12) || !clear(1272,1528,8))
            return Checksum(data);
        // VkPipelineMultisampleStateCreateInfo padding before pNext.
        std::memset(copy.data()+1540,0,4);
        return Checksum(copy);
    }

    static Tag Stable(std::span<const std::uint8_t> bytes) {
        const auto base=BaseStable(bytes);
        if (!Gow234::specialized(bytes)) return base;
        auto tag=Mix(base,234);
        for (auto size : Gow234::sizes) tag=Mix(Mix(tag,size.w),size.h);
        return tag;
    }

    bool ReuseBlob(Tag key,std::span<const std::uint8_t> bytes) {
        if (!enabled || prior.empty()) return false;
        if (!prior.contains(key) && (Gow234::specialized(bytes) || !prior.contains(Checksum(bytes)))) return false;
        done.insert(key);
        return true;
    }

    bool Reuse(Tag key) {
        if (!enabled || !prior.contains(key)) return false;
        done.insert(key);
        return true;
    }

    void Save(const fs::path& dir, Tag snapshot) const {
        if (!enabled || done.empty()) return;
        auto tmp = dir/"completed196.tmp";
        std::ofstream out(tmp,std::ios::trunc);
        out << snapshot << ' ' << profile << ' ' << done.size() << '\n';
        Tag sum = Mix(snapshot,profile);
        for (auto key : done) {
            out << key << '\n';
            sum = Mix(sum,key);
        }
        out << sum << '\n';
        out.close();
        std::error_code ec;
        if (out) fs::rename(tmp,dir/"completed196",ec);
        if (!out || ec)
            std::fprintf(stderr,"GOW_CACHE_WARNING phase=index errno=%d\n",ec ? ec.value() : errno);
        else std::fprintf(stderr,"GOW196 saved keys=%zu\n",done.size());
    }
};
inline Progress progress;
inline fs::path directory;
inline Tag snapshot{};
}
