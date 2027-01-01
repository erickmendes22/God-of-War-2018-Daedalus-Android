// SPDX-License-Identifier: GPL-2.0-or-later
// Adapted from erickmendes22/Elden-Ring-Daedalus-Android b3550152, TLOU Android.
#pragma once
#include <chrono>
#include <thread>
#include "gow211_pacing.h"
#include "gow242_live_fg.h"
#include <memory>
#include <cstdio>

#include <algorithm>
#include <cstdlib>
#include <zerofg/zerofg.h>

namespace Vulkan {

// Lives on the presentation queue. Only a copy of the last real frame survives
// its fence. The game and SurfaceControl retain ownership of their own images.
struct ZeroFrameGenerator {
    const Instance& host;
    std::unique_ptr<zerofg::Interpolator> engine;
    zerofg::Image history{}, output{}, current{};
    VmaAllocation allocations[3]{};
    u64 ticks[6]{};
    u64 serial{}, start{}, generated{}, real_count{};
    u64 planned{}, buffer_busy{}, context_busy{};
    unsigned slot{}, factor{1};
    bool failed{};
    unsigned phases{1}, panel_hz{120};
    SmoothPresentation256 timing;
    bool interpolated{};
    void Pace() {
        if (failed || !engine || !start || !timing.step.count()) return;
        using Clock = std::chrono::steady_clock;
        const auto at = Clock::time_point(std::chrono::duration_cast<Clock::duration>(timing.target()));
        // When the queue has no spare buffer, the real frame goes now.
        if (!interpolated && !timing.sent) return;
        interpolated = false;
        ++timing.sent;
        if (Clock::now() >= at) return;
        // Short final yield instead of spinning for a whole millisecond on a phone.
        std::this_thread::sleep_until(at - std::chrono::microseconds(180));
        while (Clock::now() < at) std::this_thread::yield();
    }

    explicit ZeroFrameGenerator(const Instance& instance) : host(instance) {
        if (const char* rate=std::getenv("GOW_ZERO_FG_HZ"))
            panel_hz=std::clamp(std::atoi(rate),60,120);
    }
    ~ZeroFrameGenerator() { Release(); }

    void Release() {
        engine.reset();
        start = 0;
        slot = 0;
        for (auto& tick : ticks) tick = 0;
        for (auto* img : {&history, &output, &current}) {
            if (img->view) host.GetDevice().destroyImageView(img->view);
            if (img->image) vmaDestroyImage(host.GetAllocator(), img->image,
                                            allocations[img == &history ? 0 : img == &output ? 1 : 2]);
            *img = {};
        }
    }

    bool Allocate(zerofg::Image& img, unsigned index) {
        if (&img != &current) img = current;
        img.image = VK_NULL_HANDLE;
        img.view = VK_NULL_HANDLE;
        img.sequence = 0;
        img.usage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT |
                    VK_IMAGE_USAGE_SAMPLED_BIT;
        if (index == 1) {
            // Direct storage output avoids the engine's extra RGBA conversion blit.
            VkFormatProperties props{};
            constexpr auto packed = VK_FORMAT_A2B10G10R10_UNORM_PACK32;
            VULKAN_HPP_DEFAULT_DISPATCHER.vkGetPhysicalDeviceFormatProperties(
                host.GetPhysicalDevice(), packed, &props);
            constexpr auto needed = VK_FORMAT_FEATURE_BLIT_SRC_BIT |
                                    VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT |
                                    VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT;
            if ((props.optimalTilingFeatures & needed) == needed) {
                img.format = packed;
                img.usage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
            }
        }
        VkImageCreateInfo ci{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
        ci.imageType = VK_IMAGE_TYPE_2D;
        ci.format = img.format;
        ci.extent = {img.width, img.height, 1};
        ci.mipLevels = ci.arrayLayers = 1;
        ci.samples = VK_SAMPLE_COUNT_1_BIT;
        ci.usage = img.usage;
        VmaAllocationCreateInfo mem{};
        mem.flags = VMA_ALLOCATION_CREATE_WITHIN_BUDGET_BIT;
        mem.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
        if (vmaCreateImage(host.GetAllocator(), &ci, &mem, &img.image, &allocations[index],
                           nullptr) != VK_SUCCESS) return false;
        VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        vi.image = img.image;
        vi.viewType = VK_IMAGE_VIEW_TYPE_2D;
        vi.format = img.format;
        vi.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        if (VULKAN_HPP_DEFAULT_DISPATCHER.vkCreateImageView(host.GetDevice(), &vi, nullptr,
                                                            &img.view) != VK_SUCCESS) return false;
        return true;
    }

    void Select(Scheduler& queue, unsigned requested) {
        if (requested < 1 || requested > 4 || requested == factor) return;
        generated = real_count = planned = buffer_busy = context_busy = 0;
        timing = {};
        factor = requested;
        start = history.sequence = 0;
        if ((failed || factor == 1) && engine) {
            queue.Finish();
            Release();
        }
        failed = false;
        std::fprintf(stderr, "ZeroFG live x%u\n", factor);
    }

    unsigned Begin(Scheduler& queue, const Frame& frame, vk::Format format, bool real) {
        if (failed || factor == 1) return 1;
        if (!real) {
            history.sequence = start = 0;
            timing = {};
            return 1;
        }
        if (!host.SupportsZeroFG()) {
            failed=true;
            std::fprintf(stderr, "GOW208 ZeroFG unsupported Vulkan features, real frames only\n");
            return 1;
        }
        // Only optical flow and interpolated pictures use a smaller grid.
        // The real frame still goes straight to the original full-size blit.
        const unsigned height = std::min<unsigned>(540, frame.height);
        if (!height || !frame.width) { history.sequence = start = 0; return 1; }
        const unsigned width = (frame.width * height + frame.height / 2) / frame.height;
        if (!engine || history.width != width || history.height != height ||
            history.format != static_cast<VkFormat>(format)) {
            if (engine) { queue.Finish(); Release(); }
            current.format = static_cast<VkFormat>(format);
            current.layout = VK_IMAGE_LAYOUT_GENERAL;
            current.width = width;
            current.height = height;
            zerofg::CreateInfo ci{};
            ci.vulkan.instance = host.GetInstance();
            ci.vulkan.physical_device = host.GetPhysicalDevice();
            ci.vulkan.device = host.GetDevice();
            ci.vulkan.get_instance_proc_addr = VULKAN_HPP_DEFAULT_DISPATCHER.vkGetInstanceProcAddr;
            ci.mode = zerofg::Mode::kReallyZero;
            ci.backend = zerofg::Backend::kCompat;
            ci.frame_context_count = 6;
            ci.capabilities.effective_api_version = VK_API_VERSION_1_3;
            ci.capabilities.synchronization2_enabled = host.SupportsZeroFG();
            ci.capabilities.shader_storage_image_extended_formats_enabled = host.SupportsZeroFG();
            engine = zerofg::Interpolator::Create(ci);
            if (!engine || !Allocate(current, 2) || !Allocate(history, 0) || !Allocate(output, 1) ||
                engine->Resize(width, height, current.format, output.format) !=
                    zerofg::Status::kSuccess) {
                Release();
                failed = true;
                std::fprintf(stderr, "ZeroFG unavailable, using real frames only\n");
                return 1;
            }
            std::fprintf(stderr, "ZeroFG x%u %ux%u\n", factor, width, height);
        }
        current.sequence = ++serial;
        {
            VkCommandBuffer cmd = queue.CommandBuffer();
            // The R157 post pass already transitioned the frame for transfer.
            // Preserve that layout for the real blit following interpolation.
            const auto srcLayout = frame.transfer_src157 ?
                VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL : VK_IMAGE_LAYOUT_GENERAL;
            if (!frame.transfer_src157) Barrier(cmd, frame.image);
            Barrier(cmd, current.image, true);
            VkImageBlit region{};
            region.srcSubresource = region.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
            region.srcOffsets[1] = {int(frame.width), int(frame.height), 1};
            region.dstOffsets[1] = {int(width), int(height), 1};
            VULKAN_HPP_DEFAULT_DISPATCHER.vkCmdBlitImage(cmd, frame.image, srcLayout,
                current.image, current.layout, 1, &region, VK_FILTER_LINEAR);
            Barrier(cmd, current.image);
        }
        const u64 now = std::chrono::duration_cast<std::chrono::nanoseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count();
        const u64 elapsed = now - start;
        start = now;

        using Ns = std::chrono::nanoseconds;
        timing.begin(Ns(now),Ns(elapsed),factor,panel_hz,history.sequence != 0);
        interpolated=false;
        phases=timing.phases;
        if (!timing.step.count()) {
            current.sequence = ++serial; // invalidate the engine's cached pair after a gap
            return 1;
        }
        planned += phases - 1;
        return phases;
    }

    static void Barrier(VkCommandBuffer cmd, VkImage image, bool discard = false) {
        VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        b.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT;
        b.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
        b.oldLayout = discard ? VK_IMAGE_LAYOUT_UNDEFINED : VK_IMAGE_LAYOUT_GENERAL;
        b.newLayout = VK_IMAGE_LAYOUT_GENERAL;
        b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        b.image = image;
        b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        VULKAN_HPP_DEFAULT_DISPATCHER.vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
            VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 0, nullptr, 1, &b);
    }

    bool Generate(Scheduler& queue, unsigned phase) {
        if (ticks[slot] && !queue.IsFree(ticks[slot])) {
            ++context_busy;
            return false;
        }
        VkCommandBuffer cmd = queue.CommandBuffer();
        Barrier(cmd, output.image, true);
        if (engine->Interpolate(cmd, slot, history, current, float(phase) / phases, output) !=
            zerofg::Status::kSuccess) {
            failed = true;
            std::fprintf(stderr, "ZeroFG interpolation failed, continuing with real frames\n");
            return false;
        }
        Barrier(cmd, output.image);
        interpolated = true;
        ticks[slot] = queue.CurrentTick();
        slot = (slot + 1) % 6;
        return true;
    }

    void Remember() {
        if (!engine || failed || !start) return;
        std::swap(history, current);
        std::swap(allocations[0], allocations[2]);
    }
};

} // namespace Vulkan
