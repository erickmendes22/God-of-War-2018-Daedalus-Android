#include <cstdio>
#include <ctime>
#include <cassert>
#include <algorithm>
#include <vector>
#include <random>
#include <array>
#include <numeric>
#include <cmath>
#include "gow61_desc.h"
#include "gow125_packet.h"
#include "gow208_descriptor.h"
using namespace Vulkan;
using VkBuffer=uint64_t;using VkSampler=uint64_t;using VkImageView=uint64_t;using VkBufferView=uint64_t;
namespace vk {
enum class DescriptorType:uint32_t {eSampler,eCombinedImageSampler,eSampledImage,eStorageImage,eUniformTexelBuffer,eStorageTexelBuffer,eUniformBuffer,eStorageBuffer};
struct Buffer {uint64_t buffer,offset,range;};
struct Image {uint64_t sampler,imageView;uint32_t imageLayout;};
struct WriteDescriptorSet {uint32_t sType;const void* pNext;uint64_t dstSet;uint32_t dstBinding,dstArrayElement,descriptorCount;DescriptorType descriptorType;const Image* pImageInfo;const Buffer* pBufferInfo;const uint64_t* pTexelBufferView;};
}
using W=vk::WriteDescriptorSet;
static_assert(sizeof(W)==64);
struct Result {std::span<const W> active;Desc61::Delta delta;};
struct Scheduler { alignas(64) std::array<char,262144> heap;size_t n=0;bool CanRepeatDesc59(){return true;}bool IsRecordingDeferred(){return true;}void* AllocatePacket125(size_t bytes,size_t a){if(n+bytes>=heap.size())n=0;auto p=&heap[n];n+=bytes;return p;}};
