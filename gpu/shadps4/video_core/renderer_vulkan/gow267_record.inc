// SPDX-License-Identifier: GPL-2.0-or-later
// Executed in GowComposite immediately before the original GSR2 recording.
if (gsr267) {
    auto& r=*gsr267;
    using R=Gsr267;
    const bool cold=!r.started||info.reset||!uv;
    const bool rebase=!cold&&r.phase+1>=R::Ring;
    const u32 phase=cold?0u:rebase?1u:r.phase+1u;
    const u32 ageCount=cold?0u:std::min(r.age+1u,64u);
    const u32 current=1u-r.source;
    const u32 old=r.source;
    const float jx=info.jitterOffset.x*float(ow)/float(w);
    const float jy=info.jitterOffset.y*float(oh)/float(h);
    const float resetKind=cold?1.f:0.f;
    const bool anchored=!cold&&(r.anchored||rebase);
    const float manual=r.fp32Linear?0.f:2.f;
    const auto v=[&](u32 i){return *r.view[i];};
    if (!r.started) {
        std::vector<vk::ImageMemoryBarrier2> start;
        start.reserve(R::Count+2);
        start.push_back(transitions109[0]);
        start.push_back(transitions109[1]);
        for (u32 i=0;i<R::Count;++i) {
            auto b=transition109(vk::Image(r.image[i]),undefined,general,rd|wr);
            b.srcStageMask=b.dstStageMask=compute;
            b.srcAccessMask={};
            if (i==R::Motion) b.subresourceRange.layerCount=R::Ring;
            start.push_back(b);
        }
        cmd.pipelineBarrier2({.imageMemoryBarrierCount=u32(start.size()),.pImageMemoryBarriers=start.data()});
    } else {
        cmd.pipelineBarrier2({.imageMemoryBarrierCount=2,.pImageMemoryBarriers=transitions109.data()});
    }
    // Both RAW and WAR hazards matter for ping-pong storage and the reused
    // residual image. The motion array is permanently in GENERAL.
    auto memory=[&] {
        const vk::MemoryBarrier2 b{.srcStageMask=compute,.srcAccessMask=rd|wr,
                                  .dstStageMask=compute,.dstAccessMask=rd|wr};
        cmd.pipelineBarrier2({.memoryBarrierCount=1,.pMemoryBarriers=&b});
    };
    memory();
    const std::array<float,4> sizes{float(w),float(h),float(ow),float(oh)};
    GsrParams267 p{sizes,
        {cold?0.f:info.jitterOffset.x-r.jitter[0]*float(w)/float(ow),
         cold?0.f:info.jitterOffset.y-r.jitter[1]*float(h)/float(oh),float(phase),float(R::Ring)},
        {jx,jy,0.f,0.f},
        {scale[0]*float(ow)/float(w),scale[1]*float(oh)/float(h),resetKind,manual}};
    const GsrParams129 push267{w,h,ow,oh,1.f/w,1.f/h,1.f/ow,1.f/oh,
        info.jitterOffset.x,info.jitterOffset.y,scale[0]/w,scale[1]/h,
        std::tan(info.cameraVerticalFovRadians*0.5f)*float(w)/float(h),ageCount|(packed112?0x80000000u:0u)|(r.fp32Linear?0u:0x40000000u)};
    // The descriptor layout is shared by all phases. Unused bindings
    // reference the current private source; no null descriptors required.
    auto pass267=[&](u32 index,std::array<vk::ImageView,8> views,u32 x,u32 y,bool correction=false) {
        std::array<vk::DescriptorImageInfo,8> desc{};
        std::array<vk::WriteDescriptorSet,8> writes{};
        for (u32 k=0;k<views.size();++k) {
            const bool store=k<2||k==7;
            desc[k].imageView=views[k]?views[k]:v(R::Source0+current);
            desc[k].imageLayout=general;
            if (!store) {
                const bool fp32=(k==6)||(index==R::Compose&&(k==3||k==4))||
                    ((index==R::ResidualPass||index==R::Update||index==R::Present)&&(k==4||k==5))||
                    (index==R::Observe&&k==2)||(index==R::Correct&&k==3);
                desc[k].sampler=fp32&&!r.fp32Linear?*r.nearest:*r.sampler;
            }
            writes[k]={.dstBinding=k,.descriptorCount=1,
                .descriptorType=store?vk::DescriptorType::eStorageImage:vk::DescriptorType::eCombinedImageSampler,
                .pImageInfo=&desc[k]};
        }
        cmd.bindPipeline(vk::PipelineBindPoint::eCompute,*r.pipe[index]);
        cmd.pushDescriptorSetKHR(vk::PipelineBindPoint::eCompute,*r.layout,0,writes);
        if (correction) cmd.pushConstants(*r.layout,vk::ShaderStageFlagBits::eCompute,0,sizeof(push267),&push267);
        else cmd.pushConstants(*r.layout,vk::ShaderStageFlagBits::eCompute,0,sizeof(p),&p);
        cmd.dispatch((x+7)/8,(y+7)/8,1);
        memory();
    };
    Gow2018::invalidateCompute110(scheduler);
    if (rebase) {
        // Keep the accumulated reconstruction when the motion ring wraps.
        // Only the coordinate map is checkpointed, never the color history.
        p.observation[3]=-1.f;
        pass267(R::Compose,{v(R::Anchor),{},{},v(R::Motion),
            v(R::DisplayMap0+old),{},v(R::Origin0+old),{}},ow,oh);
        p.observation[3]=0.f;
    }
    mark109(129,"GSR2 R267 motion and observation");
    pass267(R::Ingest,{v(R::Source0+current),*r.motionLayer[phase],*gow_rgb_view,
        CachedView(*m,m->info.pixel_format,vk::ImageAspectFlagBits::eColor),
        v(R::Source0+old),{},v(R::Origin0+old),v(R::Origin0+current)},w,h);
    const auto origin=v(R::Origin0+current);
    p.observation[2]=float(phase);p.config[3]=manual+(anchored?1.f:0.f);
    pass267(R::Compose,{v(R::DisplayMap0+current),{},{},v(R::Motion),v(R::Anchor),{},origin,{}},ow,oh);
    p.observation[3]=1.f;
    pass267(R::Compose,{v(R::SampleMap0+current),{},{},v(R::Motion),v(R::Anchor),{},origin,{}},w,h);
    p.observation[2]=p.observation[3]=0.f;p.config[3]=manual;
    u32 prior=r.history,next=1u-prior;
    // Transport by integer pixels only; the color lattice survives ring wrap.
    pass267(R::Transport,{v(R::History0+next),{},
        v(R::History0+prior),v(R::Source0+current),{},{},origin,{}},ow,oh);
    prior=next;
    const float age=float(ageCount);
    const float gain=1.3f*std::max(0.40f,1.f-age/64.f);
    const float quietGain=1.3f*std::max(0.04f,1.f-age/56.f);
    auto observation=[&](u32 index,bool previous) {
        p.config[3]=manual+(previous?1.f:0.f);
        p.observation={previous?r.jitter[0]:jx,previous?r.jitter[1]:jy,0,0};
        p.transform={0,0,0,1.f};
        pass267(R::ResidualPass,{v(R::Residual),{},v(R::History0+prior),v(R::Source0+index),
            v(R::DisplayMap0+index),v(R::SampleMap0+index),origin,{}},w,h);
        next=1u-prior;
        p.transform[2]=gain;p.transform[3]=quietGain;
        pass267(R::Update,{v(R::History0+next),{},v(R::History0+prior),v(R::Residual),
            v(R::DisplayMap0+index),v(R::SampleMap0+index),origin,{}},ow,oh);
        prior=next;
    };
    mark109(130,"GSR2 R267 reconstruction");
    if (!cold) observation(old,true);
    observation(current,false);
    p.transform={0,0,0,0};
    p.observation={jx,jy,0,0};p.config[3]=manual;
    pass267(R::Present,{v(R::Provisional),{},v(R::History0+prior),v(R::Source0+current),
        v(R::DisplayMap0+current),v(R::SampleMap0+current),origin,{}},ow,oh);
    // Presentation-only observation correction. No feedback into history.
    pass267(R::Observe,{v(R::Correction),{},v(R::Provisional),v(R::Source0+current),v(R::Residual),{},{},{}},w,h,true);
    pass267(R::Correct,{*storage,{},v(R::Correction),v(R::Provisional),{},{},{},{}},ow,oh,true);
    r.phase=phase;r.age=ageCount;r.source=current;r.history=prior;r.jitter={jx,jy};r.started=true;r.anchored=anchored;
    if (frame_id<=2||frame_id%300==0||capture112)
        std::fprintf(stderr,"GOW129 GSR2 %ux%u -> %ux%u jitter=%.4f,%.4f uv=%d reset=%u direct10=%d r267=1 phase=%u\n",
            w,h,ow,oh,info.jitterOffset.x,info.jitterOffset.y,int(gow_used_uv),u32(cold),int(packed112),phase);
    return true;
}
