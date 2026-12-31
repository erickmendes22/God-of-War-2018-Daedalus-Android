// SPDX-License-Identifier: GPL-2.0-or-later
#include "common/page_lock.h"
#include "common/range_lock.h"
#include <array>
#include <barrier>
#include <cassert>
#include <thread>
#include <vector>

int main() {
    std::array<Common::PageLock, 6> locks;
    assert(locks[0].try_lock());
    assert(!locks[0].try_lock());
    locks[0].unlock();
    std::array<int, 6> counts{};
    std::barrier start{8};
    std::vector<std::thread> threads;
    for (int i = 0; i < 8; ++i) {
        threads.emplace_back([&, i] {
            start.arrive_and_wait();
            for (int n = 0; n < 20000; ++n) {
                const int first = (n + i) % 4;
                errno = EDOM;
                {
                    Common::RangeLockGuard guard(locks.begin() + first, locks.begin() + first + 3);
                    for (int j = first; j < first + 3; ++j) ++counts[j];
                }
                assert(errno == EDOM);
            }
        });
    }
    for (auto& t : threads) t.join();
    assert((counts == std::array{40000,80000,120000,120000,80000,40000}));
}
