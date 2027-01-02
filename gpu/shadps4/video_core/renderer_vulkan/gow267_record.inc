// SPDX-License-Identifier: GPL-2.0-or-later
// Executed in GowComposite immediately before the original GSR2 recording.
if (gsr267) {
    auto& r=*gsr267;
    using R=Gsr267;
    const bool cold=colorOnly||!r.started||info.reset||!uv;
    if (!r.started) {
        std::vector<vk::ImageMemoryBarrier2> start;
        start.reserve(R::Count+2);
        start.push_back(transitions109[0]);
        start.push_back(transitions109[1]);
        for (u32 i=0;i<R::Count;++i) {
            auto b=transition109(vk::Image(r.image[i]),undefined,general,rd|wr);
            b.srcStageMask=b.dstStageMask=compute;
            b.srcAccessMask={};
            start.push_back(b);
        }
        cmd.pipelineBarrier2({.imageMemoryBarrierCount=u32(start.size()),.pImageMemoryBarriers=start.data()});
    } else {
        cmd.pipelineBarrier2({.imageMemoryBarrierCount=2,.pImageMemoryBarriers=transitions109.data()});
    }
    // Serialize history writes against the previous read and the next presentation.
    auto memory=[&] {
        const vk::MemoryBarrier2 b{.srcStageMask=compute,.srcAccessMask=rd|wr,
                                  .dstStageMask=compute,.dstAccessMask=rd|wr};
        cmd.pipelineBarrier2({.memoryBarrierCount=1,.pMemoryBarriers=&b});
    };
    memory();
    const GsrParams267 params{
        {float(w),float(h),float(ow),float(oh)},
        {scale[0]/float(w),scale[1]/float(h),info.jitterOffset.x,info.jitterOffset.y},
        {cold?1.f:0.f,colorOnly?1.f:0.f,0.f,0.f}};
    // Valid descriptors even when the uniform early return skips both fetches.
    const auto depthView=colorOnly ? sceneView270 : CachedView(*d,d->info.pixel_format,vk::ImageAspectFlagBits::eDepth);
    const auto velocityView=colorOnly ? sceneView270 : CachedView(*m,m->info.pixel_format,vk::ImageAspectFlagBits::eColor);
    auto run=[&](u32 index,vk::ImageView dstView,vk::ImageView historyView,
                 vk::ImageView srcView,u32 width,u32 height) {
        const std::array views{dstView,historyView,srcView,depthView,velocityView,*storage,sceneView270};
        std::array<vk::DescriptorImageInfo,7> desc{};
        std::array<vk::WriteDescriptorSet,7> writes{};
        for (u32 i=0;i<views.size();++i) {
            desc[i].imageView=views[i];
            desc[i].imageLayout=general;
            if (i!=0&&i!=5) desc[i].sampler=(i==3||i==4)?*r.nearest:*r.sampler;
            writes[i]={.dstBinding=i,.descriptorCount=1,
                .descriptorType=(i!=0&&i!=5)?vk::DescriptorType::eCombinedImageSampler:vk::DescriptorType::eStorageImage,
                .pImageInfo=&desc[i]};
        }
        cmd.bindPipeline(vk::PipelineBindPoint::eCompute,*r.pipe[index]);
        cmd.pushDescriptorSetKHR(vk::PipelineBindPoint::eCompute,*r.layout,0,writes);
        cmd.pushConstants(*r.layout,vk::ShaderStageFlagBits::eCompute,0,sizeof(params),&params);
        const u32 workgroup=index==R::Update?16u:8u;
        cmd.dispatch((width+workgroup-1)/workgroup,(height+workgroup-1)/workgroup,1);
        memory();
    };
    Gow2018::invalidateCompute110(scheduler);
    const u32 nextHistory=1u-r.history;
    mark109(129,"GSR2 R273 prefilter");
    run(R::Update,*r.view[R::Prefilter],*r.view[r.history],sceneView270,w,h);
    mark109(130,"GSR2 R273 resolve");
    run(R::Present,*r.view[nextHistory],*r.view[r.history],*r.view[R::Prefilter],ow,oh);
    r.history=nextHistory;
    r.started=true;
    static thread_local unsigned gaps271{};
    if (colorOnly) ++gaps271;
    if (frame_id<=2 || frame_id%300==0 || capture112 || (colorOnly && gaps271<=3))
        std::fprintf(stderr,"GOW273 GSR2 mode=%s gaps=%u depth=%d motion=%d ordered=%d seq=%llu\n",
            colorOnly ? "color" : cold ? "seed" : "adaptive",gaps271,int(d!=nullptr),
            int(m!=nullptr),int(source==flip),(unsigned long long)frame_id);
    if (frame_id<=2||frame_id%300==0||capture112)
        std::fprintf(stderr,"GOW129 GSR2 %ux%u -> %ux%u jitter=%.4f,%.4f uv=%d reset=%u direct10=%d r273=1\n",
            w,h,ow,oh,info.jitterOffset.x,info.jitterOffset.y,int(uv),u32(cold),int(packed112));
    return true;
}

