// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <array>
#include <cstdint>
#include <utility>

namespace Gow223 {
// One producer owns the keys. Each worker writes one distinct result and
// the pool's Wait synchronizes all results before commit or slot reuse.
struct Batch {
    static constexpr unsigned Capacity = 16;
    struct Entry { std::uint64_t tag; bool success; };
    std::array<Entry, Capacity> entries{};
    unsigned count{}, queued{}, failed{};
    std::uint64_t tag{};

    template<class Pool, class Build>
    void Submit(Pool& pool, Build build) {
        auto* result = &entries.at(count++);
        *result = {tag, false};
        ++queued;
        pool.Push([result, build=std::move(build)]() mutable {
            result->success = build();
            return result->success;
        });
    }

    template<class Pool, class Commit>
    void Flush(Pool& pool, Commit commit) {
        if (!count) return;
        pool.Wait([] {});
        for (unsigned i=0; i<count; ++i) {
            const auto& e=entries[i];
            failed += !e.success;
            commit(e.tag,e.success);
        }
        count=0;
    }
};
}

#include <cstdlib>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <vector>

namespace Gow223 {
// A driver hit is not a recipe. Keep candidates outside the active database
// until the Python publisher verifies the whole dependency graph.
inline bool Stage229(const std::vector<std::uint8_t>& bytes, std::uint64_t hash) {
    const char* root=std::getenv("GOW123_ROOT");
    if (!root || !std::getenv("GOW3_PRECOMPILE_ONLY") || bytes.size()!=1612) return false;
    namespace fs=std::filesystem;
    std::error_code ec;
    const auto folder=fs::path(root)/"optional229";
    if (!fs::is_regular_file(folder.parent_path()/"building",ec)) return false;
    fs::create_directories(folder,ec);
    if (ec || fs::is_symlink(folder,ec)) return false;
    char name[32]{};
    std::snprintf(name,sizeof(name),"g_0x%016llx.key",static_cast<unsigned long long>(hash));
    const auto path=folder/name;
    if (fs::exists(path,ec) || ec) return false;
    auto tmp=path;
    tmp+=".tmp";
    std::ofstream out(tmp,std::ios::binary|std::ios::trunc);
    out.write(reinterpret_cast<const char*>(bytes.data()),bytes.size());
    out.close();
    if (!out) return false;
    std::vector<std::uint8_t> check(bytes.size());
    std::ifstream in(tmp,std::ios::binary);
    if(!in.read(reinterpret_cast<char*>(check.data()),check.size()) || check!=bytes ||
       in.peek()!=std::char_traits<char>::eof()) return false;
    fs::rename(tmp,path,ec);
    return !ec;
}
}
