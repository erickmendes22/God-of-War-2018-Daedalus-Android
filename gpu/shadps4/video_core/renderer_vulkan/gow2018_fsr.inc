// SPDX-License-Identifier: GPL-2.0-or-later
// Included by vk_temporal_upscaler.cpp inside namespace Vulkan.
// CUSA07408 01.35. No guest address is stable across flips or save loads.
// Backend job markers are synchronous during RecordDispatch only.
static thread_local GpuProfiler* gowJobs109{};
extern "C" void Gow109FsrJob(const wchar_t* label) {
    if (!gowJobs109 || !label || !*label) return;
    std::string text{"FSR109 job "};
    for (unsigned i=0;i<80 && label[i];++i)
        text.push_back(label[i]>=32 && label[i]<=126 ? char(label[i]) : '?');
    gowJobs109->Mark(0xF509000000000000ull ^ std::hash<std::string>{}(text),
                     [&]{return text;});
}

void TemporalUpscaler::GowVelocity(std::span<const VideoCore::ImageId> images) {
    gow_uv = {};
    if (!gow_order.composite || !gow_scene.id || !gow_depth.id) return;
    bool paired = false;
    Input2018 candidate{};
    for (auto id : images) {
        if (!id) continue;
        const auto* im = texture_cache.TryGetImage(id,0);
        if (!im || !im->backing || im->binding.is_target ||
            (im->backing->state.access_mask & vk::AccessFlagBits2::eShaderWrite)) continue;
        if (id == gow_scene.id && im->image_uid == gow_scene.uid) paired = true;
        if (im->info.pixel_format != vk::Format::eR16G16Sfloat ||
            im->info.size.width != render_width || im->info.size.height != render_height ||
            id == gow_motion.id) continue;
        if (candidate.id && candidate.id != id) return;
        candidate = {id, im->image_uid};
    }
    if (paired) gow_uv = candidate;
}

bool TemporalUpscaler::GowSpatial110(std::span<const VideoCore::ImageId>, u32,u32,u32) {
    // The guest must write its temporal history on every frame.
    return false;
}

void TemporalUpscaler::GowGeometry(VideoCore::ImageId z, VideoCore::ImageId mv) {
    const auto generation = texture_cache.RegistryGeneration();
    if (gow_depth.id == z && gow_motion.id == mv && !gow_order.composite &&
        generation == gow_geometry_generation) return;
    auto& d = texture_cache.GetImage(z);
    auto& m = texture_cache.GetImage(mv);
    if (d.info.pixel_format != vk::Format::eD32SfloatS8Uint ||
        m.info.pixel_format != vk::Format::eR16G16Sfloat ||
        d.info.size.width != render_width || d.info.size.height != render_height ||
        m.info.size.width != render_width || m.info.size.height != render_height) return;
    if (gow_order.composite) {
        gow_scene = {};
        gow_history.drop();
    }
    gow_geometry_generation = generation;
    gow_order.start();
    gow_depth = {z, d.image_uid};
    gow_motion = {mv, m.image_uid};
    gow_hud = 0;
}

std::array<float,2> TemporalUpscaler::GowOffset(VideoCore::ImageId) {
    // The game owns projection jitter and removes it during its TAA resolve.
    return {};
}

void TemporalUpscaler::GowInvalidate(VideoCore::ImageId color) {
    if (!gow_hud) return;
    const auto address = texture_cache.GetImage(color).info.guest_address;
    if (address != gow_hud) return;
    std::scoped_lock lock{display_mutex};
    displays[address].valid = false;
    gow_hud = 0;
}

bool TemporalUpscaler::GowHud(VideoCore::ImageId color, const VideoCore::ImageViewInfo& view,
                              Target& target) {
    if (!gow_hud || texture_cache.GetImage(color).info.guest_address != gow_hud) return false;
    std::scoped_lock lock{display_mutex};
    auto& out = displays.at(gow_hud);
    if (!out.valid || view.format != out.format) {
        out.valid = false;
        gow_hud = 0;
        return false;
    }
    target = {Mirror(vk::Image(out.image), out.views, view.format, {}),
              vk::ImageLayout::eGeneral, out.width, out.height, true};
    return true;
}

void TemporalUpscaler::GowComposite(u64 ps, VideoCore::ImageId id) {
    if (ps != 0xa78f6982 && ps != 0x1ec2004d) return;
    auto& dst = texture_cache.GetImage(id);
    const auto address = dst.info.guest_address;
    if (dst.info.pixel_format != vk::Format::eA2B10G10R10UnormPack32 ||
        dst.info.size.width != render_width || dst.info.size.height != render_height) return;
    if (ps == 0xa78f6982) {
        // Track the pre-resolve surface only to identify the motion vectors.
        gow_uv = {};
        gow_order.seal();
        gow_scene = {id, dst.image_uid};
        return;
    }
    if (!FrameCapture::IsDisplayBuffer(address)) return;
    auto get = [&](Input2018 input) -> VideoCore::Image* {
        if (!input.id) return nullptr;
        auto* im = texture_cache.TryGetImage(input.id, input.uid);
        if (!im || im->image_uid != input.uid || !im->backing || !(im->usage_flags & vk::ImageUsageFlagBits::eSampled) ||
            im->info.size.width != render_width || im->info.size.height != render_height ||
            im->info.resources.layers != 1 || im->info.resources.levels != 1) return nullptr;
        return im;
    };
    auto* c = get(gow_scene);
    auto* d = get(gow_depth);
    auto* m = get(gow_uv);
    const bool uv = m != nullptr;
    if (!uv) m = get(gow_motion);
    gow_uv = {};
    gow_scene = {}; gow_depth = {}; gow_motion = {};
    const auto flip = gow_order.next;
    const bool paired271 = gow_order.composite == flip;
    const auto source = gow_order.consume();
    // 1ec2004d has finished TAA + sharpening, and HUD draws follow this call.
    // Retain the validated pre-composite ordering and an independent output.
    const bool sampled = bool(dst.usage_flags & vk::ImageUsageFlagBits::eSampled);
    const bool complete = gow_history.inputs(c && sampled,d,m,c == &dst,source,flip);
    const bool colorOnly = !complete && Gow2018::colorOnly271(
        std::getenv("GOW2018_GSR2") != nullptr, sampled && dst.backing && dst.info.num_samples==1,
        paired271 && c,c == &dst,source == flip,d != nullptr,m != nullptr);
    if (!complete && !colorOnly) {
        static unsigned misses{};
        if (++misses <= 3 || misses%300 == 0)
            std::fprintf(stderr,"GOW2018 %s fallback color=%d depth=%d velocity=%d ordered=%d\n",
                         std::getenv("GOW2018_GSR2") ? "GSR2" : "FSR",bool(c && sampled),!!d,!!m,flip == source);
        return;
    }
    const auto [w,h,ow,oh] = gow_profile;
    scheduler.EndRendering();
    if (!EnsureResources(w,h,ow,oh,false) || (!gsr129 && !context)) {
        failed = true;
        return;
    }
    // The legacy implementations require genuine depth and velocity bindings.
    if (colorOnly && (!gsr129 || !gsr267)) return;
    // Use one display image per guest buffer, so presentation can overlap
    // recording of the next frame. Never overwrite a guest texture.
    std::unique_lock lock{display_mutex};
    auto& out = displays[address];
    out.valid = false;
    if (!out.image) {
        out.width = ow;
        out.height = oh;
        out.format = dst.info.pixel_format;
        out.image = VideoCore::UniqueImage(instance.GetDevice(),instance.GetAllocator());
        vk::ImageCreateInfo ci112{
            .flags = vk::ImageCreateFlagBits::eMutableFormat,
            .imageType = vk::ImageType::e2D, .format = out.format,
            .extent = {ow,oh,1}, .mipLevels = 1, .arrayLayers = 1,
            .samples = vk::SampleCountFlagBits::e1, .tiling = vk::ImageTiling::eOptimal,
            .usage = vk::ImageUsageFlagBits::eSampled | vk::ImageUsageFlagBits::eColorAttachment |
                     vk::ImageUsageFlagBits::eTransferDst | vk::ImageUsageFlagBits::eTransferSrc,
            .initialLayout = vk::ImageLayout::eUndefined,
        };
        if (direct112) {
            auto storage = ci112;
            storage.usage |= vk::ImageUsageFlagBits::eStorage;
            const auto supported = instance.GetPhysicalDevice().getImageFormatProperties2(
                vk::PhysicalDeviceImageFormatInfo2{.format=storage.format,.type=storage.imageType,
                    .tiling=storage.tiling,.usage=storage.usage,.flags=storage.flags});
            if (supported.result == vk::Result::eSuccess &&
                supported.value.imageFormatProperties.maxExtent.width >= ow &&
                supported.value.imageFormatProperties.maxExtent.height >= oh) {
                out.image.Create(storage,true);
                out.storage112 = bool(out.image);
            }
            if (!out.storage112) {
                direct112 = false;
                std::fprintf(stderr,"GOW112 RCAS fallback: storage allocation unsupported\n");
            }
        }
        if (!out.image) out.image.Create(ci112,true);
        if (!out.image) {
            std::fprintf(stderr,"GOW2018 FSR display allocation failed, using guest output\n");
            failed=true;
            return;
        }
    }
    const auto now = std::chrono::steady_clock::now();
    const float dt = std::chrono::duration<float,std::milli>(now-last_frame).count();
    last_frame = now;
    // Order the final colour write before the upscaler samples it.
    const auto readInput126 = [&](auto* im) {
        runtime.Transit(im, vk::ImageLayout::eGeneral, vk::PipelineStageFlagBits2::eComputeShader,
                        vk::AccessFlagBits2::eShaderRead);
    };
    readInput126(&dst);
    if (!colorOnly) {
        readInput126(d);
        readInput126(m);
    }
    runtime.FlushBarriers();
    auto cmd = scheduler.CommandBuffer();
    const auto transition109 = [&](vk::Image image, vk::ImageLayout from, vk::ImageLayout to,
                             vk::AccessFlags2 dst_access) {
        return vk::ImageMemoryBarrier2{
            .srcStageMask = vk::PipelineStageFlagBits2::eAllCommands,
            .srcAccessMask = vk::AccessFlagBits2::eMemoryRead | vk::AccessFlagBits2::eMemoryWrite,
            .dstStageMask = vk::PipelineStageFlagBits2::eAllCommands,
            .dstAccessMask = dst_access, .oldLayout = from, .newLayout = to, .image = image,
            .subresourceRange = {vk::ImageAspectFlagBits::eColor,0,1,0,1},
        };
    };
    const auto barrier = [&](vk::Image image, vk::ImageLayout from, vk::ImageLayout to,
                             vk::AccessFlags2 access) {
        auto b = transition109(image,from,to,access);
        cmd.pipelineBarrier2({.imageMemoryBarrierCount=1,.pImageMemoryBarriers=&b});
    };
    auto* timing = GpuProfiler::Get();
    if (timing && !timing->Records(&scheduler)) timing = nullptr;
    if (timing && ![]<class P>(P* p) {
        if constexpr (requires { p->Sampling(); }) return p->Sampling();
        else return true;
    }(timing)) timing = nullptr;
    const u64 previous = timing ? timing->Current() : 0;
    auto mark109 = [&](u64 id,const char* label) {
        if (timing) timing->Mark(0xF509000000000000ull + id,[label]{return std::string(label);});
    };
    mark109(gsr129 ? 128 : 1,gsr129 ? "GSR2 guest display" : "FSR guest display");
    const auto general = vk::ImageLayout::eGeneral;
    const auto undefined = vk::ImageLayout::eUndefined;
    const auto display = vk::Image(out.image);
    const bool capture112 = Capture106::temporal.load(std::memory_order_relaxed) != 0;
    bool packed112 = direct112 && out.storage112 && !capture112;
    if (!packed112 && !EnsureOutput112(ow,oh)) {
        if (timing) timing->Resume(previous);
        gow_history.drop();
        return;
    }
    auto output = packed112 ? display : vk::Image(output_image);
    const bool captureInput = Capture106::decoded.load(std::memory_order_relaxed) != 0;
    const bool directInput = gsr129 && !captureInput;
    const auto guestView = CachedView(dst,dst.info.pixel_format,vk::ImageAspectFlagBits::eColor);
    const auto sceneView270 = directInput ? guestView : *gow_rgb_view;
    const auto rgb = directInput ? dst.GetImage() : vk::Image(gow_rgb);
    if (!directInput) {
        barrier(rgb,undefined,general,vk::AccessFlagBits2::eShaderWrite);
        const vk::DescriptorImageInfo packed{
            .imageView=guestView,
            .imageLayout=general};
        const vk::DescriptorImageInfo linearized{.imageView=*gow_rgb_view,.imageLayout=general};
        const std::array<vk::WriteDescriptorSet,2> writes{{
            {.dstBinding=0,.descriptorCount=1,.descriptorType=vk::DescriptorType::eSampledImage,
             .pImageInfo=&packed},
            {.dstBinding=1,.descriptorCount=1,.descriptorType=vk::DescriptorType::eStorageImage,
             .pImageInfo=&linearized},
        }};
        cmd.bindPipeline(vk::PipelineBindPoint::eCompute,*gow_decode);
        cmd.pushDescriptorSetKHR(vk::PipelineBindPoint::eCompute,*gow_decode_layout,0,writes);
        cmd.dispatch((w+7)/8,(h+7)/8,1);
    }
    auto rgbLayout = general;
    if (captureInput) {
        const auto src = vk::ImageLayout::eTransferSrcOptimal;
        barrier(rgb,general,src,vk::AccessFlagBits2::eTransferRead);
        Capture106::Save(instance,scheduler,cmd,rgb,src,vk::Format::eR16G16B16A16Sfloat,
                         w,h,true,"input",frame_id+1,true);
        rgbLayout = src;
    }
    std::array transitions109{
        transition109(rgb,rgbLayout,general,vk::AccessFlagBits2::eShaderRead),
        transition109(output,undefined,general,vk::AccessFlagBits2::eShaderWrite)};
    // Private decode output has one writer and one reader, both compute.
    // Capture inserts a transfer and retains the conservative scopes.
    if (!directInput && rgbLayout == general) {
        auto& ready = transitions109[0];
        ready.srcStageMask = vk::PipelineStageFlagBits2::eComputeShader;
        ready.srcAccessMask = vk::AccessFlagBits2::eShaderWrite;
        ready.dstStageMask = vk::PipelineStageFlagBits2::eComputeShader;
    }
    // SGSR2 submits these with the history transitions before its first dispatch.
    if (!gsr129)
        cmd.pipelineBarrier2({.imageMemoryBarrierCount=2,.pImageMemoryBarriers=transitions109.data()});
    const auto read = [&](VideoCore::Image* im, vk::ImageAspectFlagBits aspect) {
        return Describe(im->GetImage(),im->info.pixel_format,w,h,im->usage_flags,aspect,
                        FFX_VK_PORTABLE_RESOURCE_STATE_GENERIC_READ);
    };
    FfxVkPortableUpscaleDispatchInfo info{};
    info.structSize = sizeof(info);
    info.commandBuffer = cmd;
    info.color = directInput ? read(&dst,vk::ImageAspectFlagBits::eColor) : Describe(rgb,vk::Format::eR16G16B16A16Sfloat,w,h,
        vk::ImageUsageFlagBits::eSampled | vk::ImageUsageFlagBits::eStorage,
        vk::ImageAspectFlagBits::eColor,FFX_VK_PORTABLE_RESOURCE_STATE_GENERIC_READ);
    if (!colorOnly) {
        info.depth = read(d,vk::ImageAspectFlagBits::eDepth);
        info.motionVectors = read(m,vk::ImageAspectFlagBits::eColor);
    }
    info.output = Describe(output,packed112 ? out.format : vk::Format::eR16G16B16A16Sfloat,ow,oh,
        vk::ImageUsageFlagBits::eStorage | vk::ImageUsageFlagBits::eSampled |
        vk::ImageUsageFlagBits::eTransferSrc, vk::ImageAspectFlagBits::eColor,
        FFX_VK_PORTABLE_RESOURCE_STATE_UNORDERED_ACCESS);
    if (packed112) info.output.usage |= VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    info.exposure.structSize = sizeof(info.exposure);
    info.reactiveMask.structSize = sizeof(info.reactiveMask);
    info.transparencyAndCompositionMask.structSize = sizeof(info.transparencyAndCompositionMask);
    const auto n = gow_history.phase+1;
    info.jitterOffset = {0.f,0.f};
    const auto scale = uv ? gow_profile.uvScale() : gow_profile.scale();
    info.motionVectorScale = {scale[0],scale[1]};
    info.renderSize = {w,h};
    info.outputSize = {ow,oh};
    info.frameTimeMilliseconds = dt>0 && dt<150 ? dt : 16.667f;
    info.preExposure = 1.0f;
    info.cameraNear = 0.1f;
    info.cameraFar = 3000.0f;
    info.cameraVerticalFovRadians = 1.0471976f;
    info.viewSpaceToMeters = 1.0f;
    info.sharpness = 0.f;
    info.enableSharpening = VK_FALSE; // Already sharpened by 1ec2004d.
    info.reset = (gow_used_uv != uv || gow_history.restart(flip,dt)) ? VK_TRUE : VK_FALSE;
    info.frameId = frame_id++;
    if (!gsr129 && Capture106::temporal.load(std::memory_order_relaxed))
        std::fprintf(stderr,"GOW107 FSR seq=%llu phase=%u jitter=%.4f,%.4f motion=%s scale=%.1f,%.1f dt=%.2f reset=%d\n",
            (unsigned long long)info.frameId+1,unsigned(n),info.jitterOffset.x,info.jitterOffset.y,
            uv ? "TAA-UV" : "MRT4",scale[0],scale[1],dt,int(info.reset));
    FfxVkPortableUpscaleCreateInfo create{};
    create.structSize = sizeof(create);
    create.maxRenderSize = {w,h};
    create.maxOutputSize = {ow,oh};
    if (!gow_history.dispatch([&] {
            if (gsr129) return true;
            auto issues = ffxVkPortableValidateUpscaleDispatchInfo(&create,&info);
            // A portable backend can reject a format the Vulkan driver accepts.
            // Only retry before recording, never replay a partially recorded job.
            if (issues && packed112 && EnsureOutput112(ow,oh)) {
                PrintIssues("GOW112 packed output validation",issues);
                output = vk::Image(output_image);
                barrier(output,undefined,general,vk::AccessFlagBits2::eShaderWrite);
                info.output = Describe(output,vk::Format::eR16G16B16A16Sfloat,ow,oh,
                    vk::ImageUsageFlagBits::eStorage | vk::ImageUsageFlagBits::eSampled |
                    vk::ImageUsageFlagBits::eTransferSrc,vk::ImageAspectFlagBits::eColor,
                    FFX_VK_PORTABLE_RESOURCE_STATE_UNORDERED_ACCESS);
                issues = ffxVkPortableValidateUpscaleDispatchInfo(&create,&info);
                if (!issues) direct112 = packed112 = false;
            }
            if (issues) PrintIssues("GOW2018 FSR",issues);
            return !issues;
        }, [&] {
            if (gsr129) {
#include "gow129_record.inc"
            }
            mark109(2,"FSR109 reconstruction");
            gowJobs109 = timing;
            const auto status = ffxVkPortableUpscaleContextRecordDispatch(context,&info);
            gowJobs109 = nullptr;
            return status == FFX_VK_PORTABLE_OK;
        })) {
        if (timing) timing->Resume(previous);
        std::fprintf(stderr,"GOW2018 temporal dispatch failed, restoring guest presentation\n");
        failed = true;
        return;
    }
    if (packed112) {
        out.capture106 = 0;
        if (gsr129) mark109(131,"GSR2 output to HUD");
        else mark109(5,"FSR109 RCAS10 to HUD");
        barrier(display,general,general,vk::AccessFlagBits2::eColorAttachmentRead |
            vk::AccessFlagBits2::eColorAttachmentWrite | vk::AccessFlagBits2::eShaderRead);
    } else {
        if (gsr129) mark109(131,"GSR2 output to HUD");
        else mark109(3,"FSR109 output transition and capture");
        // Format conversion only, never scale twice. Preserve 10-bit encoded
        // color for the guest HUD and the presenter's existing sRGB decode.
        barrier(output,general,vk::ImageLayout::eTransferSrcOptimal,vk::AccessFlagBits2::eTransferRead);
        out.capture106 = Capture106::Save(instance,scheduler,cmd,output,vk::ImageLayout::eTransferSrcOptimal,
            vk::Format::eR16G16B16A16Sfloat,ow,oh,true,gsr129 ? "gsr2" : "fsr31",info.frameId+1) ? info.frameId+1 : 0;
        if (!gsr129) mark109(4,"FSR109 FP16 to display");
        barrier(display,undefined,vk::ImageLayout::eTransferDstOptimal,vk::AccessFlagBits2::eTransferWrite);
        vk::ImageBlit region{};
        region.srcSubresource = region.dstSubresource = vk::ImageSubresourceLayers{vk::ImageAspectFlagBits::eColor,0,0,1};
        region.srcOffsets[1] = region.dstOffsets[1] = vk::Offset3D{int(ow),int(oh),1};
        cmd.blitImage(output,vk::ImageLayout::eTransferSrcOptimal,display,
                      vk::ImageLayout::eTransferDstOptimal,region,vk::Filter::eNearest);
        barrier(display,vk::ImageLayout::eTransferDstOptimal,general,
                vk::AccessFlagBits2::eColorAttachmentRead | vk::AccessFlagBits2::eColorAttachmentWrite |
                vk::AccessFlagBits2::eShaderRead);
    }
    if (frame_id <= 2 || frame_id%300 == 0 || capture112)
        std::fprintf(stderr,"GOW270 %s source=post-TAA+sharpness jitter=guest directInput=%d direct10=%d seq=%llu\n",
            gsr129 ? "GSR2" : "FSR",int(directInput),int(packed112),(unsigned long long)frame_id);
    if (timing) timing->Resume(previous);
    out.valid = true;
    gow_hud = address;
    gow_used_uv = uv;
    if (colorOnly) gow_history.drop();
    else gow_history.accept(flip,gow_profile);
    if (!gsr129 && (frame_id <= 2 || frame_id%300 == 0))
        std::fprintf(stderr,"GOW2018 FSR dispatch=%llu reset=%d motion=%s input=%ux%u output=%ux%u\n",
                     (unsigned long long)frame_id,int(info.reset),uv ? "TAA-UV" : "MRT4",w,h,ow,oh);
}
