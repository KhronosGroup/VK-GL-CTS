/*-------------------------------------------------------------------------
 * Vulkan Conformance Tests
 * ------------------------
 *
 * Copyright (c) 2018 Google Inc.
 * Copyright (c) 2018 The Khronos Group Inc.
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *      http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 *
 *//*!
 * \file
 * \brief Tests for subpass dependency
 *//*--------------------------------------------------------------------*/

#include "vktRenderPassSubpassDependencyTests.hpp"
#include "vktRenderPassTestsUtil.hpp"

#include "vktTestCaseUtil.hpp"
#include "vktTestGroupUtil.hpp"
#include "vkImageUtil.hpp"
#include "vkQueryUtil.hpp"
#include "vkRefUtil.hpp"
#include "vkCmdUtil.hpp"
#include "vkObjUtil.hpp"
#include "vkBuilderUtil.hpp"
#include "vkBarrierUtil.hpp"

#include "tcuImageCompare.hpp"
#include "tcuResultCollector.hpp"
#include "tcuTestLog.hpp"
#include "tcuTextureUtil.hpp"

#include "rrRenderer.hpp"
#include "deRandom.hpp"
#include "deMath.h"
#include <cstring>

using namespace vk;

using tcu::UVec2;
using tcu::UVec4;
using tcu::Vec2;
using tcu::Vec4;

using tcu::ConstPixelBufferAccess;
using tcu::PixelBufferAccess;

using tcu::TestLog;

using de::SharedPtr;
using std::string;
using std::vector;

typedef de::SharedPtr<Unique<VkImage>> SharedPtrVkImage;
typedef de::SharedPtr<Unique<VkImageView>> SharedPtrVkImageView;
typedef de::SharedPtr<Unique<VkPipeline>> SharedPtrVkPipeline;
typedef de::SharedPtr<Unique<VkSampler>> SharedPtrVkSampler;
typedef de::SharedPtr<Unique<VkRenderPass>> SharedPtrVkRenderPass;
typedef de::SharedPtr<Unique<VkFramebuffer>> SharedPtrVkFramebuffer;
typedef de::SharedPtr<Unique<VkDescriptorPool>> SharedPtrVkDescriptorPool;
typedef de::SharedPtr<Unique<VkDescriptorSetLayout>> SharedPtrVkDescriptorLayout;
typedef de::SharedPtr<Unique<VkDescriptorSet>> SharedPtrVkDescriptorSet;
typedef de::SharedPtr<Unique<VkPipelineLayout>> SharedPtrVkPipelineLayout;
typedef de::SharedPtr<Unique<VkPipeline>> SharedPtrVkPipeline;

namespace vkt
{
namespace
{
using namespace renderpass;

template <typename T>
inline SharedPtr<Unique<T>> makeSharedPtr(Move<T> move)
{
    return SharedPtr<Unique<T>>(new Unique<T>(move));
}

tcu::TextureLevel getRepresentableDepthChannel(const ConstPixelBufferAccess &access)
{
    tcu::TextureLevel depthChannel(mapVkFormat(VK_FORMAT_R8G8B8_UNORM), access.getWidth(), access.getHeight());

    for (int y = 0; y < access.getHeight(); y++)
        for (int x = 0; x < access.getWidth(); x++)
            depthChannel.getAccess().setPixel(tcu::Vec4(access.getPixDepth(x, y)), x, y);

    return depthChannel;
}

bool verifyDepth(Context &context, const ConstPixelBufferAccess &reference, const ConstPixelBufferAccess &result,
                 const float threshold)
{
    tcu::TestLog &log(context.getTestContext().getLog());

    return tcu::floatThresholdCompare(log,                                     // log
                                      "Depth channel",                         // imageSetName
                                      "Depth compare",                         // imageSetDesc
                                      getRepresentableDepthChannel(reference), // reference
                                      getRepresentableDepthChannel(result),    // result
                                      Vec4(threshold),                         // threshold
                                      tcu::COMPARE_LOG_RESULT);                // logMode
}

bool verifyStencil(Context &context, const ConstPixelBufferAccess &reference, const ConstPixelBufferAccess &result)
{
    tcu::TextureLevel stencilErrorImage(tcu::TextureFormat(tcu::TextureFormat::RGBA, tcu::TextureFormat::UNORM_INT8),
                                        result.getWidth(), result.getHeight());
    tcu::TestLog &log(context.getTestContext().getLog());
    bool stencilOk(true);

    for (int y = 0; y < result.getHeight(); y++)
        for (int x = 0; x < result.getWidth(); x++)
        {
            if (result.getPixStencil(x, y) != reference.getPixStencil(x, y))
            {
                stencilErrorImage.getAccess().setPixel(Vec4(1.0f, 0.0f, 0.0f, 1.0f), x, y);
                stencilOk = false;
            }
            else
                stencilErrorImage.getAccess().setPixel(Vec4(0.0f, 1.0f, 0.0f, 1.0f), x, y);
        }

    log << tcu::TestLog::ImageSet("Stencil compare", "Stencil compare")
        << tcu::TestLog::Image("Result stencil channel", "Result stencil channel", result)
        << tcu::TestLog::Image("Reference stencil channel", "Reference stencil channel", reference);

    if (!stencilOk)
        log << tcu::TestLog::Image("Stencil error mask", "Stencil error mask", stencilErrorImage);

    log << tcu::TestLog::EndImageSet;

    return stencilOk;
}

#ifndef CTS_USES_VULKANSC
void beginSecondaryCmdBuffer(const DeviceInterface &vkd, VkCommandBuffer secCmdBuffer, VkFormat colorAttachmentFormat,
                             VkFormat dsAttachmentFormat, bool secondaryCmdBufferCompletelyContainsDynamicRenderpass)
{
    VkCommandBufferUsageFlags usageFlags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    if (!secondaryCmdBufferCompletelyContainsDynamicRenderpass)
        usageFlags |= VK_COMMAND_BUFFER_USAGE_RENDER_PASS_CONTINUE_BIT;

    const VkCommandBufferInheritanceRenderingInfoKHR inheritanceRenderingInfo{
        VK_STRUCTURE_TYPE_COMMAND_BUFFER_INHERITANCE_RENDERING_INFO_KHR, // VkStructureType sType;
        nullptr,                                                         // const void* pNext;
        0u,                                                              // VkRenderingFlagsKHR flags;
        0u,                                                              // uint32_t viewMask;
        1u,                                                              // uint32_t colorAttachmentCount;
        &colorAttachmentFormat,                                          // const VkFormat* pColorAttachmentFormats;
        dsAttachmentFormat,                                              // VkFormat depthAttachmentFormat;
        dsAttachmentFormat,                                              // VkFormat stencilAttachmentFormat;
        VK_SAMPLE_COUNT_1_BIT,                                           // VkSampleCountFlagBits rasterizationSamples;
    };
    const VkCommandBufferInheritanceInfo bufferInheritanceInfo{
        VK_STRUCTURE_TYPE_COMMAND_BUFFER_INHERITANCE_INFO, // VkStructureType sType;
        &inheritanceRenderingInfo,                         // const void* pNext;
        VK_NULL_HANDLE,                                    // VkRenderPass renderPass;
        0u,                                                // uint32_t subpass;
        VK_NULL_HANDLE,                                    // VkFramebuffer framebuffer;
        VK_FALSE,                                          // VkBool32 occlusionQueryEnable;
        (VkQueryControlFlags)0u,                           // VkQueryControlFlags queryFlags;
        (VkQueryPipelineStatisticFlags)0u                  // VkQueryPipelineStatisticFlags pipelineStatistics;
    };
    const VkCommandBufferBeginInfo commandBufBeginParams{
        VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, // VkStructureType sType;
        nullptr,                                     // const void* pNext;
        usageFlags,                                  // VkCommandBufferUsageFlags flags;
        &bufferInheritanceInfo                       // const VkCommandBufferInheritanceInfo* pInheritanceInfo;
    };
    VK_CHECK(vkd.beginCommandBuffer(secCmdBuffer, &commandBufBeginParams));
}
#endif // CTS_USES_VULKANSC

// Reference renderer shaders
class DepthVertShader : public rr::VertexShader
{
public:
    DepthVertShader(void) : rr::VertexShader(1, 1)
    {
        m_inputs[0].type  = rr::GENERICVECTYPE_FLOAT;
        m_outputs[0].type = rr::GENERICVECTYPE_FLOAT;
    }

    virtual ~DepthVertShader()
    {
    }

    void shadeVertices(const rr::VertexAttrib *inputs, rr::VertexPacket *const *packets, const int numPackets) const
    {
        for (int packetNdx = 0; packetNdx < numPackets; ++packetNdx)
        {
            packets[packetNdx]->position =
                rr::readVertexAttribFloat(inputs[0], packets[packetNdx]->instanceNdx, packets[packetNdx]->vertexNdx);

            packets[packetNdx]->outputs[0] =
                rr::readVertexAttribFloat(inputs[0], packets[packetNdx]->instanceNdx, packets[packetNdx]->vertexNdx);
        }
    }
};

class DepthFragShader : public rr::FragmentShader
{
public:
    DepthFragShader(void) : rr::FragmentShader(1, 1)
    {
        m_inputs[0].type  = rr::GENERICVECTYPE_FLOAT;
        m_outputs[0].type = rr::GENERICVECTYPE_FLOAT;
    }

    virtual ~DepthFragShader()
    {
    }

    void shadeFragments(rr::FragmentPacket *packets, const int numPackets,
                        const rr::FragmentShadingContext &context) const
    {
        for (int packetNdx = 0; packetNdx < numPackets; ++packetNdx)
        {
            rr::FragmentPacket &packet = packets[packetNdx];
            for (uint32_t fragNdx = 0; fragNdx < rr::NUM_FRAGMENTS_PER_PACKET; ++fragNdx)
            {
                const tcu::Vec4 vtxPosition = rr::readVarying<float>(packet, context, 0, fragNdx);

                rr::writeFragmentDepth(context, packetNdx, fragNdx, 0, vtxPosition.z());
            }
        }
    }
};

class SelfDependencyBackwardsVertShader : public rr::VertexShader
{
public:
    SelfDependencyBackwardsVertShader(void) : rr::VertexShader(1, 0)
    {
        m_inputs[0].type = rr::GENERICVECTYPE_FLOAT;
    }

    virtual ~SelfDependencyBackwardsVertShader()
    {
    }

    void shadeVertices(const rr::VertexAttrib *inputs, rr::VertexPacket *const *packets, const int numPackets) const
    {
        for (int packetNdx = 0; packetNdx < numPackets; ++packetNdx)
        {
            packets[packetNdx]->position =
                rr::readVertexAttribFloat(inputs[0], packets[packetNdx]->instanceNdx, packets[packetNdx]->vertexNdx);
        }
    }
};

class SelfDependencyBackwardsFragShader : public rr::FragmentShader
{
public:
    SelfDependencyBackwardsFragShader(void) : rr::FragmentShader(0, 1)
    {
        m_outputs[0].type = rr::GENERICVECTYPE_FLOAT;
    }

    virtual ~SelfDependencyBackwardsFragShader()
    {
    }

    void shadeFragments(rr::FragmentPacket *packets, const int numPackets,
                        const rr::FragmentShadingContext &context) const
    {
        DE_UNREF(packets);

        for (int packetNdx = 0; packetNdx < numPackets; ++packetNdx)
            for (uint32_t fragNdx = 0; fragNdx < rr::NUM_FRAGMENTS_PER_PACKET; ++fragNdx)
                rr::writeFragmentOutput<tcu::Vec4>(context, packetNdx, fragNdx, 0, tcu::Vec4(1.0f, 0.0f, 0.0f, 1.0f));
    }
};

de::MovePtr<Allocation> createBufferMemory(const DeviceInterface &vk, VkDevice device, Allocator &allocator,
                                           VkBuffer buffer)
{
    de::MovePtr<Allocation> allocation(
        allocator.allocate(getBufferMemoryRequirements(vk, device, buffer), MemoryRequirement::HostVisible));

    VK_CHECK(vk.bindBufferMemory(device, buffer, allocation->getMemory(), allocation->getOffset()));

    return allocation;
}

Move<VkImageView> createImageView(const DeviceInterface &vk, VkDevice device, VkImageViewCreateFlags flags,
                                  VkImage image, VkImageViewType viewType, VkFormat format,
                                  VkComponentMapping components, VkImageSubresourceRange subresourceRange)
{
    const VkImageViewCreateInfo pCreateInfo = {
        VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, // VkStructureType            sType
        nullptr,                                  // const void*                pNext
        flags,                                    // VkImageViewCreateFlags    flags
        image,                                    // VkImage                    image
        viewType,                                 // VkImageViewType            viewType
        format,                                   // VkFormat                    format
        components,                               // VkComponentMapping        components
        subresourceRange,                         // VkImageSubresourceRange    subresourceRange
    };

    return createImageView(vk, device, &pCreateInfo);
}

vector<SharedPtrVkImageView> createImageViews(const DeviceInterface &vkd, VkDevice device,
                                              vector<SharedPtrVkImage> images, VkFormat format,
                                              VkImageAspectFlags aspect)
{
    vector<SharedPtrVkImageView> imageViews;

    for (size_t imageViewNdx = 0; imageViewNdx < images.size(); imageViewNdx++)
    {
        const VkImageSubresourceRange range = {
            aspect, // VkImageAspectFlags    aspectMask
            0u,     // uint32_t                baseMipLevel
            1u,     // uint32_t                levelCount
            0u,     // uint32_t                baseArrayLayer
            1u      // uint32_t                layerCount
        };

        imageViews.push_back(
            makeSharedPtr(createImageView(vkd, device, 0u, **images[imageViewNdx], VK_IMAGE_VIEW_TYPE_2D, format,
                                          makeComponentMappingRGBA(), range)));
    }

    return imageViews;
}

Move<VkBuffer> createBuffer(const DeviceInterface &vkd, VkDevice device, VkFormat format, uint32_t width,
                            uint32_t height)
{
    const VkBufferUsageFlags bufferUsage(VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT);
    const VkDeviceSize pixelSize        = mapVkFormat(format).getPixelSize();
    const VkBufferCreateInfo createInfo = {
        VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, // VkStructureType        sType
        nullptr,                              // const void*            pNext
        0u,                                   // VkBufferCreateFlags    flags
        width * height * pixelSize,           // VkDeviceSize            size
        bufferUsage,                          // VkBufferUsageFlags    usage
        VK_SHARING_MODE_EXCLUSIVE,            // VkSharingMode        sharingMode
        0u,                                   // uint32_t                queueFamilyIndexCount
        nullptr                               // const uint32_t*        pQueueFamilyIndices
    };

    return createBuffer(vkd, device, &createInfo);
}

vector<SharedPtrVkDescriptorLayout> createDescriptorSetLayouts(const DeviceInterface &vkd, VkDevice device,
                                                               vector<SharedPtrVkSampler> &samplers)
{
    vector<SharedPtrVkDescriptorLayout> layouts;

    for (size_t layoutNdx = 0; layoutNdx < samplers.size(); layoutNdx++)
    {
        const VkDescriptorSetLayoutBinding bindings = {
            0u,                                        // uint32_t                binding
            VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, // VkDescriptorType        descriptorType
            1u,                                        // uint32_t                descriptorCount
            VK_SHADER_STAGE_FRAGMENT_BIT,              // VkShaderStageFlags    stageFlags
            &**samplers[layoutNdx]                     // const VkSampler*        pImmutableSamplers
        };

        const VkDescriptorSetLayoutCreateInfo createInfo = {
            VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, // VkStructureType                        sType
            nullptr,                                             // const void*                            pNext
            0u,                                                  // VkDescriptorSetLayoutCreateFlags        flags
            1u,                                                  // uint32_t                                bindingCount
            &bindings                                            // const VkDescriptorSetLayoutBinding*    pBindings
        };

        layouts.push_back(makeSharedPtr(createDescriptorSetLayout(vkd, device, &createInfo)));
    }

    return layouts;
}

vector<SharedPtrVkDescriptorPool> createDescriptorPools(const DeviceInterface &vkd, VkDevice device,
                                                        vector<SharedPtrVkDescriptorLayout> &layouts,
                                                        VkDescriptorType type)
{
    vector<SharedPtrVkDescriptorPool> descriptorPools;

    for (size_t poolNdx = 0; poolNdx < layouts.size(); poolNdx++)
    {
        const VkDescriptorPoolSize size = {
            type, // VkDescriptorType        type
            1u    // uint32_t                descriptorCount
        };

        const VkDescriptorPoolCreateInfo createInfo = {
            VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,     // VkStructureType                sType
            nullptr,                                           // const void*                    pNext
            VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT, // VkDescriptorPoolCreateFlags    flags
            1u,                                                // uint32_t                        maxSets
            1u,                                                // uint32_t                        poolSizeCount
            &size                                              // const VkDescriptorPoolSize*    pPoolSizes
        };

        descriptorPools.push_back(makeSharedPtr(createDescriptorPool(vkd, device, &createInfo)));
    }

    return descriptorPools;
}

struct ExternalTestConfig
{
    ExternalTestConfig(VkFormat format_, UVec2 imageSize_, vector<RenderPass> renderPasses_,
                       const SharedGroupParams groupParams_, SynchronizationType synchronizationType_,
                       uint32_t blurKernel_ = 4)
        : format(format_)
        , imageSize(imageSize_)
        , renderPasses(renderPasses_)
        , groupParams(groupParams_)
        , synchronizationType(synchronizationType_)
        , blurKernel(blurKernel_)
    {
    }

    VkFormat format;
    UVec2 imageSize;
    vector<RenderPass> renderPasses;
    const SharedGroupParams groupParams;
    SynchronizationType synchronizationType;
    uint32_t blurKernel;
};

class ExternalDependencyTestInstance : public TestInstance
{
public:
    ExternalDependencyTestInstance(Context &context, ExternalTestConfig testConfig);
    ~ExternalDependencyTestInstance(void) = default;

    vector<SharedPtrVkImage> createAndAllocateImages(const DeviceInterface &vk, VkDevice device, Allocator &allocator,
                                                     vector<de::SharedPtr<Allocation>> &imageMemories,
                                                     uint32_t universalQueueFamilyIndex, VkFormat format,
                                                     uint32_t width, uint32_t height, vector<RenderPass> renderPasses);

    vector<SharedPtrVkSampler> createSamplers(const DeviceInterface &vkd, const VkDevice device,
                                              vector<RenderPass> &renderPasses);

    vector<SharedPtrVkRenderPass> createRenderPasses(const DeviceInterface &vkd, VkDevice device,
                                                     vector<RenderPass> renderPassInfos,
                                                     const RenderingType renderingType,
                                                     const SynchronizationType synchronizationType);

    vector<SharedPtrVkFramebuffer> createFramebuffers(const DeviceInterface &vkd, VkDevice device,
                                                      vector<SharedPtrVkRenderPass> &renderPasses,
                                                      vector<SharedPtrVkImageView> &dstImageViews, uint32_t width,
                                                      uint32_t height);

    vector<SharedPtrVkPipelineLayout> createRenderPipelineLayouts(
        const DeviceInterface &vkd, VkDevice device, vector<SharedPtrVkRenderPass> &renderPasses,
        vector<SharedPtrVkDescriptorLayout> &descriptorSetLayouts);

    vector<SharedPtrVkPipeline> createRenderPipelines(const DeviceInterface &vkd, VkDevice device,
                                                      vector<SharedPtrVkRenderPass> &renderPasses,
                                                      vector<SharedPtrVkPipelineLayout> &pipelineLayouts,
                                                      const BinaryCollection &binaryCollection, uint32_t width,
                                                      uint32_t height);

    vector<SharedPtrVkDescriptorSet> createDescriptorSets(const DeviceInterface &vkd, VkDevice device,
                                                          vector<SharedPtrVkDescriptorPool> &pools,
                                                          vector<SharedPtrVkDescriptorLayout> &layouts,
                                                          vector<SharedPtrVkImageView> &imageViews,
                                                          vector<SharedPtrVkSampler> &samplers);

    tcu::TestStatus iterate(void);

    template <typename RenderpassSubpass>
    tcu::TestStatus iterateInternal(void);

private:
    const SharedGroupParams m_groupParams;

    const uint32_t m_width;
    const uint32_t m_height;
    const uint32_t m_blurKernel;
    const VkFormat m_format;

    vector<de::SharedPtr<Allocation>> m_imageMemories;
    vector<SharedPtrVkImage> m_images;
    vector<SharedPtrVkImageView> m_imageViews;
    vector<SharedPtrVkSampler> m_samplers;

    const Unique<VkBuffer> m_dstBuffer;
    const de::UniquePtr<Allocation> m_dstBufferMemory;

    vector<SharedPtrVkRenderPass> m_renderPasses;
    vector<SharedPtrVkFramebuffer> m_framebuffers;

    vector<SharedPtrVkDescriptorLayout> m_subpassDescriptorSetLayouts;
    vector<SharedPtrVkDescriptorPool> m_subpassDescriptorPools;
    vector<SharedPtrVkDescriptorSet> m_subpassDescriptorSets;

    vector<SharedPtrVkPipelineLayout> m_renderPipelineLayouts;
    vector<SharedPtrVkPipeline> m_renderPipelines;

    const Unique<VkCommandPool> m_commandPool;
    tcu::ResultCollector m_resultCollector;
};

ExternalDependencyTestInstance::ExternalDependencyTestInstance(Context &context, ExternalTestConfig testConfig)
    : TestInstance(context)
    , m_groupParams(testConfig.groupParams)
    , m_width(testConfig.imageSize.x())
    , m_height(testConfig.imageSize.y())
    , m_blurKernel(testConfig.blurKernel)
    , m_format(testConfig.format)
    , m_images(createAndAllocateImages(context.getDeviceInterface(), context.getDevice(), context.getDefaultAllocator(),
                                       m_imageMemories, context.getUniversalQueueFamilyIndex(), m_format, m_width,
                                       m_height, testConfig.renderPasses))
    , m_imageViews(createImageViews(context.getDeviceInterface(), context.getDevice(), m_images, m_format,
                                    VK_IMAGE_ASPECT_COLOR_BIT))
    , m_samplers(createSamplers(context.getDeviceInterface(), context.getDevice(), testConfig.renderPasses))
    , m_dstBuffer(createBuffer(context.getDeviceInterface(), context.getDevice(), m_format, m_width, m_height))
    , m_dstBufferMemory(createBufferMemory(context.getDeviceInterface(), context.getDevice(),
                                           context.getDefaultAllocator(), *m_dstBuffer))
    , m_renderPasses(createRenderPasses(context.getDeviceInterface(), context.getDevice(), testConfig.renderPasses,
                                        testConfig.groupParams->renderingType, testConfig.synchronizationType))
    , m_framebuffers(createFramebuffers(context.getDeviceInterface(), context.getDevice(), m_renderPasses, m_imageViews,
                                        m_width, m_height))
    , m_subpassDescriptorSetLayouts(
          createDescriptorSetLayouts(context.getDeviceInterface(), context.getDevice(), m_samplers))
    , m_subpassDescriptorPools(createDescriptorPools(context.getDeviceInterface(), context.getDevice(),
                                                     m_subpassDescriptorSetLayouts,
                                                     VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER))
    , m_subpassDescriptorSets(createDescriptorSets(context.getDeviceInterface(), context.getDevice(),
                                                   m_subpassDescriptorPools, m_subpassDescriptorSetLayouts,
                                                   m_imageViews, m_samplers))
    , m_renderPipelineLayouts(createRenderPipelineLayouts(context.getDeviceInterface(), context.getDevice(),
                                                          m_renderPasses, m_subpassDescriptorSetLayouts))
    , m_renderPipelines(createRenderPipelines(context.getDeviceInterface(), context.getDevice(), m_renderPasses,
                                              m_renderPipelineLayouts, context.getBinaryCollection(), m_width,
                                              m_height))
    , m_commandPool(createCommandPool(context.getDeviceInterface(), context.getDevice(),
                                      VK_COMMAND_POOL_CREATE_TRANSIENT_BIT, context.getUniversalQueueFamilyIndex()))
{
}

vector<SharedPtrVkImage> ExternalDependencyTestInstance::createAndAllocateImages(
    const DeviceInterface &vk, VkDevice device, Allocator &allocator, vector<de::SharedPtr<Allocation>> &imageMemories,
    uint32_t universalQueueFamilyIndex, VkFormat format, uint32_t width, uint32_t height,
    vector<RenderPass> renderPasses)
{
    vector<SharedPtrVkImage> images;

    for (size_t imageNdx = 0; imageNdx < renderPasses.size(); imageNdx++)
    {
        const VkExtent3D imageExtent = {
            width,  // uint32_t        width
            height, // uint32_t        height
            1u      // uint32_t        depth
        };

        const VkImageCreateInfo imageCreateInfo = {
            VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, // VkStructureType            sType
            nullptr,                             // const void*                pNext
            0u,                                  // VkImageCreateFlags        flags
            VK_IMAGE_TYPE_2D,                    // VkImageType                imageType
            format,                              // VkFormat                    format
            imageExtent,                         // VkExtent3D                extent
            1u,                                  // uint32_t                    mipLevels
            1u,                                  // uint32_t                    arrayLayers
            VK_SAMPLE_COUNT_1_BIT,               // VkSampleCountFlagBits    samples
            VK_IMAGE_TILING_OPTIMAL,             // VkImageTiling            tiling
            VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
                VK_IMAGE_USAGE_TRANSFER_SRC_BIT, // VkImageUsageFlags        usage
            VK_SHARING_MODE_EXCLUSIVE,           // VkSharingMode            sharingMode
            1u,                                  // uint32_t                    queueFamilyIndexCount
            &universalQueueFamilyIndex,          // const uint32_t*            pQueueFamilyIndices
            VK_IMAGE_LAYOUT_UNDEFINED            // VkImageLayout            initialLayout
        };

        images.push_back(makeSharedPtr(vk::createImage(vk, device, &imageCreateInfo, nullptr)));
        imageMemories.push_back(
            (de::SharedPtr<Allocation>)allocator
                .allocate(getImageMemoryRequirements(vk, device, **images[imageNdx]), MemoryRequirement::Any)
                .release());
        VK_CHECK(vk.bindImageMemory(device, **images[imageNdx], imageMemories[imageNdx]->getMemory(),
                                    imageMemories[imageNdx]->getOffset()));
    }

    return images;
}

vector<SharedPtrVkSampler> ExternalDependencyTestInstance::createSamplers(const DeviceInterface &vkd,
                                                                          const VkDevice device,
                                                                          vector<RenderPass> &renderPasses)
{
    vector<SharedPtrVkSampler> samplers;

    for (size_t samplerNdx = 0; samplerNdx < renderPasses.size() - 1; samplerNdx++)
    {
        const VkSamplerCreateInfo samplerInfo = {
            VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,   // VkStructureType            sType
            nullptr,                                 // const void*                pNext
            0u,                                      // VkSamplerCreateFlags        flags
            VK_FILTER_NEAREST,                       // VkFilter                    magFilter
            VK_FILTER_NEAREST,                       // VkFilter                    minFilter
            VK_SAMPLER_MIPMAP_MODE_NEAREST,          // VkSamplerMipmapMode        mipmapMode
            VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,   // VkSamplerAddressMode        addressModeU
            VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,   // VkSamplerAddressMode        addressModeV
            VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,   // VkSamplerAddressMode        addressModeW
            0.0f,                                    // float                    mipLodBias
            VK_FALSE,                                // VkBool32                    anisotropyEnable
            1.0f,                                    // float                    maxAnisotropy
            VK_FALSE,                                // VkBool32                    compareEnable
            VK_COMPARE_OP_ALWAYS,                    // VkCompareOp                compareOp
            0.0f,                                    // float                    minLod
            0.0f,                                    // float                    maxLod
            VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK, // VkBorderColor            borderColor
            VK_FALSE,                                // VkBool32                    unnormalizedCoordinates
        };

        samplers.push_back(makeSharedPtr(createSampler(vkd, device, &samplerInfo)));
    }

    return samplers;
}

vector<SharedPtrVkRenderPass> ExternalDependencyTestInstance::createRenderPasses(
    const DeviceInterface &vkd, VkDevice device, vector<RenderPass> renderPassInfos, const RenderingType renderingType,
    const SynchronizationType synchronizationType)
{
    vector<SharedPtrVkRenderPass> renderPasses;
    renderPasses.reserve(renderPassInfos.size());

    for (const auto &renderPassInfo : renderPassInfos)
        renderPasses.push_back(
            makeSharedPtr(createRenderPass(vkd, device, renderPassInfo, renderingType, synchronizationType)));

    return renderPasses;
}

vector<SharedPtrVkFramebuffer> ExternalDependencyTestInstance::createFramebuffers(
    const DeviceInterface &vkd, VkDevice device, vector<SharedPtrVkRenderPass> &renderPasses,
    vector<SharedPtrVkImageView> &dstImageViews, uint32_t width, uint32_t height)
{
    vector<SharedPtrVkFramebuffer> framebuffers;

    for (size_t renderPassNdx = 0; renderPassNdx < renderPasses.size(); renderPassNdx++)
    {
        VkRenderPass renderPass(**renderPasses[renderPassNdx]);

        const VkFramebufferCreateInfo createInfo = {
            VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, // VkStructureType            sType
            nullptr,                                   // const void*                pNext
            0u,                                        // VkFramebufferCreateFlags    flags
            renderPass,                                // VkRenderPass                renderPass
            1u,                                        // uint32_t                    attachmentCount
            &**dstImageViews[renderPassNdx],           // const VkImageView*        pAttachments
            width,                                     // uint32_t                    width
            height,                                    // uint32_t                    height
            1u                                         // uint32_t                    layers
        };

        framebuffers.push_back(makeSharedPtr(createFramebuffer(vkd, device, &createInfo)));
    }

    return framebuffers;
}

vector<SharedPtrVkDescriptorSet> ExternalDependencyTestInstance::createDescriptorSets(
    const DeviceInterface &vkd, VkDevice device, vector<SharedPtrVkDescriptorPool> &pools,
    vector<SharedPtrVkDescriptorLayout> &layouts, vector<SharedPtrVkImageView> &imageViews,
    vector<SharedPtrVkSampler> &samplers)
{
    vector<SharedPtrVkDescriptorSet> descriptorSets;

    for (size_t setNdx = 0; setNdx < layouts.size(); setNdx++)
    {
        const VkDescriptorSetAllocateInfo allocateInfo = {
            VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, // VkStructureType                    sType
            nullptr,                                        // const void*                        pNext
            **pools[setNdx],                                // VkDescriptorPool                    descriptorPool
            1u,                                             // uint32_t                            descriptorSetCount
            &**layouts[setNdx]                              // const VkDescriptorSetLayout*        pSetLayouts
        };

        descriptorSets.push_back(makeSharedPtr(allocateDescriptorSet(vkd, device, &allocateInfo)));

        {
            const VkDescriptorImageInfo imageInfo = {
                **samplers[setNdx],                      // VkSampler        sampler
                **imageViews[setNdx],                    // VkImageView        imageView
                VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL // VkImageLayout    imageLayout
            };

            const VkWriteDescriptorSet write = {
                VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,    // VkStructureType                    sType
                nullptr,                                   // const void*                        pNext
                **descriptorSets[setNdx],                  // VkDescriptorSet                    dstSet
                0u,                                        // uint32_t                            dstBinding
                0u,                                        // uint32_t                            dstArrayElement
                1u,                                        // uint32_t                            descriptorCount
                VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, // VkDescriptorType                    descriptorType
                &imageInfo,                                // const VkDescriptorImageInfo*        pImageInfo
                nullptr,                                   // const VkDescriptorBufferInfo*    pBufferInfo
                nullptr                                    // const VkBufferView*                pTexelBufferView
            };

            vkd.updateDescriptorSets(device, 1u, &write, 0u, nullptr);
        }
    }

    return descriptorSets;
}

vector<SharedPtrVkPipelineLayout> ExternalDependencyTestInstance::createRenderPipelineLayouts(
    const DeviceInterface &vkd, VkDevice device, vector<SharedPtrVkRenderPass> &renderPasses,
    vector<SharedPtrVkDescriptorLayout> &descriptorSetLayouts)
{
    vector<SharedPtrVkPipelineLayout> pipelineLayouts;

    for (size_t renderPassNdx = 0; renderPassNdx < renderPasses.size(); renderPassNdx++)
    {
        const VkPipelineLayoutCreateInfo createInfo = {
            VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, // VkStructureType                sType
            nullptr,                                       // const void*                    pNext
            (vk::VkPipelineLayoutCreateFlags)0,            // VkPipelineLayoutCreateFlags    flags
            renderPassNdx > 0 ? 1u : 0u,                   // uint32_t                        setLayoutCount
            renderPassNdx > 0 ? &**descriptorSetLayouts[renderPassNdx - 1] :
                                nullptr, // const VkDescriptorSetLayout*    pSetLayouts
            0u,                          // uint32_t                        pushConstantRangeCount
            nullptr                      // const VkPushConstantRange*    pPushConstantRanges
        };

        pipelineLayouts.push_back(makeSharedPtr(createPipelineLayout(vkd, device, &createInfo)));
    }

    return pipelineLayouts;
}

vector<SharedPtrVkPipeline> ExternalDependencyTestInstance::createRenderPipelines(
    const DeviceInterface &vkd, VkDevice device, vector<SharedPtrVkRenderPass> &renderPasses,
    vector<SharedPtrVkPipelineLayout> &pipelineLayouts, const BinaryCollection &binaryCollection, uint32_t width,
    uint32_t height)
{
    vector<SharedPtrVkPipeline> pipelines;

    for (size_t renderPassNdx = 0; renderPassNdx < renderPasses.size(); renderPassNdx++)
    {
        const Unique<VkShaderModule> vertexShaderModule(
            createShaderModule(vkd, device, binaryCollection.get("quad-vert-" + de::toString(renderPassNdx)), 0u));
        const Unique<VkShaderModule> fragmentShaderModule(
            createShaderModule(vkd, device, binaryCollection.get("quad-frag-" + de::toString(renderPassNdx)), 0u));

        const VkPipelineVertexInputStateCreateInfo vertexInputState = {
            VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO, // VkStructureType                            sType
            nullptr,                                   // const void*                                pNext
            (VkPipelineVertexInputStateCreateFlags)0u, // VkPipelineVertexInputStateCreateFlags    flags
            0u,      // uint32_t                                    vertexBindingDescriptionCount
            nullptr, // const VkVertexInputBindingDescription*    pVertexBindingDescriptions
            0u,      // uint32_t                                    vertexAttributeDescriptionCount
            nullptr  // const VkVertexInputAttributeDescription*    pVertexAttributeDescriptions
        };

        const std::vector<VkViewport> viewports(1, makeViewport(tcu::UVec2(width, height)));
        const std::vector<VkRect2D> scissors(1, makeRect2D(tcu::UVec2(width, height)));
        const VkRenderPass renderPass(**renderPasses[renderPassNdx]);
        const VkPipelineLayout layout(**pipelineLayouts[renderPassNdx]);

        pipelines.push_back(makeSharedPtr(makeGraphicsPipeline(
            vkd,                   // const DeviceInterface&                        vk
            device,                // const VkDevice                                device
            layout,                // const VkPipelineLayout                        pipelineLayout
            *vertexShaderModule,   // const VkShaderModule                            vertexShaderModule
            VK_NULL_HANDLE,        // const VkShaderModule                            tessellationControlShaderModule
            VK_NULL_HANDLE,        // const VkShaderModule                            tessellationEvalShaderModule
            VK_NULL_HANDLE,        // const VkShaderModule                            geometryShaderModule
            *fragmentShaderModule, // const VkShaderModule                            fragmentShaderModule
            renderPass,            // const VkRenderPass                            renderPass
            viewports,             // const std::vector<VkViewport>&                viewports
            scissors,              // const std::vector<VkRect2D>&                    scissors
            VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, // const VkPrimitiveTopology                    topology
            0u,                                  // const uint32_t                                subpass
            0u,                                  // const uint32_t                                patchControlPoints
            &vertexInputState))); // const VkPipelineVertexInputStateCreateInfo*    vertexInputStateCreateInfo
    }

    return pipelines;
}

tcu::TestStatus ExternalDependencyTestInstance::iterate(void)
{
    switch (m_groupParams->renderingType)
    {
    case RENDERING_TYPE_RENDERPASS_LEGACY:
        return iterateInternal<RenderpassSubpass1>();
    case RENDERING_TYPE_RENDERPASS2:
        return iterateInternal<RenderpassSubpass2>();
    default:
        TCU_THROW(InternalError, "Impossible");
    }
}

template <typename RenderpassSubpass>
tcu::TestStatus ExternalDependencyTestInstance::iterateInternal(void)
{
    const DeviceInterface &vkd(m_context.getDeviceInterface());
    const Unique<VkCommandBuffer> commandBuffer(
        allocateCommandBuffer(vkd, m_context.getDevice(), *m_commandPool, VK_COMMAND_BUFFER_LEVEL_PRIMARY));
    const typename RenderpassSubpass::SubpassBeginInfo subpassBeginInfo(nullptr, VK_SUBPASS_CONTENTS_INLINE);
    const typename RenderpassSubpass::SubpassEndInfo subpassEndInfo(nullptr);

    beginCommandBuffer(vkd, *commandBuffer);

    for (size_t renderPassNdx = 0; renderPassNdx < m_renderPasses.size(); renderPassNdx++)
    {
        // Begin render pass
        {
            VkRect2D renderArea = {
                {0u, 0u},           // VkOffset2D    offset
                {m_width, m_height} // VkExtent2D    extent
            };

            const VkRenderPassBeginInfo beginInfo = {
                VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, // VkStructureType        sType
                nullptr,                                  // const void*            pNext
                **m_renderPasses[renderPassNdx],          // VkRenderPass            renderPass
                **m_framebuffers[renderPassNdx],          // VkFramebuffer        framebuffer
                renderArea,                               // VkRect2D                renderArea
                0u,                                       // uint32_t                clearValueCount
                nullptr                                   // const VkClearValue*    pClearValues
            };

            RenderpassSubpass::cmdBeginRenderPass(vkd, *commandBuffer, &beginInfo, &subpassBeginInfo);
        }

        vkd.cmdBindPipeline(*commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, **m_renderPipelines[renderPassNdx]);

        // Use results from the previous pass as input texture
        if (renderPassNdx > 0)
            vkd.cmdBindDescriptorSets(*commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS,
                                      **m_renderPipelineLayouts[renderPassNdx], 0, 1,
                                      &**m_subpassDescriptorSets[renderPassNdx - 1], 0, nullptr);

        vkd.cmdDraw(*commandBuffer, 6u, 1u, 0u, 0u);

        RenderpassSubpass::cmdEndRenderPass(vkd, *commandBuffer, &subpassEndInfo);
    }

    // Memory barrier between rendering and copy
    {
        VkImageSubresourceRange imageSubresourceRange = {
            VK_IMAGE_ASPECT_COLOR_BIT, // VkImageAspectFlags    aspectMask
            0u,                        // uint32_t                baseMipLevel
            1u,                        // uint32_t                levelCount
            0u,                        // uint32_t                baseArrayLayer
            1u                         // uint32_t                layerCount
        };

        const VkImageMemoryBarrier barrier = {
            VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,   // VkStructureType            sType
            nullptr,                                  // const void*                pNext
            0,                                        // VkAccessFlags            srcAccessMask
            VK_ACCESS_TRANSFER_READ_BIT,              // VkAccessFlags            dstAccessMask
            VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, // VkImageLayout            oldLayout
            VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,     // VkImageLayout            newLayout
            VK_QUEUE_FAMILY_IGNORED,                  // uint32_t                    srcQueueFamilyIndex
            VK_QUEUE_FAMILY_IGNORED,                  // uint32_t                    dstQueueFamilyIndex
            **m_images[m_renderPasses.size() - 1],    // VkImage                    image
            imageSubresourceRange                     // VkImageSubresourceRange    subresourceRange
        };
        // Since the implicit 'end' subpass dependency has VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT in its dstStageMask,
        // we can't form an execution dependency chain with a specific pipeline stage. The cases that provide an explict
        // 'end' subpass dependency could use a specific pipline stage, but there isn't a way to distinguish between the
        // implicit and explicit cases here.
        vkd.cmdPipelineBarrier(*commandBuffer, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0u,
                               0u, nullptr, 0u, nullptr, 1u, &barrier);
    }

    // Copy image memory to buffer
    {
        const VkImageSubresourceLayers imageSubresourceLayers = {
            VK_IMAGE_ASPECT_COLOR_BIT, // VkImageAspectFlags    aspectMask
            0u,                        // uint32_t                mipLevel
            0u,                        // uint32_t                baseArrayLayer
            1u                         // uint32_t                layerCount
        };

        const VkBufferImageCopy region = {
            0u,                     // VkDeviceSize                bufferOffset
            0u,                     // uint32_t                    bufferRowLength
            0u,                     // uint32_t                    bufferImageHeight
            imageSubresourceLayers, // VkImageSubresourceLayers    imageSubresource
            {0u, 0u, 0u},           // VkOffset3D                imageOffset
            {m_width, m_height, 1u} // VkExtent3D                imageExtent
        };

        vkd.cmdCopyImageToBuffer(*commandBuffer, **m_images[m_renderPasses.size() - 1],
                                 VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, *m_dstBuffer, 1u, &region);
    }

    // Memory barrier between copy and host access
    {
        const VkBufferMemoryBarrier barrier = {
            VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER, // VkStructureType    sType
            nullptr,                                 // const void*        pNext
            VK_ACCESS_TRANSFER_WRITE_BIT,            // VkAccessFlags    srcAccessMask
            VK_ACCESS_HOST_READ_BIT,                 // VkAccessFlags    dstAccessMask
            VK_QUEUE_FAMILY_IGNORED,                 // uint32_t            srcQueueFamilyIndex
            VK_QUEUE_FAMILY_IGNORED,                 // uint32_t            dstQueueFamilyIndex
            *m_dstBuffer,                            // VkBuffer            buffer
            0u,                                      // VkDeviceSize        offset
            VK_WHOLE_SIZE                            // VkDeviceSize        size
        };

        vkd.cmdPipelineBarrier(*commandBuffer, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0u, 0u,
                               nullptr, 1u, &barrier, 0u, nullptr);
    }

    endCommandBuffer(vkd, *commandBuffer);
    submitCommandsAndWait(vkd, m_context.getDevice(), m_context.getUniversalQueue(), *commandBuffer);
    invalidateMappedMemoryRange(vkd, m_context.getDevice(), m_dstBufferMemory->getMemory(),
                                m_dstBufferMemory->getOffset(), VK_WHOLE_SIZE);

    {
        const tcu::TextureFormat format(mapVkFormat(m_format));
        const void *const ptr(m_dstBufferMemory->getHostPtr());
        const tcu::ConstPixelBufferAccess access(format, m_width, m_height, 1, ptr);
        tcu::TextureLevel reference(format, m_width, m_height);
        tcu::TextureLevel textureA(format, m_width, m_height);
        tcu::TextureLevel textureB(format, m_width, m_height);

        for (uint32_t renderPassNdx = 0; renderPassNdx < m_renderPasses.size(); renderPassNdx++)
        {
            // First pass renders four quads of different color, which will be blurred in the following passes
            if (renderPassNdx == 0)
            {
                for (uint32_t y = 0; y < m_height; y++)
                    for (uint32_t x = 0; x < m_width; x++)
                    {
                        if (x <= (m_width - 1) / 2 && y <= (m_height - 1) / 2)
                            textureA.getAccess().setPixel(Vec4(1.0f, 0.0f, 0.0f, 1.0f), x, y);
                        else if (x > (m_width - 1) / 2 && y <= (m_height - 1) / 2)
                            textureA.getAccess().setPixel(Vec4(0.0f, 1.0f, 0.0f, 1.0f), x, y);
                        else if (x <= (m_width - 1) / 2 && y > (m_height - 1) / 2)
                            textureA.getAccess().setPixel(Vec4(0.0f, 0.0f, 1.0f, 1.0f), x, y);
                        else
                            textureA.getAccess().setPixel(Vec4(0.0f, 0.0f, 0.0f, 1.0f), x, y);
                    }
            }
            // Blur previous pass
            else
            {
                for (uint32_t y = 0; y < m_height; y++)
                    for (uint32_t x = 0; x < m_width; x++)
                    {
                        Vec4 blurColor(Vec4(0.0));

                        for (uint32_t sampleNdx = 0; sampleNdx < (m_blurKernel + 1); sampleNdx++)
                        {
                            if (renderPassNdx % 2 == 0)
                            {
                                // Do a horizontal blur
                                blurColor +=
                                    0.12f *
                                    textureB.getAccess().getPixel(
                                        deClamp32((int32_t)x - (m_blurKernel / 2) + sampleNdx, 0u, m_width - 1u), y);
                            }
                            else
                            {
                                // Do a vertical blur
                                blurColor += 0.12f * textureA.getAccess().getPixel(
                                                         x, deClamp32((int32_t)y - (m_blurKernel / 2) + sampleNdx, 0u,
                                                                      m_height - 1u));
                            }
                        }

                        renderPassNdx % 2 == 0 ? textureA.getAccess().setPixel(blurColor, x, y) :
                                                 textureB.getAccess().setPixel(blurColor, x, y);
                    }
            }
        }

        reference = m_renderPasses.size() % 2 == 0 ? textureB : textureA;

        {
            // Allow error of 4 times the minimum presentable difference
            const Vec4 threshold(
                4.0f * 1.0f /
                ((UVec4(1u) << tcu::getTextureFormatMantissaBitDepth(format).cast<uint32_t>()) - 1u).cast<float>());

            if (!tcu::floatThresholdCompare(m_context.getTestContext().getLog(), "", "", reference.getAccess(), access,
                                            threshold, tcu::COMPARE_LOG_ON_ERROR))
                m_resultCollector.fail("Compare failed.");
        }
    }

    return tcu::TestStatus(m_resultCollector.getResult(), m_resultCollector.getMessage());
}

struct SubpassTestConfig
{
    SubpassTestConfig(VkFormat format_, UVec2 imageSize_, RenderPass renderPass_, SharedGroupParams groupParams_)
        : format(format_)
        , imageSize(imageSize_)
        , renderPass(renderPass_)
        , groupParams(groupParams_)
    {
    }

    VkFormat format;
    UVec2 imageSize;
    RenderPass renderPass;
    SharedGroupParams groupParams;
};

class SubpassDependencyTestInstance : public TestInstance
{
public:
    SubpassDependencyTestInstance(Context &context, SubpassTestConfig testConfig);

    ~SubpassDependencyTestInstance(void) = default;

    vector<SharedPtrVkImage> createAndAllocateImages(const DeviceInterface &vk, VkDevice device, Allocator &allocator,
                                                     vector<de::SharedPtr<Allocation>> &imageMemories,
                                                     uint32_t universalQueueFamilyIndex, RenderPass renderPassInfo,
                                                     VkFormat format, uint32_t width, uint32_t height);

    vector<SharedPtrVkPipelineLayout> createRenderPipelineLayouts(
        const DeviceInterface &vkd, VkDevice device, RenderPass renderPassInfo,
        vector<SharedPtrVkDescriptorLayout> descriptorSetLayouts);

    vector<SharedPtrVkPipeline> createRenderPipelines(const DeviceInterface &vkd, VkDevice device,
                                                      RenderPass renderPassInfo, VkRenderPass renderPass,
                                                      vector<SharedPtrVkPipelineLayout> &pipelineLayouts,
                                                      const BinaryCollection &binaryCollection, VkFormat format,
                                                      uint32_t width, uint32_t height);

    Move<VkFramebuffer> createFramebuffer(const DeviceInterface &vkd, VkDevice device, RenderPass renderPassInfo,
                                          VkRenderPass renderPass, vector<SharedPtrVkImageView> &dstImageViews,
                                          uint32_t width, uint32_t height);

    vector<SharedPtrVkDescriptorLayout> createDescriptorSetLayouts(const DeviceInterface &vkd, VkDevice device,
                                                                   RenderPass renderPassInfo);

    vector<SharedPtrVkDescriptorSet> createDescriptorSets(const DeviceInterface &vkd, VkDevice device, VkFormat format,
                                                          vector<SharedPtrVkDescriptorPool> &pools,
                                                          vector<SharedPtrVkDescriptorLayout> &layouts,
                                                          vector<SharedPtrVkImageView> &imageViews);

    tcu::TestStatus iterate(void);

    template <typename RenderpassSubpass>
    tcu::TestStatus iterateInternal(void);

private:
    const RenderPass m_renderPassInfo;
    const SharedGroupParams m_groupParams;

    const uint32_t m_width;
    const uint32_t m_height;
    const VkFormat m_format;

    vector<de::SharedPtr<Allocation>> m_imageMemories;
    vector<SharedPtrVkImage> m_images;
    vector<SharedPtrVkImageView> m_imageViews;

    const Unique<VkBuffer> m_primaryBuffer;
    const Unique<VkBuffer> m_secondaryBuffer;
    const de::UniquePtr<Allocation> m_primaryBufferMemory;
    const de::UniquePtr<Allocation> m_secondaryBufferMemory;

    const Unique<VkRenderPass> m_renderPass;
    const Unique<VkFramebuffer> m_framebuffer;

    vector<SharedPtrVkDescriptorLayout> m_subpassDescriptorSetLayouts;
    vector<SharedPtrVkDescriptorPool> m_subpassDescriptorPools;
    vector<SharedPtrVkDescriptorSet> m_subpassDescriptorSets;

    vector<SharedPtrVkPipelineLayout> m_renderPipelineLayouts;
    vector<SharedPtrVkPipeline> m_renderPipelines;

    const Unique<VkCommandPool> m_commandPool;
    tcu::ResultCollector m_resultCollector;
};

SubpassDependencyTestInstance::SubpassDependencyTestInstance(Context &context, SubpassTestConfig testConfig)
    : TestInstance(context)
    , m_renderPassInfo(testConfig.renderPass)
    , m_groupParams(testConfig.groupParams)
    , m_width(testConfig.imageSize.x())
    , m_height(testConfig.imageSize.y())
    , m_format(testConfig.format)
    , m_images(createAndAllocateImages(context.getDeviceInterface(), context.getDevice(), context.getDefaultAllocator(),
                                       m_imageMemories, context.getUniversalQueueFamilyIndex(), m_renderPassInfo,
                                       m_format, m_width, m_height))
    , m_imageViews(
          createImageViews(context.getDeviceInterface(), context.getDevice(), m_images, m_format,
                           isDepthStencilFormat(m_format) ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT))
    , m_primaryBuffer(createBuffer(context.getDeviceInterface(), context.getDevice(), m_format, m_width, m_height))
    , m_secondaryBuffer(createBuffer(context.getDeviceInterface(), context.getDevice(), m_format, m_width, m_height))
    , m_primaryBufferMemory(createBufferMemory(context.getDeviceInterface(), context.getDevice(),
                                               context.getDefaultAllocator(), *m_primaryBuffer))
    , m_secondaryBufferMemory(createBufferMemory(context.getDeviceInterface(), context.getDevice(),
                                                 context.getDefaultAllocator(), *m_secondaryBuffer))
    , m_renderPass(createRenderPass(context.getDeviceInterface(), context.getDevice(), m_renderPassInfo,
                                    m_groupParams->renderingType))
    , m_framebuffer(createFramebuffer(context.getDeviceInterface(), context.getDevice(), m_renderPassInfo,
                                      *m_renderPass, m_imageViews, m_width, m_height))
    , m_subpassDescriptorSetLayouts(
          createDescriptorSetLayouts(context.getDeviceInterface(), context.getDevice(), m_renderPassInfo))
    , m_subpassDescriptorPools(createDescriptorPools(context.getDeviceInterface(), context.getDevice(),
                                                     m_subpassDescriptorSetLayouts,
                                                     VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT))
    , m_subpassDescriptorSets(createDescriptorSets(context.getDeviceInterface(), context.getDevice(), m_format,
                                                   m_subpassDescriptorPools, m_subpassDescriptorSetLayouts,
                                                   m_imageViews))
    , m_renderPipelineLayouts(createRenderPipelineLayouts(context.getDeviceInterface(), context.getDevice(),
                                                          m_renderPassInfo, m_subpassDescriptorSetLayouts))
    , m_renderPipelines(createRenderPipelines(context.getDeviceInterface(), context.getDevice(), m_renderPassInfo,
                                              *m_renderPass, m_renderPipelineLayouts, context.getBinaryCollection(),
                                              m_format, m_width, m_height))
    , m_commandPool(createCommandPool(context.getDeviceInterface(), context.getDevice(),
                                      VK_COMMAND_POOL_CREATE_TRANSIENT_BIT, context.getUniversalQueueFamilyIndex()))
{
}

vector<SharedPtrVkImage> SubpassDependencyTestInstance::createAndAllocateImages(
    const DeviceInterface &vk, VkDevice device, Allocator &allocator, vector<de::SharedPtr<Allocation>> &imageMemories,
    uint32_t universalQueueFamilyIndex, RenderPass renderPassInfo, VkFormat format, uint32_t width, uint32_t height)
{
    vector<SharedPtrVkImage> images;

    for (size_t imageNdx = 0; imageNdx < renderPassInfo.getAttachments().size(); imageNdx++)
    {
        const VkExtent3D imageExtent = {
            width,  // uint32_t    width
            height, // uint32_t    height
            1u      // uint32_t    depth
        };

        VkImageUsageFlags usage = ((isDepthStencilFormat(format) ? VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT :
                                                                   VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT) |
                                   VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_INPUT_ATTACHMENT_BIT);

        const VkImageCreateInfo imageCreateInfo = {
            VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, // VkStructureType            sType
            nullptr,                             // const void*                pNext
            0u,                                  // VkImageCreateFlags        flags
            VK_IMAGE_TYPE_2D,                    // VkImageType                imageType
            format,                              // VkFormat                    format
            imageExtent,                         // VkExtent3D                extent
            1u,                                  // uint32_t                    mipLevels
            1u,                                  // uint32_t                    arrayLayers
            VK_SAMPLE_COUNT_1_BIT,               // VkSampleCountFlagBits    samples
            VK_IMAGE_TILING_OPTIMAL,             // VkImageTiling            tiling
            usage,                               // VkImageUsageFlags        usage
            VK_SHARING_MODE_EXCLUSIVE,           // VkSharingMode            sharingMode
            1u,                                  // uint32_t                    queueFamilyIndexCount
            &universalQueueFamilyIndex,          // const uint32_t*            pQueueFamilyIndices
            VK_IMAGE_LAYOUT_UNDEFINED            // VkImageLayout            initialLayout
        };

        images.push_back(makeSharedPtr(vk::createImage(vk, device, &imageCreateInfo, nullptr)));
        imageMemories.push_back(
            (de::SharedPtr<Allocation>)allocator
                .allocate(getImageMemoryRequirements(vk, device, **images[imageNdx]), MemoryRequirement::Any)
                .release());
        VK_CHECK(vk.bindImageMemory(device, **images[imageNdx], imageMemories[imageNdx]->getMemory(),
                                    imageMemories[imageNdx]->getOffset()));
    }

    return images;
}

vector<SharedPtrVkPipelineLayout> SubpassDependencyTestInstance::createRenderPipelineLayouts(
    const DeviceInterface &vkd, VkDevice device, RenderPass renderPassInfo,
    vector<SharedPtrVkDescriptorLayout> descriptorSetLayouts)
{
    vector<SharedPtrVkPipelineLayout> pipelineLayouts;
    vector<VkDescriptorSetLayout> descriptorSetLayoutHandles;
    const size_t descriptorSetLayoutCount = descriptorSetLayouts.size();

    for (size_t descriptorSetLayoutNdx = 0; descriptorSetLayoutNdx < descriptorSetLayoutCount; descriptorSetLayoutNdx++)
        descriptorSetLayoutHandles.push_back(**descriptorSetLayouts.at(descriptorSetLayoutNdx));

    for (size_t subpassNdx = 0; subpassNdx < renderPassInfo.getSubpasses().size(); subpassNdx++)
    {
        const VkPipelineLayoutCreateInfo createInfo = {
            VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, // VkStructureType                sType
            nullptr,                                       // const void*                    pNext
            (vk::VkPipelineLayoutCreateFlags)0,            // VkPipelineLayoutCreateFlags    flags
            (uint32_t)descriptorSetLayoutCount,            // uint32_t                        setLayoutCount
            descriptorSetLayoutHandles.data(),             // const VkDescriptorSetLayout*    pSetLayouts
            0u,                                            // uint32_t                        pushConstantRangeCount
            nullptr                                        // const VkPushConstantRange*    pPushConstantRanges
        };

        pipelineLayouts.push_back(makeSharedPtr(createPipelineLayout(vkd, device, &createInfo)));
    }

    return pipelineLayouts;
}

vector<SharedPtrVkPipeline> SubpassDependencyTestInstance::createRenderPipelines(
    const DeviceInterface &vkd, VkDevice device, RenderPass renderPassInfo, VkRenderPass renderPass,
    vector<SharedPtrVkPipelineLayout> &pipelineLayouts, const BinaryCollection &binaryCollection, VkFormat format,
    uint32_t width, uint32_t height)
{
    vector<SharedPtrVkPipeline> pipelines;

    for (size_t subpassNdx = 0; subpassNdx < renderPassInfo.getSubpasses().size(); subpassNdx++)
    {
        const Unique<VkShaderModule> vertexShaderModule(
            createShaderModule(vkd, device, binaryCollection.get("subpass-vert-" + de::toString(subpassNdx)), 0u));
        const Unique<VkShaderModule> fragmentShaderModule(
            createShaderModule(vkd, device, binaryCollection.get("subpass-frag-" + de::toString(subpassNdx)), 0u));

        const VkVertexInputBindingDescription vertexBinding0 = {
            0u,                         // uint32_t binding;
            sizeof(Vec4),               // uint32_t strideInBytes;
            VK_VERTEX_INPUT_RATE_VERTEX // VkVertexInputStepRate stepRate;
        };

        VkVertexInputAttributeDescription attr0 = {
            0u,                            // uint32_t location;
            0u,                            // uint32_t binding;
            VK_FORMAT_R32G32B32A32_SFLOAT, // VkFormat format;
            0u                             // uint32_t offsetInBytes;
        };

        const VkPipelineVertexInputStateCreateInfo vertexInputState = {
            VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO, // VkStructureType                            sType
            nullptr,                                   // const void*                                pNext
            (VkPipelineVertexInputStateCreateFlags)0u, // VkPipelineVertexInputStateCreateFlags    flags
            1u,              // uint32_t                                    vertexBindingDescriptionCount
            &vertexBinding0, // const VkVertexInputBindingDescription*    pVertexBindingDescriptions
            1u,              // uint32_t                                    vertexAttributeDescriptionCount
            &attr0           // const VkVertexInputAttributeDescription*    pVertexAttributeDescriptions
        };

        const VkStencilOpState stencilOpState = {
            VK_STENCIL_OP_KEEP,   // stencilFailOp
            VK_STENCIL_OP_KEEP,   // stencilPassOp
            VK_STENCIL_OP_KEEP,   // stencilDepthFailOp
            VK_COMPARE_OP_ALWAYS, // stencilCompareOp
            0x0u,                 // stencilCompareMask
            0x0u,                 // stencilWriteMask
            0u                    // stencilReference
        };

        const VkPipelineDepthStencilStateCreateInfo depthStencilStateCreateInfo = {
            VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO, // VkStructureType                            sType
            nullptr,                     // const void*                                pNext
            0u,                          // VkPipelineDepthStencilStateCreateFlags    flags
            VK_TRUE,                     // VkBool32                                    depthTestEnable
            VK_TRUE,                     // VkBool32                                    depthWriteEnable
            VK_COMPARE_OP_LESS_OR_EQUAL, // VkCompareOp                                depthCompareOp
            VK_FALSE,                    // VkBool32                                    depthBoundsTestEnable
            VK_TRUE,                     // VkBool32                                    stencilTestEnable
            stencilOpState,              // VkStencilOpState                            front
            stencilOpState,              // VkStencilOpState                            back
            0.0f,                        // float                                    minDepthBounds
            1.0f,                        // float                                    maxDepthBounds
        };

        const std::vector<VkViewport> viewports(1, makeViewport(tcu::UVec2(width, height)));
        const std::vector<VkRect2D> scissors(1, makeRect2D(tcu::UVec2(width, height)));
        const VkPipelineLayout layout(**pipelineLayouts[subpassNdx]);
        const VkPipelineDepthStencilStateCreateInfo depthStencilCreateInfo(
            isDepthStencilFormat(format) ? depthStencilStateCreateInfo : VkPipelineDepthStencilStateCreateInfo());

        pipelines.push_back(makeSharedPtr(makeGraphicsPipeline(
            vkd,                 // const DeviceInterface&                            vk
            device,              // const VkDevice                                    device
            layout,              // const VkPipelineLayout                            pipelineLayout
            *vertexShaderModule, // const VkShaderModule                                vertexShaderModule
            VK_NULL_HANDLE,      // const VkShaderModule                                tessellationControlShaderModule
            VK_NULL_HANDLE,      // const VkShaderModule                                tessellationEvalShaderModule
            VK_NULL_HANDLE,      // const VkShaderModule                                geometryShaderModule
            *fragmentShaderModule, // const VkShaderModule                                fragmentShaderModule
            renderPass,            // const VkRenderPass                                renderPass
            viewports,             // const std::vector<VkViewport>&                    viewports
            scissors,              // const std::vector<VkRect2D>&                        scissors
            VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, // const VkPrimitiveTopology                        topology
            (uint32_t)subpassNdx,                // const uint32_t                                    subpass
            0u,                                  // const uint32_t                                    patchControlPoints
            &vertexInputState,       // const VkPipelineVertexInputStateCreateInfo*        vertexInputStateCreateInfo
            nullptr,                 // const VkPipelineRasterizationStateCreateInfo*    rasterizationStateCreateInfo
            nullptr,                 // const VkPipelineMultisampleStateCreateInfo*        multisampleStateCreateInfo
            &depthStencilCreateInfo, // const VkPipelineDepthStencilStateCreateInfo*        depthStencilStateCreateInfo
            nullptr)));              // const VkPipelineDynamicStateCreateInfo*            pDynamicState
    }

    return pipelines;
}

Move<VkFramebuffer> SubpassDependencyTestInstance::createFramebuffer(const DeviceInterface &vkd, VkDevice device,
                                                                     RenderPass renderPassInfo, VkRenderPass renderPass,
                                                                     vector<SharedPtrVkImageView> &dstImageViews,
                                                                     uint32_t width, uint32_t height)
{
    const size_t attachmentCount(renderPassInfo.getAttachments().size());
    vector<VkImageView> attachmentHandles;

    for (uint32_t attachmentNdx = 0; attachmentNdx < attachmentCount; attachmentNdx++)
        attachmentHandles.push_back(**dstImageViews.at(attachmentNdx));

    const VkFramebufferCreateInfo createInfo = {
        VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, // VkStructureType            sType
        nullptr,                                   // const void*                pNext
        0u,                                        // VkFramebufferCreateFlags    flags
        renderPass,                                // VkRenderPass                renderPass
        (uint32_t)attachmentCount,                 // uint32_t                    attachmentCount
        attachmentHandles.data(),                  // const VkImageView*        pAttachments
        width,                                     // uint32_t                    width
        height,                                    // uint32_t                    height
        1u                                         // uint32_t                    layers
    };

    return vk::createFramebuffer(vkd, device, &createInfo);
}

vector<SharedPtrVkDescriptorLayout> SubpassDependencyTestInstance::createDescriptorSetLayouts(
    const DeviceInterface &vkd, VkDevice device, RenderPass renderPassInfo)
{
    vector<SharedPtrVkDescriptorLayout> layouts;

    size_t attachmentCount = renderPassInfo.getAttachments().size();

    for (size_t layoutNdx = 0; layoutNdx < attachmentCount - 1; layoutNdx++)
    {
        const VkDescriptorSetLayoutBinding bindings = {
            0u,                                  // uint32_t                binding
            VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT, // VkDescriptorType        descriptorType
            1u,                                  // uint32_t                descriptorCount
            VK_SHADER_STAGE_FRAGMENT_BIT,        // VkShaderStageFlags    stageFlags
            nullptr                              // const VkSampler*        pImmutableSamplers
        };

        const VkDescriptorSetLayoutCreateInfo createInfo = {
            VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, // VkStructureType                        sType
            nullptr,                                             // const void*                            pNext
            0u,                                                  // VkDescriptorSetLayoutCreateFlags        flags
            1u,                                                  // uint32_t                                bindingCount
            &bindings                                            // const VkDescriptorSetLayoutBinding*    pBindings
        };

        layouts.push_back(makeSharedPtr(createDescriptorSetLayout(vkd, device, &createInfo)));
    }

    return layouts;
}

vector<SharedPtrVkDescriptorSet> SubpassDependencyTestInstance::createDescriptorSets(
    const DeviceInterface &vkd, VkDevice device, VkFormat format, vector<SharedPtrVkDescriptorPool> &pools,
    vector<SharedPtrVkDescriptorLayout> &layouts, vector<SharedPtrVkImageView> &imageViews)
{
    vector<SharedPtrVkDescriptorSet> descriptorSets;

    for (size_t setNdx = 0; setNdx < layouts.size(); setNdx++)
    {
        const VkDescriptorSetAllocateInfo allocateInfo = {
            VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, // VkStructureType                sType
            nullptr,                                        // const void*                    pNext
            **pools[setNdx],                                // VkDescriptorPool                descriptorPool
            1u,                                             // uint32_t                        descriptorSetCount
            &**layouts[setNdx]                              // const VkDescriptorSetLayout*    pSetLayouts
        };

        descriptorSets.push_back(makeSharedPtr(allocateDescriptorSet(vkd, device, &allocateInfo)));

        {
            VkImageLayout imageLayout = isDepthStencilFormat(format) ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL :
                                                                       VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

            const VkDescriptorImageInfo imageInfo = {
                VK_NULL_HANDLE,       // VkSampler        sampler
                **imageViews[setNdx], // VkImageView        imageView
                imageLayout           // VkImageLayout    imageLayout
            };

            const VkWriteDescriptorSet write = {
                VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, // VkStructureType                    sType
                nullptr,                                // const void*                        pNext
                **descriptorSets[setNdx],               // VkDescriptorSet                    dstSet
                0u,                                     // uint32_t                            dstBinding
                0u,                                     // uint32_t                            dstArrayElement
                1u,                                     // uint32_t                            descriptorCount
                VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT,    // VkDescriptorType                    descriptorType
                &imageInfo,                             // const VkDescriptorImageInfo*        pImageInfo
                nullptr,                                // const VkDescriptorBufferInfo*    pBufferInfo
                nullptr                                 // const VkBufferView*                pTexelBufferView
            };

            vkd.updateDescriptorSets(device, 1u, &write, 0u, nullptr);
        }
    }

    return descriptorSets;
}

tcu::TestStatus SubpassDependencyTestInstance::iterate(void)
{
    switch (m_groupParams->renderingType)
    {
    case RENDERING_TYPE_RENDERPASS_LEGACY:
        return iterateInternal<RenderpassSubpass1>();
    case RENDERING_TYPE_RENDERPASS2:
        return iterateInternal<RenderpassSubpass2>();
    default:
        TCU_THROW(InternalError, "Impossible");
    }
}

template <typename RenderpassSubpass>
tcu::TestStatus SubpassDependencyTestInstance::iterateInternal(void)
{
    de::Random rand(5);
    const DeviceInterface &vkd(m_context.getDeviceInterface());
    const Unique<VkCommandBuffer> commandBuffer(
        allocateCommandBuffer(vkd, m_context.getDevice(), *m_commandPool, VK_COMMAND_BUFFER_LEVEL_PRIMARY));
    const typename RenderpassSubpass::SubpassBeginInfo subpassBeginInfo(nullptr, VK_SUBPASS_CONTENTS_INLINE);
    const typename RenderpassSubpass::SubpassEndInfo subpassEndInfo(nullptr);
    const size_t attachmentCount(m_renderPassInfo.getAttachments().size());
    const size_t subpassCount(m_renderPassInfo.getSubpasses().size());
    vector<VkClearValue> clearValues;
    vector<Vec4> vertexData;

    beginCommandBuffer(vkd, *commandBuffer);

    // Transition depth/stencil aspects to the final layout directly
    if (isDepthStencilFormat(m_format))
    {
        // VUID-VkImageMemoryBarrier-image-03320
        const VkImageSubresourceRange imageSubresourceRange = {
            getImageAspectFlags(mapVkFormat(m_format)), // VkImageAspectFlags    aspectMask
            0u,                                         // uint32_t                baseMipLevel
            1u,                                         // uint32_t                levelCount
            0u,                                         // uint32_t                baseArrayLayer
            1u                                          // uint32_t                layerCount
        };

        VkImageMemoryBarrier barrier = {
            VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,          // VkStructureType            sType
            nullptr,                                         // const void*                pNext
            0u,                                              // VkAccessFlags            srcAccessMask
            VK_ACCESS_TRANSFER_READ_BIT,                     // VkAccessFlags            dstAccessMask
            VK_IMAGE_LAYOUT_UNDEFINED,                       // VkImageLayout            oldLayout
            VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL, // VkImageLayout            newLayout
            VK_QUEUE_FAMILY_IGNORED,                         // uint32_t                    srcQueueFamilyIndex
            VK_QUEUE_FAMILY_IGNORED,                         // uint32_t                    dstQueueFamilyIndex
            VK_NULL_HANDLE,                                  // VkImage                    image
            imageSubresourceRange                            // VkImageSubresourceRange    subresourceRange
        };

        for (uint32_t attachmentNdx = 0; attachmentNdx < attachmentCount; ++attachmentNdx)
        {
            barrier.image = **m_images[attachmentNdx];
            vkd.cmdPipelineBarrier(*commandBuffer, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                                   0u, 0u, nullptr, 0u, nullptr, 1u, &barrier);
        }
    }

    // Begin render pass
    {
        VkRect2D renderArea = {
            {0u, 0u},           // VkOffset2D    offset
            {m_width, m_height} // VkExtent2D    extent
        };

        for (size_t attachmentNdx = 0; attachmentNdx < attachmentCount; attachmentNdx++)
            clearValues.push_back(isDepthStencilFormat(m_format) ? makeClearValueDepthStencil(1.0f, 255u) :
                                                                   makeClearValueColor(Vec4(1.0f, 0.0f, 0.0f, 1.0f)));

        const VkRenderPassBeginInfo beginInfo = {
            VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, // VkStructureType        sType
            nullptr,                                  // const void*            pNext
            *m_renderPass,                            // VkRenderPass            renderPass
            *m_framebuffer,                           // VkFramebuffer        framebuffer
            renderArea,                               // VkRect2D                renderArea
            (uint32_t)attachmentCount,                // uint32_t                clearValueCount
            clearValues.data()                        // const VkClearValue*    pClearValues
        };

        RenderpassSubpass::cmdBeginRenderPass(vkd, *commandBuffer, &beginInfo, &subpassBeginInfo);
    }

    // Generate vertices for 128 triangles with pseudorandom positions and depths values
    for (int primitiveNdx = 0; primitiveNdx < 128; primitiveNdx++)
    {
        float primitiveDepth = rand.getFloat();

        for (int vertexNdx = 0; vertexNdx < 3; vertexNdx++)
        {
            float x = 2.0f * rand.getFloat() - 1.0f;
            float y = 2.0f * rand.getFloat() - 1.0f;

            vertexData.push_back(Vec4(x, y, primitiveDepth, 1.0f));
        }
    }

    const size_t singleVertexDataSize = sizeof(Vec4);
    const size_t vertexCount          = vertexData.size();
    const size_t vertexDataSize       = vertexCount * singleVertexDataSize;
    const uint32_t queueFamilyIndices = m_context.getUniversalQueueFamilyIndex();

    const VkBufferCreateInfo vertexBufferParams = {
        VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, // VkStructureType sType;
        nullptr,                              // const void* pNext;
        0u,                                   // VkBufferCreateFlags flags;
        (VkDeviceSize)vertexDataSize,         // VkDeviceSize size;
        VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,    // VkBufferUsageFlags usage;
        VK_SHARING_MODE_EXCLUSIVE,            // VkSharingMode sharingMode;
        1u,                                   // uint32_t queueFamilyCount;
        &queueFamilyIndices,                  // const uint32_t* pQueueFamilyIndices;
    };

    const Unique<VkBuffer> vertexBuffer(createBuffer(vkd, m_context.getDevice(), &vertexBufferParams));
    const de::UniquePtr<Allocation> vertexBufferMemory(m_context.getDefaultAllocator().allocate(
        getBufferMemoryRequirements(vkd, m_context.getDevice(), *vertexBuffer), MemoryRequirement::HostVisible));

    VK_CHECK(vkd.bindBufferMemory(m_context.getDevice(), *vertexBuffer, vertexBufferMemory->getMemory(),
                                  vertexBufferMemory->getOffset()));

    const VkDeviceSize bindingOffset = 0;
    vkd.cmdBindVertexBuffers(*commandBuffer, 0u, 1u, &vertexBuffer.get(), &bindingOffset);

    for (size_t subpassNdx = 0; subpassNdx < subpassCount; subpassNdx++)
    {
        if (subpassNdx > 0)
        {
            RenderpassSubpass::cmdNextSubpass(vkd, *commandBuffer, &subpassBeginInfo, &subpassEndInfo);
            vkd.cmdBindDescriptorSets(*commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS,
                                      **m_renderPipelineLayouts[subpassNdx], 0, 1,
                                      &**m_subpassDescriptorSets[subpassNdx - 1], 0, nullptr);
        }

        vkd.cmdBindPipeline(*commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, **m_renderPipelines[subpassNdx]);

        if (subpassNdx == 0)
        {
            // Upload vertex data
            {
                void *vertexBufPtr = vertexBufferMemory->getHostPtr();
                std::memcpy(vertexBufPtr, vertexData.data(), vertexDataSize);
                flushAlloc(vkd, m_context.getDevice(), *vertexBufferMemory);
            }

            vkd.cmdDraw(*commandBuffer, (uint32_t)vertexData.size(), 1u, 0u, 0u);
        }
        else
            vkd.cmdDraw(*commandBuffer, 6u, 1u, 0u, 0u);
    }

    RenderpassSubpass::cmdEndRenderPass(vkd, *commandBuffer, &subpassEndInfo);

    // Memory barrier between rendering and copy
    {
        const VkImageAspectFlags imageAspectFlags = isDepthStencilFormat(m_format) ?
                                                        VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT :
                                                        VK_IMAGE_ASPECT_COLOR_BIT;
        const VkAccessFlags srcAccessMask         = isDepthStencilFormat(m_format) ?
                                                        VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT :
                                                        VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
        const VkImageLayout oldLayout             = isDepthStencilFormat(m_format) ?
                                                        VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL :
                                                        VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        const VkPipelineStageFlags srcStageMask   = isDepthStencilFormat(m_format) ?
                                                        VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT :
                                                        VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;

        VkImageSubresourceRange imageSubresourceRange = {
            imageAspectFlags, // VkImageAspectFlags    aspectMask
            0u,               // uint32_t                baseMipLevel
            1u,               // uint32_t                levelCount
            0u,               // uint32_t                baseArrayLayer
            1u                // uint32_t                layerCount
        };

        const VkImageMemoryBarrier barrier = {
            VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, // VkStructureType            sType
            nullptr,                                // const void*                pNext
            srcAccessMask,                          // VkAccessFlags            srcAccessMask
            VK_ACCESS_TRANSFER_READ_BIT,            // VkAccessFlags            dstAccessMask
            oldLayout,                              // VkImageLayout            oldLayout
            VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,   // VkImageLayout            newLayout
            VK_QUEUE_FAMILY_IGNORED,                // uint32_t                    srcQueueFamilyIndex
            VK_QUEUE_FAMILY_IGNORED,                // uint32_t                    dstQueueFamilyIndex
            **m_images[attachmentCount - 1],        // VkImage                    image
            imageSubresourceRange                   // VkImageSubresourceRange    subresourceRange
        };

        vkd.cmdPipelineBarrier(*commandBuffer, srcStageMask, VK_PIPELINE_STAGE_TRANSFER_BIT, 0u, 0u, nullptr, 0u,
                               nullptr, 1u, &barrier);
    }

    // Copy image memory to buffer
    {
        if (isDepthStencilFormat(m_format))
        {
            // Copy depth
            const VkImageSubresourceLayers subresourceLayersDepth = {
                VK_IMAGE_ASPECT_DEPTH_BIT, // VkImageAspectFlags    aspectMask
                0u,                        // uint32_t                mipLevel
                0u,                        // uint32_t                baseArrayLayer
                1u                         // uint32_t                layerCount
            };

            const VkBufferImageCopy regionDepth = {
                0u,                     // VkDeviceSize                bufferOffset
                0u,                     // uint32_t                    bufferRowLength
                0u,                     // uint32_t                    bufferImageHeight
                subresourceLayersDepth, // VkImageSubresourceLayers    imageSubresource
                {0u, 0u, 0u},           // VkOffset3D                imageOffset
                {m_width, m_height, 1u} // VkExtent3D                imageExtent
            };

            vkd.cmdCopyImageToBuffer(*commandBuffer, **m_images[attachmentCount - 1],
                                     VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, *m_primaryBuffer, 1u, &regionDepth);

            // Copy stencil
            const VkImageSubresourceLayers subresourceLayersStencil = {
                VK_IMAGE_ASPECT_STENCIL_BIT, // VkImageAspectFlags    aspectMask
                0u,                          // uint32_t                mipLevel
                0u,                          // uint32_t                baseArrayLayer
                1u                           // uint32_t                layerCount
            };

            const VkBufferImageCopy regionStencil = {
                0u,                       // VkDeviceSize                bufferOffset
                0u,                       // uint32_t                    bufferRowLength
                0u,                       // uint32_t                    bufferImageHeight
                subresourceLayersStencil, // VkImageSubresourceLayers    imageSubresource
                {0u, 0u, 0u},             // VkOffset3D                imageOffset
                {m_width, m_height, 1u}   // VkExtent3D                imageExtent
            };

            vkd.cmdCopyImageToBuffer(*commandBuffer, **m_images[attachmentCount - 1],
                                     VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, *m_secondaryBuffer, 1u, &regionStencil);
        }
        else
        {
            // Copy color
            const VkImageSubresourceLayers imageSubresourceLayers = {
                VK_IMAGE_ASPECT_COLOR_BIT, // VkImageAspectFlags    aspectMask
                0u,                        // uint32_t                mipLevel
                0u,                        // uint32_t                baseArrayLayer
                1u                         // uint32_t                layerCount
            };

            const VkBufferImageCopy region = {
                0u,                     // VkDeviceSize                bufferOffset
                0u,                     // uint32_t                    bufferRowLength
                0u,                     // uint32_t                    bufferImageHeight
                imageSubresourceLayers, // VkImageSubresourceLayers    imageSubresource
                {0u, 0u, 0u},           // VkOffset3D                imageOffset
                {m_width, m_height, 1u} // VkExtent3D                imageExtent
            };

            vkd.cmdCopyImageToBuffer(*commandBuffer, **m_images[attachmentCount - 1],
                                     VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, *m_primaryBuffer, 1u, &region);
        }
    }

    // Memory barrier between copy and host access
    {
        const VkBufferMemoryBarrier barrier = {
            VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER, // VkStructureType    sType
            nullptr,                                 // const void*        pNext
            VK_ACCESS_TRANSFER_WRITE_BIT,            // VkAccessFlags    srcAccessMask
            VK_ACCESS_HOST_READ_BIT,                 // VkAccessFlags    dstAccessMask
            VK_QUEUE_FAMILY_IGNORED,                 // uint32_t            srcQueueFamilyIndex
            VK_QUEUE_FAMILY_IGNORED,                 // uint32_t            dstQueueFamilyIndex
            *m_primaryBuffer,                        // VkBuffer            buffer
            0u,                                      // VkDeviceSize        offset
            VK_WHOLE_SIZE                            // VkDeviceSize        size
        };

        vkd.cmdPipelineBarrier(*commandBuffer, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0u, 0u,
                               nullptr, 1u, &barrier, 0u, nullptr);

        if (isDepthStencilFormat(m_format))
        {
            const VkBufferMemoryBarrier stencilBarrier = {
                VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER, // VkStructureType    sType
                nullptr,                                 // const void*        pNext
                VK_ACCESS_TRANSFER_WRITE_BIT,            // VkAccessFlags    srcAccessMask
                VK_ACCESS_HOST_READ_BIT,                 // VkAccessFlags    dstAccessMask
                VK_QUEUE_FAMILY_IGNORED,                 // uint32_t            srcQueueFamilyIndex
                VK_QUEUE_FAMILY_IGNORED,                 // uint32_t            dstQueueFamilyIndex
                *m_secondaryBuffer,                      // VkBuffer            buffer
                0u,                                      // VkDeviceSize        offset
                VK_WHOLE_SIZE                            // VkDeviceSize        size
            };

            vkd.cmdPipelineBarrier(*commandBuffer, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0u, 0u,
                                   nullptr, 1u, &stencilBarrier, 0u, nullptr);
        }
    }

    endCommandBuffer(vkd, *commandBuffer);
    submitCommandsAndWait(vkd, m_context.getDevice(), m_context.getUniversalQueue(), *commandBuffer);
    invalidateMappedMemoryRange(vkd, m_context.getDevice(), m_primaryBufferMemory->getMemory(),
                                m_primaryBufferMemory->getOffset(), VK_WHOLE_SIZE);
    invalidateMappedMemoryRange(vkd, m_context.getDevice(), m_secondaryBufferMemory->getMemory(),
                                m_secondaryBufferMemory->getOffset(), VK_WHOLE_SIZE);

    // Verify result
    {
        const tcu::TextureFormat format(mapVkFormat(m_format));

        if (isDepthStencilFormat(m_format))
        {
            const void *const ptrDepth(m_primaryBufferMemory->getHostPtr());
            const void *const ptrStencil(m_secondaryBufferMemory->getHostPtr());
            tcu::TextureLevel reference(format, m_width, m_height);
            tcu::TextureLevel colorBuffer(mapVkFormat(VK_FORMAT_R8G8B8A8_UNORM), m_width, m_height);
            const tcu::ConstPixelBufferAccess resultDepthAccess(getDepthCopyFormat(m_format), m_width, m_height, 1,
                                                                ptrDepth);
            const tcu::ConstPixelBufferAccess resultStencilAccess(getStencilCopyFormat(m_format), m_width, m_height, 1,
                                                                  ptrStencil);
            const PixelBufferAccess referenceDepthAccess(
                tcu::getEffectiveDepthStencilAccess(reference.getAccess(), tcu::Sampler::MODE_DEPTH));
            const PixelBufferAccess referenceStencilAccess(
                tcu::getEffectiveDepthStencilAccess(reference.getAccess(), tcu::Sampler::MODE_STENCIL));

            tcu::clearDepth(referenceDepthAccess, 1.0f);
            tcu::clearStencil(referenceStencilAccess, 255);

            // Setup and run reference renderer
            {
                const DepthVertShader vertShader;
                const DepthFragShader fragShader;
                const rr::Renderer renderer;
                const rr::Program program(&vertShader, &fragShader);
                const rr::MultisamplePixelBufferAccess depthBuffer(
                    rr::MultisamplePixelBufferAccess::fromSinglesampleAccess(referenceDepthAccess));
                const rr::MultisamplePixelBufferAccess colorBufferAccess(
                    rr::MultisamplePixelBufferAccess::fromSinglesampleAccess(colorBuffer.getAccess()));
                const rr::RenderTarget renderTarget(rr::MultisamplePixelBufferAccess(colorBufferAccess), depthBuffer,
                                                    rr::MultisamplePixelBufferAccess());
                const rr::PrimitiveType primitiveType(rr::PRIMITIVETYPE_TRIANGLES);
                const rr::PrimitiveList primitiveList(rr::PrimitiveList(primitiveType, (uint32_t)vertexData.size(), 0));
                rr::RenderState renderState((rr::ViewportState(depthBuffer)),
                                            m_context.getDeviceProperties().limits.subPixelPrecisionBits);

                const rr::VertexAttrib vertices =
                    rr::VertexAttrib(rr::VERTEXATTRIBTYPE_FLOAT, 4, sizeof(tcu::Vec4), 0, &vertexData[0]);

                renderState.fragOps.depthTestEnabled = true;
                renderState.fragOps.depthFunc        = rr::TESTFUNC_LEQUAL;

                renderer.draw(rr::DrawCommand(renderState, renderTarget, program, 1u, &vertices, primitiveList));
            }

            for (size_t subpassNdx = 0; subpassNdx < subpassCount - 1; subpassNdx++)
            {
                for (int y = 0; y < reference.getHeight(); y++)
                    for (int x = 0; x < reference.getWidth(); x++)
                        reference.getAccess().setPixDepth(reference.getAccess().getPixDepth(x, y) - 0.02f, x, y);
            }

            // Threshold size of subpass count multiplied by the minimum representable difference is allowed for depth compare
            const float depthThreshold(
                (float)subpassCount *
                (1.0f /
                 ((UVec4(1u) << tcu::getTextureFormatMantissaBitDepth(resultDepthAccess.getFormat()).cast<uint32_t>()) -
                  1u)
                     .cast<float>()
                     .x()));

            if (!verifyDepth(m_context, reference.getAccess(), resultDepthAccess, depthThreshold))
                m_resultCollector.fail("Depth compare failed.");

            if (!verifyStencil(m_context, referenceStencilAccess, resultStencilAccess))
                m_resultCollector.fail("Stencil compare failed.");
        }
        else
            DE_FATAL("Not implemented");
    }

    return tcu::TestStatus(m_resultCollector.getResult(), m_resultCollector.getMessage());
}

struct SubpassSelfDependencyBackwardsTestConfig
{
    SubpassSelfDependencyBackwardsTestConfig(VkFormat format_, UVec2 imageSize_, RenderingType renderingType_)
        : format(format_)
        , imageSize(imageSize_)
        , renderingType(renderingType_)
    {
    }

    VkFormat format;
    UVec2 imageSize;
    RenderingType renderingType;
};

class SubpassSelfDependencyBackwardsTestInstance : public TestInstance
{
public:
    SubpassSelfDependencyBackwardsTestInstance(Context &context, SubpassSelfDependencyBackwardsTestConfig testConfig);

    ~SubpassSelfDependencyBackwardsTestInstance(void) = default;

    tcu::TestStatus iterate(void);

    template <typename RenderpassSubpass>
    tcu::TestStatus iterateInternal(void);

private:
    const RenderingType m_renderingType;

    const uint32_t m_width;
    const uint32_t m_height;
    const VkFormat m_format;
    tcu::ResultCollector m_resultCollector;
};

SubpassSelfDependencyBackwardsTestInstance::SubpassSelfDependencyBackwardsTestInstance(
    Context &context, SubpassSelfDependencyBackwardsTestConfig testConfig)
    : TestInstance(context)
    , m_renderingType(testConfig.renderingType)
    , m_width(testConfig.imageSize.x())
    , m_height(testConfig.imageSize.y())
    , m_format(testConfig.format)
{
}

tcu::TestStatus SubpassSelfDependencyBackwardsTestInstance::iterate(void)
{
    switch (m_renderingType)
    {
    case RENDERING_TYPE_RENDERPASS_LEGACY:
        return iterateInternal<RenderpassSubpass1>();
    case RENDERING_TYPE_RENDERPASS2:
        return iterateInternal<RenderpassSubpass2>();
    default:
        TCU_THROW(InternalError, "Impossible");
    }
}

template <typename RenderpassSubpass>
tcu::TestStatus SubpassSelfDependencyBackwardsTestInstance::iterateInternal(void)
{
    de::Random rand(5);
    const DeviceInterface &vkd(m_context.getDeviceInterface());
    const VkDevice device           = m_context.getDevice();
    const uint32_t queueFamilyIndex = m_context.getUniversalQueueFamilyIndex();
    const Unique<VkCommandPool> commandPool(
        createCommandPool(vkd, m_context.getDevice(), VK_COMMAND_POOL_CREATE_TRANSIENT_BIT, queueFamilyIndex));
    const Unique<VkCommandBuffer> commandBuffer(
        allocateCommandBuffer(vkd, m_context.getDevice(), *commandPool, VK_COMMAND_BUFFER_LEVEL_PRIMARY));
    const typename RenderpassSubpass::SubpassBeginInfo subpassBeginInfo(nullptr, VK_SUBPASS_CONTENTS_INLINE);
    const typename RenderpassSubpass::SubpassEndInfo subpassEndInfo(nullptr);
    vector<Vec4> vertexData;
    Move<VkImage> outputImage;
    de::MovePtr<Allocation> outputImageAllocation;
    Move<VkImageView> outputImageView;
    Move<VkPipelineLayout> pipelineLayout;
    Move<VkPipeline> renderPipeline;
    Move<VkFramebuffer> framebuffer;
    Move<VkRenderPass> renderPass;
    Move<VkBuffer> indirectBuffer;
    de::MovePtr<Allocation> indirectBufferMemory;
    Move<VkBuffer> resultBuffer;
    de::MovePtr<Allocation> resultBufferMemory;
    const VkDeviceSize indirectBufferSize = 4 * sizeof(uint32_t);
    Move<VkBuffer> vertexBuffer;
    de::MovePtr<Allocation> vertexBufferMemory;

    // Create output image.
    {
        const VkExtent3D imageExtent = {
            m_width,  // uint32_t    width
            m_height, // uint32_t    height
            1u        // uint32_t    depth
        };

        VkImageUsageFlags usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;

        const VkImageCreateInfo imageCreateInfo = {
            VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, // VkStructureType            sType
            nullptr,                             // const void*                pNext
            0u,                                  // VkImageCreateFlags        flags
            VK_IMAGE_TYPE_2D,                    // VkImageType                imageType
            m_format,                            // VkFormat                    format
            imageExtent,                         // VkExtent3D                extent
            1u,                                  // uint32_t                    mipLevels
            1u,                                  // uint32_t                    arrayLayers
            VK_SAMPLE_COUNT_1_BIT,               // VkSampleCountFlagBits    samples
            VK_IMAGE_TILING_OPTIMAL,             // VkImageTiling            tiling
            usage,                               // VkImageUsageFlags        usage
            VK_SHARING_MODE_EXCLUSIVE,           // VkSharingMode            sharingMode
            1u,                                  // uint32_t                    queueFamilyIndexCount
            &queueFamilyIndex,                   // const uint32_t*            pQueueFamilyIndices
            VK_IMAGE_LAYOUT_UNDEFINED            // VkImageLayout            initialLayout
        };

        outputImage           = createImage(vkd, device, &imageCreateInfo, nullptr);
        outputImageAllocation = m_context.getDefaultAllocator().allocate(
            getImageMemoryRequirements(vkd, device, *outputImage), MemoryRequirement::Any);
        VK_CHECK(vkd.bindImageMemory(device, *outputImage, outputImageAllocation->getMemory(),
                                     outputImageAllocation->getOffset()));
    }

    // Create indirect buffer and initialize.
    {
        const VkBufferUsageFlags bufferUsage(VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
        const VkBufferCreateInfo bufferCreateInfo = {
            VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, // VkStructureType        sType
            nullptr,                              // const void*            pNext
            0u,                                   // VkBufferCreateFlags    flags
            indirectBufferSize,                   // VkDeviceSize            size
            bufferUsage,                          // VkBufferUsageFlags    usage
            VK_SHARING_MODE_EXCLUSIVE,            // VkSharingMode        sharingMode
            0u,                                   // uint32_t                queueFamilyIndexCount
            nullptr                               // const uint32_t*        pQueueFamilyIndices
        };

        indirectBuffer       = createBuffer(vkd, device, &bufferCreateInfo);
        indirectBufferMemory = createBufferMemory(vkd, device, m_context.getDefaultAllocator(), *indirectBuffer);

        VkDrawIndirectCommand drawIndirectCommand = {
            64u, // uint32_t    vertexCount
            1u,  // uint32_t    instanceCount
            0u,  // uint32_t    firstVertex
            0u,  // uint32_t    firstInstance
        };

        std::memcpy(indirectBufferMemory->getHostPtr(), &drawIndirectCommand, sizeof(VkDrawIndirectCommand));
        flushAlloc(vkd, device, *indirectBufferMemory);
    }

    // Create result buffer.
    {
        resultBuffer       = createBuffer(vkd, device, m_format, m_width, m_height);
        resultBufferMemory = createBufferMemory(vkd, device, m_context.getDefaultAllocator(), *resultBuffer);
    }

    // Create descriptor set layout.
    Unique<VkDescriptorSetLayout> descriptorSetLayout(
        DescriptorSetLayoutBuilder()
            .addSingleBinding(VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, VK_SHADER_STAGE_GEOMETRY_BIT)
            .build(vkd, device));
    // Create descriptor pool.
    Unique<VkDescriptorPool> descriptorPool(
        DescriptorPoolBuilder()
            .addType(VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1u)
            .build(vkd, device, VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT, 1u));
    // Create descriptor set.
    Unique<VkDescriptorSet> descriptorSet(makeDescriptorSet(vkd, device, *descriptorPool, *descriptorSetLayout));

    // Update descriptor set information.
    {
        VkDescriptorBufferInfo descIndirectBuffer = makeDescriptorBufferInfo(*indirectBuffer, 0, indirectBufferSize);

        DescriptorSetUpdateBuilder()
            .writeSingle(*descriptorSet, DescriptorSetUpdateBuilder::Location::binding(0u),
                         VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, &descIndirectBuffer)
            .update(vkd, device);
    }

    // Create render pipeline layout.
    {
        const VkPipelineLayoutCreateInfo pipelineLayoutCreateInfo = {
            VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, // VkStructureType                sType
            nullptr,                                       // const void*                    pNext
            (vk::VkPipelineLayoutCreateFlags)0,            // VkPipelineLayoutCreateFlags    flags
            1u,                                            // uint32_t                        setLayoutCount
            &*descriptorSetLayout,                         // const VkDescriptorSetLayout*    pSetLayouts
            0u,                                            // uint32_t                        pushConstantRangeCount
            nullptr                                        // const VkPushConstantRange*    pPushConstantRanges
        };

        pipelineLayout = createPipelineLayout(vkd, device, &pipelineLayoutCreateInfo);
    }

    // Create render pass.
    {
        vector<Attachment> attachments;
        vector<AttachmentReference> colorAttachmentReferences;

        attachments.push_back(Attachment(m_format, VK_SAMPLE_COUNT_1_BIT, VK_ATTACHMENT_LOAD_OP_CLEAR,
                                         VK_ATTACHMENT_STORE_OP_STORE, VK_ATTACHMENT_LOAD_OP_DONT_CARE,
                                         VK_ATTACHMENT_STORE_OP_DONT_CARE, VK_IMAGE_LAYOUT_UNDEFINED,
                                         VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL));
        colorAttachmentReferences.push_back(AttachmentReference(0u, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL));

        const vector<Subpass> subpasses(1, Subpass(VK_PIPELINE_BIND_POINT_GRAPHICS, 0u, vector<AttachmentReference>(),
                                                   colorAttachmentReferences, vector<AttachmentReference>(),
                                                   AttachmentReference(VK_ATTACHMENT_UNUSED, VK_IMAGE_LAYOUT_GENERAL),
                                                   vector<uint32_t>()));
        vector<SubpassDependency> deps;

        deps.push_back(SubpassDependency(0u,                                    // uint32_t                srcPass
                                         0u,                                    // uint32_t                dstPass
                                         VK_PIPELINE_STAGE_GEOMETRY_SHADER_BIT, // VkPipelineStageFlags    srcStageMask
                                         VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT,   // VkPipelineStageFlags    dstStageMask
                                         VK_ACCESS_SHADER_WRITE_BIT,            // VkAccessFlags        srcAccessMask
                                         VK_ACCESS_INDIRECT_COMMAND_READ_BIT,   // VkAccessFlags        dstAccessMask
                                         0));                                   // VkDependencyFlags    flags

        renderPass = createRenderPass(vkd, device, RenderPass(attachments, subpasses, deps), m_renderingType);
    }

    // Create render pipeline.
    {
        const Unique<VkShaderModule> vertexShaderModule(
            createShaderModule(vkd, device, m_context.getBinaryCollection().get("vert"), 0u));
        const Unique<VkShaderModule> geometryShaderModule(
            createShaderModule(vkd, device, m_context.getBinaryCollection().get("geom"), 0u));
        const Unique<VkShaderModule> fragmentShaderModule(
            createShaderModule(vkd, device, m_context.getBinaryCollection().get("frag"), 0u));

        const VkVertexInputBindingDescription vertexBinding0 = {
            0u,                         // uint32_t binding;
            sizeof(Vec4),               // uint32_t strideInBytes;
            VK_VERTEX_INPUT_RATE_VERTEX // VkVertexInputStepRate stepRate;
        };

        VkVertexInputAttributeDescription attr0 = {
            0u,                            // uint32_t location;
            0u,                            // uint32_t binding;
            VK_FORMAT_R32G32B32A32_SFLOAT, // VkFormat format;
            0u                             // uint32_t offsetInBytes;
        };

        const VkPipelineVertexInputStateCreateInfo vertexInputState = {
            VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO, // VkStructureType                            sType
            nullptr,                                   // const void*                                pNext
            (VkPipelineVertexInputStateCreateFlags)0u, // VkPipelineVertexInputStateCreateFlags    flags
            1u,              // uint32_t                                    vertexBindingDescriptionCount
            &vertexBinding0, // const VkVertexInputBindingDescription*    pVertexBindingDescriptions
            1u,              // uint32_t                                    vertexAttributeDescriptionCount
            &attr0           // const VkVertexInputAttributeDescription*    pVertexAttributeDescriptions
        };

        const std::vector<VkViewport> viewports(1, makeViewport(tcu::UVec2(m_width, m_height)));
        const std::vector<VkRect2D> scissors(1, makeRect2D(tcu::UVec2(m_width, m_height)));

        renderPipeline = makeGraphicsPipeline(
            vkd,                   // const DeviceInterface&                        vk
            device,                // const VkDevice                                device
            *pipelineLayout,       // const VkPipelineLayout                        pipelineLayout
            *vertexShaderModule,   // const VkShaderModule                            vertexShaderModule
            VK_NULL_HANDLE,        // const VkShaderModule                            tessellationControlShaderModule
            VK_NULL_HANDLE,        // const VkShaderModule                            tessellationEvalShaderModule
            *geometryShaderModule, // const VkShaderModule                            geometryShaderModule
            *fragmentShaderModule, // const VkShaderModule                            fragmentShaderModule
            *renderPass,           // const VkRenderPass                            renderPass
            viewports,             // const std::vector<VkViewport>&                viewports
            scissors,              // const std::vector<VkRect2D>&                    scissors
            VK_PRIMITIVE_TOPOLOGY_POINT_LIST, // const VkPrimitiveTopology                    topology
            0u,                               // const uint32_t                                subpass
            0u,                               // const uint32_t                                patchControlPoints
            &vertexInputState); // const VkPipelineVertexInputStateCreateInfo*    vertexInputStateCreateInfo
    }

    // Create framebuffer.
    {
        const VkImageViewCreateInfo imageViewCreateInfo = {
            VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, // VkStructureType            sType
            nullptr,                                  // const void*                pNext
            0u,                                       // VkImageViewCreateFlags    flags
            *outputImage,                             // VkImage                    image
            VK_IMAGE_VIEW_TYPE_2D,                    // VkImageViewType            viewType
            m_format,                                 // VkFormat                    format
            makeComponentMappingRGBA(),               // VkComponentMapping        components
            {                                         // VkImageSubresourceRange    subresourceRange
             VK_IMAGE_ASPECT_COLOR_BIT, 0u, 1u, 0u, 1u}};
        outputImageView = createImageView(vkd, device, &imageViewCreateInfo);

        const VkFramebufferCreateInfo framebufferCreateInfo = {
            VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, // VkStructureType            sType
            nullptr,                                   // const void*                pNext
            0u,                                        // VkFramebufferCreateFlags    flags
            *renderPass,                               // VkRenderPass                renderPass
            1u,                                        // uint32_t                    attachmentCount
            &*outputImageView,                         // const VkImageView*        pAttachments
            m_width,                                   // uint32_t                    width
            m_height,                                  // uint32_t                    height
            1u                                         // uint32_t                    layers
        };

        framebuffer = vk::createFramebuffer(vkd, device, &framebufferCreateInfo);
    }

    // Generate random point locations (pixel centered to make reference comparison easier).
    for (int primitiveNdx = 0; primitiveNdx < 128; primitiveNdx++)
    {
        vertexData.push_back(Vec4((float)((rand.getUint32() % m_width) * 2) / (float)m_width - 1.0f,
                                  (float)((rand.getUint32() % m_height) * 2) / (float)m_height - 1.0f, 1.0f, 1.0f));
    }

    // Upload vertex data.
    {
        const size_t vertexDataSize = vertexData.size() * sizeof(Vec4);

        const VkBufferCreateInfo vertexBufferParams = {
            VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, // VkStructureType sType;
            nullptr,                              // const void* pNext;
            0u,                                   // VkBufferCreateFlags flags;
            (VkDeviceSize)vertexDataSize,         // VkDeviceSize size;
            VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,    // VkBufferUsageFlags usage;
            VK_SHARING_MODE_EXCLUSIVE,            // VkSharingMode sharingMode;
            1u,                                   // uint32_t queueFamilyCount;
            &queueFamilyIndex,                    // const uint32_t* pQueueFamilyIndices;
        };

        vertexBuffer       = createBuffer(vkd, m_context.getDevice(), &vertexBufferParams);
        vertexBufferMemory = createBufferMemory(vkd, device, m_context.getDefaultAllocator(), *vertexBuffer);

        std::memcpy(vertexBufferMemory->getHostPtr(), vertexData.data(), vertexDataSize);
        flushAlloc(vkd, device, *vertexBufferMemory);
    }

    beginCommandBuffer(vkd, *commandBuffer);
    vkd.cmdBindPipeline(*commandBuffer, vk::VK_PIPELINE_BIND_POINT_GRAPHICS, *renderPipeline);
    vkd.cmdBindDescriptorSets(*commandBuffer, vk::VK_PIPELINE_BIND_POINT_GRAPHICS, *pipelineLayout, 0u, 1u,
                              &*descriptorSet, 0u, nullptr);

    // Begin render pass.
    {
        VkRect2D renderArea = {
            {0u, 0u},           // VkOffset2D    offset
            {m_width, m_height} // VkExtent2D    extent
        };

        VkClearValue clearValue = makeClearValueColor(Vec4(0.0f, 1.0f, 0.0f, 1.0f));

        const VkRenderPassBeginInfo beginInfo = {
            VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, // VkStructureType        sType
            nullptr,                                  // const void*            pNext
            *renderPass,                              // VkRenderPass            renderPass
            *framebuffer,                             // VkFramebuffer        framebuffer
            renderArea,                               // VkRect2D                renderArea
            1u,                                       // uint32_t                clearValueCount
            &clearValue                               // const VkClearValue*    pClearValues
        };

        RenderpassSubpass::cmdBeginRenderPass(vkd, *commandBuffer, &beginInfo, &subpassBeginInfo);
    }

    const VkDeviceSize bindingOffset = 0;
    vkd.cmdBindVertexBuffers(*commandBuffer, 0u, 1u, &vertexBuffer.get(), &bindingOffset);

    vkd.cmdBindPipeline(*commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, *renderPipeline);

    // The first indirect draw: Draw the first 64 items.
    vkd.cmdDrawIndirect(*commandBuffer, *indirectBuffer, 0u, 1u, 0u);

    // Barrier for indirect buffer.
    {
        const VkMemoryBarrier barrier = {
            VK_STRUCTURE_TYPE_MEMORY_BARRIER,   // VkStructureType    sType
            nullptr,                            // const void*        pNext
            VK_ACCESS_SHADER_WRITE_BIT,         // VkAccessFlags    srcAccessMask
            VK_ACCESS_INDIRECT_COMMAND_READ_BIT // VkAccessFlags    dstAccessMask
        };

        vkd.cmdPipelineBarrier(*commandBuffer, VK_PIPELINE_STAGE_GEOMETRY_SHADER_BIT,
                               VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT, 0u, 1u, &barrier, 0u, nullptr, 0u, nullptr);
    }

    // The second indirect draw: Draw the last 64 items.
    vkd.cmdDrawIndirect(*commandBuffer, *indirectBuffer, 0u, 1u, 0u);

    RenderpassSubpass::cmdEndRenderPass(vkd, *commandBuffer, &subpassEndInfo);

    // Copy results to a buffer.
    copyImageToBuffer(vkd, *commandBuffer, *outputImage, *resultBuffer, tcu::IVec2(m_width, m_height));

    endCommandBuffer(vkd, *commandBuffer);
    submitCommandsAndWait(vkd, m_context.getDevice(), m_context.getUniversalQueue(), *commandBuffer);
    invalidateMappedMemoryRange(vkd, m_context.getDevice(), resultBufferMemory->getMemory(),
                                resultBufferMemory->getOffset(), VK_WHOLE_SIZE);

    // Verify result.
    {
        const tcu::TextureFormat format(mapVkFormat(m_format));

        const void *const ptrResult(resultBufferMemory->getHostPtr());
        tcu::TextureLevel reference(format, m_width, m_height);
        const tcu::ConstPixelBufferAccess resultAccess(format, m_width, m_height, 1, ptrResult);
        const PixelBufferAccess referenceAccess(reference.getAccess());

        // Setup and run reference renderer.
        {
            vector<Vec4> triangles;
            const float offset = 0.03f;

            // Convert points into triangles to have quads similar to what GPU is producing from geometry shader.
            for (size_t vtxIdx = 0; vtxIdx < vertexData.size(); vtxIdx++)
            {
                triangles.push_back(vertexData[vtxIdx] + tcu::Vec4(-offset, offset, 0.0f, 0.0f));
                triangles.push_back(vertexData[vtxIdx] + tcu::Vec4(-offset, -offset, 0.0f, 0.0f));
                triangles.push_back(vertexData[vtxIdx] + tcu::Vec4(offset, offset, 0.0f, 0.0f));

                triangles.push_back(vertexData[vtxIdx] + tcu::Vec4(-offset, -offset, 0.0f, 0.0f));
                triangles.push_back(vertexData[vtxIdx] + tcu::Vec4(offset, offset, 0.0f, 0.0f));
                triangles.push_back(vertexData[vtxIdx] + tcu::Vec4(offset, -offset, 0.0f, 0.0f));
            }

            const SelfDependencyBackwardsVertShader vertShader;
            const SelfDependencyBackwardsFragShader fragShader;
            const rr::Renderer renderer;
            const rr::Program program(&vertShader, &fragShader);
            const rr::MultisamplePixelBufferAccess msAccess(
                rr::MultisamplePixelBufferAccess::fromSinglesampleAccess(referenceAccess));
            const rr::RenderTarget renderTarget(msAccess);
            const rr::PrimitiveType primitiveType(rr::PRIMITIVETYPE_TRIANGLES);
            const rr::PrimitiveList primitiveList(rr::PrimitiveList(primitiveType, (uint32_t)triangles.size(), 0));
            const rr::ViewportState viewportState(msAccess);
            const rr::RenderState renderState(viewportState,
                                              m_context.getDeviceProperties().limits.subPixelPrecisionBits);
            const rr::VertexAttrib vertices =
                rr::VertexAttrib(rr::VERTEXATTRIBTYPE_FLOAT, 4, sizeof(tcu::Vec4), 0, &triangles[0]);

            tcu::clear(referenceAccess, tcu::UVec4(0, 255, 0, 255));
            renderer.draw(rr::DrawCommand(renderState, renderTarget, program, 1u, &vertices, primitiveList));
        }

        if (!tcu::floatThresholdCompare(m_context.getTestContext().getLog(), // log
                                        "Color buffer",                      // imageSetName
                                        "",                                  // imageSetDesc
                                        referenceAccess,                     // reference
                                        resultAccess,                        // result
                                        Vec4(0.01f),                         // threshold
                                        tcu::COMPARE_LOG_RESULT))            // logMode
        {
            m_resultCollector.fail("Image compare failed.");
        }
    }

    return tcu::TestStatus(m_resultCollector.getResult(), m_resultCollector.getMessage());
}

struct SeparateChannelsTestConfig
{
    SeparateChannelsTestConfig(VkFormat format_, SharedGroupParams groupParams_)
        : format(format_)
        , groupParams(groupParams_)
    {
    }

    VkFormat format;
    SharedGroupParams groupParams;
};

class SeparateChannelsTestInstance : public TestInstance
{
public:
    SeparateChannelsTestInstance(Context &context, SeparateChannelsTestConfig testConfig);

    ~SeparateChannelsTestInstance(void) = default;

    tcu::TestStatus iterate(void);

protected:
    void setup(void);
#ifndef CTS_USES_VULKANSC
    void startDynamicRendering(VkCommandBuffer cmdBuffer, VkRenderingFlagsKHR renderingFlags = 0u);
#endif // CTS_USES_VULKANSC
    void draw(VkCommandBuffer cmdBuffer);
    void postRenderCommands(VkCommandBuffer cmdBuffer);
    tcu::TestStatus verifyResults(void);

    template <typename RenderpassSubpass>
    void iterateInternal(void);
    void iterateInternalDynamicRendering(void);

private:
    SharedGroupParams m_groupParams;
    const uint32_t m_width;
    const uint32_t m_height;
    const VkFormat m_format;
    const uint32_t m_stencilRefValue;
    const uint32_t m_tileSize;
    const tcu::Vec4 m_colorInitValues[2];
    const float m_depthInitValues[2];
    const uint32_t m_stencilInitValues[2];

    Move<VkImage> m_colorImage;
    de::MovePtr<Allocation> m_colorImageAllocation;
    Move<VkImage> m_dsImage;
    de::MovePtr<Allocation> m_dsImageAllocation;
    Move<VkImageView> m_imageView;
    Move<VkImageView> m_dsImageView;
    PipelineLayoutWrapper m_pipelineLayout;
    GraphicsPipelineWrapper m_renderPipeline;
    Move<VkFramebuffer> m_framebuffer;
    Move<VkRenderPass> m_renderPass;
    Move<VkBuffer> m_resultBuffer0;
    de::MovePtr<Allocation> m_resultBuffer0Memory;
    Move<VkBuffer> m_resultBuffer1;
    de::MovePtr<Allocation> m_resultBuffer1Memory;
    Move<VkBuffer> m_vertexBuffer;
    de::MovePtr<Allocation> m_vertexBufferMemory;
    Move<VkDescriptorSetLayout> m_descriptorSetLayout;
    Move<VkDescriptorPool> m_descriptorPool;
    Move<VkDescriptorSet> m_descriptorSet;
};

SeparateChannelsTestInstance::SeparateChannelsTestInstance(Context &context, SeparateChannelsTestConfig testConfig)
    : TestInstance(context)
    , m_groupParams(testConfig.groupParams)
    , m_width(256u)
    , m_height(256u)
    , m_format(testConfig.format)
    , m_stencilRefValue(200u)
    , m_tileSize(32u)
    , m_colorInitValues{tcu::Vec4(0.2f, 0.4f, 0.1f, 1.0f), tcu::Vec4(0.5f, 0.4f, 0.7f, 1.0f)}
    , m_depthInitValues{0.3f, 0.7f}
    , m_stencilInitValues{2u, 100u}
    , m_renderPipeline(context.getInstanceInterface(), context.getDeviceInterface(), context.getPhysicalDevice(),
                       context.getDevice(), context.getDeviceExtensions(), m_groupParams->pipelineConstructionType)
{
}

tcu::TestStatus SeparateChannelsTestInstance::iterate(void)
{
    setup();

    switch (m_groupParams->renderingType)
    {
    case RENDERING_TYPE_RENDERPASS_LEGACY:
        iterateInternal<RenderpassSubpass1>();
        break;
    case RENDERING_TYPE_RENDERPASS2:
        iterateInternal<RenderpassSubpass2>();
        break;
    case RENDERING_TYPE_DYNAMIC_RENDERING:
        iterateInternalDynamicRendering();
        break;
    default:
        TCU_THROW(InternalError, "Impossible");
    }

    return verifyResults();
}

void SeparateChannelsTestInstance::setup(void)
{
    const DeviceInterface &vkd      = m_context.getDeviceInterface();
    const VkDevice device           = m_context.getDevice();
    const VkQueue queue             = m_context.getUniversalQueue();
    const uint32_t queueFamilyIndex = m_context.getUniversalQueueFamilyIndex();
    const bool isDSFormat           = isDepthStencilFormat(m_format);
    const VkFormat colorFormat      = isDSFormat ? VK_FORMAT_R8G8B8A8_UNORM : m_format;
    const VkExtent3D imageExtent{
        m_width,  // uint32_t    width
        m_height, // uint32_t    height
        1u        // uint32_t    depth
    };

    // When testing color formats the same attachment is used as input and output.
    // VUID-vkCmdBeginRendering-pRenderingInfo-09592
    VkImageLayout colorImageLayout = isDSFormat ? VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL :
                                                  (m_groupParams->renderingType == RENDERING_TYPE_DYNAMIC_RENDERING ?
#ifndef CTS_USES_VULKANSC
                                                       VK_IMAGE_LAYOUT_RENDERING_LOCAL_READ :
#else
                                                       VK_IMAGE_LAYOUT_GENERAL :
#endif
                                                       VK_IMAGE_LAYOUT_GENERAL);

    // Create image used for both input and output in case of color test, and as a color output in depth/stencil test.
    {
        VkImageUsageFlags usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_INPUT_ATTACHMENT_BIT |
                                  VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;

        const VkImageCreateInfo imageCreateInfo = {
            VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, // VkStructureType            sType
            nullptr,                             // const void*                pNext
            0u,                                  // VkImageCreateFlags        flags
            VK_IMAGE_TYPE_2D,                    // VkImageType                imageType
            colorFormat,                         // VkFormat                    format
            imageExtent,                         // VkExtent3D                extent
            1u,                                  // uint32_t                    mipLevels
            1u,                                  // uint32_t                    arrayLayers
            VK_SAMPLE_COUNT_1_BIT,               // VkSampleCountFlagBits    samples
            VK_IMAGE_TILING_OPTIMAL,             // VkImageTiling            tiling
            usage,                               // VkImageUsageFlags        usage
            VK_SHARING_MODE_EXCLUSIVE,           // VkSharingMode            sharingMode
            1u,                                  // uint32_t                    queueFamilyIndexCount
            &queueFamilyIndex,                   // const uint32_t*            pQueueFamilyIndices
            VK_IMAGE_LAYOUT_UNDEFINED            // VkImageLayout            initialLayout
        };

        checkImageSupport(m_context.getInstanceInterface(), m_context.getPhysicalDevice(), imageCreateInfo);

        m_colorImage           = createImage(vkd, device, &imageCreateInfo, nullptr);
        m_colorImageAllocation = m_context.getDefaultAllocator().allocate(
            getImageMemoryRequirements(vkd, device, *m_colorImage), MemoryRequirement::Any);
        VK_CHECK(vkd.bindImageMemory(device, *m_colorImage, m_colorImageAllocation->getMemory(),
                                     m_colorImageAllocation->getOffset()));
    }

    // Create depth/stencil image
    if (isDSFormat)
    {
        VkImageUsageFlags usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
                                  VK_IMAGE_USAGE_TRANSFER_DST_BIT;

        const VkImageCreateInfo imageCreateInfo = {
            VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, // VkStructureType            sType
            nullptr,                             // const void*                pNext
            0u,                                  // VkImageCreateFlags        flags
            VK_IMAGE_TYPE_2D,                    // VkImageType                imageType
            m_format,                            // VkFormat                    format
            imageExtent,                         // VkExtent3D                extent
            1u,                                  // uint32_t                    mipLevels
            1u,                                  // uint32_t                    arrayLayers
            VK_SAMPLE_COUNT_1_BIT,               // VkSampleCountFlagBits    samples
            VK_IMAGE_TILING_OPTIMAL,             // VkImageTiling            tiling
            usage,                               // VkImageUsageFlags        usage
            VK_SHARING_MODE_EXCLUSIVE,           // VkSharingMode            sharingMode
            1u,                                  // uint32_t                    queueFamilyIndexCount
            &queueFamilyIndex,                   // const uint32_t*            pQueueFamilyIndices
            VK_IMAGE_LAYOUT_UNDEFINED            // VkImageLayout            initialLayout
        };

        checkImageSupport(m_context.getInstanceInterface(), m_context.getPhysicalDevice(), imageCreateInfo);

        m_dsImage           = createImage(vkd, device, &imageCreateInfo, nullptr);
        m_dsImageAllocation = m_context.getDefaultAllocator().allocate(
            getImageMemoryRequirements(vkd, device, *m_dsImage), MemoryRequirement::Any);
        VK_CHECK(vkd.bindImageMemory(device, *m_dsImage, m_dsImageAllocation->getMemory(),
                                     m_dsImageAllocation->getOffset()));

        // Initialize depth / stencil image
        initDepthStencilImageChessboardPattern(
            vkd, device, queue, queueFamilyIndex, m_context.getDefaultAllocator(), *m_dsImage, m_format,
            m_depthInitValues[0], m_depthInitValues[1], m_stencilInitValues[0], m_stencilInitValues[1], m_width,
            m_height, m_tileSize, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
            VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);
    }

    // Initialize color image
    initColorImageChessboardPattern(vkd, device, queue, queueFamilyIndex, m_context.getDefaultAllocator(),
                                    *m_colorImage, colorFormat, m_colorInitValues[0], m_colorInitValues[1], m_width,
                                    m_height, m_tileSize, VK_IMAGE_LAYOUT_UNDEFINED, colorImageLayout,
                                    VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);

    // Create color image views
    {
        const VkImageViewCreateInfo imageViewCreateInfo = {
            VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, // VkStructureType            sType
            nullptr,                                  // const void*                pNext
            0u,                                       // VkImageViewCreateFlags    flags
            *m_colorImage,                            // VkImage                    image
            VK_IMAGE_VIEW_TYPE_2D,                    // VkImageViewType            viewType
            colorFormat,                              // VkFormat                    format
            makeComponentMappingRGBA(),               // VkComponentMapping        components
            {                                         // VkImageSubresourceRange    subresourceRange
             VK_IMAGE_ASPECT_COLOR_BIT, 0u, 1u, 0u, 1u}};

        m_imageView = createImageView(vkd, device, &imageViewCreateInfo);
    }

    // Create depth/stencil image view
    if (isDSFormat)
    {
        const VkImageViewCreateInfo imageViewCreateInfo = {
            VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, // VkStructureType            sType
            nullptr,                                  // const void*                pNext
            0u,                                       // VkImageViewCreateFlags    flags
            *m_dsImage,                               // VkImage                    image
            VK_IMAGE_VIEW_TYPE_2D,                    // VkImageViewType            viewType
            m_format,                                 // VkFormat                    format
            makeComponentMappingRGBA(),               // VkComponentMapping        components
            {                                         // VkImageSubresourceRange    subresourceRange
             VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT, 0u, 1u, 0u, 1u}};

        m_dsImageView = createImageView(vkd, device, &imageViewCreateInfo);
    }

    // Create result buffers.
    {
        m_resultBuffer0       = createBuffer(vkd, device, m_format, m_width, m_height);
        m_resultBuffer0Memory = createBufferMemory(vkd, device, m_context.getDefaultAllocator(), *m_resultBuffer0);
        m_resultBuffer1       = createBuffer(vkd, device, m_format, m_width, m_height);
        m_resultBuffer1Memory = createBufferMemory(vkd, device, m_context.getDefaultAllocator(), *m_resultBuffer1);
    }

    // Create descriptor set layout.
    m_descriptorSetLayout = DescriptorSetLayoutBuilder()
                                .addSingleBinding(VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT, VK_SHADER_STAGE_FRAGMENT_BIT)
                                .build(vkd, device);
    // Create descriptor pool.
    m_descriptorPool = DescriptorPoolBuilder()
                           .addType(VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT, 1u)
                           .build(vkd, device, VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT, 1u);
    // Create descriptor set.
    m_descriptorSet = makeDescriptorSet(vkd, device, *m_descriptorPool, *m_descriptorSetLayout);

    // Update descriptor set information.
    if (!isDSFormat)
    {
        // VUID-vkCmdDraw-imageLayout-00344
        const VkImageLayout inputAttachmentLayout = (m_groupParams->renderingType == RENDERING_TYPE_DYNAMIC_RENDERING) ?
#ifndef CTS_USES_VULKANSC
                                                        VK_IMAGE_LAYOUT_RENDERING_LOCAL_READ :
#else
                                                        VK_IMAGE_LAYOUT_GENERAL :
#endif
                                                        VK_IMAGE_LAYOUT_GENERAL;
        VkDescriptorImageInfo descInputAttachment =
            makeDescriptorImageInfo(VK_NULL_HANDLE, *m_imageView, inputAttachmentLayout);

        DescriptorSetUpdateBuilder()
            .writeSingle(*m_descriptorSet, DescriptorSetUpdateBuilder::Location::binding(0u),
                         VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT, &descInputAttachment)
            .update(vkd, device);
    }

    // Create render pipeline layout.
    m_pipelineLayout =
        PipelineLayoutWrapper(m_groupParams->pipelineConstructionType, vkd, device, *m_descriptorSetLayout);

    if (m_groupParams->renderingType != RENDERING_TYPE_DYNAMIC_RENDERING)
    {
        // Create render pass.
        vector<Attachment> attachments;
        vector<AttachmentReference> colorAttachmentReferences;
        vector<AttachmentReference> inputAttachmentReferences;
        AttachmentReference dsAttachmentReference(1u, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
                                                  VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT);

        const VkImageAspectFlags inputAttachmentAspectMask(
            (m_groupParams->renderingType == RENDERING_TYPE_RENDERPASS2) ?
                static_cast<VkImageAspectFlags>(VK_IMAGE_ASPECT_COLOR_BIT) :
                static_cast<VkImageAspectFlags>(0));

        attachments.push_back(Attachment(colorFormat, VK_SAMPLE_COUNT_1_BIT, VK_ATTACHMENT_LOAD_OP_LOAD,
                                         VK_ATTACHMENT_STORE_OP_STORE, VK_ATTACHMENT_LOAD_OP_DONT_CARE,
                                         VK_ATTACHMENT_STORE_OP_DONT_CARE, colorImageLayout, colorImageLayout));
        colorAttachmentReferences.push_back(AttachmentReference(0u, colorImageLayout));

        if (isDSFormat)
        {
            attachments.push_back(Attachment(
                m_format, VK_SAMPLE_COUNT_1_BIT, VK_ATTACHMENT_LOAD_OP_LOAD, VK_ATTACHMENT_STORE_OP_STORE,
                VK_ATTACHMENT_LOAD_OP_DONT_CARE, VK_ATTACHMENT_STORE_OP_STORE,
                VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL));
        }
        else
        {
            inputAttachmentReferences.push_back(
                AttachmentReference(0u, VK_IMAGE_LAYOUT_GENERAL, inputAttachmentAspectMask));
        }

        const vector<Subpass> subpasses(
            1, Subpass(VK_PIPELINE_BIND_POINT_GRAPHICS, 0u, inputAttachmentReferences, colorAttachmentReferences,
                       vector<AttachmentReference>(),
                       isDSFormat ? dsAttachmentReference :
                                    AttachmentReference(VK_ATTACHMENT_UNUSED, VK_IMAGE_LAYOUT_GENERAL),
                       vector<uint32_t>()));
        vector<SubpassDependency> subpassDependency;
        if (!isDSFormat)
        {
            /* Self supass-dependency */
            subpassDependency.push_back(
                SubpassDependency(0u, 0u, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                                  VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                                  VK_ACCESS_INPUT_ATTACHMENT_READ_BIT, VK_DEPENDENCY_BY_REGION_BIT));
        }
        m_renderPass = createRenderPass(vkd, device, RenderPass(attachments, subpasses, subpassDependency),
                                        m_groupParams->renderingType);

        // Create framebuffer.
        const VkImageView dsAttachments[]{*m_imageView, *m_dsImageView};

        const VkFramebufferCreateInfo framebufferCreateInfo{
            VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO,  // VkStructureType            sType
            nullptr,                                    // const void*                pNext
            0u,                                         // VkFramebufferCreateFlags    flags
            *m_renderPass,                              // VkRenderPass                renderPass
            isDSFormat ? 2u : 1u,                       // uint32_t                    attachmentCount
            isDSFormat ? dsAttachments : &*m_imageView, // const VkImageView*        pAttachments
            m_width,                                    // uint32_t                    width
            m_height,                                   // uint32_t                    height
            1u                                          // uint32_t                    layers
        };

        m_framebuffer = vk::createFramebuffer(vkd, device, &framebufferCreateInfo);
    }

    // Create render pipeline.
    {
        const ShaderWrapper vertexShaderModule(vkd, device, m_context.getBinaryCollection().get("vert"), 0u);
        const ShaderWrapper fragmentShaderModule(vkd, device, m_context.getBinaryCollection().get("frag"), 0u);

        const VkVertexInputBindingDescription vertexBinding0{
            0u,                         // uint32_t                    binding
            sizeof(Vec4),               // uint32_t                    strideInBytes
            VK_VERTEX_INPUT_RATE_VERTEX // VkVertexInputStepRate    stepRate
        };

        const VkVertexInputAttributeDescription attr0{
            0u,                            // uint32_t    location
            0u,                            // uint32_t    binding
            VK_FORMAT_R32G32B32A32_SFLOAT, // VkFormat    format
            0u                             // uint32_t    offsetInBytes
        };

        const VkPipelineVertexInputStateCreateInfo vertexInputState{
            VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO, // VkStructureType                            sType
            nullptr,                                   // const void*                                pNext
            (VkPipelineVertexInputStateCreateFlags)0u, // VkPipelineVertexInputStateCreateFlags    flags
            1u,              // uint32_t                                    vertexBindingDescriptionCount
            &vertexBinding0, // const VkVertexInputBindingDescription*    pVertexBindingDescriptions
            1u,              // uint32_t                                    vertexAttributeDescriptionCount
            &attr0           // const VkVertexInputAttributeDescription*    pVertexAttributeDescriptions
        };

        // Use write mask to enable only B and A channels to prevent self dependency (reads are done for channels R and G).
        const VkPipelineColorBlendAttachmentState colorBlendAttachmentState{
            VK_FALSE,                                           // VkBool32                    blendEnable
            VK_BLEND_FACTOR_ZERO,                               // VkBlendFactor            srcColorBlendFactor
            VK_BLEND_FACTOR_ZERO,                               // VkBlendFactor            dstColorBlendFactor
            VK_BLEND_OP_ADD,                                    // VkBlendOp                colorBlendOp
            VK_BLEND_FACTOR_ZERO,                               // VkBlendFactor            srcAlphaBlendFactor
            VK_BLEND_FACTOR_ZERO,                               // VkBlendFactor            dstAlphaBlendFactor
            VK_BLEND_OP_ADD,                                    // VkBlendOp                alphaBlendOp
            VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT // VkColorComponentFlags    colorWriteMask
        };

        const VkPipelineColorBlendStateCreateInfo colorBlendState{
            VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO, // VkStructureType                                sType
            nullptr,                    // const void*                                    pNext
            0u,                         // VkPipelineColorBlendStateCreateFlags            flags
            VK_FALSE,                   // VkBool32                                        logicOpEnable
            VK_LOGIC_OP_CLEAR,          // VkLogicOp                                    logicOp
            1u,                         // uint32_t                                        attachmentCount
            &colorBlendAttachmentState, // const VkPipelineColorBlendAttachmentState*    pAttachments
            {0.0f, 0.0f, 0.0f, 0.0f}    // float                                        blendConstants[4]
        };

        const VkStencilOpState stencilOpState{
            VK_STENCIL_OP_REPLACE, // VkStencilOp    failOp
            VK_STENCIL_OP_REPLACE, // VkStencilOp    passOp
            VK_STENCIL_OP_ZERO,    // VkStencilOp    depthFailOp
            VK_COMPARE_OP_ALWAYS,  // VkCompareOp    compareOp
            0xff,                  // uint32_t        compareMask
            0xff,                  // uint32_t        writeMask
            m_stencilRefValue      // uint32_t        reference
        };

        const VkPipelineDepthStencilStateCreateInfo depthStencilState{
            VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO, // VkStructureType                            sType
            nullptr,            // const void*                                pNext
            0u,                 // VkPipelineDepthStencilStateCreateFlags    flags
            VK_TRUE,            // VkBool32                                    depthTestEnable
            VK_FALSE,           // VkBool32                                    depthWriteEnable
            VK_COMPARE_OP_LESS, // VkCompareOp                                depthCompareOp
            VK_FALSE,           // VkBool32                                    depthBoundsTestEnable
            VK_TRUE,            // VkBool32                                    stencilTestEnable
            stencilOpState,     // VkStencilOpState                            front
            stencilOpState,     // VkStencilOpState                            back
            0.0f,               // float                                    minDepthBounds
            1.0f                // float                                    maxDepthBounds
        };

        PipelineRenderingCreateInfoWrapper renderingCreateInfoWrapper;
        RenderingInputAttachmentIndexInfoWrapper renderingInputAttachmentIndexInfoWrapper;
        const std::vector<VkViewport> viewports{makeViewport(m_width, m_height)};
        const std::vector<VkRect2D> scissors{makeRect2D(m_width, m_height)};

#ifndef CTS_USES_VULKANSC
        const uint32_t inputAttachmentIndex   = 0;
        const uint32_t dsInputAttachmentIndex = VK_ATTACHMENT_UNUSED;
        VkRenderingInputAttachmentIndexInfoKHR renderingInputAttachmentIndexInfo{
            VK_STRUCTURE_TYPE_RENDERING_INPUT_ATTACHMENT_INDEX_INFO_KHR,
            nullptr,
            1u,
            &inputAttachmentIndex,
            (isDSFormat ? &dsInputAttachmentIndex : nullptr),
            (isDSFormat ? &dsInputAttachmentIndex : nullptr)};
        VkPipelineRenderingCreateInfo renderingCreateInfo{VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO_KHR,
                                                          nullptr,
                                                          0u,
                                                          1u,
                                                          &colorFormat,
                                                          (isDSFormat ? m_format : VK_FORMAT_UNDEFINED),
                                                          (isDSFormat ? m_format : VK_FORMAT_UNDEFINED)};
        if (*m_renderPass == VK_NULL_HANDLE)
        {
            renderingCreateInfoWrapper.ptr = &renderingCreateInfo;
            if (!isDSFormat)
                renderingInputAttachmentIndexInfoWrapper.ptr = &renderingInputAttachmentIndexInfo;
        }
#endif
        if (isDSFormat)
            m_renderPipeline.setDefaultColorBlendState();
        else
            m_renderPipeline.setDefaultDepthStencilState();

        m_renderPipeline.setDefaultMultisampleState()
            .setDefaultRasterizationState()
            .setDefaultTopology(VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP)
            .setupVertexInputState(&vertexInputState)
            .setupPreRasterizationShaderState(viewports, scissors, m_pipelineLayout, *m_renderPass, 0u,
                                              vertexShaderModule, 0u, ShaderWrapper(), ShaderWrapper(), ShaderWrapper(),
                                              nullptr, nullptr, renderingCreateInfoWrapper, VK_NULL_HANDLE)
            .setupFragmentShaderState(m_pipelineLayout, *m_renderPass, 0u, fragmentShaderModule,
                                      (isDSFormat ? &depthStencilState : nullptr), 0, 0, VK_NULL_HANDLE, {},
                                      renderingInputAttachmentIndexInfoWrapper)
            .setupFragmentOutputState(*m_renderPass, 0u, (isDSFormat ? nullptr : &colorBlendState))
            .setMonolithicPipelineLayout(m_pipelineLayout)
            .buildPipeline();
    }

    // Generate quad vertices
    vector<Vec4> vertexData{tcu::Vec4(-1.0f, -1.0f, 0.5f, 1.0f), tcu::Vec4(-1.0f, 1.0f, 0.5f, 1.0f),
                            tcu::Vec4(1.0f, -1.0f, 0.5f, 1.0f), tcu::Vec4(1.0f, 1.0f, 0.5f, 1.0f)};

    // Upload vertex data.
    {
        const size_t vertexDataSize = vertexData.size() * sizeof(Vec4);

        const VkBufferCreateInfo vertexBufferParams{
            VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, //    VkStructureType        sType
            nullptr,                              //    const void*            pNext
            0u,                                   //    VkBufferCreateFlags    flags
            (VkDeviceSize)vertexDataSize,         //    VkDeviceSize        size
            VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,    //    VkBufferUsageFlags    usage
            VK_SHARING_MODE_EXCLUSIVE,            //    VkSharingMode        sharingMode
            1u,                                   //    uint32_t            queueFamilyCount
            &queueFamilyIndex,                    //    const uint32_t*        pQueueFamilyIndices
        };

        m_vertexBuffer       = createBuffer(vkd, m_context.getDevice(), &vertexBufferParams);
        m_vertexBufferMemory = createBufferMemory(vkd, device, m_context.getDefaultAllocator(), *m_vertexBuffer);

        std::memcpy(m_vertexBufferMemory->getHostPtr(), vertexData.data(), vertexDataSize);
        flushAlloc(vkd, device, *m_vertexBufferMemory);
    }
}

#ifndef CTS_USES_VULKANSC
void SeparateChannelsTestInstance::startDynamicRendering(VkCommandBuffer cmdBuffer, VkRenderingFlagsKHR renderingFlags)
{
    const DeviceInterface &vkd(m_context.getDeviceInterface());
    const bool isDSFormat         = isDepthStencilFormat(m_format);
    const VkClearValue clearValue = makeClearValueColor(Vec4(0.0f));
    const VkRect2D renderArea     = makeRect2D(m_width, m_height);

    if (isDSFormat)
    {
        beginRendering(vkd, cmdBuffer, *m_imageView, *m_dsImageView, true, renderArea, clearValue, clearValue,
                       VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
                       VK_ATTACHMENT_LOAD_OP_LOAD, renderingFlags);
    }
    else
    {
        beginRendering(vkd, cmdBuffer, *m_imageView, renderArea, clearValue, VK_IMAGE_LAYOUT_RENDERING_LOCAL_READ_KHR,
                       VK_ATTACHMENT_LOAD_OP_LOAD, renderingFlags);
    }
}
#endif

void SeparateChannelsTestInstance::draw(VkCommandBuffer cmdBuffer)
{
    const DeviceInterface &vkd(m_context.getDeviceInterface());
    const bool isDSFormat            = isDepthStencilFormat(m_format);
    const VkDeviceSize bindingOffset = 0;

    vkd.cmdBindPipeline(cmdBuffer, vk::VK_PIPELINE_BIND_POINT_GRAPHICS, m_renderPipeline.getPipeline());
    vkd.cmdBindVertexBuffers(cmdBuffer, 0u, 1u, &m_vertexBuffer.get(), &bindingOffset);
    if (!isDSFormat)
    {
        vkd.cmdBindDescriptorSets(cmdBuffer, vk::VK_PIPELINE_BIND_POINT_GRAPHICS, *m_pipelineLayout, 0u, 1u,
                                  &*m_descriptorSet, 0u, nullptr);

        const VkMemoryBarrier memoryBarrier =
            makeMemoryBarrier(VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_INPUT_ATTACHMENT_READ_BIT);
        vkd.cmdPipelineBarrier(cmdBuffer, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                               VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_DEPENDENCY_BY_REGION_BIT, 1u, &memoryBarrier,
                               0u, nullptr, 0u, nullptr);
    }
    vkd.cmdDraw(cmdBuffer, 4u, 1u, 0u, 0u);
}

void SeparateChannelsTestInstance::postRenderCommands(VkCommandBuffer cmdBuffer)
{
    const DeviceInterface &vkd(m_context.getDeviceInterface());
    const bool isDSFormat = isDepthStencilFormat(m_format);

    if (isDSFormat)
        copyDepthStencilImageToBuffers(vkd, cmdBuffer, *m_dsImage, *m_resultBuffer0, *m_resultBuffer1,
                                       tcu::IVec2(m_width, m_height), VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
                                       VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL);
    else
    {
        // VUID-vkCmdCopyImageToBuffer-srcImageLayout-00189
        const VkImageLayout colorImageLayout = (m_groupParams->renderingType == RENDERING_TYPE_DYNAMIC_RENDERING) ?
#ifndef CTS_USES_VULKANSC
                                                   VK_IMAGE_LAYOUT_RENDERING_LOCAL_READ :
#else
                                                   VK_IMAGE_LAYOUT_GENERAL :
#endif
                                                   VK_IMAGE_LAYOUT_GENERAL;
        copyImageToBuffer(vkd, cmdBuffer, *m_colorImage, *m_resultBuffer0, tcu::IVec2(m_width, m_height),
                          VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, colorImageLayout);
    }
}

tcu::TestStatus SeparateChannelsTestInstance::verifyResults(void)
{
    const tcu::TextureFormat format(mapVkFormat(m_format));
    tcu::TextureLevel reference(format, m_width, m_height);
    tcu::ResultCollector resultCollector;

    if (isDepthStencilFormat(m_format))
    {
        const void *const ptrDepth(m_resultBuffer0Memory->getHostPtr());
        const void *const ptrStencil(m_resultBuffer1Memory->getHostPtr());
        const tcu::ConstPixelBufferAccess resultDepthAccess(getDepthCopyFormat(m_format), m_width, m_height, 1,
                                                            ptrDepth);
        const tcu::ConstPixelBufferAccess resultStencilAccess(getStencilCopyFormat(m_format), m_width, m_height, 1,
                                                              ptrStencil);
        const PixelBufferAccess referenceDepthAccess(
            tcu::getEffectiveDepthStencilAccess(reference.getAccess(), tcu::Sampler::MODE_DEPTH));
        const PixelBufferAccess referenceStencilAccess(
            tcu::getEffectiveDepthStencilAccess(reference.getAccess(), tcu::Sampler::MODE_STENCIL));
        const float depthThreshold(
            1.0f /
            ((UVec4(1u) << tcu::getTextureFormatMantissaBitDepth(resultDepthAccess.getFormat()).cast<uint32_t>()) - 1u)
                .cast<float>()
                .x());

        for (uint32_t x = 0; x < m_width; x++)
            for (uint32_t y = 0; y < m_height; y++)
            {
                float depthValue =
                    ((x / m_tileSize) % 2 != (y / m_tileSize) % 2) ? m_depthInitValues[0] : m_depthInitValues[1];
                referenceDepthAccess.setPixDepth(depthValue, x, y, 0);
                referenceStencilAccess.setPixel(tcu::IVec4(0.5f < depthValue ? m_stencilRefValue : 0), x, y, 0);
            }

        if (!verifyDepth(m_context, reference.getAccess(), resultDepthAccess, depthThreshold))
            resultCollector.fail("Depth compare failed.");

        if (!verifyStencil(m_context, referenceStencilAccess, resultStencilAccess))
            resultCollector.fail("Stencil compare failed.");
    }
    else
    {
        const void *const ptrResult(m_resultBuffer0Memory->getHostPtr());
        const tcu::ConstPixelBufferAccess resultAccess(format, m_width, m_height, 1, ptrResult);
        const PixelBufferAccess referenceAccess(reference.getAccess());

        for (uint32_t x = 0; x < m_width; x++)
            for (uint32_t y = 0; y < m_height; y++)
            {
                const tcu::Vec4 initValue =
                    ((x / m_tileSize) % 2 != (y / m_tileSize) % 2) ? m_colorInitValues[0] : m_colorInitValues[1];
                const tcu::Vec4 refValue = tcu::Vec4(initValue.x(), initValue.y(), initValue.x() + initValue.y(), 1.0f);

                referenceAccess.setPixel(refValue, x, y, 0);
            }

        if (!tcu::floatThresholdCompare(m_context.getTestContext().getLog(), // log
                                        "Image comparison result",           // imageSetName
                                        "",                                  // imageSetDesc
                                        referenceAccess,                     // reference
                                        resultAccess,                        // result
                                        Vec4(0.01f),                         // threshold
                                        tcu::COMPARE_LOG_RESULT))            // logMode
        {
            resultCollector.fail("Image comparison failed.");
        }
    }

    return tcu::TestStatus(resultCollector.getResult(), resultCollector.getMessage());
}

template <typename RenderpassSubpass>
void SeparateChannelsTestInstance::iterateInternal(void)
{
    const DeviceInterface &vkd(m_context.getDeviceInterface());
    const VkDevice device           = m_context.getDevice();
    const uint32_t queueFamilyIndex = m_context.getUniversalQueueFamilyIndex();
    const Unique<VkCommandPool> commandPool(
        createCommandPool(vkd, device, VK_COMMAND_POOL_CREATE_TRANSIENT_BIT, queueFamilyIndex));
    const Unique<VkCommandBuffer> commandBuffer(
        allocateCommandBuffer(vkd, device, *commandPool, VK_COMMAND_BUFFER_LEVEL_PRIMARY));
    const typename RenderpassSubpass::SubpassBeginInfo subpassBeginInfo(nullptr, VK_SUBPASS_CONTENTS_INLINE);
    const typename RenderpassSubpass::SubpassEndInfo subpassEndInfo(nullptr);

    beginCommandBuffer(vkd, *commandBuffer);

    // Begin render pass.
    {
        VkRect2D renderArea                   = makeRect2D(m_width, m_height);
        const VkRenderPassBeginInfo beginInfo = {
            VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, // VkStructureType        sType
            nullptr,                                  // const void*            pNext
            *m_renderPass,                            // VkRenderPass            renderPass
            *m_framebuffer,                           // VkFramebuffer        framebuffer
            renderArea,                               // VkRect2D                renderArea
            0u,                                       // uint32_t                clearValueCount
            nullptr                                   // const VkClearValue*    pClearValues
        };

        RenderpassSubpass::cmdBeginRenderPass(vkd, *commandBuffer, &beginInfo, &subpassBeginInfo);
    }

    draw(*commandBuffer);
    RenderpassSubpass::cmdEndRenderPass(vkd, *commandBuffer, &subpassEndInfo);

    // Copy results to a buffer.
    postRenderCommands(*commandBuffer);

    endCommandBuffer(vkd, *commandBuffer);
    submitCommandsAndWait(vkd, device, m_context.getUniversalQueue(), *commandBuffer);
    invalidateMappedMemoryRange(vkd, device, m_resultBuffer0Memory->getMemory(), m_resultBuffer0Memory->getOffset(),
                                VK_WHOLE_SIZE);
    invalidateMappedMemoryRange(vkd, device, m_resultBuffer1Memory->getMemory(), m_resultBuffer1Memory->getOffset(),
                                VK_WHOLE_SIZE);
}

void SeparateChannelsTestInstance::iterateInternalDynamicRendering(void)
{
#ifndef CTS_USES_VULKANSC
    const DeviceInterface &vkd(m_context.getDeviceInterface());
    const VkDevice device           = m_context.getDevice();
    const uint32_t queueFamilyIndex = m_context.getUniversalQueueFamilyIndex();
    const Unique<VkCommandPool> commandPool(
        createCommandPool(vkd, device, VK_COMMAND_POOL_CREATE_TRANSIENT_BIT, queueFamilyIndex));
    const Unique<VkCommandBuffer> cmdBuffer(
        allocateCommandBuffer(vkd, device, *commandPool, VK_COMMAND_BUFFER_LEVEL_PRIMARY));
    Move<VkCommandBuffer> secCmdBuffer;
    const bool isDSFormat      = isDepthStencilFormat(m_format);
    const VkFormat colorFormat = isDSFormat ? VK_FORMAT_R8G8B8A8_UNORM : m_format;
    const VkFormat dsFormat    = isDSFormat ? m_format : VK_FORMAT_UNDEFINED;

    if (m_groupParams->useSecondaryCmdBuffer)
    {
        secCmdBuffer = allocateCommandBuffer(vkd, device, *commandPool, VK_COMMAND_BUFFER_LEVEL_SECONDARY);

        // record secondary command buffer
        {
            if (m_groupParams->secondaryCmdBufferCompletelyContainsDynamicRenderpass)
            {
                beginSecondaryCmdBuffer(vkd, *secCmdBuffer, colorFormat, dsFormat, true);
                startDynamicRendering(*secCmdBuffer);
            }
            else
                beginSecondaryCmdBuffer(vkd, *secCmdBuffer, colorFormat, dsFormat, false);

            draw(*secCmdBuffer);

            if (m_groupParams->secondaryCmdBufferCompletelyContainsDynamicRenderpass)
                vkd.cmdEndRendering(*secCmdBuffer);

            endCommandBuffer(vkd, *secCmdBuffer);
        }

        // record primary command buffer
        beginCommandBuffer(vkd, *cmdBuffer);

        if (!m_groupParams->secondaryCmdBufferCompletelyContainsDynamicRenderpass)
            startDynamicRendering(*cmdBuffer, VK_RENDERING_CONTENTS_SECONDARY_COMMAND_BUFFERS_BIT);
        vkd.cmdExecuteCommands(*cmdBuffer, 1u, &*secCmdBuffer);
        if (!m_groupParams->secondaryCmdBufferCompletelyContainsDynamicRenderpass)
            vkd.cmdEndRendering(*cmdBuffer);

        postRenderCommands(*cmdBuffer);
        endCommandBuffer(vkd, *cmdBuffer);
    }
    else
    {
        beginCommandBuffer(vkd, *cmdBuffer);

        startDynamicRendering(*cmdBuffer);
        draw(*cmdBuffer);
        endRendering(vkd, *cmdBuffer);

        // Copy results to a buffer.
        postRenderCommands(*cmdBuffer);

        endCommandBuffer(vkd, *cmdBuffer);
    }

    submitCommandsAndWait(vkd, device, m_context.getUniversalQueue(), *cmdBuffer);
    invalidateMappedMemoryRange(vkd, device, m_resultBuffer0Memory->getMemory(), m_resultBuffer0Memory->getOffset(),
                                VK_WHOLE_SIZE);
    invalidateMappedMemoryRange(vkd, device, m_resultBuffer1Memory->getMemory(), m_resultBuffer1Memory->getOffset(),
                                VK_WHOLE_SIZE);
#endif
}

struct SingleAttachmentTestConfig
{
    SingleAttachmentTestConfig(VkFormat format_, SharedGroupParams groupParams_)
        : format(format_)
        , groupParams(groupParams_)
    {
    }

    SingleAttachmentTestConfig(const SingleAttachmentTestConfig &config)
        : format(config.format)
        , groupParams(config.groupParams)
    {
    }

    VkFormat format;
    SharedGroupParams groupParams;
};

class SingleAttachmentTestInstance : public TestInstance
{
public:
    SingleAttachmentTestInstance(Context &context, SingleAttachmentTestConfig testConfig);

    ~SingleAttachmentTestInstance(void) = default;

    tcu::TestStatus iterate(void);

protected:
    void setup(void);
    tcu::TestStatus verifyResults(void);

    template <typename RenderpassSubpass>
    void iterateInternal(void);
    void iterateInternalDynamicRendering(void);

#ifndef CTS_USES_VULKANSC
    void preRenderCommands(VkCommandBuffer cmdBuffer);
#endif // CTS_USES_VULKANSC

    void drawThatUsesInputAttachment(VkCommandBuffer cmdBuffer);
    void inbetweenDrawsRenderBarriers(VkCommandBuffer cmdBuffer);
    void drawThatSamplesPreviousResult(VkCommandBuffer cmdBuffer);
    void postRenderCommands(VkCommandBuffer cmdBuffer);

private:
    SharedGroupParams m_groupParams;

    const uint32_t m_width;
    const uint32_t m_height;
    const VkFormat m_format;

    Move<VkImage> m_colorImage;
    Move<VkImage> m_resultImage;
    de::MovePtr<Allocation> m_colorImageAllocation;
    de::MovePtr<Allocation> m_resultImageAllocation;
    Move<VkImageView> m_imageViewInput;
    Move<VkImageView> m_imageViewResult;
    PipelineLayoutWrapper m_pipelineLayoutInput;
    PipelineLayoutWrapper m_pipelineLayoutImageSampler;
    GraphicsPipelineWrapper m_pipelineSolidColor;
    GraphicsPipelineWrapper m_pipelineInputAtt;
    GraphicsPipelineWrapper m_pipelineImageSampler;
    Move<VkFramebuffer> m_framebuffer1;
    Move<VkFramebuffer> m_framebuffer0;
    Move<VkRenderPass> m_renderPass0;
    Move<VkRenderPass> m_renderPass1;
    Move<VkBuffer> m_resultBuffer;
    de::MovePtr<Allocation> m_resultBufferMemory;
    Move<VkBuffer> m_vertexBuffer;
    de::MovePtr<Allocation> m_vertexBufferMemory;
    Move<VkSampler> m_sampler;
    Move<VkDescriptorSetLayout> m_descriptorSetLayoutInput;
    Move<VkDescriptorSetLayout> m_descriptorSetLayoutImageSampler;
    Move<VkDescriptorPool> m_descriptorPool;
    Move<VkDescriptorSet> m_descriptorSetInput;
    Move<VkDescriptorSet> m_descriptorSetImageSampler;
};

SingleAttachmentTestInstance::SingleAttachmentTestInstance(Context &context, SingleAttachmentTestConfig testConfig)
    : TestInstance(context)
    , m_groupParams(testConfig.groupParams)
    , m_width(256u)
    , m_height(256u)
    , m_format(testConfig.format)
    , m_pipelineSolidColor(context.getInstanceInterface(), context.getDeviceInterface(), context.getPhysicalDevice(),
                           context.getDevice(), context.getDeviceExtensions(), m_groupParams->pipelineConstructionType)
    , m_pipelineInputAtt(context.getInstanceInterface(), context.getDeviceInterface(), context.getPhysicalDevice(),
                         context.getDevice(), context.getDeviceExtensions(), m_groupParams->pipelineConstructionType)
    , m_pipelineImageSampler(context.getInstanceInterface(), context.getDeviceInterface(), context.getPhysicalDevice(),
                             context.getDevice(), context.getDeviceExtensions(),
                             m_groupParams->pipelineConstructionType)
{
}

tcu::TestStatus SingleAttachmentTestInstance::iterate(void)
{
    setup();

    switch (m_groupParams->renderingType)
    {
    case RENDERING_TYPE_RENDERPASS_LEGACY:
        iterateInternal<RenderpassSubpass1>();
        break;
    case RENDERING_TYPE_RENDERPASS2:
        iterateInternal<RenderpassSubpass2>();
        break;
    case RENDERING_TYPE_DYNAMIC_RENDERING:
        iterateInternalDynamicRendering();
        break;
    default:
        TCU_THROW(InternalError, "Impossible");
    }

    return verifyResults();
}

void SingleAttachmentTestInstance::setup(void)
{
    const DeviceInterface &vkd(m_context.getDeviceInterface());
    const VkDevice device              = m_context.getDevice();
    const VkQueue queue                = m_context.getUniversalQueue();
    const uint32_t queueFamilyIndex    = m_context.getUniversalQueueFamilyIndex();
    const tcu::Vec4 colorInitValues[2] = {tcu::Vec4(0.2f, 0.4f, 0.1f, 1.0f), tcu::Vec4(0.5f, 0.4f, 0.7f, 1.0f)};
    const VkExtent3D imageExtent       = {m_width, m_height, 1u};

    // Create image used for both input and output.
    {
        VkImageUsageFlags usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_INPUT_ATTACHMENT_BIT |
                                  VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT |
                                  VK_IMAGE_USAGE_SAMPLED_BIT;

        const VkImageCreateInfo imageCreateInfo{
            VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, // VkStructureType            sType
            nullptr,                             // const void*                pNext
            0u,                                  // VkImageCreateFlags        flags
            VK_IMAGE_TYPE_2D,                    // VkImageType                imageType
            m_format,                            // VkFormat                    format
            imageExtent,                         // VkExtent3D                extent
            1u,                                  // uint32_t                    mipLevels
            1u,                                  // uint32_t                    arrayLayers
            VK_SAMPLE_COUNT_1_BIT,               // VkSampleCountFlagBits    samples
            VK_IMAGE_TILING_OPTIMAL,             // VkImageTiling            tiling
            usage,                               // VkImageUsageFlags        usage
            VK_SHARING_MODE_EXCLUSIVE,           // VkSharingMode            sharingMode
            1u,                                  // uint32_t                    queueFamilyIndexCount
            &queueFamilyIndex,                   // const uint32_t*            pQueueFamilyIndices
            VK_IMAGE_LAYOUT_UNDEFINED            // VkImageLayout            initialLayout
        };

        checkImageSupport(m_context.getInstanceInterface(), m_context.getPhysicalDevice(), imageCreateInfo);

        m_colorImage           = createImage(vkd, device, &imageCreateInfo, nullptr);
        m_colorImageAllocation = m_context.getDefaultAllocator().allocate(
            getImageMemoryRequirements(vkd, device, *m_colorImage), MemoryRequirement::Any);
        VK_CHECK(vkd.bindImageMemory(device, *m_colorImage, m_colorImageAllocation->getMemory(),
                                     m_colorImageAllocation->getOffset()));
    }

    // Create image used for final result.
    {
        VkImageUsageFlags usage =
            VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;

        const VkImageCreateInfo imageCreateInfo{
            VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, // VkStructureType            sType
            nullptr,                             // const void*                pNext
            0u,                                  // VkImageCreateFlags        flags
            VK_IMAGE_TYPE_2D,                    // VkImageType                imageType
            m_format,                            // VkFormat                    format
            imageExtent,                         // VkExtent3D                extent
            1u,                                  // uint32_t                    mipLevels
            1u,                                  // uint32_t                    arrayLayers
            VK_SAMPLE_COUNT_1_BIT,               // VkSampleCountFlagBits    samples
            VK_IMAGE_TILING_OPTIMAL,             // VkImageTiling            tiling
            usage,                               // VkImageUsageFlags        usage
            VK_SHARING_MODE_EXCLUSIVE,           // VkSharingMode            sharingMode
            1u,                                  // uint32_t                    queueFamilyIndexCount
            &queueFamilyIndex,                   // const uint32_t*            pQueueFamilyIndices
            VK_IMAGE_LAYOUT_UNDEFINED            // VkImageLayout            initialLayout
        };

        checkImageSupport(m_context.getInstanceInterface(), m_context.getPhysicalDevice(), imageCreateInfo);

        m_resultImage           = createImage(vkd, device, &imageCreateInfo, nullptr);
        m_resultImageAllocation = m_context.getDefaultAllocator().allocate(
            getImageMemoryRequirements(vkd, device, *m_resultImage), MemoryRequirement::Any);
        VK_CHECK(vkd.bindImageMemory(device, *m_resultImage, m_resultImageAllocation->getMemory(),
                                     m_resultImageAllocation->getOffset()));
    }

    // Initialize color image. This is expected to be cleared later.
    initColorImageChessboardPattern(vkd, device, queue, queueFamilyIndex, m_context.getDefaultAllocator(),
                                    *m_colorImage, m_format, colorInitValues[0], colorInitValues[1], m_width, m_height,
                                    32u, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL,
                                    VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);
    // Initialize result image. This will be overwritten later.
    initColorImageChessboardPattern(vkd, device, queue, queueFamilyIndex, m_context.getDefaultAllocator(),
                                    *m_resultImage, m_format, colorInitValues[0], colorInitValues[1], m_width, m_height,
                                    32u, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                                    VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);

    // Create image views.
    {
        VkImageViewCreateInfo imageViewCreateInfo{
            VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, // VkStructureType            sType
            nullptr,                                  // const void*                pNext
            0u,                                       // VkImageViewCreateFlags    flags
            *m_colorImage,                            // VkImage                    image
            VK_IMAGE_VIEW_TYPE_2D,                    // VkImageViewType            viewType
            m_format,                                 // VkFormat                    format
            makeComponentMappingRGBA(),               // VkComponentMapping        components
            {                                         // VkImageSubresourceRange    subresourceRange
             VK_IMAGE_ASPECT_COLOR_BIT, 0u, 1u, 0u, 1u}};

        m_imageViewInput          = createImageView(vkd, device, &imageViewCreateInfo);
        imageViewCreateInfo.image = *m_resultImage;
        m_imageViewResult         = createImageView(vkd, device, &imageViewCreateInfo);
    }

    // Create result buffer.
    {
        m_resultBuffer       = createBuffer(vkd, device, m_format, m_width, m_height);
        m_resultBufferMemory = createBufferMemory(vkd, device, m_context.getDefaultAllocator(), *m_resultBuffer);
    }

    // Create sampler.
    {
        const VkSamplerCreateInfo samplerInfo{
            VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,   // VkStructureType            sType
            nullptr,                                 // const void*                pNext
            0u,                                      // VkSamplerCreateFlags        flags
            VK_FILTER_NEAREST,                       // VkFilter                    magFilter
            VK_FILTER_NEAREST,                       // VkFilter                    minFilter
            VK_SAMPLER_MIPMAP_MODE_NEAREST,          // VkSamplerMipmapMode        mipmapMode
            VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,   // VkSamplerAddressMode        addressModeU
            VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,   // VkSamplerAddressMode        addressModeV
            VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,   // VkSamplerAddressMode        addressModeW
            0.0f,                                    // float                    mipLodBias
            VK_FALSE,                                // VkBool32                    anisotropyEnable
            1.0f,                                    // float                    maxAnisotropy
            VK_FALSE,                                // VkBool32                    compareEnable
            VK_COMPARE_OP_ALWAYS,                    // VkCompareOp                compareOp
            0.0f,                                    // float                    minLod
            0.0f,                                    // float                    maxLod
            VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK, // VkBorderColor            borderColor
            VK_FALSE,                                // VkBool32                    unnormalizedCoordinates
        };

        m_sampler = createSampler(vkd, device, &samplerInfo);
    }

    // Create descriptor set layouts.
    m_descriptorSetLayoutInput =
        DescriptorSetLayoutBuilder()
            .addSingleBinding(VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT, VK_SHADER_STAGE_FRAGMENT_BIT)
            .build(vkd, device);

    m_descriptorSetLayoutImageSampler =
        DescriptorSetLayoutBuilder()
            .addSingleBinding(VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, VK_SHADER_STAGE_FRAGMENT_BIT)
            .build(vkd, device);

    // Create descriptor pool.
    m_descriptorPool = DescriptorPoolBuilder()
                           .addType(VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT, 1u)
                           .addType(VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1u)
                           .build(vkd, device, VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT, 2u);

    // Create desriptor sets.
    m_descriptorSetInput        = makeDescriptorSet(vkd, device, *m_descriptorPool, *m_descriptorSetLayoutInput);
    m_descriptorSetImageSampler = makeDescriptorSet(vkd, device, *m_descriptorPool, *m_descriptorSetLayoutImageSampler);

    VkImageLayout ioImageLayout = VK_IMAGE_LAYOUT_GENERAL;
#ifndef CTS_USES_VULKANSC
    if (m_groupParams->renderingType == RENDERING_TYPE_DYNAMIC_RENDERING)
        ioImageLayout = VK_IMAGE_LAYOUT_RENDERING_LOCAL_READ_KHR;
#endif // CTS_USES_VULKANSC

    // Update descriptor set information.
    VkDescriptorImageInfo descIOAttachment = makeDescriptorImageInfo(VK_NULL_HANDLE, *m_imageViewInput, ioImageLayout);
    VkDescriptorImageInfo descImageSampler =
        makeDescriptorImageInfo(*m_sampler, *m_imageViewInput, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);

    DescriptorSetUpdateBuilder()
        .writeSingle(*m_descriptorSetInput, DescriptorSetUpdateBuilder::Location::binding(0u),
                     VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT, &descIOAttachment)
        .update(vkd, device);

    DescriptorSetUpdateBuilder()
        .writeSingle(*m_descriptorSetImageSampler, DescriptorSetUpdateBuilder::Location::binding(0u),
                     VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &descImageSampler)
        .update(vkd, device);

    // Create pipeline layouts.
    m_pipelineLayoutInput =
        PipelineLayoutWrapper(m_groupParams->pipelineConstructionType, vkd, device, *m_descriptorSetLayoutInput);
    m_pipelineLayoutImageSampler =
        PipelineLayoutWrapper(m_groupParams->pipelineConstructionType, vkd, device, *m_descriptorSetLayoutImageSampler);

    if (m_groupParams->renderingType != RENDERING_TYPE_DYNAMIC_RENDERING)
    {
        // Create render passes.

        vector<Attachment> attachments{{m_format, VK_SAMPLE_COUNT_1_BIT, VK_ATTACHMENT_LOAD_OP_LOAD,
                                        VK_ATTACHMENT_STORE_OP_STORE, VK_ATTACHMENT_LOAD_OP_DONT_CARE,
                                        VK_ATTACHMENT_STORE_OP_DONT_CARE, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                                        VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL}};

        vector<AttachmentReference> colorAttachmentReferences{{0u, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL}};

        vector<Subpass> subpasses{{VK_PIPELINE_BIND_POINT_GRAPHICS, 0u, vector<AttachmentReference>(),
                                   colorAttachmentReferences, vector<AttachmentReference>(),
                                   AttachmentReference(VK_ATTACHMENT_UNUSED, VK_IMAGE_LAYOUT_GENERAL),
                                   vector<uint32_t>()}};

        m_renderPass1 = createRenderPass(vkd, device, RenderPass(attachments, subpasses, vector<SubpassDependency>()),
                                         m_groupParams->renderingType);

        attachments.clear();
        attachments.emplace_back(m_format, VK_SAMPLE_COUNT_1_BIT, VK_ATTACHMENT_LOAD_OP_CLEAR,
                                 VK_ATTACHMENT_STORE_OP_STORE, VK_ATTACHMENT_LOAD_OP_DONT_CARE,
                                 VK_ATTACHMENT_STORE_OP_DONT_CARE, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL);

        colorAttachmentReferences[0].setImageLayout(VK_IMAGE_LAYOUT_GENERAL);

        const VkImageAspectFlags inputAttachmentAspectMask(
            (m_groupParams->renderingType == RENDERING_TYPE_RENDERPASS2) ?
                static_cast<VkImageAspectFlags>(VK_IMAGE_ASPECT_COLOR_BIT) :
                static_cast<VkImageAspectFlags>(0));
        vector<AttachmentReference> inputAttachmentReferences{{0u, VK_IMAGE_LAYOUT_GENERAL, inputAttachmentAspectMask}};

        subpasses.clear();
        subpasses.emplace_back(VK_PIPELINE_BIND_POINT_GRAPHICS, 0u, inputAttachmentReferences,
                               colorAttachmentReferences, vector<AttachmentReference>(),
                               AttachmentReference(VK_ATTACHMENT_UNUSED, VK_IMAGE_LAYOUT_GENERAL), vector<uint32_t>());

        const vector<SubpassDependency> dependencies(
            1, SubpassDependency(0u, 0u, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                                 VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                                 VK_ACCESS_INPUT_ATTACHMENT_READ_BIT, VK_DEPENDENCY_BY_REGION_BIT));

        m_renderPass0 = createRenderPass(vkd, device, RenderPass(attachments, subpasses, dependencies),
                                         m_groupParams->renderingType);

        // Create framebuffers.
        VkFramebufferCreateInfo framebufferCreateInfo{
            VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, // VkStructureType            sType
            nullptr,                                   // const void*                pNext
            0u,                                        // VkFramebufferCreateFlags    flags
            *m_renderPass0,                            // VkRenderPass                renderPass
            1u,                                        // uint32_t                    attachmentCount
            &m_imageViewInput.get(),                   // const VkImageView*        pAttachments
            m_width,                                   // uint32_t                    width
            m_height,                                  // uint32_t                    height
            1u                                         // uint32_t                    layers
        };

        m_framebuffer0 = vk::createFramebuffer(vkd, device, &framebufferCreateInfo);

        framebufferCreateInfo.pAttachments = &m_imageViewResult.get();
        framebufferCreateInfo.renderPass   = *m_renderPass1;

        m_framebuffer1 = vk::createFramebuffer(vkd, device, &framebufferCreateInfo);
    }

    // Create pipelines.
    {
        const ShaderWrapper vertexShaderModule(vkd, device, m_context.getBinaryCollection().get("vert"), 0u);
        const ShaderWrapper fragmentShaderModuleInputAtt(
            vkd, device, m_context.getBinaryCollection().get("frag_input_attachment"), 0u);
        const ShaderWrapper fragmentShaderModuleSolidColor(vkd, device,
                                                           m_context.getBinaryCollection().get("frag_solid_color"), 0u);
        const ShaderWrapper fragmentShaderModuleSampler(
            vkd, device, m_context.getBinaryCollection().get("frag_combined_image_sampler"), 0u);

        const VkVertexInputBindingDescription vertexBinding0 = {
            0u,                         // uint32_t                    binding
            sizeof(Vec4),               // uint32_t                    strideInBytes
            VK_VERTEX_INPUT_RATE_VERTEX // VkVertexInputStepRate    stepRate
        };

        const VkVertexInputAttributeDescription attr0 = {
            0u,                            // uint32_t    location
            0u,                            // uint32_t    binding
            VK_FORMAT_R32G32B32A32_SFLOAT, // VkFormat    format
            0u                             // uint32_t    offsetInBytes
        };

        const VkPipelineVertexInputStateCreateInfo vertexInputState = {
            VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO, // VkStructureType                            sType
            nullptr,                                   // const void*                                pNext
            (VkPipelineVertexInputStateCreateFlags)0u, // VkPipelineVertexInputStateCreateFlags    flags
            1u,              // uint32_t                                    vertexBindingDescriptionCount
            &vertexBinding0, // const VkVertexInputBindingDescription*    pVertexBindingDescriptions
            1u,              // uint32_t                                    vertexAttributeDescriptionCount
            &attr0           // const VkVertexInputAttributeDescription*    pVertexAttributeDescriptions
        };

        PipelineRenderingCreateInfoWrapper renderingCreateInfoWrapper;
        const std::vector<VkViewport> viewports{makeViewport(m_width, m_height)};
        const std::vector<VkRect2D> scissors{makeRect2D(m_width, m_height)};

        const VkPipelineColorBlendAttachmentState colorBlendAttachmentState = {
            VK_TRUE,                             // VkBool32                    blendEnable
            VK_BLEND_FACTOR_ONE,                 // VkBlendFactor            srcColorBlendFactor
            VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA, // VkBlendFactor            dstColorBlendFactor
            VK_BLEND_OP_ADD,                     // VkBlendOp                colorBlendOp
            VK_BLEND_FACTOR_ONE,                 // VkBlendFactor            srcAlphaBlendFactor
            VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA, // VkBlendFactor            dstAlphaBlendFactor
            VK_BLEND_OP_ADD,                     // VkBlendOp                alphaBlendOp
            VK_COLOR_COMPONENT_R_BIT             // VkColorComponentFlags    colorWriteMask
                | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT};

        const VkPipelineColorBlendStateCreateInfo colorBlendState = {
            VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO, // VkStructureType                                sType
            nullptr,                    // const void*                                    pNext
            0u,                         // VkPipelineColorBlendStateCreateFlags            flags
            VK_FALSE,                   // VkBool32                                        logicOpEnable
            VK_LOGIC_OP_CLEAR,          // VkLogicOp                                    logicOp
            1u,                         // uint32_t                                        attachmentCount
            &colorBlendAttachmentState, // const VkPipelineColorBlendAttachmentState*    pAttachments
            {0.0f, 0.0f, 0.0f, 0.0f}    // float                                        blendConstants[4]
        };

#ifndef CTS_USES_VULKANSC
        VkPipelineRenderingCreateInfo renderingCreateInfo{VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO_KHR,
                                                          nullptr,
                                                          0u,
                                                          1u,
                                                          &m_format,
                                                          VK_FORMAT_UNDEFINED,
                                                          VK_FORMAT_UNDEFINED};
        if (*m_renderPass0 == VK_NULL_HANDLE)
            renderingCreateInfoWrapper.ptr = &renderingCreateInfo;
#endif
        m_pipelineSolidColor.setDefaultMultisampleState()
            .setDefaultDepthStencilState()
            .setDefaultRasterizationState()
            .setDefaultTopology(VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP)
            .setupVertexInputState(&vertexInputState)
            .setupPreRasterizationShaderState(viewports, scissors, m_pipelineLayoutInput, *m_renderPass0, 0u,
                                              vertexShaderModule, 0u, ShaderWrapper(), ShaderWrapper(), ShaderWrapper(),
                                              nullptr, nullptr, renderingCreateInfoWrapper)
            .setupFragmentShaderState(m_pipelineLayoutInput, *m_renderPass0, 0u, fragmentShaderModuleSolidColor)
            .setupFragmentOutputState(*m_renderPass0, 0u, &colorBlendState)
            .setMonolithicPipelineLayout(m_pipelineLayoutInput)
            .buildPipeline();

        m_pipelineInputAtt.setDefaultMultisampleState()
            .setDefaultDepthStencilState()
            .setDefaultRasterizationState()
            .setDefaultTopology(VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP)
            .setupVertexInputState(&vertexInputState)
            .setupPreRasterizationShaderState(viewports, scissors, m_pipelineLayoutInput, *m_renderPass0, 0u,
                                              vertexShaderModule, 0u, ShaderWrapper(), ShaderWrapper(), ShaderWrapper(),
                                              nullptr, nullptr, renderingCreateInfoWrapper)
            .setupFragmentShaderState(m_pipelineLayoutInput, *m_renderPass0, 0u, fragmentShaderModuleInputAtt)
            .setupFragmentOutputState(*m_renderPass0, 0u, &colorBlendState)
            .setMonolithicPipelineLayout(m_pipelineLayoutInput)
            .buildPipeline();

        m_pipelineImageSampler.setDefaultMultisampleState()
            .setDefaultDepthStencilState()
            .setDefaultRasterizationState()
            .setDefaultTopology(VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP)
            .setupVertexInputState(&vertexInputState)
            .setupPreRasterizationShaderState(viewports, scissors, m_pipelineLayoutImageSampler, *m_renderPass1, 0u,
                                              vertexShaderModule, 0u, ShaderWrapper(), ShaderWrapper(), ShaderWrapper(),
                                              nullptr, nullptr, renderingCreateInfoWrapper)
            .setupFragmentShaderState(m_pipelineLayoutImageSampler, *m_renderPass1, 0u, fragmentShaderModuleSampler)
            .setupFragmentOutputState(*m_renderPass1, 0u, &colorBlendState)
            .setMonolithicPipelineLayout(m_pipelineLayoutImageSampler)
            .buildPipeline();
    }

    // Generate quad vertices.
    vector<Vec4> vertexData{tcu::Vec4(-1.0f, -1.0f, 0.5f, 1.0f), tcu::Vec4(-1.0f, 1.0f, 0.5f, 1.0f),
                            tcu::Vec4(1.0f, -1.0f, 0.5f, 1.0f), tcu::Vec4(1.0f, 1.0f, 0.5f, 1.0f)};

    // Upload vertex data.
    {
        const size_t vertexDataSize = vertexData.size() * sizeof(Vec4);

        const VkBufferCreateInfo vertexBufferParams = {
            VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, //    VkStructureType        sType
            nullptr,                              //    const void*            pNext
            0u,                                   //    VkBufferCreateFlags    flags
            (VkDeviceSize)vertexDataSize,         //    VkDeviceSize        size
            VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,    //    VkBufferUsageFlags    usage
            VK_SHARING_MODE_EXCLUSIVE,            //    VkSharingMode        sharingMode
            1u,                                   //    uint32_t            queueFamilyCount
            &queueFamilyIndex,                    //    const uint32_t*        pQueueFamilyIndices
        };

        m_vertexBuffer       = createBuffer(vkd, m_context.getDevice(), &vertexBufferParams);
        m_vertexBufferMemory = createBufferMemory(vkd, device, m_context.getDefaultAllocator(), *m_vertexBuffer);

        std::memcpy(m_vertexBufferMemory->getHostPtr(), vertexData.data(), vertexDataSize);
        flushAlloc(vkd, device, *m_vertexBufferMemory);
    }
}

tcu::TestStatus SingleAttachmentTestInstance::verifyResults()
{
    const tcu::TextureFormat format(mapVkFormat(m_format));
    tcu::TextureLevel reference(format, m_width, m_height);
    const void *const ptrResult(m_resultBufferMemory->getHostPtr());
    const tcu::ConstPixelBufferAccess resultAccess(format, m_width, m_height, 1, ptrResult);
    const PixelBufferAccess referenceAccess(reference.getAccess());
    tcu::ResultCollector resultCollector;

    for (uint32_t x = 0; x < m_width; x++)
        for (uint32_t y = 0; y < m_height; y++)
        {
            referenceAccess.setPixel(tcu::Vec4(0.3f, 0.6f, 0.0f, 1.0f), x, y, 0);
        }

    if (!tcu::floatThresholdCompare(m_context.getTestContext().getLog(), // log
                                    "Image comparison result",           // imageSetName
                                    "",                                  // imageSetDesc
                                    referenceAccess,                     // reference
                                    resultAccess,                        // result
                                    Vec4(0.05f),                         // threshold
                                    tcu::COMPARE_LOG_RESULT))            // logMode
    {
        resultCollector.fail("Image comparison failed.");
    }

    return tcu::TestStatus(resultCollector.getResult(), resultCollector.getMessage());
}

template <typename RenderpassSubpass>
void SingleAttachmentTestInstance::iterateInternal(void)
{
    const DeviceInterface &vkd(m_context.getDeviceInterface());
    const VkDevice device           = m_context.getDevice();
    const uint32_t queueFamilyIndex = m_context.getUniversalQueueFamilyIndex();
    const Unique<VkCommandPool> commandPool(
        createCommandPool(vkd, device, VK_COMMAND_POOL_CREATE_TRANSIENT_BIT, queueFamilyIndex));
    const Unique<VkCommandBuffer> commandBuffer(
        allocateCommandBuffer(vkd, device, *commandPool, VK_COMMAND_BUFFER_LEVEL_PRIMARY));
    const VkRect2D renderArea = makeRect2D(m_width, m_height);
    const typename RenderpassSubpass::SubpassBeginInfo subpassBeginInfo(nullptr, VK_SUBPASS_CONTENTS_INLINE);
    const typename RenderpassSubpass::SubpassEndInfo subpassEndInfo(nullptr);
    vector<Vec4> vertexData;

    beginCommandBuffer(vkd, *commandBuffer);

    // Begin render pass.
    {
        const VkClearValue clearValue         = makeClearValueColor(Vec4(0.0f, 0.0f, 0.0f, 0.0f));
        const VkRenderPassBeginInfo beginInfo = {
            VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, // VkStructureType        sType
            nullptr,                                  // const void*            pNext
            *m_renderPass0,                           // VkRenderPass            renderPass
            *m_framebuffer0,                          // VkFramebuffer        framebuffer
            renderArea,                               // VkRect2D                renderArea
            1u,                                       // uint32_t                clearValueCount
            &clearValue                               // const VkClearValue*    pClearValues
        };

        RenderpassSubpass::cmdBeginRenderPass(vkd, *commandBuffer, &beginInfo, &subpassBeginInfo);
    }

    drawThatUsesInputAttachment(*commandBuffer);

    // End render pass.
    RenderpassSubpass::cmdEndRenderPass(vkd, *commandBuffer, &subpassEndInfo);

    // Pipeline barrier.
    inbetweenDrawsRenderBarriers(*commandBuffer);

    // Begin render pass.
    {
        const VkRenderPassBeginInfo beginInfo{
            VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, // VkStructureType        sType
            nullptr,                                  // const void*            pNext
            *m_renderPass1,                           // VkRenderPass            renderPass
            *m_framebuffer1,                          // VkFramebuffer        framebuffer
            renderArea,                               // VkRect2D                renderArea
            0u,                                       // uint32_t                clearValueCount
            nullptr                                   // const VkClearValue*    pClearValues
        };

        RenderpassSubpass::cmdBeginRenderPass(vkd, *commandBuffer, &beginInfo, &subpassBeginInfo);
    }

    drawThatSamplesPreviousResult(*commandBuffer);

    // End render pass.
    RenderpassSubpass::cmdEndRenderPass(vkd, *commandBuffer, &subpassEndInfo);

    // Copy results to a buffer.
    postRenderCommands(*commandBuffer);

    endCommandBuffer(vkd, *commandBuffer);
    submitCommandsAndWait(vkd, device, m_context.getUniversalQueue(), *commandBuffer);
    invalidateMappedMemoryRange(vkd, device, m_resultBufferMemory->getMemory(), m_resultBufferMemory->getOffset(),
                                VK_WHOLE_SIZE);
}

void SingleAttachmentTestInstance::iterateInternalDynamicRendering(void)
{
#ifndef CTS_USES_VULKANSC
    const DeviceInterface &vkd(m_context.getDeviceInterface());
    const VkDevice device           = m_context.getDevice();
    const uint32_t queueFamilyIndex = m_context.getUniversalQueueFamilyIndex();
    const Unique<VkCommandPool> commandPool(
        createCommandPool(vkd, device, VK_COMMAND_POOL_CREATE_TRANSIENT_BIT, queueFamilyIndex));
    const Unique<VkCommandBuffer> cmdBuffer(
        allocateCommandBuffer(vkd, device, *commandPool, VK_COMMAND_BUFFER_LEVEL_PRIMARY));
    Move<VkCommandBuffer> secCmdBuffer[2];
    const VkClearValue clearValue = makeClearValueColor(Vec4(0.0f));
    const VkRect2D renderArea     = makeRect2D(m_width, m_height);

    if (m_groupParams->useSecondaryCmdBuffer)
    {
        secCmdBuffer[0] = allocateCommandBuffer(vkd, device, *commandPool, VK_COMMAND_BUFFER_LEVEL_SECONDARY);
        secCmdBuffer[1] = allocateCommandBuffer(vkd, device, *commandPool, VK_COMMAND_BUFFER_LEVEL_SECONDARY);

        // record first secondary command buffer
        {
            if (m_groupParams->secondaryCmdBufferCompletelyContainsDynamicRenderpass)
            {
                beginSecondaryCmdBuffer(vkd, *secCmdBuffer[0], m_format, VK_FORMAT_UNDEFINED, true);
                beginRendering(vkd, *secCmdBuffer[0], *m_imageViewInput, renderArea, clearValue,
                               VK_IMAGE_LAYOUT_RENDERING_LOCAL_READ_KHR, VK_ATTACHMENT_LOAD_OP_CLEAR);
            }
            else
                beginSecondaryCmdBuffer(vkd, *secCmdBuffer[0], m_format, VK_FORMAT_UNDEFINED, false);

            drawThatUsesInputAttachment(*secCmdBuffer[0]);

            if (m_groupParams->secondaryCmdBufferCompletelyContainsDynamicRenderpass)
                vkd.cmdEndRendering(*secCmdBuffer[0]);

            endCommandBuffer(vkd, *secCmdBuffer[0]);
        }

        // record second secondary command buffer
        {
            if (m_groupParams->secondaryCmdBufferCompletelyContainsDynamicRenderpass)
            {
                beginSecondaryCmdBuffer(vkd, *secCmdBuffer[1], m_format, VK_FORMAT_UNDEFINED, true);
                beginRendering(vkd, *secCmdBuffer[1], *m_imageViewResult, renderArea, clearValue,
                               VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
            }
            else
                beginSecondaryCmdBuffer(vkd, *secCmdBuffer[1], m_format, VK_FORMAT_UNDEFINED, false);

            drawThatSamplesPreviousResult(*secCmdBuffer[1]);

            if (m_groupParams->secondaryCmdBufferCompletelyContainsDynamicRenderpass)
                vkd.cmdEndRendering(*secCmdBuffer[1]);

            endCommandBuffer(vkd, *secCmdBuffer[1]);
        }

        // record primary command buffer
        beginCommandBuffer(vkd, *cmdBuffer);
        preRenderCommands(*cmdBuffer);

        if (!m_groupParams->secondaryCmdBufferCompletelyContainsDynamicRenderpass)
        {
            beginRendering(vkd, *cmdBuffer, *m_imageViewInput, renderArea, clearValue,
                           VK_IMAGE_LAYOUT_RENDERING_LOCAL_READ_KHR, VK_ATTACHMENT_LOAD_OP_CLEAR,
                           VK_RENDERING_CONTENTS_SECONDARY_COMMAND_BUFFERS_BIT);
        }
        vkd.cmdExecuteCommands(*cmdBuffer, 1u, &*secCmdBuffer[0]);
        if (!m_groupParams->secondaryCmdBufferCompletelyContainsDynamicRenderpass)
            vkd.cmdEndRendering(*cmdBuffer);

        inbetweenDrawsRenderBarriers(*cmdBuffer);

        if (!m_groupParams->secondaryCmdBufferCompletelyContainsDynamicRenderpass)
        {
            beginRendering(vkd, *cmdBuffer, *m_imageViewResult, renderArea, clearValue,
                           VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_ATTACHMENT_LOAD_OP_LOAD,
                           VK_RENDERING_CONTENTS_SECONDARY_COMMAND_BUFFERS_BIT);
        }
        vkd.cmdExecuteCommands(*cmdBuffer, 1u, &*secCmdBuffer[1]);
        if (!m_groupParams->secondaryCmdBufferCompletelyContainsDynamicRenderpass)
            vkd.cmdEndRendering(*cmdBuffer);

        postRenderCommands(*cmdBuffer);
        endCommandBuffer(vkd, *cmdBuffer);
    }
    else
    {
        beginCommandBuffer(vkd, *cmdBuffer);
        preRenderCommands(*cmdBuffer);

        beginRendering(vkd, *cmdBuffer, *m_imageViewInput, renderArea, clearValue,
                       VK_IMAGE_LAYOUT_RENDERING_LOCAL_READ_KHR, VK_ATTACHMENT_LOAD_OP_CLEAR);
        drawThatUsesInputAttachment(*cmdBuffer);
        vkd.cmdEndRendering(*cmdBuffer);

        inbetweenDrawsRenderBarriers(*cmdBuffer);

        beginRendering(vkd, *cmdBuffer, *m_imageViewResult, renderArea, clearValue,
                       VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
        drawThatSamplesPreviousResult(*cmdBuffer);
        vkd.cmdEndRendering(*cmdBuffer);

        postRenderCommands(*cmdBuffer);
        endCommandBuffer(vkd, *cmdBuffer);
    }

    submitCommandsAndWait(vkd, device, m_context.getUniversalQueue(), *cmdBuffer);
    invalidateMappedMemoryRange(vkd, device, m_resultBufferMemory->getMemory(), m_resultBufferMemory->getOffset(),
                                VK_WHOLE_SIZE);
#endif
}

#ifndef CTS_USES_VULKANSC
void SingleAttachmentTestInstance::preRenderCommands(VkCommandBuffer cmdBuffer)
{
    const DeviceInterface &vkd(m_context.getDeviceInterface());
    const VkImageSubresourceRange subresourceRange{VK_IMAGE_ASPECT_COLOR_BIT, 0u, 1u, 0u, 1u};
    VkImageMemoryBarrier imageBarrier =
        makeImageMemoryBarrier(0, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
                               VK_IMAGE_LAYOUT_RENDERING_LOCAL_READ_KHR, *m_colorImage, subresourceRange);

    // Transition color attachment to proper layout.
    vkd.cmdPipelineBarrier(cmdBuffer, 0, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, 0u, 0u, nullptr, 0u, nullptr,
                           1u, &imageBarrier);
}
#endif // CTS_USES_VULKANSC

void SingleAttachmentTestInstance::drawThatUsesInputAttachment(VkCommandBuffer cmdBuffer)
{
    const DeviceInterface &vkd(m_context.getDeviceInterface());
    const VkDeviceSize bindingOffset(0);
    const VkImageSubresourceRange subresourceRange{VK_IMAGE_ASPECT_COLOR_BIT, 0u, 1u, 0u, 1u};
    VkImageMemoryBarrier imageBarrier =
        makeImageMemoryBarrier(VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_INPUT_ATTACHMENT_READ_BIT,
                               VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL, *m_colorImage, subresourceRange);
    // Bind pipeline.
    vkd.cmdBindPipeline(cmdBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, m_pipelineSolidColor.getPipeline());

    // Bind vertex buffer.
    vkd.cmdBindVertexBuffers(cmdBuffer, 0u, 1u, &m_vertexBuffer.get(), &bindingOffset);

    // Bind descriptor set.
    vkd.cmdBindDescriptorSets(cmdBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, *m_pipelineLayoutInput, 0u, 1u,
                              &*m_descriptorSetInput, 0u, nullptr);

    // Draw solid color.
    vkd.cmdDraw(cmdBuffer, 4u, 1u, 0u, 0u);

    // Pipeline barrier to handle self dependency.
#ifndef CTS_USES_VULKANSC
    if (m_groupParams->renderingType == RENDERING_TYPE_DYNAMIC_RENDERING)
    {
        imageBarrier.newLayout = VK_IMAGE_LAYOUT_RENDERING_LOCAL_READ_KHR;
        imageBarrier.oldLayout = VK_IMAGE_LAYOUT_RENDERING_LOCAL_READ_KHR;
    }
#endif
    vkd.cmdPipelineBarrier(cmdBuffer, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                           VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_DEPENDENCY_BY_REGION_BIT, 0u, nullptr, 0u, nullptr,
                           1u, &imageBarrier);

    // Bind pipeline.
    vkd.cmdBindPipeline(cmdBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, m_pipelineInputAtt.getPipeline());

    // Bind descriptor set.
    vkd.cmdBindDescriptorSets(cmdBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, *m_pipelineLayoutInput, 0u, 1u,
                              &*m_descriptorSetInput, 0u, nullptr);

    // Draw. Adds (0.1, 0.2, 0.0, 0.0) to the previous result.
    vkd.cmdDraw(cmdBuffer, 4u, 1u, 0u, 0u);
}

void SingleAttachmentTestInstance::inbetweenDrawsRenderBarriers(VkCommandBuffer cmdBuffer)
{
    const DeviceInterface &vkd(m_context.getDeviceInterface());
    const VkImageSubresourceRange subresourceRange{1u, 0u, 1u, 0u, 1u};
    VkImageMemoryBarrier imageBarriers[]{
        makeImageMemoryBarrier(VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT |
                                   VK_ACCESS_HOST_WRITE_BIT,
                               VK_ACCESS_SHADER_READ_BIT, VK_IMAGE_LAYOUT_GENERAL,
                               VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, *m_colorImage, subresourceRange),
        makeImageMemoryBarrier(VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                               VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                               VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                               *m_resultImage, subresourceRange)};

#ifndef CTS_USES_VULKANSC
    if (m_groupParams->renderingType == RENDERING_TYPE_DYNAMIC_RENDERING)
    {
        imageBarriers[0].oldLayout = VK_IMAGE_LAYOUT_RENDERING_LOCAL_READ_KHR;
        imageBarriers[1].oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    }
#endif

    vkd.cmdPipelineBarrier(cmdBuffer,
                           VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_ALL_COMMANDS_BIT |
                               VK_PIPELINE_STAGE_HOST_BIT,
                           VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, 0u,
                           0u, nullptr, 0u, nullptr, 2u, imageBarriers);
}

void SingleAttachmentTestInstance::drawThatSamplesPreviousResult(VkCommandBuffer cmdBuffer)
{
    const DeviceInterface &vkd(m_context.getDeviceInterface());
    const VkDeviceSize bindingOffset(0);

    // Bind pipeline.
    vkd.cmdBindPipeline(cmdBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, m_pipelineImageSampler.getPipeline());

    // Bind vertex buffer.
    vkd.cmdBindVertexBuffers(cmdBuffer, 0u, 1u, &m_vertexBuffer.get(), &bindingOffset);

    // Bind descriptor set.
    vkd.cmdBindDescriptorSets(cmdBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, *m_pipelineLayoutImageSampler, 0u, 1u,
                              &*m_descriptorSetImageSampler, 0u, nullptr);

    // Draw. Samples the previous results and adds (0.1, 0.2, 0.0, 0.0).
    vkd.cmdDraw(cmdBuffer, 4u, 1u, 0u, 0u);
}

void SingleAttachmentTestInstance::postRenderCommands(VkCommandBuffer cmdBuffer)
{
    const DeviceInterface &vkd(m_context.getDeviceInterface());

    // Copy results to a buffer.
    copyImageToBuffer(vkd, cmdBuffer, *m_resultImage, *m_resultBuffer, tcu::IVec2(m_width, m_height),
                      VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
}

// Shader programs for testing dependencies between render pass instances
struct ExternalPrograms
{
    void init(vk::SourceCollections &dst, ExternalTestConfig testConfig) const
    {
        for (size_t renderPassNdx = 0; renderPassNdx < testConfig.renderPasses.size(); renderPassNdx++)
        {
            dst.glslSources.add("quad-vert-" + de::toString(renderPassNdx)) << glu::VertexSource(
                "#version 450\n"
                "layout(location = 0) out highp vec2 vtxTexCoords;\n"
                "highp float;\n"
                "void main (void)\n"
                "{\n"
                "    vec4 position;"
                "    position = vec4(((gl_VertexIndex + 2) / 3) % 2 == 0 ? -1.0 : 1.0,\n"
                "                    ((gl_VertexIndex + 1) / 3) % 2 == 0 ? -1.0 : 1.0, 0.0, 1.0);\n"
                "    gl_Position = position;\n"
                "    vtxTexCoords = position.xy / 2.0 + vec2(0.5);"
                "}\n");

            // First pass renders four quads of different color
            if (renderPassNdx == 0)
            {
                dst.glslSources.add("quad-frag-" + de::toString(renderPassNdx))
                    << glu::FragmentSource("#version 450\n"
                                           "layout(location = 0) in highp vec2 vtxTexCoords;\n"
                                           "layout(location = 0) out highp vec4 o_color;\n"
                                           "void main (void)\n"
                                           "{\n"
                                           "    if (gl_FragCoord.x <= " +
                                           de::toString(testConfig.imageSize.x() / 2) +
                                           " && gl_FragCoord.y <= " + de::toString(testConfig.imageSize.y() / 2) +
                                           ")\n"
                                           "        o_color = vec4(1.0, 0.0, 0.0, 1.0);\n"
                                           "    else if (gl_FragCoord.x > " +
                                           de::toString(testConfig.imageSize.x() / 2) +
                                           " && gl_FragCoord.y <= " + de::toString(testConfig.imageSize.y() / 2) +
                                           ")\n"
                                           "        o_color = vec4(0.0, 1.0, 0.0, 1.0);\n"
                                           "    else if (gl_FragCoord.x <= " +
                                           de::toString(testConfig.imageSize.x() / 2) + " && gl_FragCoord.y > " +
                                           de::toString(testConfig.imageSize.y() / 2) +
                                           ")\n"
                                           "        o_color = vec4(0.0, 0.0, 1.0, 1.0);\n"
                                           "    else\n"
                                           "        o_color = vec4(0.0, 0.0, 0.0, 1.0);\n"
                                           ""
                                           "}\n");
            }
            else
            {
                if (renderPassNdx % 2 == 0)
                {
                    // Blur previous pass horizontally
                    dst.glslSources.add("quad-frag-" + de::toString(renderPassNdx)) << glu::FragmentSource(
                        "#version 450\n"
                        "layout(binding = 0) uniform sampler2D previousPass;\n"
                        "layout(location = 0) in highp vec2 vtxTexCoords;\n"
                        "layout(location = 0) out highp vec4 o_color;\n"
                        "void main (void)\n"
                        "{\n"
                        "    vec2 step = vec2(1.0 / " +
                        de::toString(testConfig.imageSize.x()) + ", 1.0 / " + de::toString(testConfig.imageSize.y()) +
                        ");\n"
                        "    vec2 minCoord = vec2(0.0, 0.0);\n"
                        "    vec2 maxCoord = vec2(1.0, 1.0);\n"
                        "    vec4 blurColor = vec4(0.0);\n"
                        "    for(int sampleNdx = 0; sampleNdx < " +
                        de::toString(testConfig.blurKernel + 1) +
                        "; sampleNdx++)\n"
                        "    {\n"
                        "        vec2 sampleCoord = vec2((vtxTexCoords.x - " +
                        de::toString(testConfig.blurKernel / 2) +
                        " * step.x) + step.x * sampleNdx, vtxTexCoords.y);\n"
                        "        blurColor += 0.12 * texture(previousPass, clamp(sampleCoord, minCoord, maxCoord));\n"
                        "    }\n"
                        "    o_color = blurColor;\n"
                        "}\n");
                }
                else
                {
                    // Blur previous pass vertically
                    dst.glslSources.add("quad-frag-" + de::toString(renderPassNdx)) << glu::FragmentSource(
                        "#version 450\n"
                        "layout(binding = 0) uniform highp sampler2D previousPass;\n"
                        "layout(location = 0) in highp vec2 vtxTexCoords;\n"
                        "layout(location = 0) out highp vec4 o_color;\n"
                        "void main (void)\n"
                        "{\n"
                        "    vec2 step = vec2(1.0 / " +
                        de::toString(testConfig.imageSize.x()) + ", 1.0 / " + de::toString(testConfig.imageSize.y()) +
                        ");\n"
                        "    vec2 minCoord = vec2(0.0, 0.0);\n"
                        "    vec2 maxCoord = vec2(1.0, 1.0);\n"
                        "    vec4 blurColor = vec4(0.0);\n"
                        "    for(int sampleNdx = 0; sampleNdx < " +
                        de::toString(testConfig.blurKernel + 1) +
                        "; sampleNdx++)\n"
                        "    {\n"
                        "        vec2 sampleCoord = vec2(vtxTexCoords.x, (vtxTexCoords.y - " +
                        de::toString(testConfig.blurKernel / 2) +
                        " * step.y) + step.y * sampleNdx);\n"
                        "        blurColor += 0.12 * texture(previousPass, clamp(sampleCoord, minCoord, maxCoord));\n"
                        "    }\n"
                        "    o_color = blurColor;\n"
                        "}\n");
                }
            }
        }
    }
};

template <typename TestConfig>
void checkSupport(Context &context, TestConfig config)
{
    const InstanceInterface &vki        = context.getInstanceInterface();
    vk::VkPhysicalDevice physicalDevice = context.getPhysicalDevice();

    checkPipelineConstructionRequirements(vki, physicalDevice, config.groupParams->pipelineConstructionType);
    if (config.groupParams->renderingType == RENDERING_TYPE_RENDERPASS2)
        context.requireDeviceFunctionality("VK_KHR_create_renderpass2");
    else if (config.groupParams->renderingType == RENDERING_TYPE_DYNAMIC_RENDERING)
    {
        context.requireDeviceFunctionality("VK_KHR_dynamic_rendering_local_read");

#ifndef CTS_USES_VULKANSC
        if (context.getEquivalentApiVersion() > VK_API_VERSION_1_3 &&
            !context.getDeviceVulkan14Properties().dynamicRenderingLocalReadDepthStencilAttachments)
        {
            if ((config.format == VK_FORMAT_D24_UNORM_S8_UINT) || (config.format == VK_FORMAT_D32_SFLOAT_S8_UINT))
                TCU_THROW(NotSupportedError, "dynamicRenderingLocalReadDepthStencilAttachments not supported");
        }
#endif
    }

    if constexpr (std::is_same<TestConfig, SubpassTestConfig>::value)
    {
        VkFormatFeatureFlags flags = VK_FORMAT_FEATURE_TRANSFER_SRC_BIT;
        flags |= (isDepthStencilFormat(config.format) ? VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT :
                                                        VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT);
        const auto properties = getPhysicalDeviceFormatProperties(vki, physicalDevice, config.format);

        if ((properties.optimalTilingFeatures & flags) != flags)
            TCU_THROW(NotSupportedError, "Format not supported");
    }
}

// checkSupport specialization for ExternalDependencyTestInstance
template <>
void checkSupport(Context &context, ExternalTestConfig config)
{
    if (config.groupParams->renderingType == RENDERING_TYPE_RENDERPASS2)
        context.requireDeviceFunctionality("VK_KHR_create_renderpass2");
    if (config.synchronizationType == SYNCHRONIZATION_TYPE_SYNCHRONIZATION2)
        context.requireDeviceFunctionality("VK_KHR_synchronization2");
}

// checkSupport specialization for SubpassSelfDependencyBackwardsTestInstance
template <>
void checkSupport(Context &context, SubpassSelfDependencyBackwardsTestConfig config)
{
    context.requireDeviceCoreFeature(DEVICE_CORE_FEATURE_GEOMETRY_SHADER);
    if (config.renderingType == RENDERING_TYPE_RENDERPASS2)
        context.requireDeviceFunctionality("VK_KHR_create_renderpass2");
}

// Shader programs for testing dependencies between subpasses
struct SubpassPrograms
{
    void init(vk::SourceCollections &dst, SubpassTestConfig testConfig) const
    {
        size_t subpassCount = testConfig.renderPass.getSubpasses().size();

        for (size_t subpassNdx = 0; subpassNdx < subpassCount; subpassNdx++)
        {
            if (subpassNdx == 0)
            {
                dst.glslSources.add("subpass-vert-" + de::toString(subpassNdx))
                    << glu::VertexSource("#version 450\n"
                                         "highp float;\n"
                                         "layout(location = 0) in highp vec4 position;\n"
                                         "void main (void)\n"
                                         "{\n"
                                         "    gl_Position = position;\n"
                                         "}\n");
            }
            else
            {
                dst.glslSources.add("subpass-vert-" + de::toString(subpassNdx)) << glu::VertexSource(
                    "#version 450\n"
                    "highp float;\n"
                    "void main (void)\n"
                    "{\n"
                    "    vec4 position;"
                    "    position = vec4(((gl_VertexIndex + 2) / 3) % 2 == 0 ? -1.0 : 1.0,\n"
                    "                    ((gl_VertexIndex + 1) / 3) % 2 == 0 ? -1.0 : 1.0, 0.0, 1.0);\n"
                    "    gl_Position = position;\n"
                    "}\n");
            }

            if (isDepthStencilFormat(testConfig.format))
            {
                if (subpassNdx == 0)
                {
                    // Empty fragment shader: Fragment depth unmodified.
                    dst.glslSources.add("subpass-frag-" + de::toString(subpassNdx))
                        << glu::FragmentSource("#version 450\n"
                                               "void main (void)\n"
                                               "{\n"
                                               "}\n");
                }
                else
                {
                    // Use fragment depth from previous depth rendering result.
                    dst.glslSources.add("subpass-frag-" + de::toString(subpassNdx)) << glu::FragmentSource(
                        "#version 450\n"
                        "layout (input_attachment_index = 0, binding = 0) uniform subpassInput depthStencil;\n"
                        "void main (void)\n"
                        "{\n"
                        "    float inputDepth = subpassLoad(depthStencil).x;\n"
                        "    gl_FragDepth = inputDepth - 0.02;\n"
                        "}\n");
                }
            }
            else
                DE_FATAL("Unimplemented");
        }
    }
};

// Shader programs for testing backwards subpass self dependency from geometry stage to indirect draw
struct SubpassSelfDependencyBackwardsPrograms
{
    void init(vk::SourceCollections &dst, SubpassSelfDependencyBackwardsTestConfig testConfig) const
    {
        DE_UNREF(testConfig);

        dst.glslSources.add("vert") << glu::VertexSource("#version 450\n"
                                                         "layout(location = 0) in highp vec4 position;\n"
                                                         "out gl_PerVertex {\n"
                                                         "    vec4 gl_Position;\n"
                                                         "};\n"
                                                         "void main (void)\n"
                                                         "{\n"
                                                         "    gl_Position = position;\n"
                                                         "}\n");

        dst.glslSources.add("geom") << glu::GeometrySource("#version 450\n"
                                                           "layout(points) in;\n"
                                                           "layout(triangle_strip, max_vertices = 4) out;\n"
                                                           "\n"
                                                           "in gl_PerVertex {\n"
                                                           "    vec4 gl_Position;\n"
                                                           "} gl_in[];\n"
                                                           "\n"
                                                           "out gl_PerVertex {\n"
                                                           "    vec4 gl_Position;\n"
                                                           "};\n"
                                                           "layout (binding = 0) buffer IndirectBuffer\n"
                                                           "{\n"
                                                           "    uint vertexCount;\n"
                                                           "    uint instanceCount;\n"
                                                           "    uint firstVertex;\n"
                                                           "    uint firstInstance;\n"
                                                           "} indirectBuffer;\n"
                                                           "\n"
                                                           "void main (void) {\n"
                                                           "    vec4 p = gl_in[0].gl_Position;\n"
                                                           "    float offset = 0.03f;\n"
                                                           "    gl_Position = p + vec4(-offset, offset, 0, 0);\n"
                                                           "    EmitVertex();\n"
                                                           "    gl_Position = p + vec4(-offset, -offset, 0, 0);\n"
                                                           "    EmitVertex();\n"
                                                           "    gl_Position = p + vec4(offset, offset, 0, 0);\n"
                                                           "    EmitVertex();\n"
                                                           "    gl_Position = p + vec4(offset, -offset, 0, 0);\n"
                                                           "    EmitVertex();\n"
                                                           "    EndPrimitive();\n"
                                                           "    indirectBuffer.vertexCount = 64;\n"
                                                           "    indirectBuffer.instanceCount = 1;\n"
                                                           "    indirectBuffer.firstVertex = 64;\n"
                                                           "    indirectBuffer.firstInstance = 0;\n"
                                                           "}\n");

        dst.glslSources.add("frag") << glu::FragmentSource("#version 450\n"
                                                           "layout(location = 0) out highp vec4 fragColor;\n"
                                                           "void main (void)\n"
                                                           "{\n"
                                                           "    fragColor = vec4(1, 0, 0, 1);\n"
                                                           "}\n");
    }
};

struct SeparateChannelsPrograms
{
    void init(vk::SourceCollections &dst, SeparateChannelsTestConfig testConfig) const
    {
        dst.glslSources.add("vert") << glu::VertexSource("#version 450\n"
                                                         "layout(location = 0) in highp vec4 position;\n"
                                                         "void main (void)\n"
                                                         "{\n"
                                                         "    gl_Position = position;\n"
                                                         "}\n");

        if (isDepthStencilFormat(testConfig.format))
        {
            dst.glslSources.add("frag") << glu::FragmentSource("#version 450\n"
                                                               "layout(location = 0) out highp vec4 fragColor;\n"
                                                               "void main (void)\n"
                                                               "{\n"
                                                               "    fragColor = vec4(1);\n"
                                                               "}\n");
        }
        else
        {
            dst.glslSources.add("frag") << glu::FragmentSource(
                "#version 450\n"
                "layout(set = 0, binding = 0, input_attachment_index = 0) uniform subpassInput inputAtt;\n"
                "layout(location = 0) out highp vec4 fragColor;\n"
                "void main (void)\n"
                "{\n"
                "    vec4 inputColor = subpassLoad(inputAtt);\n"
                "    fragColor = vec4(1, 1, inputColor.r + inputColor.g, 1);\n"
                "}\n");
        }
    }
};

struct SingleAttachmentPrograms
{
    void init(vk::SourceCollections &dst, SingleAttachmentTestConfig testConfig) const
    {
        DE_UNREF(testConfig);

        dst.glslSources.add("vert") << glu::VertexSource("#version 450\n"
                                                         "layout(location = 0) in highp vec4 position;\n"
                                                         "void main (void)\n"
                                                         "{\n"
                                                         "    gl_Position = position;\n"
                                                         "}\n");

        dst.glslSources.add("frag_solid_color")
            << glu::FragmentSource("#version 450\n"
                                   "layout(location = 0) out highp vec4 fragColor;\n"
                                   "void main (void)\n"
                                   "{\n"
                                   "    fragColor = vec4(0.1, 0.2, 0.0, 1.0);\n"
                                   "}\n");

        dst.glslSources.add("frag_input_attachment") << glu::FragmentSource(
            "#version 450\n"
            "layout(set = 0, binding = 0, input_attachment_index = 0) uniform subpassInput inputAtt;\n"
            "layout(location = 0) out highp vec4 fragColor;\n"
            "void main (void)\n"
            "{\n"
            "    vec4 inputColor = subpassLoad(inputAtt);\n"
            "    fragColor = inputColor + vec4(0.1, 0.2, 0.0, 0.0);\n"
            "}\n");

        dst.glslSources.add("frag_combined_image_sampler")
            << glu::FragmentSource("#version 450\n"
                                   "layout(set = 0, binding = 0) uniform highp sampler2D tex;\n"
                                   "layout(location = 0) out highp vec4 fragColor;\n"
                                   "void main (void)\n"
                                   "{\n"
                                   "    vec2 uv = vec2(gl_FragCoord) / 255.0;\n"
                                   "    vec4 inputColor = texture(tex, uv);\n"
                                   "    fragColor = inputColor + vec4(0.1, 0.2, 0.0, 0.0);\n"
                                   "}\n");
    }
};

struct InputAttachmentCoherencyTestConfig
{
    InputAttachmentCoherencyTestConfig(SharedGroupParams groupParams_) : groupParams(groupParams_)
    {
    }

    SharedGroupParams groupParams;
};

struct InputAttachmentCoherencyPrograms
{
    void init(vk::SourceCollections &dst, InputAttachmentCoherencyTestConfig testConfig) const
    {
        DE_UNREF(testConfig);

        dst.glslSources.add("vert") << glu::VertexSource("#version 450\n"
                                                         "layout(location = 0) in vec4 inPosition;\n"
                                                         "void main (void)\n"
                                                         "{\n"
                                                         "    gl_Position = inPosition;\n"
                                                         "}\n");

        dst.glslSources.add("frag_opaque")
            << glu::FragmentSource("#version 450\n"
                                   "layout(location = 0) out vec4 outGBuffer;\n"
                                   "layout(location = 1) out vec4 outResolvedColor;\n"
                                   "void main (void)\n"
                                   "{\n"
                                   "    outGBuffer = vec4(0.0, 1.0, 0.0, 1.0);\n"       // Green
                                   "    outResolvedColor = vec4(1.0, 1.0, 0.0, 1.0);\n" // Yellow
                                   "}\n");

        dst.glslSources.add("frag_resolve") << glu::FragmentSource(
            "#version 450\n"
            "layout(set = 0, input_attachment_index = 0, binding = 0) uniform subpassInput inGBuffer;\n"
            "layout(location = 0) out vec4 outColor;\n"
            "void main (void)\n"
            "{\n"
            "    outColor = subpassLoad(inGBuffer);\n"
            "}\n");
    }
};

void checkInputAttachmentCoherencySupport(Context &context, InputAttachmentCoherencyTestConfig config)
{
    const InstanceInterface &vki        = context.getInstanceInterface();
    vk::VkPhysicalDevice physicalDevice = context.getPhysicalDevice();

    checkPipelineConstructionRequirements(vki, physicalDevice, config.groupParams->pipelineConstructionType);
    if (config.groupParams->renderingType == RENDERING_TYPE_RENDERPASS2)
        context.requireDeviceFunctionality("VK_KHR_create_renderpass2");

    // Verify Color Format Support (VK_FORMAT_R8G8B8A8_UNORM)
    {
        const VkFormatProperties properties =
            vk::getPhysicalDeviceFormatProperties(vki, physicalDevice, VK_FORMAT_R8G8B8A8_UNORM);
        const VkFormatFeatureFlags requiredFlags =
            VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT | VK_FORMAT_FEATURE_TRANSFER_SRC_BIT;
        if ((properties.optimalTilingFeatures & requiredFlags) != requiredFlags)
            TCU_THROW(NotSupportedError,
                      "VK_FORMAT_R8G8B8A8_UNORM format not supported for required rendering/readback features");
    }

    // Verify Depth-Stencil Format Support (VK_FORMAT_D24_UNORM_S8_UINT)
    {
        const VkFormatProperties properties =
            vk::getPhysicalDeviceFormatProperties(vki, physicalDevice, VK_FORMAT_D24_UNORM_S8_UINT);
        const VkFormatFeatureFlags requiredFlags = VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT;
        if ((properties.optimalTilingFeatures & requiredFlags) != requiredFlags)
            TCU_THROW(NotSupportedError, "VK_FORMAT_D24_UNORM_S8_UINT format not supported for depth/stencil features");
    }
}

class InputAttachmentCoherencyTestInstance : public TestInstance
{
public:
    InputAttachmentCoherencyTestInstance(Context &context, InputAttachmentCoherencyTestConfig testConfig)
        : TestInstance(context)
        , m_groupParams(testConfig.groupParams)
    {
    }

    ~InputAttachmentCoherencyTestInstance(void) = default;

    tcu::TestStatus iterate(void) override
    {
        switch (m_groupParams->renderingType)
        {
        case RENDERING_TYPE_RENDERPASS_LEGACY:
            return iterateInternal<RenderpassSubpass1>();
        case RENDERING_TYPE_RENDERPASS2:
            return iterateInternal<RenderpassSubpass2>();
        default:
            TCU_THROW(InternalError, "Impossible");
        }
    }

    template <typename RenderpassSubpass>
    tcu::TestStatus iterateInternal(void)
    {
        /*
         * Input Attachment Coherency Test Architecture:
         *
         * Attachments:
         *   [0] depthImage   : Depth buffer for geometry overlap testing.
         *   [1] colorImage   : Final resolved output (cleared Black).
         *   [2] gbufferImage : Intermediate tile memory (cleared Red).
         *
         * Execution Lifecycle:
         *   RenderPassStart
         *     Subpass 0 (Opaque Geometry) Start:
         *       - Draws quad geometry; outputs Green to gbufferImage and Yellow to colorImage.
         *     Subpass 0 End
         *     Subpass 1 (G-Buffer Resolve) Start:
         *       - Reads gbufferImage via subpassLoad(); writes resolved Green to colorImage.
         *     Subpass 1 End
         *   RenderPassEnd
         *
         * Geometry Overlap & Verification Region (32x32 Framebuffer):
         *   (0,0) +----------------------------------+
         *         | Subpass 0 Quad (-1.0 to 1.0)     |  Subpass 0 covers full 32x32 viewport.
         *         | (Yellow in color, Green in tile cache) |
         *         |   (6,6) +------------------------+  Subpass 1 (-0.6 to 1.4) clips at bottom-
         *         |         | Subpass 1 Quad         |  right corner covering (6,6) to (32,32).
         *         |         |   (10,10) +--------+   |
         *         |         |           | Overlap|   |  We verify only the interior region from
         *         |         |           | 16x16  |   |  (10,10) to (25,25) to avoid edge raster
         *         |         |   (25,25) +--------+   |  pixels.
         *         +---------+------------------------+ (32,32)
         *
         * CPU Verification Pass:
         *   - Extracts 16x16 overlap subregion from colorImage and checks against expected Green.
         *   - Detects driver tile cache write-back defects if stale Yellow/Red pixels remain.
         */
        const DeviceInterface &vkd    = m_context.getDeviceInterface();
        const VkDevice device         = m_context.getDevice();
        const VkQueue queue           = m_context.getUniversalQueue();
        const uint32_t queueFamilyIdx = m_context.getUniversalQueueFamilyIndex();
        Allocator &alloc              = m_context.getDefaultAllocator();

        const uint32_t width         = 32u;
        const uint32_t height        = 32u;
        const VkExtent3D imageExtent = {width, height, 1u};

        // Overlapping region for verification (in pixel space, mapped from NDC overlap)
        const int overlapMinX = 10;
        const int overlapMaxX = 25;
        const int overlapMinY = 10;
        const int overlapMaxY = 25;

        // Create Images & Views
        VkImageCreateInfo depthImageCreateInfo = {VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
                                                  nullptr,
                                                  0u,
                                                  VK_IMAGE_TYPE_2D,
                                                  VK_FORMAT_D24_UNORM_S8_UINT,
                                                  imageExtent,
                                                  1u,
                                                  1u,
                                                  VK_SAMPLE_COUNT_1_BIT,
                                                  VK_IMAGE_TILING_OPTIMAL,
                                                  VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT |
                                                      VK_IMAGE_USAGE_INPUT_ATTACHMENT_BIT,
                                                  VK_SHARING_MODE_EXCLUSIVE,
                                                  0u,
                                                  nullptr,
                                                  VK_IMAGE_LAYOUT_UNDEFINED};
        Move<VkImage> depthImage               = createImage(vkd, device, &depthImageCreateInfo, nullptr);

        const VkFormat colorFormat = VK_FORMAT_R8G8B8A8_UNORM;

        VkImageCreateInfo colorImageCreateInfo = {
            VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
            nullptr,
            0u,
            VK_IMAGE_TYPE_2D,
            colorFormat,
            imageExtent,
            1u,
            1u,
            VK_SAMPLE_COUNT_1_BIT,
            VK_IMAGE_TILING_OPTIMAL,
            VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_INPUT_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
            VK_SHARING_MODE_EXCLUSIVE,
            0u,
            nullptr,
            VK_IMAGE_LAYOUT_UNDEFINED};
        Move<VkImage> colorImage = createImage(vkd, device, &colorImageCreateInfo, nullptr);

        VkImageCreateInfo gbufferImageCreateInfo = {VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
                                                    nullptr,
                                                    0u,
                                                    VK_IMAGE_TYPE_2D,
                                                    colorFormat,
                                                    imageExtent,
                                                    1u,
                                                    1u,
                                                    VK_SAMPLE_COUNT_1_BIT,
                                                    VK_IMAGE_TILING_OPTIMAL,
                                                    VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
                                                        VK_IMAGE_USAGE_INPUT_ATTACHMENT_BIT,
                                                    VK_SHARING_MODE_EXCLUSIVE,
                                                    0u,
                                                    nullptr,
                                                    VK_IMAGE_LAYOUT_UNDEFINED};
        Move<VkImage> gbufferImage               = createImage(vkd, device, &gbufferImageCreateInfo, nullptr);

        de::MovePtr<Allocation> depthAlloc =
            alloc.allocate(getImageMemoryRequirements(vkd, device, *depthImage), MemoryRequirement::Any);
        de::MovePtr<Allocation> colorAlloc =
            alloc.allocate(getImageMemoryRequirements(vkd, device, *colorImage), MemoryRequirement::Any);
        de::MovePtr<Allocation> gbufferAlloc =
            alloc.allocate(getImageMemoryRequirements(vkd, device, *gbufferImage), MemoryRequirement::Any);

        VK_CHECK(vkd.bindImageMemory(device, *depthImage, depthAlloc->getMemory(), depthAlloc->getOffset()));
        VK_CHECK(vkd.bindImageMemory(device, *colorImage, colorAlloc->getMemory(), colorAlloc->getOffset()));
        VK_CHECK(vkd.bindImageMemory(device, *gbufferImage, gbufferAlloc->getMemory(), gbufferAlloc->getOffset()));

        VkImageViewCreateInfo depthImageViewCreateInfo = {
            VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
            nullptr,
            0u,
            *depthImage,
            VK_IMAGE_VIEW_TYPE_2D,
            VK_FORMAT_D24_UNORM_S8_UINT,
            makeComponentMappingIdentity(),
            {VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT, 0u, 1u, 0u, 1u}};
        Move<VkImageView> depthImageView = createImageView(vkd, device, &depthImageViewCreateInfo);

        VkImageViewCreateInfo colorImageViewCreateInfo = {VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
                                                          nullptr,
                                                          0u,
                                                          *colorImage,
                                                          VK_IMAGE_VIEW_TYPE_2D,
                                                          colorFormat,
                                                          makeComponentMappingRGBA(),
                                                          {VK_IMAGE_ASPECT_COLOR_BIT, 0u, 1u, 0u, 1u}};
        Move<VkImageView> colorImageView               = createImageView(vkd, device, &colorImageViewCreateInfo);

        VkImageViewCreateInfo gbufferImageViewCreateInfo = {VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
                                                            nullptr,
                                                            0u,
                                                            *gbufferImage,
                                                            VK_IMAGE_VIEW_TYPE_2D,
                                                            colorFormat,
                                                            makeComponentMappingRGBA(),
                                                            {VK_IMAGE_ASPECT_COLOR_BIT, 0u, 1u, 0u, 1u}};
        Move<VkImageView> gbufferImageView               = createImageView(vkd, device, &gbufferImageViewCreateInfo);

        Move<VkBuffer> resultBuffer               = createBuffer(vkd, device, colorFormat, width, height);
        de::MovePtr<Allocation> resultBufferAlloc = createBufferMemory(vkd, device, alloc, *resultBuffer);

        // Vertex Data
        const tcu::Vec4 subpass0Vertices[6] = {
            tcu::Vec4(-1.0f, -1.0f, 0.0665f, 1.0f), // (top-left)
            tcu::Vec4(1.0f, 1.0f, 0.0665f, 1.0f),   // (bottom-right)
            tcu::Vec4(1.0f, -1.0f, 0.0665f, 1.0f),  // (top-right)

            tcu::Vec4(-1.0f, -1.0f, 0.0665f, 1.0f), // (top-left)
            tcu::Vec4(-1.0f, 1.0f, 0.0665f, 1.0f),  // (bottom-left)
            tcu::Vec4(1.0f, 1.0f, 0.0665f, 1.0f)    // (bottom-right)
        };

        const tcu::Vec4 subpass1Vertices[6] = {
            tcu::Vec4(-0.6f, -0.6f, 0.0857f, 1.0f), // (top-left)
            tcu::Vec4(1.4f, 1.4f, 0.0857f, 1.0f),   // (bottom-right)
            tcu::Vec4(1.4f, -0.6f, 0.0857f, 1.0f),  // (top-right)

            tcu::Vec4(-0.6f, -0.6f, 0.0857f, 1.0f), // (top-left)
            tcu::Vec4(-0.6f, 1.4f, 0.0857f, 1.0f),  // (bottom-left)
            tcu::Vec4(1.4f, 1.4f, 0.0857f, 1.0f)    // (bottom-right)
        };

        const VkDeviceSize vertexDataSize = static_cast<VkDeviceSize>(sizeof(tcu::Vec4) * 6);

        // Subpass 0 VB
        const VkBufferCreateInfo vbCreateInfo0 = {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
                                                  nullptr,
                                                  0u,
                                                  vertexDataSize,
                                                  VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,
                                                  VK_SHARING_MODE_EXCLUSIVE,
                                                  0u,
                                                  nullptr};
        Move<VkBuffer> vertexBuffer0           = createBuffer(vkd, device, &vbCreateInfo0);
        de::MovePtr<Allocation> vertexBufferAlloc0 =
            alloc.allocate(getBufferMemoryRequirements(vkd, device, *vertexBuffer0), MemoryRequirement::HostVisible);
        VK_CHECK(vkd.bindBufferMemory(device, *vertexBuffer0, vertexBufferAlloc0->getMemory(),
                                      vertexBufferAlloc0->getOffset()));
        std::memcpy(static_cast<uint8_t *>(vertexBufferAlloc0->getHostPtr()) + vertexBufferAlloc0->getOffset(),
                    subpass0Vertices, static_cast<size_t>(vertexDataSize));
        flushAlloc(vkd, device, *vertexBufferAlloc0);

        // Subpass 1 VB
        Move<VkBuffer> vertexBuffer1 = createBuffer(vkd, device, &vbCreateInfo0);
        de::MovePtr<Allocation> vertexBufferAlloc1 =
            alloc.allocate(getBufferMemoryRequirements(vkd, device, *vertexBuffer1), MemoryRequirement::HostVisible);
        VK_CHECK(vkd.bindBufferMemory(device, *vertexBuffer1, vertexBufferAlloc1->getMemory(),
                                      vertexBufferAlloc1->getOffset()));
        std::memcpy(static_cast<uint8_t *>(vertexBufferAlloc1->getHostPtr()) + vertexBufferAlloc1->getOffset(),
                    subpass1Vertices, static_cast<size_t>(vertexDataSize));
        flushAlloc(vkd, device, *vertexBufferAlloc1);

        // Descriptor Sets
        Move<VkDescriptorSetLayout> descriptorSetLayout =
            DescriptorSetLayoutBuilder()
                .addSingleBinding(VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT, VK_SHADER_STAGE_FRAGMENT_BIT)
                .build(vkd, device);

        Move<VkDescriptorPool> descriptorPool =
            DescriptorPoolBuilder()
                .addType(VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT, 1u)
                .build(vkd, device, VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT, 1u);

        Move<VkDescriptorSet> descriptorSet = makeDescriptorSet(vkd, device, *descriptorPool, *descriptorSetLayout);

        VkImageLayout inputAttachmentLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        VkDescriptorImageInfo descImageInfo =
            makeDescriptorImageInfo(VK_NULL_HANDLE, *gbufferImageView, inputAttachmentLayout);
        DescriptorSetUpdateBuilder()
            .writeSingle(*descriptorSet, DescriptorSetUpdateBuilder::Location::binding(0u),
                         VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT, &descImageInfo)
            .update(vkd, device);

        PipelineLayoutWrapper geometryPipelineLayout(m_groupParams->pipelineConstructionType, vkd, device);
        PipelineLayoutWrapper resolvePipelineLayout(m_groupParams->pipelineConstructionType, vkd, device,
                                                    *descriptorSetLayout);

        // Create Render Pass
        std::vector<vkt::renderpass::Attachment> renderPassAttachments;
        renderPassAttachments.push_back(vkt::renderpass::Attachment(
            VK_FORMAT_D24_UNORM_S8_UINT, VK_SAMPLE_COUNT_1_BIT, VK_ATTACHMENT_LOAD_OP_CLEAR,
            VK_ATTACHMENT_STORE_OP_STORE, VK_ATTACHMENT_LOAD_OP_CLEAR, VK_ATTACHMENT_STORE_OP_STORE,
            VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL));
        renderPassAttachments.push_back(vkt::renderpass::Attachment(
            colorFormat, VK_SAMPLE_COUNT_1_BIT, VK_ATTACHMENT_LOAD_OP_CLEAR, VK_ATTACHMENT_STORE_OP_STORE,
            VK_ATTACHMENT_LOAD_OP_DONT_CARE, VK_ATTACHMENT_STORE_OP_DONT_CARE, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
            VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL));
        renderPassAttachments.push_back(vkt::renderpass::Attachment(
            colorFormat, VK_SAMPLE_COUNT_1_BIT, VK_ATTACHMENT_LOAD_OP_CLEAR, VK_ATTACHMENT_STORE_OP_DONT_CARE,
            VK_ATTACHMENT_LOAD_OP_DONT_CARE, VK_ATTACHMENT_STORE_OP_DONT_CARE, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
            VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL));

        std::vector<vkt::renderpass::Subpass> subpasses;
        // Subpass 0: Opaque Geometry
        std::vector<vkt::renderpass::AttachmentReference> subpass0_color;
        subpass0_color.push_back(vkt::renderpass::AttachmentReference(2, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                                                                      VK_IMAGE_ASPECT_COLOR_BIT));
        subpass0_color.push_back(vkt::renderpass::AttachmentReference(1, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                                                                      VK_IMAGE_ASPECT_COLOR_BIT));
        subpasses.push_back(vkt::renderpass::Subpass(
            VK_PIPELINE_BIND_POINT_GRAPHICS, 0u, std::vector<vkt::renderpass::AttachmentReference>(), subpass0_color,
            std::vector<vkt::renderpass::AttachmentReference>(),
            vkt::renderpass::AttachmentReference(0, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
                                                 VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT),
            std::vector<uint32_t>()));

        // Subpass 1: G-Buffer Resolve
        std::vector<vkt::renderpass::AttachmentReference> subpass1_input;
        subpass1_input.push_back(vkt::renderpass::AttachmentReference(2, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                                                                      VK_IMAGE_ASPECT_COLOR_BIT));
        std::vector<vkt::renderpass::AttachmentReference> subpass1_color;
        subpass1_color.push_back(vkt::renderpass::AttachmentReference(1, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                                                                      VK_IMAGE_ASPECT_COLOR_BIT));
        subpasses.push_back(vkt::renderpass::Subpass(
            VK_PIPELINE_BIND_POINT_GRAPHICS, 0u, subpass1_input, subpass1_color,
            std::vector<vkt::renderpass::AttachmentReference>(),
            vkt::renderpass::AttachmentReference(0, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
                                                 VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT),
            std::vector<uint32_t>()));

        std::vector<vkt::renderpass::SubpassDependency> dependencies;
        // Subpass dependency between subpass 0 and subpass 1
        dependencies.push_back(vkt::renderpass::SubpassDependency(
            0, 1, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
            VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT |
                VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT,
            VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
            VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT |
                VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT | VK_ACCESS_INPUT_ATTACHMENT_READ_BIT,
            VK_DEPENDENCY_BY_REGION_BIT));

        Move<VkRenderPass> renderPass =
            createRenderPass(vkd, device, vkt::renderpass::RenderPass(renderPassAttachments, subpasses, dependencies),
                             m_groupParams->renderingType);

        const VkImageView framebufferAttachments[]          = {*depthImageView, *colorImageView, *gbufferImageView};
        const VkFramebufferCreateInfo framebufferCreateInfo = {VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO,
                                                               nullptr,
                                                               0u,
                                                               *renderPass,
                                                               3u,
                                                               framebufferAttachments,
                                                               width,
                                                               height,
                                                               1u};
        Move<VkFramebuffer> framebuffer                     = createFramebuffer(vkd, device, &framebufferCreateInfo);

        // Create Pipelines
        const ShaderWrapper vertexShaderModule(vkd, device, m_context.getBinaryCollection().get("vert"), 0u);
        const ShaderWrapper fragOpaqueModule(vkd, device, m_context.getBinaryCollection().get("frag_opaque"), 0u);
        const ShaderWrapper fragResolveModule(vkd, device, m_context.getBinaryCollection().get("frag_resolve"), 0u);

        const VkVertexInputBindingDescription vertexInputBindingDescription = {
            0u, static_cast<uint32_t>(sizeof(tcu::Vec4)), VK_VERTEX_INPUT_RATE_VERTEX};

        const VkVertexInputAttributeDescription vertexInputAttributeDescription = {
            0u, 0u,
            VK_FORMAT_R32G32B32A32_SFLOAT, // Vertex format matches 4D float input
            0u};

        const VkPipelineVertexInputStateCreateInfo vertexInputState = {
            VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO,
            nullptr,
            0u,
            1u,
            &vertexInputBindingDescription,
            1u,
            &vertexInputAttributeDescription};

        const std::vector<VkViewport> viewports{makeViewport(width, height)};
        const std::vector<VkRect2D> scissors{makeRect2D(width, height)};

        const VkPipelineColorBlendAttachmentState colorBlendAttachmentState0 = {
            VK_FALSE,
            VK_BLEND_FACTOR_ONE,
            VK_BLEND_FACTOR_ZERO,
            VK_BLEND_OP_ADD,
            VK_BLEND_FACTOR_ONE,
            VK_BLEND_FACTOR_ZERO,
            VK_BLEND_OP_ADD,
            VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT};
        const VkPipelineColorBlendAttachmentState colorBlendAttachments0[] = {colorBlendAttachmentState0,
                                                                              colorBlendAttachmentState0};
        const VkPipelineColorBlendStateCreateInfo colorBlendState0         = {
            VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
            nullptr,
            0u,
            VK_FALSE,
            VK_LOGIC_OP_CLEAR,
            2u,
            colorBlendAttachments0,
            {0.0f, 0.0f, 0.0f, 0.0f}};

        const VkPipelineColorBlendStateCreateInfo colorBlendState1 = {
            VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
            nullptr,
            0u,
            VK_FALSE,
            VK_LOGIC_OP_CLEAR,
            1u,
            &colorBlendAttachmentState0,
            {0.0f, 0.0f, 0.0f, 0.0f}};

        const VkPipelineDepthStencilStateCreateInfo depthStencilState = {
            VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO,
            nullptr,
            0u,
            VK_TRUE,
            VK_TRUE,
            VK_COMPARE_OP_GREATER_OR_EQUAL, // Reversed depth comparison
            VK_FALSE,
            VK_FALSE,
            {},
            {},
            0.0f,
            1.0f};

        const VkPipelineRasterizationStateCreateInfo rasterizationState = {
            VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
            nullptr,
            0u,
            VK_FALSE,
            VK_FALSE,
            VK_POLYGON_MODE_FILL,
            VK_CULL_MODE_BACK_BIT,
            VK_FRONT_FACE_COUNTER_CLOCKWISE,
            VK_FALSE,
            0.0f,
            0.0f,
            0.0f,
            1.0f};

        GraphicsPipelineWrapper geometryPipeline(m_context.getInstanceInterface(), vkd, m_context.getPhysicalDevice(),
                                                 device, m_context.getDeviceExtensions(),
                                                 m_groupParams->pipelineConstructionType);
        geometryPipeline.setDefaultMultisampleState()
            .setDefaultTopology(VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST)
            .setupVertexInputState(&vertexInputState)
            .setupPreRasterizationShaderState(viewports, scissors, geometryPipelineLayout, *renderPass, 0u,
                                              vertexShaderModule, &rasterizationState)
            .setupFragmentShaderState(geometryPipelineLayout, *renderPass, 0u, fragOpaqueModule, &depthStencilState)
            .setupFragmentOutputState(*renderPass, 0u, &colorBlendState0)
            .setMonolithicPipelineLayout(geometryPipelineLayout)
            .buildPipeline();

        GraphicsPipelineWrapper resolvePipeline(m_context.getInstanceInterface(), vkd, m_context.getPhysicalDevice(),
                                                device, m_context.getDeviceExtensions(),
                                                m_groupParams->pipelineConstructionType);
        resolvePipeline.setDefaultMultisampleState()
            .setDefaultTopology(VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST)
            .setupVertexInputState(&vertexInputState)
            .setupPreRasterizationShaderState(viewports, scissors, resolvePipelineLayout, *renderPass, 1u,
                                              vertexShaderModule, &rasterizationState)
            .setupFragmentShaderState(resolvePipelineLayout, *renderPass, 1u, fragResolveModule, &depthStencilState)
            .setupFragmentOutputState(*renderPass, 1u, &colorBlendState1)
            .setMonolithicPipelineLayout(resolvePipelineLayout)
            .buildPipeline();

        CommandPoolWithBuffer cmd(vkd, device, queueFamilyIdx);
        const VkCommandBuffer cmdBuffer = *cmd.cmdBuffer;

        const typename RenderpassSubpass::SubpassBeginInfo subpassBeginInfo(nullptr, VK_SUBPASS_CONTENTS_INLINE);
        const typename RenderpassSubpass::SubpassEndInfo subpassEndInfo(nullptr);

        VkClearValue clearValues[3];
        clearValues[0].depthStencil = {0.0f, 0u};                 // Reversed depth clear value
        clearValues[1].color        = {{0.0f, 0.0f, 0.0f, 1.0f}}; // Black resolved output clear
        clearValues[2].color        = {{1.0f, 0.0f, 0.0f, 1.0f}}; // Initial red G-Buffer clear

        beginCommandBuffer(vkd, cmdBuffer);

        // Transition image layouts from UNDEFINED to initial optimal states
        VkImageMemoryBarrier initialBarriers[3];
        initialBarriers[0] = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
                              nullptr,
                              0u,
                              VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
                              VK_IMAGE_LAYOUT_UNDEFINED,
                              VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
                              VK_QUEUE_FAMILY_IGNORED,
                              VK_QUEUE_FAMILY_IGNORED,
                              *depthImage,
                              {VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT, 0u, 1u, 0u, 1u}};
        initialBarriers[1] = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
                              nullptr,
                              0u,
                              VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                              VK_IMAGE_LAYOUT_UNDEFINED,
                              VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                              VK_QUEUE_FAMILY_IGNORED,
                              VK_QUEUE_FAMILY_IGNORED,
                              *colorImage,
                              {VK_IMAGE_ASPECT_COLOR_BIT, 0u, 1u, 0u, 1u}};
        initialBarriers[2] = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
                              nullptr,
                              0u,
                              VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                              VK_IMAGE_LAYOUT_UNDEFINED,
                              VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                              VK_QUEUE_FAMILY_IGNORED,
                              VK_QUEUE_FAMILY_IGNORED,
                              *gbufferImage,
                              {VK_IMAGE_ASPECT_COLOR_BIT, 0u, 1u, 0u, 1u}};
        vkd.cmdPipelineBarrier(cmdBuffer, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_ALL_GRAPHICS_BIT, 0u, 0u,
                               nullptr, 0u, nullptr, 3u, initialBarriers);

        const VkRenderPassBeginInfo beginInfo = {VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO,
                                                 nullptr,
                                                 *renderPass,
                                                 *framebuffer,
                                                 {{0u, 0u}, {width, height}},
                                                 3u,
                                                 clearValues};

        RenderpassSubpass::cmdBeginRenderPass(vkd, cmdBuffer, &beginInfo, &subpassBeginInfo);

        // Subpass 0: Draw Green Opaque Geometry
        geometryPipeline.bind(cmdBuffer);
        const VkDeviceSize vbOffset = 0;
        vkd.cmdBindVertexBuffers(cmdBuffer, 0u, 1u, &vertexBuffer0.get(), &vbOffset);
        vkd.cmdDraw(cmdBuffer, 6u, 1u, 0u, 0u);

        // Subpass 1: Resolve G-Buffer (expects Green)
        RenderpassSubpass::cmdNextSubpass(vkd, cmdBuffer, &subpassBeginInfo, &subpassEndInfo);
        resolvePipeline.bind(cmdBuffer);
        vkd.cmdBindVertexBuffers(cmdBuffer, 0u, 1u, &vertexBuffer1.get(), &vbOffset);
        vkd.cmdBindDescriptorSets(cmdBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, resolvePipelineLayout.get(), 0u, 1u,
                                  &descriptorSet.get(), 0u, nullptr);
        vkd.cmdDraw(cmdBuffer, 6u, 1u, 0u, 0u);

        RenderpassSubpass::cmdEndRenderPass(vkd, cmdBuffer, &subpassEndInfo);

        // Copy resolved color attachment to staging buffer using builtin helper (which also emits post-copy buffer memory barrier)
        copyImageToBuffer(vkd, cmdBuffer, *colorImage, *resultBuffer, tcu::IVec2(width, height));

        endCommandBuffer(vkd, cmdBuffer);

        // Submit the recorded command buffer to the graphics queue
        VkCommandBuffer commandBuffers[] = {cmdBuffer};
        const VkSubmitInfo submitInfo    = {
            VK_STRUCTURE_TYPE_SUBMIT_INFO, nullptr, 0u, nullptr, nullptr, 1u, commandBuffers, 0u, nullptr};

        const Unique<VkFence> fence(createFence(vkd, device));
        VK_CHECK(vkd.queueSubmit(queue, 1u, &submitInfo, *fence));
        waitForFence(vkd, device, *fence);

        invalidateAlloc(vkd, device, *resultBufferAlloc);

        const tcu::TextureFormat tcuFormat = mapVkFormat(colorFormat);
        tcu::ConstPixelBufferAccess resultAccess(tcuFormat, width, height, 1u,
                                                 static_cast<uint8_t *>(resultBufferAlloc->getHostPtr()) +
                                                     resultBufferAlloc->getOffset());

        const tcu::Vec4 expectedColor(0.0f, 1.0f, 0.0f, 1.0f); // Expected final resolved color is Green
        const tcu::Vec4 threshold(0.02f, 0.02f, 0.02f, 0.02f);

        // Verify overlapping region
        const tcu::ConstPixelBufferAccess overlapAccess = tcu::getSubregion(
            resultAccess, overlapMinX, overlapMinY, 0, overlapMaxX - overlapMinX + 1, overlapMaxY - overlapMinY + 1, 1);
        if (!tcu::floatThresholdCompare(m_context.getTestContext().getLog(), "Result", "Image comparison result",
                                        expectedColor, overlapAccess, threshold, tcu::COMPARE_LOG_ON_ERROR))
        {
            return tcu::TestStatus::fail(
                "Resolved color attachment holds corrupted pixels (stale cache read detected)");
        }

        return tcu::TestStatus::pass("Pass");
    }

private:
    SharedGroupParams m_groupParams;
};

std::string formatToName(VkFormat format)
{
    const std::string formatStr = de::toString(format);
    const std::string prefix    = "VK_FORMAT_";

    DE_ASSERT(formatStr.substr(0, prefix.length()) == prefix);

    return de::toLower(formatStr.substr(prefix.length()));
}

constexpr uint32_t kMsaaSelfDepSize = 16u;

struct MsaaSelfDepParams
{
    SharedGroupParams groupParams;
    bool lazilyAllocated;
};

VkImageCreateInfo makeMsaaAttachmentImageInfo(VkExtent3D extent, VkFormat format, VkSampleCountFlagBits samples,
                                              VkImageUsageFlags usage, bool lazilyAllocated)
{
    VkImageCreateInfo info = initVulkanStructure();
    info.imageType         = VK_IMAGE_TYPE_2D;
    info.format            = format;
    info.extent            = extent;
    info.mipLevels         = 1u;
    info.arrayLayers       = 1u;
    info.samples           = samples;
    info.tiling            = VK_IMAGE_TILING_OPTIMAL;
    info.usage = usage | (lazilyAllocated ? VK_IMAGE_USAGE_TRANSIENT_ATTACHMENT_BIT : (VkImageUsageFlagBits)0);
    return info;
}

VkFormat findSupportedMsaaDepthStencilFormat(const InstanceInterface &vki, VkPhysicalDevice physDev,
                                             bool lazilyAllocated)
{
    const VkFormat formats[] = {VK_FORMAT_D32_SFLOAT_S8_UINT, VK_FORMAT_D24_UNORM_S8_UINT, VK_FORMAT_D16_UNORM_S8_UINT};
    const VkImageUsageFlags usage =
        VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT |
        (lazilyAllocated ? VK_IMAGE_USAGE_TRANSIENT_ATTACHMENT_BIT : (VkImageUsageFlagBits)0);
    for (VkFormat fmt : formats)
    {
        VkImageFormatProperties props;
        if (vki.getPhysicalDeviceImageFormatProperties(physDev, fmt, VK_IMAGE_TYPE_2D, VK_IMAGE_TILING_OPTIMAL, usage,
                                                       0u, &props) == VK_SUCCESS &&
            (props.sampleCounts & VK_SAMPLE_COUNT_4_BIT) != 0u)
            return fmt;
    }
    TCU_THROW(NotSupportedError, "4x MSAA depth/stencil attachment not supported");
}

void checkMsaaSubpassSelfDependencySupport(Context &context, MsaaSelfDepParams params)
{
    const InstanceInterface &vki   = context.getInstanceInterface();
    const VkPhysicalDevice physDev = context.getPhysicalDevice();

    checkPipelineConstructionRequirements(vki, physDev, params.groupParams->pipelineConstructionType);
    if (params.groupParams->renderingType == RENDERING_TYPE_RENDERPASS2)
        context.requireDeviceFunctionality("VK_KHR_create_renderpass2");

    if (params.lazilyAllocated && getCompatibleMemoryTypes(getPhysicalDeviceMemoryProperties(vki, physDev),
                                                           MemoryRequirement::LazilyAllocated) == 0u)
        TCU_THROW(NotSupportedError, "Lazily allocated memory not supported");

    checkImageSupport(
        vki, physDev,
        makeMsaaAttachmentImageInfo(
            makeExtent3D(kMsaaSelfDepSize, kMsaaSelfDepSize, 1u), VK_FORMAT_R8G8B8A8_UNORM, VK_SAMPLE_COUNT_4_BIT,
            VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_INPUT_ATTACHMENT_BIT, params.lazilyAllocated));

    (void)findSupportedMsaaDepthStencilFormat(vki, physDev, params.lazilyAllocated);
}

void initMsaaSubpassSelfDependencyPrograms(vk::SourceCollections &dst, MsaaSelfDepParams params)
{
    DE_UNREF(params);
    // The first draw uses firstInstance = 0 (gl_InstanceIndex == 0, z = 0.75).
    // The second draw uses firstInstance = 1 (gl_InstanceIndex == 1, z = 0.5),
    // which is nearer than 0.75 so VK_COMPARE_OP_LESS_OR_EQUAL passes.
    dst.glslSources.add("vert") << glu::VertexSource(
        "#version 450\n"
        "void main (void) {\n"
        "    vec2 pos = vec2((gl_VertexIndex << 1) & 2, gl_VertexIndex & 2) * 2.0 - 1.0;\n"
        "    gl_Position = vec4(pos, (gl_InstanceIndex == 0) ? 0.75 : 0.5, 1.0);\n"
        "}\n");
    dst.glslSources.add("frag_pre_barrier")
        << glu::FragmentSource("#version 450\n"
                               "layout(location = 0) out highp vec4 outColor;\n"
                               "void main (void) { outColor = vec4(0.0, 102.0 / 255.0, 0.0, 1.0); }\n");
    // Reading sample 0 only is fine since the first draw covers the whole pixel and all four samples are equal.
    dst.glslSources.add("frag_post_barrier") << glu::FragmentSource(
        "#version 450\n"
        "layout(input_attachment_index = 0, set = 0, binding = 0) uniform highp subpassInputMS uInput;\n"
        "layout(location = 0) out highp vec4 outColor;\n"
        "void main (void) { outColor = subpassLoad(uInput, 0) + vec4(0.0, 153.0 / 255.0, 0.0, 0.0); }\n");
}

tcu::TestStatus testMsaaSubpassSelfDependency(Context &context, MsaaSelfDepParams params)
{
    const InstanceInterface &vki        = context.getInstanceInterface();
    const DeviceInterface &vkd          = context.getDeviceInterface();
    const VkPhysicalDevice physDev      = context.getPhysicalDevice();
    const VkDevice device               = context.getDevice();
    Allocator &allocator                = context.getDefaultAllocator();
    const uint32_t size                 = kMsaaSelfDepSize;
    const VkExtent3D extent             = makeExtent3D(size, size, 1u);
    const VkFormat colorFormat          = VK_FORMAT_R8G8B8A8_UNORM;
    const VkSampleCountFlagBits samples = VK_SAMPLE_COUNT_4_BIT;
    const VkFormat dsFormat             = findSupportedMsaaDepthStencilFormat(vki, physDev, params.lazilyAllocated);
    const MemoryRequirement memReq =
        params.lazilyAllocated ? MemoryRequirement::LazilyAllocated : MemoryRequirement::Any;

    const ImageWithMemory msaaColorImage(
        vkd, device, allocator,
        makeMsaaAttachmentImageInfo(extent, colorFormat, samples,
                                    VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_INPUT_ATTACHMENT_BIT,
                                    params.lazilyAllocated),
        memReq);
    const Move<VkImageView> msaaColorView =
        makeImageView(vkd, device, *msaaColorImage, VK_IMAGE_VIEW_TYPE_2D, colorFormat,
                      makeImageSubresourceRange(VK_IMAGE_ASPECT_COLOR_BIT, 0u, 1u, 0u, 1u));

    const ImageWithBuffer resolveColorImage(vkd, device, allocator, extent, colorFormat,
                                            VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
                                            VK_IMAGE_TYPE_2D);
    zeroBuffer(vkd, device, resolveColorImage.getBufferAllocation(), resolveColorImage.getBufferSize());

    const ImageWithMemory msaaDsImage(vkd, device, allocator,
                                      makeMsaaAttachmentImageInfo(extent, dsFormat, samples,
                                                                  VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT,
                                                                  params.lazilyAllocated),
                                      memReq);
    const Move<VkImageView> msaaDsView = makeImageView(
        vkd, device, *msaaDsImage, VK_IMAGE_VIEW_TYPE_2D, dsFormat,
        makeImageSubresourceRange(VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT, 0u, 1u, 0u, 1u));

    const vector<Attachment> attachments{
        Attachment(colorFormat, samples, VK_ATTACHMENT_LOAD_OP_CLEAR, VK_ATTACHMENT_STORE_OP_DONT_CARE,
                   VK_ATTACHMENT_LOAD_OP_DONT_CARE, VK_ATTACHMENT_STORE_OP_DONT_CARE, VK_IMAGE_LAYOUT_UNDEFINED,
                   VK_IMAGE_LAYOUT_GENERAL),
        Attachment(colorFormat, VK_SAMPLE_COUNT_1_BIT, VK_ATTACHMENT_LOAD_OP_DONT_CARE, VK_ATTACHMENT_STORE_OP_STORE,
                   VK_ATTACHMENT_LOAD_OP_DONT_CARE, VK_ATTACHMENT_STORE_OP_DONT_CARE, VK_IMAGE_LAYOUT_UNDEFINED,
                   VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL),
        Attachment(dsFormat, samples, VK_ATTACHMENT_LOAD_OP_CLEAR, VK_ATTACHMENT_STORE_OP_DONT_CARE,
                   VK_ATTACHMENT_LOAD_OP_CLEAR, VK_ATTACHMENT_STORE_OP_DONT_CARE, VK_IMAGE_LAYOUT_UNDEFINED,
                   VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL)};

    const vector<Subpass> subpasses{Subpass(
        VK_PIPELINE_BIND_POINT_GRAPHICS, 0u,
        vector<AttachmentReference>{AttachmentReference(0u, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_ASPECT_COLOR_BIT)},
        vector<AttachmentReference>{AttachmentReference(0u, VK_IMAGE_LAYOUT_GENERAL)},
        vector<AttachmentReference>{AttachmentReference(1u, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL)},
        AttachmentReference(2u, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL), vector<uint32_t>())};

    const VkPipelineStageFlags srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    const VkPipelineStageFlags dstStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
    const VkAccessFlags srcAccessMask       = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    const VkAccessFlags dstAccessMask       = VK_ACCESS_INPUT_ATTACHMENT_READ_BIT;
    const vector<SubpassDependency> deps{SubpassDependency(0u, 0u, srcStageMask, dstStageMask, srcAccessMask,
                                                           dstAccessMask, VK_DEPENDENCY_BY_REGION_BIT)};

    const Move<VkRenderPass> renderPass =
        createRenderPass(vkd, device, RenderPass(attachments, subpasses, deps), params.groupParams->renderingType);
    const VkImageView fbAttachments[] = {*msaaColorView, resolveColorImage.getImageView(), *msaaDsView};
    const Move<VkFramebuffer> fb =
        makeFramebuffer(vkd, device, *renderPass, DE_LENGTH_OF_ARRAY(fbAttachments), fbAttachments, size, size);

    const Move<VkDescriptorSetLayout> descSetLayout =
        DescriptorSetLayoutBuilder()
            .addSingleBinding(VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT, VK_SHADER_STAGE_FRAGMENT_BIT)
            .build(vkd, device);
    const Move<VkDescriptorPool> descPool =
        DescriptorPoolBuilder()
            .addType(VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT, 1u)
            .build(vkd, device, VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT, 1u);
    const Move<VkDescriptorSet> descSet = makeDescriptorSet(vkd, device, *descPool, *descSetLayout);
    const VkDescriptorImageInfo inputImageInfo =
        makeDescriptorImageInfo(VK_NULL_HANDLE, *msaaColorView, VK_IMAGE_LAYOUT_GENERAL);
    DescriptorSetUpdateBuilder()
        .writeSingle(*descSet, DescriptorSetUpdateBuilder::Location::binding(0u), VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT,
                     &inputImageInfo)
        .update(vkd, device);

    const PipelineLayoutWrapper pipelineLayout(params.groupParams->pipelineConstructionType, vkd, device,
                                               *descSetLayout);
    const ShaderWrapper vertShader(vkd, device, context.getBinaryCollection().get("vert"), 0u);
    const ShaderWrapper fragPreShader(vkd, device, context.getBinaryCollection().get("frag_pre_barrier"), 0u);
    const ShaderWrapper fragPostShader(vkd, device, context.getBinaryCollection().get("frag_post_barrier"), 0u);

    const vector<VkViewport> viewports{makeViewport(size, size)};
    const vector<VkRect2D> scissors{makeRect2D(size, size)};
    const VkPipelineVertexInputStateCreateInfo vertexInputState = initVulkanStructure();
    VkPipelineMultisampleStateCreateInfo multisampleState       = initVulkanStructure();
    multisampleState.rasterizationSamples                       = samples;

    const auto buildPipeline =
        [&](GraphicsPipelineWrapper &pipeline, const ShaderWrapper &fragShader, VkCompareOp stencilCompareOp)
    {
        const VkStencilOpState stencilState = {
            VK_STENCIL_OP_KEEP, VK_STENCIL_OP_REPLACE, VK_STENCIL_OP_KEEP, stencilCompareOp, 0xFFu, 0xFFu, 1u};
        VkPipelineDepthStencilStateCreateInfo dsState = initVulkanStructure();
        dsState.depthTestEnable                       = VK_TRUE;
        dsState.depthWriteEnable                      = VK_TRUE;
        dsState.depthCompareOp                        = VK_COMPARE_OP_LESS_OR_EQUAL;
        dsState.stencilTestEnable                     = VK_TRUE;
        dsState.front                                 = stencilState;
        dsState.back                                  = stencilState;
        dsState.maxDepthBounds                        = 1.0f;
        pipeline.setDefaultRasterizationState()
            .setDefaultColorBlendState()
            .setupVertexInputState(&vertexInputState)
            .setupPreRasterizationShaderState(viewports, scissors, pipelineLayout, *renderPass, 0u, vertShader)
            .setupFragmentShaderState(pipelineLayout, *renderPass, 0u, fragShader, &dsState, &multisampleState)
            .setupFragmentOutputState(*renderPass, 0u, nullptr, &multisampleState)
            .setMonolithicPipelineLayout(pipelineLayout)
            .buildPipeline();
    };

    GraphicsPipelineWrapper pipelinePre(vki, vkd, physDev, device, context.getDeviceExtensions(),
                                        params.groupParams->pipelineConstructionType);
    GraphicsPipelineWrapper pipelinePost(vki, vkd, physDev, device, context.getDeviceExtensions(),
                                         params.groupParams->pipelineConstructionType);
    buildPipeline(pipelinePre, fragPreShader, VK_COMPARE_OP_ALWAYS);
    buildPipeline(pipelinePost, fragPostShader, VK_COMPARE_OP_EQUAL);

    const CommandPoolWithBuffer cmd(vkd, device, context.getUniversalQueueFamilyIndex());
    beginCommandBuffer(vkd, *cmd.cmdBuffer);

    const VkClearValue clearValues[]        = {makeClearValueColor(Vec4(0.0f, 0.0f, 0.0f, 1.0f)),
                                               makeClearValueColor(Vec4(0.0f, 0.0f, 0.0f, 1.0f)),
                                               makeClearValueDepthStencil(1.0f, 0u)};
    const VkRenderPassBeginInfo rpBeginInfo = {
        VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, nullptr,     *renderPass, *fb, makeRect2D(size, size),
        DE_LENGTH_OF_ARRAY(clearValues),          clearValues,
    };
    const bool useRenderPass2 = (params.groupParams->renderingType == RENDERING_TYPE_RENDERPASS2);
    if (useRenderPass2)
    {
        const SubpassBeginInfo2 subpassBeginInfo(nullptr, VK_SUBPASS_CONTENTS_INLINE);
        RenderpassSubpass2::cmdBeginRenderPass(vkd, *cmd.cmdBuffer, &rpBeginInfo, &subpassBeginInfo);
    }
    else
    {
        vkd.cmdBeginRenderPass(*cmd.cmdBuffer, &rpBeginInfo, VK_SUBPASS_CONTENTS_INLINE);
    }

    pipelinePre.bind(*cmd.cmdBuffer);
    vkd.cmdDraw(*cmd.cmdBuffer, 3u, 1u, 0u, 0u);

    const VkMemoryBarrier selfDepBarrier = makeMemoryBarrier(srcAccessMask, dstAccessMask);
    vkd.cmdPipelineBarrier(*cmd.cmdBuffer, srcStageMask, dstStageMask, VK_DEPENDENCY_BY_REGION_BIT, 1u, &selfDepBarrier,
                           0u, nullptr, 0u, nullptr);

    pipelinePost.bind(*cmd.cmdBuffer);
    vkd.cmdBindDescriptorSets(*cmd.cmdBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, *pipelineLayout, 0u, 1u, &*descSet, 0u,
                              nullptr);
    // firstInstance = 1 selects z = 0.5 in the vertex shader so VK_COMPARE_OP_LESS_OR_EQUAL passes against 0.75.
    vkd.cmdDraw(*cmd.cmdBuffer, 3u, 1u, 0u, 1u);

    if (useRenderPass2)
    {
        const SubpassEndInfo2 subpassEndInfo(nullptr);
        RenderpassSubpass2::cmdEndRenderPass(vkd, *cmd.cmdBuffer, &subpassEndInfo);
    }
    else
    {
        vkd.cmdEndRenderPass(*cmd.cmdBuffer);
    }

    copyImageToBuffer(vkd, *cmd.cmdBuffer, resolveColorImage.getImage(), resolveColorImage.getBuffer(),
                      tcu::IVec2(size, size));

    endCommandBuffer(vkd, *cmd.cmdBuffer);
    submitCommandsAndWait(vkd, device, context.getUniversalQueue(), *cmd.cmdBuffer);
    invalidateAlloc(vkd, device, resolveColorImage.getBufferAllocation());

    const ConstPixelBufferAccess resultAccess(mapVkFormat(colorFormat), size, size, 1,
                                              resolveColorImage.getBufferAllocation().getHostPtr());
    if (!tcu::floatThresholdCompare(context.getTestContext().getLog(), "Rendered result", "",
                                    Vec4(0.0f, 1.0f, 0.0f, 1.0f), resultAccess, Vec4(0.02f), tcu::COMPARE_LOG_ON_ERROR))
        return tcu::TestStatus::fail("Image compare failed");

    return tcu::TestStatus::pass("Pass");
}

void initTests(tcu::TestCaseGroup *group, const renderpass::SharedGroupParams groupParams)
{
    using SubpassSupport                        = FunctionSupport1<SubpassTestConfig>::Args;
    using SubpassSelfDependencyBackwardsSupport = FunctionSupport1<SubpassSelfDependencyBackwardsTestConfig>::Args;
    using ExternalSupport                       = FunctionSupport1<ExternalTestConfig>::Args;
    using SeparateChannelsSupport               = FunctionSupport1<SeparateChannelsTestConfig>::Args;
    using SingleAttachmentSupport               = FunctionSupport1<SingleAttachmentTestConfig>::Args;

    using ExternalDependencyInstanceFactory =
        InstanceFactory1WithSupport<ExternalDependencyTestInstance, ExternalTestConfig,
                                    FunctionSupport1<ExternalTestConfig>, ExternalPrograms>;

    tcu::TestContext &testCtx(group->getTestContext());

    // Test external subpass dependencies
    if (groupParams->renderingType != RENDERING_TYPE_DYNAMIC_RENDERING)
    {
        const uint32_t renderPassCounts[] = {2u, 3u, 5u};

        const UVec2 renderSizes[] = {UVec2(64, 64), UVec2(128, 128), UVec2(512, 512)};

        de::MovePtr<tcu::TestCaseGroup> externalGroup(new tcu::TestCaseGroup(testCtx, "external_subpass"));

        for (size_t renderSizeNdx = 0; renderSizeNdx < DE_LENGTH_OF_ARRAY(renderSizes); renderSizeNdx++)
        {
            string groupName("render_size_" + de::toString(renderSizes[renderSizeNdx].x()) + "_" +
                             de::toString(renderSizes[renderSizeNdx].y()));
            de::MovePtr<tcu::TestCaseGroup> renderSizeGroup(new tcu::TestCaseGroup(testCtx, groupName.c_str()));

            for (size_t renderPassCountNdx = 0; renderPassCountNdx < DE_LENGTH_OF_ARRAY(renderPassCounts);
                 renderPassCountNdx++)
            {
                vector<RenderPass> renderPasses;

                for (size_t renderPassNdx = 0; renderPassNdx < renderPassCounts[renderPassCountNdx]; renderPassNdx++)
                {
                    vector<Attachment> attachments;
                    vector<AttachmentReference> colorAttachmentReferences;

                    const VkFormat format(VK_FORMAT_R8G8B8A8_UNORM);
                    const VkSampleCountFlagBits sampleCount(VK_SAMPLE_COUNT_1_BIT);
                    const VkAttachmentLoadOp loadOp(VK_ATTACHMENT_LOAD_OP_DONT_CARE);
                    const VkAttachmentStoreOp storeOp(VK_ATTACHMENT_STORE_OP_STORE);
                    const VkAttachmentLoadOp stencilLoadOp(VK_ATTACHMENT_LOAD_OP_DONT_CARE);
                    const VkAttachmentStoreOp stencilStoreOp(VK_ATTACHMENT_STORE_OP_DONT_CARE);
                    const VkImageLayout initialLayout(VK_IMAGE_LAYOUT_UNDEFINED);
                    const VkImageLayout finalLayout(VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
                    const VkImageLayout subpassLayout(VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);

                    attachments.emplace_back(format, sampleCount, loadOp, storeOp, stencilLoadOp, stencilStoreOp,
                                             initialLayout, finalLayout);
                    colorAttachmentReferences.emplace_back((uint32_t)0, subpassLayout);

                    const VkImageLayout depthStencilLayout(VK_IMAGE_LAYOUT_GENERAL);
                    const vector<Subpass> subpasses(
                        1, Subpass(VK_PIPELINE_BIND_POINT_GRAPHICS, 0u, vector<AttachmentReference>(),
                                   colorAttachmentReferences, vector<AttachmentReference>(),
                                   AttachmentReference(VK_ATTACHMENT_UNUSED, depthStencilLayout), vector<uint32_t>()));
                    vector<SubpassDependency> deps;

                    deps.emplace_back(
                        VK_SUBPASS_EXTERNAL,                           // uint32_t                srcPass
                        0,                                             // uint32_t                dstPass
                        VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, // VkPipelineStageFlags    srcStageMask
                        VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT |
                            VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, // VkPipelineStageFlags    dstStageMask
                        VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,              // VkAccessFlags        srcAccessMask
                        VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT |
                            VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, // VkAccessFlags        dstAccessMask
                        0);                                       // VkDependencyFlags    flags

                    deps.emplace_back(
                        0,                   // uint32_t                srcPass
                        VK_SUBPASS_EXTERNAL, // uint32_t                dstPass
                        VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT |
                            VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, // VkPipelineStageFlags    srcStageMask
                        VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,     // VkPipelineStageFlags    dstStageMask
                        VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT |
                            VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, // VkAccessFlags        srcAccessMask
                        VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,     // VkAccessFlags        dstAccessMask
                        0);                                       // VkDependencyFlags    flags

                    renderPasses.emplace_back(attachments, subpasses, deps);
                }

                const uint32_t blurKernel(12u);
                string testName("render_passes_" + de::toString(renderPassCounts[renderPassCountNdx]));
                ExternalTestConfig testConfig{VK_FORMAT_R8G8B8A8_UNORM,
                                              renderSizes[renderSizeNdx],
                                              renderPasses,
                                              groupParams,
                                              SYNCHRONIZATION_TYPE_LEGACY,
                                              blurKernel};

                renderSizeGroup->addChild(new ExternalDependencyInstanceFactory(
                    testCtx, testName.c_str(), testConfig,
                    ExternalSupport(checkSupport<ExternalTestConfig>, testConfig)));

                if (groupParams->renderingType == RENDERING_TYPE_RENDERPASS2)
                {
                    testName += "_sync_2";
                    testConfig.synchronizationType = SYNCHRONIZATION_TYPE_SYNCHRONIZATION2;
                    renderSizeGroup->addChild(new ExternalDependencyInstanceFactory(
                        testCtx, testName.c_str(), testConfig,
                        ExternalSupport(checkSupport<ExternalTestConfig>, testConfig)));
                }
            }

            externalGroup->addChild(renderSizeGroup.release());
        }

        group->addChild(externalGroup.release());
    }

    // Test implicit subpass dependencies
    if (groupParams->renderingType != RENDERING_TYPE_DYNAMIC_RENDERING)
    {
        const uint32_t renderPassCounts[] = {2u, 3u, 5u};

        de::MovePtr<tcu::TestCaseGroup> implicitGroup(new tcu::TestCaseGroup(testCtx, "implicit_dependencies"));

        for (size_t renderPassCountNdx = 0; renderPassCountNdx < DE_LENGTH_OF_ARRAY(renderPassCounts);
             renderPassCountNdx++)
        {
            vector<RenderPass> renderPasses;

            for (size_t renderPassNdx = 0; renderPassNdx < renderPassCounts[renderPassCountNdx]; renderPassNdx++)
            {
                vector<Attachment> attachments;
                vector<AttachmentReference> colorAttachmentReferences;

                const VkFormat format(VK_FORMAT_R8G8B8A8_UNORM);
                const VkSampleCountFlagBits sampleCount(VK_SAMPLE_COUNT_1_BIT);
                const VkAttachmentLoadOp loadOp(VK_ATTACHMENT_LOAD_OP_DONT_CARE);
                const VkAttachmentStoreOp storeOp(VK_ATTACHMENT_STORE_OP_STORE);
                const VkAttachmentLoadOp stencilLoadOp(VK_ATTACHMENT_LOAD_OP_DONT_CARE);
                const VkAttachmentStoreOp stencilStoreOp(VK_ATTACHMENT_STORE_OP_DONT_CARE);
                const VkImageLayout initialLayout(VK_IMAGE_LAYOUT_UNDEFINED);
                const VkImageLayout finalLayout(VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
                const VkImageLayout subpassLayout(VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);

                attachments.emplace_back(format, sampleCount, loadOp, storeOp, stencilLoadOp, stencilStoreOp,
                                         initialLayout, finalLayout);
                colorAttachmentReferences.emplace_back((uint32_t)0, subpassLayout);

                const VkImageLayout depthStencilLayout(VK_IMAGE_LAYOUT_GENERAL);
                const vector<Subpass> subpasses(
                    1, Subpass(VK_PIPELINE_BIND_POINT_GRAPHICS, 0u, vector<AttachmentReference>(),
                               colorAttachmentReferences, vector<AttachmentReference>(),
                               AttachmentReference(VK_ATTACHMENT_UNUSED, depthStencilLayout), vector<uint32_t>()));
                vector<SubpassDependency> deps;

                // The first render pass lets the implementation add all subpass dependencies implicitly.
                // On the following passes only the dependency from external to first subpass is defined as
                // we need to make sure we have the image ready from previous render pass. In this case
                // the dependency from subpass 0 to external is added implicitly by the implementation.
                if (renderPassNdx > 0)
                {
                    deps.emplace_back(VK_SUBPASS_EXTERNAL,                  // uint32_t                srcPass
                                      0,                                    // uint32_t                dstPass
                                      VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, // VkPipelineStageFlags    srcStageMask
                                      VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
                                          VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, // VkPipelineStageFlags    dstStageMask
                                      0,                                         // VkAccessFlags        srcAccessMask
                                      VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT |
                                          VK_ACCESS_SHADER_WRITE_BIT, // VkAccessFlags        dstAccessMask
                                      0);                             // VkDependencyFlags    flags
                }

                renderPasses.emplace_back(attachments, subpasses, deps);
            }

            const uint32_t blurKernel(12u);
            const ExternalTestConfig testConfig(VK_FORMAT_R8G8B8A8_UNORM, UVec2(128, 128), renderPasses, groupParams,
                                                SYNCHRONIZATION_TYPE_LEGACY, blurKernel);
            const string testName("render_passes_" + de::toString(renderPassCounts[renderPassCountNdx]));

            implicitGroup->addChild(new ExternalDependencyInstanceFactory(
                testCtx, testName.c_str(), testConfig, ExternalSupport(checkSupport<ExternalTestConfig>, testConfig)));
        }

        group->addChild(implicitGroup.release());
    }

    // Test late fragment operations using depth_stencil attachments in multipass rendering
    if (groupParams->renderingType != RENDERING_TYPE_DYNAMIC_RENDERING)
    {
        const UVec2 renderSizes[] = {UVec2(32, 32), UVec2(64, 64), UVec2(128, 128)};

        const uint32_t subpassCounts[] = {2u, 3u, 5u};

        // Implementations must support at least one of the following formats
        // for depth_stencil attachments
        const VkFormat formats[] = {VK_FORMAT_D24_UNORM_S8_UINT, VK_FORMAT_D32_SFLOAT_S8_UINT};

        de::MovePtr<tcu::TestCaseGroup> lateFragmentTestsGroup(new tcu::TestCaseGroup(testCtx, "late_fragment_tests"));

        for (size_t renderSizeNdx = 0; renderSizeNdx < DE_LENGTH_OF_ARRAY(renderSizes); renderSizeNdx++)
        {
            string renderSizeGroupName("render_size_" + de::toString(renderSizes[renderSizeNdx].x()) + "_" +
                                       de::toString(renderSizes[renderSizeNdx].y()));
            de::MovePtr<tcu::TestCaseGroup> renderSizeGroup(
                new tcu::TestCaseGroup(testCtx, renderSizeGroupName.c_str()));

            for (size_t subpassCountNdx = 0; subpassCountNdx < DE_LENGTH_OF_ARRAY(subpassCounts); subpassCountNdx++)
            {
                string subpassGroupName("subpass_count_" + de::toString(subpassCounts[subpassCountNdx]));
                de::MovePtr<tcu::TestCaseGroup> subpassCountGroup(
                    new tcu::TestCaseGroup(testCtx, subpassGroupName.c_str()));

                for (size_t formatNdx = 0; formatNdx < DE_LENGTH_OF_ARRAY(formats); formatNdx++)
                {
                    const uint32_t subpassCount(subpassCounts[subpassCountNdx]);
                    const uint32_t attachmentCount(subpassCount);
                    vector<Subpass> subpasses;
                    vector<Attachment> attachments;
                    vector<SubpassDependency> deps;

                    // Attachments
                    for (size_t attachmentNdx = 0; attachmentNdx < attachmentCount; attachmentNdx++)
                    {
                        const VkFormat format(formats[formatNdx]);
                        const VkSampleCountFlagBits sampleCount(VK_SAMPLE_COUNT_1_BIT);
                        const VkAttachmentLoadOp loadOp(VK_ATTACHMENT_LOAD_OP_CLEAR);
                        const VkAttachmentStoreOp storeOp((attachmentNdx == attachmentCount - 1) ?
                                                              VK_ATTACHMENT_STORE_OP_STORE :
                                                              VK_ATTACHMENT_STORE_OP_DONT_CARE);
                        const VkAttachmentLoadOp stencilLoadOp(VK_ATTACHMENT_LOAD_OP_CLEAR);
                        const VkAttachmentStoreOp stencilStoreOp((attachmentNdx == attachmentCount - 1) ?
                                                                     VK_ATTACHMENT_STORE_OP_STORE :
                                                                     VK_ATTACHMENT_STORE_OP_DONT_CARE);
                        const VkImageLayout initialLayout(VK_IMAGE_LAYOUT_UNDEFINED);
                        const VkImageLayout finalLayout(VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL);

                        attachments.emplace_back(format, sampleCount, loadOp, storeOp, stencilLoadOp, stencilStoreOp,
                                                 initialLayout, finalLayout);
                    }

                    // Subpasses
                    for (size_t subpassNdx = 0; subpassNdx < subpassCount; subpassNdx++)
                    {
                        vector<AttachmentReference> inputAttachmentReferences;
                        const VkImageAspectFlags inputAttachmentAspectMask(
                            (groupParams->renderingType == RENDERING_TYPE_RENDERPASS2) ?
                                static_cast<VkImageAspectFlags>(VK_IMAGE_ASPECT_DEPTH_BIT) :
                                static_cast<VkImageAspectFlags>(0));

                        // Input attachment references
                        if (subpassNdx > 0)
                            inputAttachmentReferences.emplace_back((uint32_t)subpassNdx - 1,
                                                                   VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL,
                                                                   inputAttachmentAspectMask);

                        subpasses.emplace_back(
                            VK_PIPELINE_BIND_POINT_GRAPHICS, 0u, inputAttachmentReferences,
                            vector<AttachmentReference>(), vector<AttachmentReference>(),
                            AttachmentReference((uint32_t)subpassNdx, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL),
                            vector<uint32_t>());

                        // Subpass dependencies from current subpass to previous subpass.
                        // Subpasses will wait for the late fragment operations before reading the contents
                        // of previous subpass.
                        if (subpassNdx > 0)
                        {
                            deps.emplace_back(
                                (uint32_t)subpassNdx - 1,                  // uint32_t                srcPass
                                (uint32_t)subpassNdx,                      // uint32_t                dstPass
                                VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT, // VkPipelineStageFlags    srcStageMask
                                VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT |
                                    VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT, // VkPipelineStageFlags    dstStageMask
                                VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,  // VkAccessFlags        srcAccessMask
                                VK_ACCESS_INPUT_ATTACHMENT_READ_BIT,           // VkAccessFlags        dstAccessMask
                                VK_DEPENDENCY_BY_REGION_BIT);                  // VkDependencyFlags    flags
                        }
                    }
                    deps.emplace_back(
                        (uint32_t)subpassCount - 1,                   // uint32_t                srcPass
                        VK_SUBPASS_EXTERNAL,                          // uint32_t                dstPass
                        VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,    // VkPipelineStageFlags    srcStageMask
                        VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,    // VkPipelineStageFlags    dstStageMask
                        VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT, // VkAccessFlags        srcAccessMask
                        VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT |
                            VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT, // VkAccessFlags        dstAccessMask
                        VK_DEPENDENCY_BY_REGION_BIT);                     // VkDependencyFlags    flags

                    const RenderPass renderPass(attachments, subpasses, deps);
                    const SubpassTestConfig testConfig(formats[formatNdx], renderSizes[renderSizeNdx], renderPass,
                                                       groupParams);
                    const string format(formatToName(formats[formatNdx]).c_str());

                    subpassCountGroup->addChild(
                        new InstanceFactory1WithSupport<SubpassDependencyTestInstance, SubpassTestConfig,
                                                        FunctionSupport1<SubpassTestConfig>, SubpassPrograms>(
                            testCtx, format, testConfig, SubpassSupport(checkSupport<SubpassTestConfig>, testConfig)));
                }

                renderSizeGroup->addChild(subpassCountGroup.release());
            }

            lateFragmentTestsGroup->addChild(renderSizeGroup.release());
        }

        group->addChild(lateFragmentTestsGroup.release());
    }

    // Test subpass self dependency
    if (groupParams->renderingType != RENDERING_TYPE_DYNAMIC_RENDERING)
    {
        const UVec2 renderSizes[] = {UVec2(64, 64), UVec2(128, 128), UVec2(512, 512)};

        de::MovePtr<tcu::TestCaseGroup> selfDependencyGroup(new tcu::TestCaseGroup(testCtx, "self_dependency"));

        for (size_t renderSizeNdx = 0; renderSizeNdx < DE_LENGTH_OF_ARRAY(renderSizes); renderSizeNdx++)
        {
            string groupName("render_size_" + de::toString(renderSizes[renderSizeNdx].x()) + "_" +
                             de::toString(renderSizes[renderSizeNdx].y()));
            de::MovePtr<tcu::TestCaseGroup> renderSizeGroup(new tcu::TestCaseGroup(testCtx, groupName.c_str()));

            const SubpassSelfDependencyBackwardsTestConfig testConfig(
                VK_FORMAT_R8G8B8A8_UNORM, renderSizes[renderSizeNdx], groupParams->renderingType);
            renderSizeGroup->addChild(
                new InstanceFactory1WithSupport<
                    SubpassSelfDependencyBackwardsTestInstance, SubpassSelfDependencyBackwardsTestConfig,
                    FunctionSupport1<SubpassSelfDependencyBackwardsTestConfig>, SubpassSelfDependencyBackwardsPrograms>(
                    testCtx, "geometry_to_indirectdraw", testConfig,
                    SubpassSelfDependencyBackwardsSupport(checkSupport<SubpassSelfDependencyBackwardsTestConfig>,
                                                          testConfig)));

            selfDependencyGroup->addChild(renderSizeGroup.release());
        }

        {
            de::MovePtr<tcu::TestCaseGroup> msaaRenderSizeGroup(new tcu::TestCaseGroup(testCtx, "render_size_16_16"));
            addFunctionCaseWithPrograms(msaaRenderSizeGroup.get(), "msaa_attachment",
                                        checkMsaaSubpassSelfDependencySupport, initMsaaSubpassSelfDependencyPrograms,
                                        testMsaaSubpassSelfDependency, MsaaSelfDepParams{groupParams, false});
            addFunctionCaseWithPrograms(msaaRenderSizeGroup.get(), "lazy_transient_msaa_attachment",
                                        checkMsaaSubpassSelfDependencySupport, initMsaaSubpassSelfDependencyPrograms,
                                        testMsaaSubpassSelfDependency, MsaaSelfDepParams{groupParams, true});
            selfDependencyGroup->addChild(msaaRenderSizeGroup.release());
        }

        group->addChild(selfDependencyGroup.release());
    }

    // Test using a single attachment with reads and writes using separate channels. This should work without subpass self-dependency.
    {
        de::MovePtr<tcu::TestCaseGroup> separateChannelsGroup(new tcu::TestCaseGroup(testCtx, "separate_channels"));

        struct TestConfig
        {
            string name;
            VkFormat format;
        } configs[] = {{"r8g8b8a8_unorm", VK_FORMAT_R8G8B8A8_UNORM},
                       {"r16g16b16a16_sfloat", VK_FORMAT_R16G16B16A16_SFLOAT},
                       {"d24_unorm_s8_uint", VK_FORMAT_D24_UNORM_S8_UINT},
                       {"d32_sfloat_s8_uint", VK_FORMAT_D32_SFLOAT_S8_UINT}};

        for (uint32_t configIdx = 0; configIdx < DE_LENGTH_OF_ARRAY(configs); configIdx++)
        {
            const SeparateChannelsTestConfig testConfig(configs[configIdx].format, groupParams);

            separateChannelsGroup->addChild(
                new InstanceFactory1WithSupport<SeparateChannelsTestInstance, SeparateChannelsTestConfig,
                                                FunctionSupport1<SeparateChannelsTestConfig>, SeparateChannelsPrograms>(
                    testCtx, configs[configIdx].name, testConfig,
                    SeparateChannelsSupport(checkSupport<SeparateChannelsTestConfig>, testConfig)));
        }

        group->addChild(separateChannelsGroup.release());
    }

    // Test using a single attachment for input and output.
    {
        de::MovePtr<tcu::TestCaseGroup> singleAttachmentGroup(new tcu::TestCaseGroup(testCtx, "single_attachment"));

        struct TestConfig
        {
            string name;
            VkFormat format;
        } configs[] = {{"r8g8b8a8_unorm", VK_FORMAT_R8G8B8A8_UNORM},
                       {"b8g8r8a8_unorm", VK_FORMAT_B8G8R8A8_UNORM},
                       {"r16g16b16a16_sfloat", VK_FORMAT_R16G16B16A16_SFLOAT},
                       {"r5g6b5_unorm_pack16", VK_FORMAT_R5G6B5_UNORM_PACK16},
                       {"a1r5g5b5_unorm_pack16", VK_FORMAT_A1R5G5B5_UNORM_PACK16}};

        for (uint32_t configIdx = 0; configIdx < DE_LENGTH_OF_ARRAY(configs); configIdx++)
        {
            const SingleAttachmentTestConfig testConfig(configs[configIdx].format, groupParams);

            singleAttachmentGroup->addChild(
                new InstanceFactory1WithSupport<SingleAttachmentTestInstance, SingleAttachmentTestConfig,
                                                FunctionSupport1<SingleAttachmentTestConfig>, SingleAttachmentPrograms>(
                    testCtx, configs[configIdx].name, testConfig,
                    SingleAttachmentSupport(checkSupport<SingleAttachmentTestConfig>, testConfig)));
        }

        group->addChild(singleAttachmentGroup.release());
    }

    // Input attachment coherency (opaque geometry resolve tile cache bug)
    if (groupParams->renderingType != RENDERING_TYPE_DYNAMIC_RENDERING)
    {
        de::MovePtr<tcu::TestCaseGroup> inputAttachmentCoherencyGroup(
            new tcu::TestCaseGroup(testCtx, "input_attachment_coherency"));
        const InputAttachmentCoherencyTestConfig testConfig(groupParams);

        inputAttachmentCoherencyGroup->addChild(
            new InstanceFactory1WithSupport<InputAttachmentCoherencyTestInstance, InputAttachmentCoherencyTestConfig,
                                            FunctionSupport1<InputAttachmentCoherencyTestConfig>,
                                            InputAttachmentCoherencyPrograms>(
                testCtx, "test", testConfig,
                typename FunctionSupport1<InputAttachmentCoherencyTestConfig>::Args(
                    checkInputAttachmentCoherencySupport, testConfig)));
        group->addChild(inputAttachmentCoherencyGroup.release());
    }
}
} // namespace

tcu::TestCaseGroup *createRenderPassSubpassDependencyTests(tcu::TestContext &testCtx,
                                                           const renderpass::SharedGroupParams groupParams)
{
    return createTestGroup(testCtx, "subpass_dependencies", initTests, groupParams);
}

} // namespace vkt
