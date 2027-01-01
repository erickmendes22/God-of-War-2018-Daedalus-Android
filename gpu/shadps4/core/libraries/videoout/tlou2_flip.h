// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <array>
#include <bit>
#include <cstdint>

namespace Libraries::VideoOut {
// The GPU consumes the token in the same command buffer as the draw.
// Use only dwords so this remains valid at a 4-byte PM4 packet boundary.
struct FlipToken {
    static constexpr uint32_t Tag = 0x544c4632;
    uint32_t tag, handle, slot, lo, hi;
    static constexpr FlipToken Make(uint32_t handle, uint32_t slot, int64_t arg) {
        const auto bits = std::bit_cast<uint64_t>(arg);
        return {Tag, handle, slot, uint32_t(bits), uint32_t(bits >> 32)};
    }
    constexpr int64_t Argument() const {
        return std::bit_cast<int64_t>((uint64_t(hi) << 32) | lo);
    }
};
static_assert(sizeof(FlipToken) == 20);

// Serialized by vo_mutex. A completion releases only the exact use that was
// on screen, never a newer use of the same slot already in the present queue.
template<std::size_t N>
struct FlipOwnership {
    uint64_t serial{};
    std::array<uint64_t, N> owner{};
    uint64_t visible{};
    int current{-1};
    uint64_t Acquire(std::array<uint64_t,N>& labels, unsigned slot) {
        if (slot >= N) return 0;
        if (++serial == 0) ++serial;
        labels[slot] = 1;
        return owner[slot] = serial;
    }
    void Reset(std::array<uint64_t,N>& labels, unsigned slot) {
        owner[slot] = labels[slot] = 0;
        if (current == int(slot)) {current = -1; visible = 0;}
    }
    bool Present(std::array<uint64_t,N>& labels, int next, uint64_t ticket) {
        const bool release = current >= 0 && visible && owner[current] == visible;
        if (release) owner[current] = labels[current] = 0;
        current = next;
        visible = ticket;
        return release;
    }
};
} // namespace Libraries::VideoOut
