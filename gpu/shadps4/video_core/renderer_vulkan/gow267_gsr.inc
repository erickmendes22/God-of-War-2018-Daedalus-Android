// SPDX-License-Identifier: GPL-2.0-or-later
// R273 keeps the existing shader paths for the Android overlay.
struct GsrParams267 {
    std::array<float,4> sizes, motionJitter, flags;
};
static_assert(sizeof(GsrParams267)==48);

bool TemporalUpscaler::InitGsr267(u32 w,u32 h,u32 ow,u32 oh) {
    if (instance.MaxPushDescriptors()<7) return false;
    // The projection tile uses 256 invocations and about 10 KiB of
    // workgroup storage. Keep the existing fallback for smaller devices.
    const auto limits=instance.GetPhysicalDevice().getProperties().limits;
    if (limits.maxComputeWorkGroupInvocations<256 ||
        limits.maxComputeWorkGroupSize[0]<16 || limits.maxComputeWorkGroupSize[1]<16 ||
        limits.maxComputeSharedMemorySize<11264) return false;
    const auto device=instance.GetDevice();
    const auto fp16=vk::Format::eR16G16B16A16Sfloat;
    const auto need=vk::FormatFeatureFlagBits::eSampledImage|vk::FormatFeatureFlagBits::eStorageImage;
    const auto f16=instance.GetPhysicalDevice().getFormatProperties(fp16).optimalTilingFeatures;
    const auto linear=vk::FormatFeatureFlagBits::eSampledImageFilterLinear;
    if ((f16&(need|linear))!=(need|linear)) return false;
    auto state=std::make_unique<Gsr267>();
    auto& g=*state;
    const auto stage=vk::ShaderStageFlagBits::eCompute;
    std::array<vk::DescriptorSetLayoutBinding,7> bindings{};
    for (u32 i=0;i<bindings.size();++i)
        bindings[i]={.binding=i,.descriptorType=(i==0||i==5) ?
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
        case Gsr267::Update: module=CompileSPV(GSR267_UPDATE_COMP,device); break;
        case Gsr267::Present: module=CompileSPV(GSR267_PRESENT_COMP,device); break;
        default: return false;
        }
        auto pipe=device.createComputePipelineUnique({},vk::ComputePipelineCreateInfo{
            .stage={.stage=stage,.module=module,.pName="main"},.layout=*g.layout});
        device.destroyShaderModule(module);
        if (pipe.result!=vk::Result::eSuccess) return false;
        g.pipe[i]=std::move(pipe.value);
    }
    for (u32 i=0;i<Gsr267::Count;++i) {
        g.image[i]=VideoCore::UniqueImage(device,instance.GetAllocator());
        g.image[i].Create(vk::ImageCreateInfo{
            .imageType=vk::ImageType::e2D,.format=fp16,
            .extent={i==Gsr267::Prefilter?w:ow,i==Gsr267::Prefilter?h:oh,1},.mipLevels=1,.arrayLayers=1,
            .samples=vk::SampleCountFlagBits::e1,.tiling=vk::ImageTiling::eOptimal,
            .usage=vk::ImageUsageFlagBits::eStorage|vk::ImageUsageFlagBits::eSampled,
            .initialLayout=vk::ImageLayout::eUndefined},true);
        if (!g.image[i]) return false;
        auto view=device.createImageViewUnique({
            .image=vk::Image(g.image[i]),.viewType=vk::ImageViewType::e2D,.format=fp16,
            .subresourceRange={vk::ImageAspectFlagBits::eColor,0,1,0,1}});
        if (view.result!=vk::Result::eSuccess) return false;
        g.view[i]=std::move(view.value);
    }
    gsr267=std::move(state);
    std::fprintf(stderr,"GOW273 temporal %ux%u -> %ux%u passes=2\n",w,h,ow,oh);
    return true;
}
