// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <array>
#include <atomic>
#include <cstdint>
#include <mutex>
#include <unordered_map>

namespace AmdGpu {
struct TlouLabelTracker {
    using Word=std::uint64_t;
    struct Token {
        Word sequence{}, address{};
        unsigned bytes{}, queue{};
        const char* source{};
    };
    struct Event {
        Token token{};
        Word value{};
        bool completed{};
    };
    Token Issue(Word address,unsigned bytes,unsigned queue,const char* source) {
        if (!address || (bytes!=4 && bytes!=8) || address+bytes<address) return {};
        std::scoped_lock lock{mutex};
        const Token token{++sequence,address,bytes,queue,source};
        ForWords(token,[&](Word a){++pending[a];});
        outstanding.fetch_add(1,std::memory_order_release);
        Record({token,0,false});
        return token;
    }
    // Called only after the existing actual guest store. Never wakes a queue
    // by inventing a value, including in case of a failed mapping.
    void Complete(Token token,Word value) {
        if (!token.sequence) return;
        std::scoped_lock lock{mutex};
        ForWords(token,[&](Word a){
            auto it=pending.find(a);
            if (it!=pending.end() && !--it->second) pending.erase(it);
        });
        Record({token,value,true});
        outstanding.fetch_sub(1,std::memory_order_release);
    }
    void Write(Word address,unsigned bytes,Word value,unsigned queue,const char* source) {
        if (!address || !bytes || address+bytes<address) return;
        std::scoped_lock lock{mutex};
        Record({{++sequence,address,bytes,queue,source},value,true});
    }
    bool Pending(Word address) {
        if (!outstanding.load(std::memory_order_acquire)) return false;
        std::scoped_lock lock{mutex};
        return pending.contains(address&~Word{3});
    }
    Event Last(Word address) {
        std::scoped_lock lock{mutex};
        const Word count=cursor<events.size()?cursor:events.size();
        for (Word n=0;n<count;++n) {
            const auto& e=events[(cursor-1-n)%events.size()];
            if (e.token.address<address+4 && address<e.token.address+e.token.bytes)
                return e;
        }
        return {};
    }
private:
    template<class F> static void ForWords(const Token& token,F f) {
        for (Word a=token.address&~Word{3};a<token.address+token.bytes;a+=4) f(a);
    }
    void Record(Event event) {events[cursor++%events.size()]=event;}
    std::mutex mutex;
    std::unordered_map<Word,unsigned> pending;
    std::atomic<unsigned> outstanding{};
    Word sequence{},cursor{};
    std::array<Event,4096> events{};
};
inline TlouLabelTracker tlou_labels;
}
