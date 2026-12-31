// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <atomic>
#include <cerrno>
#include <linux/futex.h>
#include <sys/syscall.h>
#include <unistd.h>

namespace Common {

// Page faults can race a long mprotect. Keep the uncontended path in
// userspace and park prolonged waiters without allocating in the handler.
class PageLock {
public:
    bool try_lock() {
        int expected = 0;
        return state.compare_exchange_strong(expected, 1, std::memory_order_acquire,
                                             std::memory_order_relaxed);
    }

    void lock() {
        if (try_lock()) {
            return;
        }
        for (int i = 0; i < 32; ++i) {
#if defined(__aarch64__)
            asm volatile("yield");
#elif defined(__x86_64__)
            __builtin_ia32_pause();
#endif
            if (!state.load(std::memory_order_relaxed) && try_lock()) {
                return;
            }
        }
        // A woken waiter owns the next wake, even if another thread barges.
        while (state.exchange(2, std::memory_order_acquire) != 0) {
            Futex(FUTEX_WAIT_PRIVATE, 2); // Recheck on EINTR or EAGAIN too.
        }
    }

    void unlock() {
        if (state.exchange(0, std::memory_order_release) == 2) {
            Futex(FUTEX_WAKE_PRIVATE, 1);
        }
    }

private:
    void Futex(int op, int value) {
        const int saved = errno;
        syscall(SYS_futex, &state, op, value, nullptr, nullptr, 0);
        errno = saved;
    }

    static_assert(std::atomic<int>::is_always_lock_free && sizeof(std::atomic<int>) == 4);
    alignas(4) std::atomic<int> state{0}; // 1 held, 2 held with potential waiters
};

} // namespace Common
