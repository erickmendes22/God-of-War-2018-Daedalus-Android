// SPDX-License-Identifier: GPL-2.0-or-later
// R267 host-only projection-consistent temporal reconstruction.
struct GsrParams267 {
    std::array<float,4> sizes,transform,observation,config;
};
static_assert(sizeof(GsrParams267)==64);

bool TemporalUpscaler::InitGsr267(u32 w,u32 h,u32 ow,u32 oh) {
    if (instance.MaxPushDescriptors()<8) return false;
    const auto device=instance.GetDevice();
    const auto fp16=vk::Format::eR16G16B16A16Sfloat;
    const auto fp32=vk::Format::eR32G32B32A32Sfloat;
    const auto need=vk::FormatFeatureFlagBits::eSampledImage|vk::FormatFeatureFlagBits::eStorageImage;
    const auto f16=instance.GetPhysicalDevice().getFormatProperties(fp16).optimalTilingFeatures;
    const auto f32=instance.GetPhysicalDevice().getFormatProperties(fp32).optimalTilingFeatures;
    const auto linear=vk::FormatFeatureFlagBits::eSampledImageFilterLinear;
    if ((f16&(need|linear))!=(need|linear)||(f32&need)!=need) return false;
    auto state=std::make_unique<Gsr267>();
    auto& g=*state;
    g.fp32Linear=bool(f32&linear);
    const auto stage=vk::ShaderStageFlagBits::eCompute;
    std::array<vk::DescriptorSetLayoutBinding,8> bindings{};
    for (u32 i=0;i<bindings.size();++i)
        bindings[i]={.binding=i,.descriptorType=(i<2||i==7) ?
            vk::DescriptorType::eStorageImage : vk::DescriptorType::eCombinedImageSampler,
            .descriptorCount=1,.stageFlags=stage};
    auto set=device.createDescriptorSetLayoutUnique({
        .flags=vk::DescriptorSetLayoutCreateFlagBits::ePushDescriptorKHR,
        .bindingCount=u32(bindings.size()),.pBindings=bindings.data()});
    if (set.result!=vk::Result::eSuccess) return false;
    g.set=std::move(set.value);
    const vk::PushConstantRange range{.stageFlags=stage,.offset=0,.size=sizeof(GsrParams267)};
    auto layout=device.createPipelineLayoutUnique({
        .setLayoutCount=1,.pSetLayouts=&*g.set,.pushConstantRangeCount=1,.pPushConstantRanges=&range});
    if (layout.result!=vk::Result::eSuccess) return false;
    g.layout=std::move(layout.value);
    const auto clamp=vk::SamplerAddressMode::eClampToEdge;
    auto sampler=device.createSamplerUnique({.magFilter=vk::Filter::eLinear,.minFilter=vk::Filter::eLinear,
        .mipmapMode=vk::SamplerMipmapMode::eNearest,.addressModeU=clamp,
        .addressModeV=clamp,.addressModeW=clamp});
    if (sampler.result!=vk::Result::eSuccess) return false;
    g.sampler=std::move(sampler.value);
    auto nearest=device.createSamplerUnique({.magFilter=vk::Filter::eNearest,.minFilter=vk::Filter::eNearest,
        .mipmapMode=vk::SamplerMipmapMode::eNearest,.addressModeU=clamp,
        .addressModeV=clamp,.addressModeW=clamp});
    if (nearest.result!=vk::Result::eSuccess) return false;
    g.nearest=std::move(nearest.value);
    for (u32 i=0;i<Gsr267::PassCount;++i) {
        vk::ShaderModule module{};
        switch(i) {
        case Gsr267::Ingest: module=CompileSPV(GSR267_INGEST_COMP,device); break;
        case Gsr267::Compose: module=CompileSPV(GSR267_COMPOSE_COMP,device); break;
        case Gsr267::Transport: module=CompileSPV(GSR267_TRANSPORT_COMP,device); break;
        case Gsr267::ResidualPass: module=CompileSPV(GSR267_RESIDUAL_COMP,device); break;
        case Gsr267::Update: module=CompileSPV(GSR267_UPDATE_COMP,device); break;
        case Gsr267::Present: module=CompileSPV(GSR267_PRESENT_COMP,device); break;
        case Gsr267::Observe: module=CompileSPV(GSR267_OBSERVE_COMP,device); break;
        case Gsr267::Correct: module=CompileSPV(GSR267_CORRECT_COMP,device); break;
        default: return false;
        }
        auto pipe=device.createComputePipelineUnique({},vk::ComputePipelineCreateInfo{
            .stage={.stage=stage,.module=module,.pName="main"},.layout=*g.layout});
        device.destroyShaderModule(module);
        if (pipe.result!=vk::Result::eSuccess) return false;
        g.pipe[i]=std::move(pipe.value);
    }
    for (u32 i=0;i<Gsr267::Count;++i) {
        const bool origin=i==Gsr267::Origin0||i==Gsr267::Origin1;
        const bool motion=i==Gsr267::Motion;
        const bool high=i==Gsr267::History0||i==Gsr267::History1||
                        i==Gsr267::DisplayMap0||i==Gsr267::DisplayMap1||i==Gsr267::Provisional||i==Gsr267::Anchor;
        const bool wide=i==Gsr267::DisplayMap0||i==Gsr267::DisplayMap1||
                        i==Gsr267::SampleMap0||i==Gsr267::SampleMap1||
                        i==Gsr267::Provisional||i==Gsr267::Anchor||origin||motion;
        const auto format=wide?fp32:fp16;
        // Retain the captured flow lattice scale; it keeps the motion ring
        // bounded while the display/sample maps remain full resolution.
        const u32 width=origin?2u:motion?std::min(w,96u):high?ow:w;
        const u32 height=origin?1u:motion?std::min(h,54u):high?oh:h;
        const u32 layers=motion?Gsr267::Ring:1u;
        g.image[i]=VideoCore::UniqueImage(device,instance.GetAllocator());
        g.image[i].Create(vk::ImageCreateInfo{
            .imageType=vk::ImageType::e2D,.format=format,
            .extent={width,height,1},.mipLevels=1,.arrayLayers=layers,
            .samples=vk::SampleCountFlagBits::e1,.tiling=vk::ImageTiling::eOptimal,
            .usage=vk::ImageUsageFlagBits::eStorage|vk::ImageUsageFlagBits::eSampled,
            .initialLayout=vk::ImageLayout::eUndefined},true);
        if (!g.image[i]) return false;
        auto makeView=[&](vk::ImageViewType type,u32 first,u32 count) {
            return device.createImageViewUnique({.image=vk::Image(g.image[i]),
                .viewType=type,.format=format,
                .subresourceRange={vk::ImageAspectFlagBits::eColor,0,1,first,count}});
        };
        auto view=makeView(motion?vk::ImageViewType::e2DArray:vk::ImageViewType::e2D,0,layers);
        if (view.result!=vk::Result::eSuccess) return false;
        g.view[i]=std::move(view.value);
        if (motion) for (u32 j=0;j<layers;++j) {
            auto layer=makeView(vk::ImageViewType::e2D,j,1);
            if (layer.result!=vk::Result::eSuccess) return false;
            g.motionLayer[j]=std::move(layer.value);
        }
    }
    gsr267=std::move(state);
    std::fprintf(stderr,"GOW267 compensated temporal reconstruction %ux%u -> %ux%u linear32=%d\n",w,h,ow,oh,int(gsr267->fp32Linear));
    return true;
}
