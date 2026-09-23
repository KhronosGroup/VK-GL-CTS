/*------------------------------------------------------------------------
 * Vulkan Conformance Tests
 * ------------------------
 *
 * Copyright (c) 2019 The Khronos Group Inc.
 * Copyright (c) 2019 Valve Corporation.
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
 * \brief Tests vkCmdClearAttachments with unused attachments.
 *//*--------------------------------------------------------------------*/

#include "vktRenderPassUnusedClearAttachmentTests.hpp"
#include "pipeline/vktPipelineImageUtil.hpp"
#include "vktRenderPassTestsUtil.hpp"
#include "vkQueryUtil.hpp"
#include "vkRefUtil.hpp"
#include "vkCmdUtil.hpp"
#include "vkObjUtil.hpp"
#include "vkImageUtil.hpp"
#include "tcuTextureUtil.hpp"
#include <sstream>
#include <functional>
#include <vector>
#include <string>
#include <memory>

namespace vkt
{
namespace renderpass
{

namespace
{

constexpr size_t COLOR_ATTACHMENTS_NUMBER = 4; // maxColorAttachments is guaranteed to be at least 4.
constexpr VkFormat FORMAT_COLOR           = VK_FORMAT_R8G8B8A8_UNORM;
constexpr VkFormat FORMAT_DEPTH           = VK_FORMAT_D32_SFLOAT;
constexpr VkFormat FORMAT_STENCIL         = VK_FORMAT_S8_UINT;
constexpr VkFormat FORMAT_DEPTH_STENCIL   = VK_FORMAT_D32_SFLOAT_S8_UINT;
const bool DE_BOOL_VALUES[]               = {false, true};

enum DepthStencilType
{
    DEPTH_STENCIL_NONE         = 0,
    DEPTH_STENCIL_DEPTH_ONLY   = 1,
    DEPTH_STENCIL_STENCIL_ONLY = 2,
    DEPTH_STENCIL_BOTH         = 3,
    DEPTH_STENCIL_MAX_ENUM     = 4
};

std::string getFormatBriefName(VkFormat format)
{
    switch (format)
    {
    case VK_FORMAT_D32_SFLOAT:
        return "d32";
    case VK_FORMAT_S8_UINT:
        return "s8";
    case VK_FORMAT_D32_SFLOAT_S8_UINT:
        return "d32s8";
    case VK_FORMAT_D24_UNORM_S8_UINT:
        return "d24s8";
    default:
        break;
    }

    return "";
}

std::string depthStencilTypeName(DepthStencilType type, VkFormat format)
{
    DE_ASSERT(type >= DEPTH_STENCIL_NONE && type < DEPTH_STENCIL_MAX_ENUM);

    const std::string formatName = getFormatBriefName(format);

    switch (type)
    {
    case DEPTH_STENCIL_NONE:
        return "nods";
    case DEPTH_STENCIL_DEPTH_ONLY:
        return "depthonly_" + formatName;
    case DEPTH_STENCIL_STENCIL_ONLY:
        return "stencilonly_" + formatName;
    case DEPTH_STENCIL_BOTH:
        return "depthstencil_" + formatName;
    default:
        return "UNKNOWN"; // Unreachable.
    }

    return "UNKNOWN"; // Unreachable.
}

VkImageAspectFlags getClearAspectMask(DepthStencilType type)
{
    VkImageAspectFlags aspectMask = 0u;

    if (type == DEPTH_STENCIL_DEPTH_ONLY || type == DEPTH_STENCIL_BOTH)
        aspectMask |= VK_IMAGE_ASPECT_DEPTH_BIT;

    if (type == DEPTH_STENCIL_STENCIL_ONLY || type == DEPTH_STENCIL_BOTH)
        aspectMask |= VK_IMAGE_ASPECT_STENCIL_BIT;

    return aspectMask;
}

VkImageAspectFlags getFormatAspectMask(VkFormat format)
{
    const auto order              = mapVkFormat(format).order;
    VkImageAspectFlags aspectMask = 0u;

    if (tcu::hasDepthComponent(order))
        aspectMask |= VK_IMAGE_ASPECT_DEPTH_BIT;

    if (tcu::hasStencilComponent(order))
        aspectMask |= VK_IMAGE_ASPECT_STENCIL_BIT;

    if (!aspectMask)
        aspectMask |= VK_IMAGE_ASPECT_COLOR_BIT;

    return aspectMask;
}

std::vector<VkFormat> getFormats(DepthStencilType type)
{
    DE_ASSERT(type >= DEPTH_STENCIL_NONE && type < DEPTH_STENCIL_MAX_ENUM);

    std::vector<VkFormat> formats;

    if (type != DEPTH_STENCIL_NONE)
        formats.push_back(FORMAT_DEPTH_STENCIL);
    else
        formats.push_back(VK_FORMAT_UNDEFINED);

    if (type == DEPTH_STENCIL_DEPTH_ONLY)
        formats.push_back(FORMAT_DEPTH);
    else if (type == DEPTH_STENCIL_STENCIL_ONLY)
        formats.push_back(FORMAT_STENCIL);

    return formats;
}

bool isDepthOnly(DepthStencilType type)
{
    return (type == DEPTH_STENCIL_DEPTH_ONLY);
}

bool isStencilOnly(DepthStencilType type)
{
    return (type == DEPTH_STENCIL_STENCIL_ONLY);
}

bool hasDepthStencil(DepthStencilType type)
{
    return (type != DEPTH_STENCIL_NONE);
}

struct TestParams
{
    TestParams(size_t numColorAttachments, DepthStencilType depthStencilType_, bool depthStencilUsed_,
               VkFormat depthStencilFormat_, const SharedGroupParams groupParams_)
        : colorUsed(numColorAttachments, false)
        , depthStencilType(depthStencilType_)
        , depthStencilUsed(depthStencilUsed_)
        , depthStencilFormat(depthStencilFormat_)
        , groupParams(groupParams_)
    {
    }

    std::vector<bool> colorUsed;
    DepthStencilType depthStencilType;
    bool depthStencilUsed;
    VkFormat depthStencilFormat;
    const SharedGroupParams groupParams;
    bool clearBothAspects = false;
};

class UnusedClearAttachmentTestInstance : public vkt::TestInstance
{
public:
    UnusedClearAttachmentTestInstance(Context &context, const TestParams &testParams);
    virtual ~UnusedClearAttachmentTestInstance(void)
    {
    }
    virtual tcu::TestStatus iterate(void);
    template <typename RenderpassSubpass>
    void createCommandBuffer(const DeviceInterface &vk, VkDevice vkDevice);

#ifndef CTS_USES_VULKANSC
    void createCommandBufferDynamicRendering(const DeviceInterface &vk, VkDevice vkDevice);
#endif // CTS_USES_VULKANSC

private:
    static constexpr uint32_t kImageWidth  = 32;
    static constexpr uint32_t kImageHeight = 32;
    const tcu::UVec2 m_renderSize          = {kImageWidth, kImageHeight};

    VkClearValue m_initialColor;
    VkClearValue m_initialColorDepth;
    VkClearValue m_clearColor;
    VkClearValue m_clearColorDepth;

    const TestParams m_testParams;

    std::vector<Move<VkImage>> m_colorImages;
    std::vector<de::MovePtr<Allocation>> m_colorImageAllocs;
    std::vector<Move<VkImageView>> m_colorAttachmentViews;

    Move<VkImage> m_depthImage;
    de::MovePtr<Allocation> m_depthImageAlloc;
    Move<VkImageView> m_depthAttachmentView;

    Move<VkRenderPass> m_renderPass;
    Move<VkFramebuffer> m_framebuffer;
    Move<VkShaderModule> m_vertexShaderModule;
    Move<VkShaderModule> m_fragmentShaderModule;
    Move<VkDescriptorSetLayout> m_descriptorSetLayout;
    Move<VkPipelineLayout> m_pipelineLayout;
    Move<VkPipeline> m_graphicsPipeline;
    Move<VkCommandPool> m_cmdPool;
    Move<VkCommandBuffer> m_cmdBuffer;
    Move<VkCommandBuffer> m_secCmdBuffer;
};

class UnusedClearAttachmentTest : public vkt::TestCase
{
public:
    UnusedClearAttachmentTest(tcu::TestContext &testContext, const std::string &name, const TestParams &testParams)
        : vkt::TestCase(testContext, name)
        , m_testParams(testParams)
    {
    }
    virtual ~UnusedClearAttachmentTest(void)
    {
    }
    virtual void initPrograms(SourceCollections &sourceCollections) const;
    virtual TestInstance *createInstance(Context &context) const;
    virtual void checkSupport(Context &context) const;

private:
    const TestParams m_testParams;
};

void checkFormatSupported(Context &context, VkFormat format, VkImageUsageFlags usage)
{
    VkResult result;
    VkImageFormatProperties properties;

    result = context.getInstanceInterface().getPhysicalDeviceImageFormatProperties(
        context.getPhysicalDevice(), format, VK_IMAGE_TYPE_2D, VK_IMAGE_TILING_OPTIMAL, usage, 0, &properties);

    if (result == VK_ERROR_FORMAT_NOT_SUPPORTED)
    {
        std::ostringstream msg;
        msg << "Format " << format << " not supported for usage flags 0x" << std::hex << usage;
        TCU_THROW(NotSupportedError, msg.str());
    }

    VK_CHECK(result);
}

void UnusedClearAttachmentTest::checkSupport(Context &context) const
{
    // Check for renderpass2 extension if used
    if (m_testParams.groupParams->renderingType == RENDERING_TYPE_RENDERPASS2)
        context.requireDeviceFunctionality("VK_KHR_create_renderpass2");

    // Check for dynamic_rendering extension if used
    if (m_testParams.groupParams->renderingType == RENDERING_TYPE_DYNAMIC_RENDERING)
        context.requireDeviceFunctionality("VK_KHR_dynamic_rendering");

    // Check support for the needed color, depth and stencil formats.
    if (!m_testParams.colorUsed.empty())
        checkFormatSupported(context, FORMAT_COLOR, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT);

    if (hasDepthStencil(m_testParams.depthStencilType))
        checkFormatSupported(context, m_testParams.depthStencilFormat, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT);
}

TestInstance *UnusedClearAttachmentTest::createInstance(Context &context) const
{
    return new UnusedClearAttachmentTestInstance(context, m_testParams);
}

// These shaders are needed to create the graphics pipeline, but they will not be actually used because we will not draw anything.
void UnusedClearAttachmentTest::initPrograms(SourceCollections &sourceCollections) const
{
    // Vertex shader.
    sourceCollections.glslSources.add("vert_shader") << glu::VertexSource("#version 450\n"
                                                                          "precision highp float;\n"
                                                                          "layout(location = 0) in vec4 position;\n"
                                                                          "layout(location = 0) out vec4 vtxColor;\n"
                                                                          "void main (void)\n"
                                                                          "{\n"
                                                                          "\tgl_Position = position;\n"
                                                                          "\tvtxColor = vec4(0.5, 0.5, 0.5, 1.0);\n"
                                                                          "}\n");

    // Fragment shader.
    std::ostringstream fragmentSource;

    fragmentSource << "#version 450\n"
                   << "precision highp float;\n"
                   << "layout(location = 0) in vec4 vtxColor;\n";

    for (size_t i = 0; i < m_testParams.colorUsed.size(); ++i)
    {
        if (m_testParams.colorUsed[i])
            fragmentSource << "layout(location = " << i << ") out vec4 fragColor" << i << ";\n";
    }

    fragmentSource << "void main (void)\n"
                   << "{\n";

    for (size_t i = 0; i < m_testParams.colorUsed.size(); ++i)
    {
        if (m_testParams.colorUsed[i])
            fragmentSource << "\tfragColor" << i << " = vtxColor;\n";
    }

    fragmentSource << "}\n";

    sourceCollections.glslSources.add("frag_shader") << glu::FragmentSource(fragmentSource.str());
}

// Create a render pass for this use case.
template <typename AttachmentDesc, typename AttachmentRef, typename SubpassDesc, typename SubpassDep,
          typename RenderPassCreateInfo>
Move<VkRenderPass> createRenderPass(const DeviceInterface &vk, VkDevice vkDevice, const TestParams testParams)
{
    const VkImageAspectFlags colorAspectMask   = VK_IMAGE_ASPECT_COLOR_BIT;
    const VkImageAspectFlags dsClearAspectMask = getClearAspectMask(testParams.depthStencilType);
    const bool isDepthStencil                  = hasDepthStencil(testParams.depthStencilType);

    // Create attachment descriptions.
    const AttachmentDesc attachmentDescription(
        nullptr,                                  // const void*                        pNext
        (VkAttachmentDescriptionFlags)0,          // VkAttachmentDescriptionFlags        flags
        FORMAT_COLOR,                             // VkFormat                            format
        VK_SAMPLE_COUNT_1_BIT,                    // VkSampleCountFlagBits            samples
        VK_ATTACHMENT_LOAD_OP_LOAD,               // VkAttachmentLoadOp                loadOp
        VK_ATTACHMENT_STORE_OP_STORE,             // VkAttachmentStoreOp                storeOp
        VK_ATTACHMENT_LOAD_OP_DONT_CARE,          // VkAttachmentLoadOp                stencilLoadOp
        VK_ATTACHMENT_STORE_OP_DONT_CARE,         // VkAttachmentStoreOp                stencilStoreOp
        VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, // VkImageLayout                    initialLayout
        VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL  // VkImageLayout                    finalLayout
    );
    std::vector<AttachmentDesc> attachmentDescriptions(testParams.colorUsed.size(), attachmentDescription);

    if (isDepthStencil)
    {
        const bool depthOnly   = isDepthOnly(testParams.depthStencilType);
        const bool stencilOnly = isStencilOnly(testParams.depthStencilType);
        const VkAttachmentLoadOp depthLoadOp =
            (stencilOnly ? VK_ATTACHMENT_LOAD_OP_DONT_CARE : VK_ATTACHMENT_LOAD_OP_LOAD);
        const VkAttachmentStoreOp depthStoreOp =
            (stencilOnly ? VK_ATTACHMENT_STORE_OP_DONT_CARE : VK_ATTACHMENT_STORE_OP_STORE);
        const VkAttachmentLoadOp stencilLoadOp =
            (depthOnly ? VK_ATTACHMENT_LOAD_OP_DONT_CARE : VK_ATTACHMENT_LOAD_OP_LOAD);
        const VkAttachmentStoreOp stencilStoreOp =
            (depthOnly ? VK_ATTACHMENT_STORE_OP_DONT_CARE : VK_ATTACHMENT_STORE_OP_STORE);

        attachmentDescriptions.emplace_back(
            nullptr,                                          // const void*                        pNext
            (VkAttachmentDescriptionFlags)0,                  // VkAttachmentDescriptionFlags        flags
            testParams.depthStencilFormat,                    // VkFormat                            format
            VK_SAMPLE_COUNT_1_BIT,                            // VkSampleCountFlagBits            samples
            depthLoadOp,                                      // VkAttachmentLoadOp                loadOp
            depthStoreOp,                                     // VkAttachmentStoreOp                storeOp
            stencilLoadOp,                                    // VkAttachmentLoadOp                stencilLoadOp
            stencilStoreOp,                                   // VkAttachmentStoreOp                stencilStoreOp
            VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, // VkImageLayout                    initialLayout
            VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL  // VkImageLayout                    finalLayout
        );
    }

    // Mark attachments as used or not depending on the test parameters.
    std::vector<AttachmentRef> attachmentReferences;
    for (size_t i = 0; i < testParams.colorUsed.size(); ++i)
    {
        attachmentReferences.push_back(
            AttachmentRef(nullptr, // const void*            pNext
                          (testParams.colorUsed[i] ? static_cast<uint32_t>(i) :
                                                     VK_ATTACHMENT_UNUSED), // uint32_t                attachment
                          VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,         // VkImageLayout        layout
                          colorAspectMask                                   // VkImageAspectFlags    aspectMask
                          ));
    }

    std::unique_ptr<AttachmentRef> depthAttachmentRef;
    if (isDepthStencil)
    {
        depthAttachmentRef.reset(new AttachmentRef(
            nullptr,
            (testParams.depthStencilUsed ? static_cast<uint32_t>(testParams.colorUsed.size()) : VK_ATTACHMENT_UNUSED),
            VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, dsClearAspectMask));
    }

    // Create subpass description with the previous color attachment references.
    const SubpassDesc subpassDescription(
        nullptr,
        (VkSubpassDescriptionFlags)0,                       // VkSubpassDescriptionFlags        flags
        VK_PIPELINE_BIND_POINT_GRAPHICS,                    // VkPipelineBindPoint                pipelineBindPoint
        0u,                                                 // uint32_t                            viewMask
        0u,                                                 // uint32_t                            inputAttachmentCount
        nullptr,                                            // const VkAttachmentReference*        pInputAttachments
        static_cast<uint32_t>(attachmentReferences.size()), // uint32_t                            colorAttachmentCount
        (attachmentReferences.empty() ?
             nullptr :
             attachmentReferences.data()), // const VkAttachmentReference*        pColorAttachments
        nullptr,                           // const VkAttachmentReference*        pResolveAttachments
        (depthAttachmentRef ? depthAttachmentRef.get() :
                              nullptr), // const VkAttachmentReference*        pDepthStencilAttachment
        0u,                             // uint32_t                            preserveAttachmentCount
        nullptr                         // const uint32_t*                    pPreserveAttachments
    );

    const RenderPassCreateInfo renderPassInfo(
        nullptr,                                              // const void*                        pNext
        (VkRenderPassCreateFlags)0,                           // VkRenderPassCreateFlags            flags
        static_cast<uint32_t>(attachmentDescriptions.size()), // uint32_t                            attachmentCount
        (attachmentDescriptions.empty() ?
             nullptr :
             attachmentDescriptions.data()), // const VkAttachmentDescription*    pAttachments
        1u,                                  // uint32_t                            subpassCount
        &subpassDescription,                 // const VkSubpassDescription*        pSubpasses
        0u,                                  // uint32_t                            dependencyCount
        nullptr,                             // const VkSubpassDependency*        pDependencies
        0u,                                  // uint32_t                            correlatedViewMaskCount
        nullptr                              // const uint32_t*                    pCorrelatedViewMasks
    );

    return renderPassInfo.createRenderPass(vk, vkDevice);
}

UnusedClearAttachmentTestInstance::UnusedClearAttachmentTestInstance(Context &context, const TestParams &testParams)
    : vkt::TestInstance(context)
    , m_testParams(testParams)
{
    // Initial color for all images.
    m_initialColor.color.float32[0] = 0.0f;
    m_initialColor.color.float32[1] = 0.0f;
    m_initialColor.color.float32[2] = 0.0f;
    m_initialColor.color.float32[3] = 1.0f;

    m_initialColorDepth.depthStencil.depth   = 1.0f;
    m_initialColorDepth.depthStencil.stencil = 0u;

    // Clear color for used attachments.
    m_clearColor.color.float32[0] = 1.0f;
    m_clearColor.color.float32[1] = 1.0f;
    m_clearColor.color.float32[2] = 1.0f;
    m_clearColor.color.float32[3] = 1.0f;

    m_clearColorDepth.depthStencil.depth   = 0.0f;
    m_clearColorDepth.depthStencil.stencil = 255u;

    const DeviceInterface &vk       = m_context.getDeviceInterface();
    const VkDevice vkDevice         = m_context.getDevice();
    const uint32_t queueFamilyIndex = m_context.getUniversalQueueFamilyIndex();
    SimpleAllocator memAlloc(
        vk, vkDevice,
        getPhysicalDeviceMemoryProperties(m_context.getInstanceInterface(), m_context.getPhysicalDevice()));
    const VkComponentMapping componentMapping = {VK_COMPONENT_SWIZZLE_IDENTITY, VK_COMPONENT_SWIZZLE_IDENTITY,
                                                 VK_COMPONENT_SWIZZLE_IDENTITY, VK_COMPONENT_SWIZZLE_IDENTITY};

    // Create color images.
    {
        const VkImageCreateInfo colorImageParams = {
            VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, // VkStructureType sType;
            nullptr,                             // const void* pNext;
            0u,                                  // VkImageCreateFlags flags;
            VK_IMAGE_TYPE_2D,                    // VkImageType imageType;
            FORMAT_COLOR,                        // VkFormat format;
            {kImageWidth, kImageHeight, 1u},     // VkExtent3D extent;
            1u,                                  // uint32_t mipLevels;
            1u,                                  // uint32_t arrayLayers;
            VK_SAMPLE_COUNT_1_BIT,               // VkSampleCountFlagBits samples;
            VK_IMAGE_TILING_OPTIMAL,             // VkImageTiling tiling;
            VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
                VK_IMAGE_USAGE_TRANSFER_DST_BIT, // VkImageUsageFlags usage;
            VK_SHARING_MODE_EXCLUSIVE,           // VkSharingMode sharingMode;
            1u,                                  // uint32_t queueFamilyIndexCount;
            &queueFamilyIndex,                   // const uint32_t* pQueueFamilyIndices;
            VK_IMAGE_LAYOUT_UNDEFINED            // VkImageLayout initialLayout;
        };

        const VkImageCreateInfo depthImageParams = {
            VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, // VkStructureType sType;
            nullptr,                             // const void* pNext;
            0u,                                  // VkImageCreateFlags flags;
            VK_IMAGE_TYPE_2D,                    // VkImageType imageType;
            m_testParams.depthStencilFormat,     // VkFormat format;
            {kImageWidth, kImageHeight, 1u},     // VkExtent3D extent;
            1u,                                  // uint32_t mipLevels;
            1u,                                  // uint32_t arrayLayers;
            VK_SAMPLE_COUNT_1_BIT,               // VkSampleCountFlagBits samples;
            VK_IMAGE_TILING_OPTIMAL,             // VkImageTiling tiling;
            VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
                VK_IMAGE_USAGE_TRANSFER_DST_BIT, // VkImageUsageFlags usage;
            VK_SHARING_MODE_EXCLUSIVE,           // VkSharingMode sharingMode;
            1u,                                  // uint32_t queueFamilyIndexCount;
            &queueFamilyIndex,                   // const uint32_t* pQueueFamilyIndices;
            VK_IMAGE_LAYOUT_UNDEFINED            // VkImageLayout initialLayout;
        };

        for (size_t i = 0; i < testParams.colorUsed.size(); ++i)
        {
            // Create, allocate and bind image memory.
            m_colorImages.emplace_back(createImage(vk, vkDevice, &colorImageParams));
            m_colorImageAllocs.emplace_back(memAlloc.allocate(
                getImageMemoryRequirements(vk, vkDevice, *m_colorImages.back()), MemoryRequirement::Any));
            VK_CHECK(vk.bindImageMemory(vkDevice, *m_colorImages.back(), m_colorImageAllocs.back()->getMemory(),
                                        m_colorImageAllocs.back()->getOffset()));

            // Create image view.
            {
                const VkImageViewCreateInfo colorAttachmentViewParams = {
                    VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,   // VkStructureType sType;
                    nullptr,                                    // const void* pNext;
                    0u,                                         // VkImageViewCreateFlags flags;
                    *m_colorImages.back(),                      // VkImage image;
                    VK_IMAGE_VIEW_TYPE_2D,                      // VkImageViewType viewType;
                    FORMAT_COLOR,                               // VkFormat format;
                    componentMapping,                           // VkChannelMapping channels;
                    {VK_IMAGE_ASPECT_COLOR_BIT, 0u, 1u, 0u, 1u} // VkImageSubresourceRange subresourceRange;
                };

                m_colorAttachmentViews.emplace_back(createImageView(vk, vkDevice, &colorAttachmentViewParams));
            }

            // Clear image and leave it prepared to be used as a color attachment.
            {
                const VkImageAspectFlags aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
                Move<VkCommandPool> cmdPool;
                Move<VkCommandBuffer> cmdBuffer;

                // Create command pool and buffer
                cmdPool   = createCommandPool(vk, vkDevice, VK_COMMAND_POOL_CREATE_TRANSIENT_BIT, queueFamilyIndex);
                cmdBuffer = allocateCommandBuffer(vk, vkDevice, *cmdPool, VK_COMMAND_BUFFER_LEVEL_PRIMARY);

                // From undefined layout to VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL.
                const VkImageMemoryBarrier preImageBarrier = {
                    VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, // VkStructureType sType;
                    nullptr,                                // const void* pNext;
                    0u,                                     // VkAccessFlags srcAccessMask;
                    VK_ACCESS_TRANSFER_WRITE_BIT,           // VkAccessFlags dstAccessMask;
                    VK_IMAGE_LAYOUT_UNDEFINED,              // VkImageLayout oldLayout;
                    VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,   // VkImageLayout newLayout;
                    VK_QUEUE_FAMILY_IGNORED,                // uint32_t srcQueueFamilyIndex;
                    VK_QUEUE_FAMILY_IGNORED,                // uint32_t dstQueueFamilyIndex;
                    *m_colorImages.back(),                  // VkImage image;
                    {
                        // VkImageSubresourceRange subresourceRange;
                        aspectMask, // VkImageAspect aspect;
                        0u,         // uint32_t baseMipLevel;
                        1u,         // uint32_t mipLevels;
                        0u,         // uint32_t baseArraySlice;
                        1u          // uint32_t arraySize;
                    }};

                // From VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL to VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL.
                const VkImageMemoryBarrier postImageBarrier = {
                    VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,   // VkStructureType sType;
                    nullptr,                                  // const void* pNext;
                    VK_ACCESS_TRANSFER_WRITE_BIT,             // VkAccessFlags srcAccessMask;
                    VK_ACCESS_SHADER_READ_BIT,                // VkAccessFlags dstAccessMask;
                    VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,     // VkImageLayout oldLayout;
                    VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, // VkImageLayout newLayout;
                    VK_QUEUE_FAMILY_IGNORED,                  // uint32_t srcQueueFamilyIndex;
                    VK_QUEUE_FAMILY_IGNORED,                  // uint32_t dstQueueFamilyIndex;
                    *m_colorImages.back(),                    // VkImage image;
                    {
                        // VkImageSubresourceRange subresourceRange;
                        aspectMask, // VkImageAspect aspect;
                        0u,         // uint32_t baseMipLevel;
                        1u,         // uint32_t mipLevels;
                        0u,         // uint32_t baseArraySlice;
                        1u          // uint32_t arraySize;
                    }};

                const VkImageSubresourceRange clearRange = {
                    aspectMask, // VkImageAspectFlags aspectMask;
                    0u,         // uint32_t baseMipLevel;
                    1u,         // uint32_t levelCount;
                    0u,         // uint32_t baseArrayLayer;
                    1u          // uint32_t layerCount;
                };

                // Clear image and transfer layout.
                beginCommandBuffer(vk, *cmdBuffer);
                vk.cmdPipelineBarrier(*cmdBuffer, VK_PIPELINE_STAGE_HOST_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                                      (VkDependencyFlags)0, 0, nullptr, 0, nullptr, 1, &preImageBarrier);
                vk.cmdClearColorImage(*cmdBuffer, *m_colorImages.back(), VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                                      &m_initialColor.color, 1, &clearRange);
                vk.cmdPipelineBarrier(*cmdBuffer, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_ALL_GRAPHICS_BIT,
                                      (VkDependencyFlags)0, 0, nullptr, 0, nullptr, 1, &postImageBarrier);
                endCommandBuffer(vk, *cmdBuffer);

                submitCommandsAndWait(vk, vkDevice, m_context.getUniversalQueue(), cmdBuffer.get());
            }
        }

        if (hasDepthStencil(m_testParams.depthStencilType))
        {
            const VkImageAspectFlags formatAspectMask = getFormatAspectMask(m_testParams.depthStencilFormat);
            const VkImageAspectFlags clearAspectMask =
                m_testParams.clearBothAspects ? formatAspectMask : getClearAspectMask(m_testParams.depthStencilType);

            // Create, allocate and bind image memory.
            m_depthImage = createImage(vk, vkDevice, &depthImageParams);
            m_depthImageAlloc =
                memAlloc.allocate(getImageMemoryRequirements(vk, vkDevice, *m_depthImage), MemoryRequirement::Any);
            VK_CHECK(vk.bindImageMemory(vkDevice, *m_depthImage, m_depthImageAlloc->getMemory(),
                                        m_depthImageAlloc->getOffset()));

            // Create image view.
            {
                const VkImageViewCreateInfo depthAttachmentViewParams = {
                    VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, // VkStructureType sType;
                    nullptr,                                  // const void* pNext;
                    0u,                                       // VkImageViewCreateFlags flags;
                    *m_depthImage,                            // VkImage image;
                    VK_IMAGE_VIEW_TYPE_2D,                    // VkImageViewType viewType;
                    m_testParams.depthStencilFormat,          // VkFormat format;
                    componentMapping,                         // VkChannelMapping channels;
                    {clearAspectMask, 0u, 1u, 0u, 1u}         // VkImageSubresourceRange subresourceRange;
                };

                m_depthAttachmentView = createImageView(vk, vkDevice, &depthAttachmentViewParams);
            }

            // Clear image and leave it prepared to be used as a depth/stencil attachment.
            {
                Move<VkCommandPool> cmdPool;
                Move<VkCommandBuffer> cmdBuffer;

                // Create command pool and buffer
                cmdPool   = createCommandPool(vk, vkDevice, VK_COMMAND_POOL_CREATE_TRANSIENT_BIT, queueFamilyIndex);
                cmdBuffer = allocateCommandBuffer(vk, vkDevice, *cmdPool, VK_COMMAND_BUFFER_LEVEL_PRIMARY);

                // From undefined layout to VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL.
                const VkImageMemoryBarrier preImageBarrier = {
                    VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, // VkStructureType sType;
                    nullptr,                                // const void* pNext;
                    0u,                                     // VkAccessFlags srcAccessMask;
                    VK_ACCESS_TRANSFER_WRITE_BIT,           // VkAccessFlags dstAccessMask;
                    VK_IMAGE_LAYOUT_UNDEFINED,              // VkImageLayout oldLayout;
                    VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,   // VkImageLayout newLayout;
                    VK_QUEUE_FAMILY_IGNORED,                // uint32_t srcQueueFamilyIndex;
                    VK_QUEUE_FAMILY_IGNORED,                // uint32_t dstQueueFamilyIndex;
                    *m_depthImage,                          // VkImage image;
                    {
                        // VkImageSubresourceRange subresourceRange;
                        formatAspectMask, // VkImageAspect aspect;
                        0u,               // uint32_t baseMipLevel;
                        1u,               // uint32_t mipLevels;
                        0u,               // uint32_t baseArraySlice;
                        1u                // uint32_t arraySize;
                    }};

                // From VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL to VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL.
                const VkImageMemoryBarrier postImageBarrier = {
                    VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,           // VkStructureType sType;
                    nullptr,                                          // const void* pNext;
                    VK_ACCESS_TRANSFER_WRITE_BIT,                     // VkAccessFlags srcAccessMask;
                    VK_ACCESS_SHADER_READ_BIT,                        // VkAccessFlags dstAccessMask;
                    VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,             // VkImageLayout oldLayout;
                    VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, // VkImageLayout newLayout;
                    VK_QUEUE_FAMILY_IGNORED,                          // uint32_t srcQueueFamilyIndex;
                    VK_QUEUE_FAMILY_IGNORED,                          // uint32_t dstQueueFamilyIndex;
                    *m_depthImage,                                    // VkImage image;
                    {
                        // VkImageSubresourceRange subresourceRange;
                        formatAspectMask, // VkImageAspect aspect;
                        0u,               // uint32_t baseMipLevel;
                        1u,               // uint32_t mipLevels;
                        0u,               // uint32_t baseArraySlice;
                        1u                // uint32_t arraySize;
                    }};

                const VkImageSubresourceRange clearRange = {
                    clearAspectMask, // VkImageAspectFlags aspectMask;
                    0u,              // uint32_t baseMipLevel;
                    1u,              // uint32_t levelCount;
                    0u,              // uint32_t baseArrayLayer;
                    1u               // uint32_t layerCount;
                };

                // Clear image and transfer layout.
                beginCommandBuffer(vk, *cmdBuffer);
                vk.cmdPipelineBarrier(*cmdBuffer, VK_PIPELINE_STAGE_HOST_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                                      (VkDependencyFlags)0, 0, nullptr, 0, nullptr, 1, &preImageBarrier);
                vk.cmdClearDepthStencilImage(*cmdBuffer, *m_depthImage, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                                             &m_initialColorDepth.depthStencil, 1, &clearRange);
                vk.cmdPipelineBarrier(*cmdBuffer, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_ALL_GRAPHICS_BIT,
                                      (VkDependencyFlags)0, 0, nullptr, 0, nullptr, 1, &postImageBarrier);
                endCommandBuffer(vk, *cmdBuffer);

                submitCommandsAndWait(vk, vkDevice, m_context.getUniversalQueue(), cmdBuffer.get());
            }
        }
    }

    // Create render pass when dynamic_rendering is not tested
    if (testParams.groupParams->renderingType == RENDERING_TYPE_RENDERPASS_LEGACY)
        m_renderPass = createRenderPass<AttachmentDescription1, AttachmentReference1, SubpassDescription1,
                                        SubpassDependency1, RenderPassCreateInfo1>(vk, vkDevice, testParams);
    else if (testParams.groupParams->renderingType == RENDERING_TYPE_RENDERPASS2)
        m_renderPass = createRenderPass<AttachmentDescription2, AttachmentReference2, SubpassDescription2,
                                        SubpassDependency2, RenderPassCreateInfo2>(vk, vkDevice, testParams);

    // Create framebuffer
    if (testParams.groupParams->renderingType != RENDERING_TYPE_DYNAMIC_RENDERING)
    {
        std::vector<VkImageView> imageViews;

        for (auto &movePtr : m_colorAttachmentViews)
            imageViews.push_back(movePtr.get());

        if (hasDepthStencil(m_testParams.depthStencilType))
            imageViews.push_back(m_depthAttachmentView.get());

        const VkFramebufferCreateInfo framebufferParams = {
            VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO,          // VkStructureType sType;
            nullptr,                                            // const void* pNext;
            0u,                                                 // VkFramebufferCreateFlags flags;
            *m_renderPass,                                      // VkRenderPass renderPass;
            static_cast<uint32_t>(imageViews.size()),           // uint32_t attachmentCount;
            (imageViews.empty() ? nullptr : imageViews.data()), // const VkImageView* pAttachments;
            kImageWidth,                                        // uint32_t width;
            kImageHeight,                                       // uint32_t height;
            1u                                                  // uint32_t layers;
        };

        m_framebuffer = createFramebuffer(vk, vkDevice, &framebufferParams);
    }

    // Create pipeline layout for subpass 0.
    {
        const VkDescriptorSetLayoutCreateInfo descriptorSetLayoutParams = {
            VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, // VkStructureType                        sType
            nullptr,                                             // const void*                            pNext
            0u,                                                  // VkDescriptorSetLayoutCreateFlags        flags
            0u,                                                  // uint32_t                                bindingCount
            nullptr                                              // const VkDescriptorSetLayoutBinding*    pBindings
        };
        m_descriptorSetLayout = createDescriptorSetLayout(vk, vkDevice, &descriptorSetLayoutParams);

        const VkPipelineLayoutCreateInfo pipelineLayoutParams = {
            VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, // VkStructureType sType;
            nullptr,                                       // const void* pNext;
            0u,                                            // VkPipelineLayoutCreateFlags flags;
            1u,                                            // uint32_t setLayoutCount;
            &m_descriptorSetLayout.get(),                  // const VkDescriptorSetLayout* pSetLayouts;
            0u,                                            // uint32_t pushConstantRangeCount;
            nullptr                                        // const VkPushConstantRange* pPushConstantRanges;
        };

        m_pipelineLayout = createPipelineLayout(vk, vkDevice, &pipelineLayoutParams);
    }

    m_vertexShaderModule   = createShaderModule(vk, vkDevice, m_context.getBinaryCollection().get("vert_shader"), 0);
    m_fragmentShaderModule = createShaderModule(vk, vkDevice, m_context.getBinaryCollection().get("frag_shader"), 0);

    // Create pipeline.
    {
        const std::vector<VkViewport> viewports(1, makeViewport(m_renderSize));
        const std::vector<VkRect2D> scissors(1, makeRect2D(m_renderSize));

        const VkPipelineColorBlendAttachmentState colorBlendAttachmentState = {
            VK_FALSE,                // VkBool32                    blendEnable
            VK_BLEND_FACTOR_ZERO,    // VkBlendFactor            srcColorBlendFactor
            VK_BLEND_FACTOR_ZERO,    // VkBlendFactor            dstColorBlendFactor
            VK_BLEND_OP_ADD,         // VkBlendOp                colorBlendOp
            VK_BLEND_FACTOR_ZERO,    // VkBlendFactor            srcAlphaBlendFactor
            VK_BLEND_FACTOR_ZERO,    // VkBlendFactor            dstAlphaBlendFactor
            VK_BLEND_OP_ADD,         // VkBlendOp                alphaBlendOp
            VK_COLOR_COMPONENT_R_BIT // VkColorComponentFlags    colorWriteMask
                | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT};

        std::vector<VkPipelineColorBlendAttachmentState> colorBlendAttachmentStates;
        for (size_t i = 0; i < testParams.colorUsed.size(); ++i)
            colorBlendAttachmentStates.push_back(colorBlendAttachmentState);

        const VkPipelineColorBlendStateCreateInfo colorBlendStateCreateInfo = {
            VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO, // VkStructureType                                sType
            nullptr,           // const void*                                    pNext
            0u,                // VkPipelineColorBlendStateCreateFlags            flags
            VK_FALSE,          // VkBool32                                        logicOpEnable
            VK_LOGIC_OP_CLEAR, // VkLogicOp                                    logicOp
            static_cast<uint32_t>(
                colorBlendAttachmentStates.size()), // uint32_t                                        attachmentCount
            (colorBlendAttachmentStates.empty() ?
                 nullptr :
                 colorBlendAttachmentStates.data()), // const VkPipelineColorBlendAttachmentState*    pAttachments
            {0.0f, 0.0f, 0.0f, 0.0f}                 // float                                        blendConstants[4]
        };

        void *pNext = nullptr;
#ifndef CTS_USES_VULKANSC
        const std::vector<VkFormat> colorAttachmentFormats(testParams.colorUsed.size(), FORMAT_COLOR);
        const bool hasDepth = m_testParams.depthStencilType == DEPTH_STENCIL_BOTH ||
                              m_testParams.depthStencilType == DEPTH_STENCIL_DEPTH_ONLY;
        const bool hasStencil = m_testParams.depthStencilType == DEPTH_STENCIL_BOTH ||
                                m_testParams.depthStencilType == DEPTH_STENCIL_STENCIL_ONLY;
        VkPipelineRenderingCreateInfoKHR renderingCreateInfo{
            VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO_KHR,
            nullptr,
            0u,
            static_cast<uint32_t>(colorAttachmentFormats.size()),
            colorAttachmentFormats.data(),
            (hasDepth ? m_testParams.depthStencilFormat : vk::VK_FORMAT_UNDEFINED),
            (hasStencil ? m_testParams.depthStencilFormat : vk::VK_FORMAT_UNDEFINED),
        };

        if (testParams.groupParams->renderingType == RENDERING_TYPE_DYNAMIC_RENDERING)
            pNext = &renderingCreateInfo;
#endif // CTS_USES_VULKANSC

        m_graphicsPipeline = makeGraphicsPipeline(
            vk,                      // const DeviceInterface&                            vk
            vkDevice,                // const VkDevice                                    device
            *m_pipelineLayout,       // const VkPipelineLayout                            pipelineLayout
            *m_vertexShaderModule,   // const VkShaderModule                                vertexShaderModule
            VK_NULL_HANDLE,          // const VkShaderModule                                tessellationControlModule
            VK_NULL_HANDLE,          // const VkShaderModule                                tessellationEvalModule
            VK_NULL_HANDLE,          // const VkShaderModule                                geometryShaderModule
            *m_fragmentShaderModule, // const VkShaderModule                                fragmentShaderModule
            *m_renderPass,           // const VkRenderPass                                renderPass
            viewports,               // const std::vector<VkViewport>&                    viewports
            scissors,                // const std::vector<VkRect2D>&                        scissors
            VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, // const VkPrimitiveTopology                        topology
            0u,                                  // const uint32_t                                    subpass
            0u,                                  // const uint32_t                                    patchControlPoints
            nullptr, // const VkPipelineVertexInputStateCreateInfo*        vertexInputStateCreateInfo
            nullptr, // const VkPipelineRasterizationStateCreateInfo*    rasterizationStateCreateInfo
            nullptr, // const VkPipelineMultisampleStateCreateInfo*        multisampleStateCreateInfo
            nullptr, // const VkPipelineDepthStencilStateCreateInfo*        depthStencilStateCreateInfo
            &colorBlendStateCreateInfo, // const VkPipelineColorBlendStateCreateInfo*        colorBlendStateCreateInfo
            nullptr,                    // const VkPipelineDynamicStateCreateInfo*            dynamicStateCreateInfo
            pNext);                     // const void*                                        pNext
    }

    // Create command pool
    m_cmdPool = createCommandPool(vk, vkDevice, VK_COMMAND_POOL_CREATE_TRANSIENT_BIT, queueFamilyIndex);

    // Create command buffer
    if (testParams.groupParams->renderingType == RENDERING_TYPE_RENDERPASS_LEGACY)
        createCommandBuffer<RenderpassSubpass1>(vk, vkDevice);
    else if (testParams.groupParams->renderingType == RENDERING_TYPE_RENDERPASS2)
        createCommandBuffer<RenderpassSubpass2>(vk, vkDevice);
    else
    {
#ifndef CTS_USES_VULKANSC
        createCommandBufferDynamicRendering(vk, vkDevice);
#endif // CTS_USES_VULKANSC
    }
}

template <typename RenderpassSubpass>
void UnusedClearAttachmentTestInstance::createCommandBuffer(const DeviceInterface &vk, VkDevice vkDevice)
{
    m_cmdBuffer = allocateCommandBuffer(vk, vkDevice, *m_cmdPool, VK_COMMAND_BUFFER_LEVEL_PRIMARY);

    const VkClearRect clearRect = {
        {
            // VkRect2D rect;
            {
                0,
                0,
            },                          // VkOffset2D offset;
            {kImageWidth, kImageHeight} // VkExtent2D extent;
        },
        0u, // uint32_t baseArrayLayer;
        1u  // uint32_t layerCount;
    };

    std::vector<VkClearAttachment> clearAttachments;
    for (size_t i = 0; i < m_testParams.colorUsed.size(); ++i)
    {
        const VkClearAttachment clearAttachment = {
            VK_IMAGE_ASPECT_COLOR_BIT, // VkImageAspectFlags aspectMask;
            static_cast<uint32_t>(i),  // uint32_t colorAttachment;
            m_clearColor               // VkClearValue clearValue;
        };
        clearAttachments.push_back(clearAttachment);
    }

    if (hasDepthStencil(m_testParams.depthStencilType))
    {
        const VkClearAttachment clearAttachment = {
            getClearAspectMask(m_testParams.depthStencilType), // VkImageAspectFlags aspectMask;
            0u,                                                // uint32_t colorAttachment;
            m_clearColorDepth                                  // VkClearValue clearValue;
        };
        clearAttachments.push_back(clearAttachment);
    }

    beginCommandBuffer(vk, *m_cmdBuffer, 0u);

    VkRect2D renderArea = makeRect2D(m_renderSize);

    const VkRenderPassBeginInfo renderPassBeginInfo{
        VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, // VkStructureType sType;
        nullptr,                                  // const void* pNext;
        *m_renderPass,                            // VkRenderPass renderPass;
        *m_framebuffer,                           // VkFramebuffer framebuffer;
        renderArea,                               // VkRect2D renderArea;
        0u,                                       // uint32_t clearValueCount;
        nullptr                                   // const VkClearValue* pClearValues;
    };

    const typename RenderpassSubpass::SubpassBeginInfo subpassBeginInfo(nullptr, VK_SUBPASS_CONTENTS_INLINE);
    RenderpassSubpass::cmdBeginRenderPass(vk, *m_cmdBuffer, &renderPassBeginInfo, &subpassBeginInfo);

    vk.cmdBindPipeline(*m_cmdBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, *m_graphicsPipeline);
    if (!clearAttachments.empty())
    {
        vk.cmdClearAttachments(*m_cmdBuffer, static_cast<uint32_t>(clearAttachments.size()), clearAttachments.data(),
                               1u, &clearRect);
    }

    const typename RenderpassSubpass::SubpassEndInfo subpassEndInfo(nullptr);
    RenderpassSubpass::cmdEndRenderPass(vk, *m_cmdBuffer, &subpassEndInfo);

    endCommandBuffer(vk, *m_cmdBuffer);
}

#ifndef CTS_USES_VULKANSC
void UnusedClearAttachmentTestInstance::createCommandBufferDynamicRendering(const DeviceInterface &vk,
                                                                            VkDevice vkDevice)
{
    const VkClearRect clearRect{
        {
            // VkRect2D rect;
            {
                0,
                0,
            },                          // VkOffset2D offset;
            {kImageWidth, kImageHeight} // VkExtent2D extent;
        },
        0u, // uint32_t baseArrayLayer;
        1u  // uint32_t layerCount;
    };

    std::vector<VkClearAttachment> clearAttachments;
    for (size_t i = 0; i < m_testParams.colorUsed.size(); ++i)
    {
        const VkClearAttachment clearAttachment = {
            VK_IMAGE_ASPECT_COLOR_BIT, // VkImageAspectFlags aspectMask;
            static_cast<uint32_t>(i),  // uint32_t colorAttachment;
            m_clearColor               // VkClearValue clearValue;
        };
        clearAttachments.push_back(clearAttachment);
    }

    if (m_testParams.depthStencilUsed)
    {
        const VkImageAspectFlags aspectMask     = m_testParams.clearBothAspects ?
                                                      getFormatAspectMask(m_testParams.depthStencilFormat) :
                                                      getClearAspectMask(m_testParams.depthStencilType);
        const VkClearAttachment clearAttachment = {
            aspectMask,       // VkImageAspectFlags aspectMask;
            0u,               // uint32_t colorAttachment;
            m_clearColorDepth // VkClearValue clearValue;
        };
        clearAttachments.push_back(clearAttachment);
    }

    VkRect2D renderArea = makeRect2D(m_renderSize);
    std::vector<VkRenderingAttachmentInfoKHR> colorAttachments;
    for (size_t i = 0; i < m_colorAttachmentViews.size(); ++i)
    {
        colorAttachments.push_back({
            VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO_KHR,                           // VkStructureType sType;
            nullptr,                                                                   // const void* pNext;
            (m_testParams.colorUsed[i]) ? *m_colorAttachmentViews[i] : VK_NULL_HANDLE, // VkImageView imageView;
            VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,                                  // VkImageLayout imageLayout;
            VK_RESOLVE_MODE_NONE,         // VkResolveModeFlagBits resolveMode;
            VK_NULL_HANDLE,               // VkImageView resolveImageView;
            VK_IMAGE_LAYOUT_UNDEFINED,    // VkImageLayout resolveImageLayout;
            VK_ATTACHMENT_LOAD_OP_LOAD,   // VkAttachmentLoadOp loadOp;
            VK_ATTACHMENT_STORE_OP_STORE, // VkAttachmentStoreOp storeOp;
            m_clearColor                  // VkClearValue clearValue;
        });
    }

    VkRenderingAttachmentInfoKHR depthAttachment{
        VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO_KHR,                           // VkStructureType sType;
        nullptr,                                                                   // const void* pNext;
        (m_testParams.depthStencilUsed) ? *m_depthAttachmentView : VK_NULL_HANDLE, // VkImageView imageView;
        VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,                          // VkImageLayout imageLayout;
        VK_RESOLVE_MODE_NONE,                                                      // VkResolveModeFlagBits resolveMode;
        VK_NULL_HANDLE,                                                            // VkImageView resolveImageView;
        VK_IMAGE_LAYOUT_UNDEFINED,                                                 // VkImageLayout resolveImageLayout;
        VK_ATTACHMENT_LOAD_OP_LOAD,                                                // VkAttachmentLoadOp loadOp;
        VK_ATTACHMENT_STORE_OP_STORE,                                              // VkAttachmentStoreOp storeOp;
        m_clearColorDepth                                                          // VkClearValue clearValue;
    };

    const bool hasDepth = (m_testParams.depthStencilType == DEPTH_STENCIL_BOTH ||
                           m_testParams.depthStencilType == DEPTH_STENCIL_DEPTH_ONLY) &&
                          m_testParams.depthStencilUsed;
    const bool hasStencil = (m_testParams.depthStencilType == DEPTH_STENCIL_BOTH ||
                             m_testParams.depthStencilType == DEPTH_STENCIL_STENCIL_ONLY) &&
                            m_testParams.depthStencilUsed;

    std::vector<VkFormat> colorAttachmentFormats(m_testParams.colorUsed.size(), VK_FORMAT_UNDEFINED);
    for (size_t i = 0; i < m_testParams.colorUsed.size(); ++i)
        if (m_testParams.colorUsed[i])
            colorAttachmentFormats[i] = FORMAT_COLOR;

    VkCommandBufferInheritanceRenderingInfoKHR inheritanceRenderingInfo{
        VK_STRUCTURE_TYPE_COMMAND_BUFFER_INHERITANCE_RENDERING_INFO_KHR,    // VkStructureType sType;
        nullptr,                                                            // const void* pNext;
        0u,                                                                 // VkRenderingFlagsKHR flags;
        0u,                                                                 // uint32_t viewMask;
        static_cast<uint32_t>(colorAttachmentFormats.size()),               // uint32_t colorAttachmentCount;
        colorAttachmentFormats.data(),                                      // const VkFormat* pColorAttachmentFormats;
        hasDepth ? m_testParams.depthStencilFormat : VK_FORMAT_UNDEFINED,   // VkFormat depthAttachmentFormat;
        hasStencil ? m_testParams.depthStencilFormat : VK_FORMAT_UNDEFINED, // VkFormat stencilAttachmentFormat;
        VK_SAMPLE_COUNT_1_BIT, // VkSampleCountFlagBits rasterizationSamples;
    };

    const VkCommandBufferInheritanceInfo bufferInheritanceInfo = initVulkanStructure(&inheritanceRenderingInfo);
    VkCommandBufferBeginInfo commandBufBeginParams{
        VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, // VkStructureType sType;
        nullptr,                                     // const void* pNext;
        VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT, // VkCommandBufferUsageFlags flags;
        &bufferInheritanceInfo};

    VkRenderingInfoKHR renderingInfo{
        VK_STRUCTURE_TYPE_RENDERING_INFO_KHR,
        nullptr,
        0u,                                             // VkRenderingFlagsKHR flags;
        renderArea,                                     // VkRect2D renderArea;
        1u,                                             // uint32_t layerCount;
        0u,                                             // uint32_t viewMask;
        static_cast<uint32_t>(colorAttachments.size()), // uint32_t colorAttachmentCount;
        colorAttachments.empty() ? nullptr :
                                   colorAttachments.data(), // const VkRenderingAttachmentInfoKHR* pColorAttachments;
        hasDepth ? &depthAttachment : nullptr,              // const VkRenderingAttachmentInfoKHR* pDepthAttachment;
        hasStencil ? &depthAttachment : nullptr,            // const VkRenderingAttachmentInfoKHR* pStencilAttachment;
    };

    m_cmdBuffer = allocateCommandBuffer(vk, vkDevice, *m_cmdPool, VK_COMMAND_BUFFER_LEVEL_PRIMARY);

    if (m_testParams.groupParams->useSecondaryCmdBuffer)
    {
        m_secCmdBuffer = allocateCommandBuffer(vk, vkDevice, *m_cmdPool, VK_COMMAND_BUFFER_LEVEL_SECONDARY);

        // record secondary command buffer
        if (m_testParams.groupParams->secondaryCmdBufferCompletelyContainsDynamicRenderpass)
        {
            inheritanceRenderingInfo.flags = VK_RENDERING_CONTENTS_SECONDARY_COMMAND_BUFFERS_BIT;
            vk.beginCommandBuffer(*m_secCmdBuffer, &commandBufBeginParams);
            vk.cmdBeginRendering(*m_secCmdBuffer, &renderingInfo);
        }
        else
        {
            commandBufBeginParams.flags |= VK_COMMAND_BUFFER_USAGE_RENDER_PASS_CONTINUE_BIT;
            vk.beginCommandBuffer(*m_secCmdBuffer, &commandBufBeginParams);
        }

        vk.cmdBindPipeline(*m_secCmdBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, *m_graphicsPipeline);
        if (!clearAttachments.empty())
        {
            vk.cmdClearAttachments(*m_secCmdBuffer, static_cast<uint32_t>(clearAttachments.size()),
                                   clearAttachments.data(), 1u, &clearRect);
        }

        if (m_testParams.groupParams->secondaryCmdBufferCompletelyContainsDynamicRenderpass)
            vk.cmdEndRendering(*m_secCmdBuffer);
        endCommandBuffer(vk, *m_secCmdBuffer);

        // record primary command buffer
        beginCommandBuffer(vk, *m_cmdBuffer, 0u);
        if (!m_testParams.groupParams->secondaryCmdBufferCompletelyContainsDynamicRenderpass)
        {
            renderingInfo.flags = vk::VK_SUBPASS_CONTENTS_SECONDARY_COMMAND_BUFFERS;
            vk.cmdBeginRendering(*m_cmdBuffer, &renderingInfo);
        }
        vk.cmdExecuteCommands(*m_cmdBuffer, 1u, &*m_secCmdBuffer);
        if (!m_testParams.groupParams->secondaryCmdBufferCompletelyContainsDynamicRenderpass)
            vk.cmdEndRendering(*m_cmdBuffer);
        endCommandBuffer(vk, *m_cmdBuffer);
    }
    else
    {
        beginCommandBuffer(vk, *m_cmdBuffer, 0u);
        vk.cmdBeginRendering(*m_cmdBuffer, &renderingInfo);

        vk.cmdBindPipeline(*m_cmdBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, *m_graphicsPipeline);
        if (!clearAttachments.empty())
        {
            vk.cmdClearAttachments(*m_cmdBuffer, static_cast<uint32_t>(clearAttachments.size()),
                                   clearAttachments.data(), 1u, &clearRect);
        }

        vk.cmdEndRendering(*m_cmdBuffer);
        endCommandBuffer(vk, *m_cmdBuffer);
    }
}
#endif // CTS_USES_VULKANSC

tcu::TestStatus UnusedClearAttachmentTestInstance::iterate(void)
{
    const DeviceInterface &vk       = m_context.getDeviceInterface();
    const VkDevice vkDevice         = m_context.getDevice();
    const VkQueue queue             = m_context.getUniversalQueue();
    const uint32_t queueFamilyIndex = m_context.getUniversalQueueFamilyIndex();
    SimpleAllocator allocator(
        vk, vkDevice,
        getPhysicalDeviceMemoryProperties(m_context.getInstanceInterface(), m_context.getPhysicalDevice()));

    submitCommandsAndWait(vk, vkDevice, queue, m_cmdBuffer.get());

    // Read result images.
    std::vector<de::MovePtr<tcu::TextureLevel>> imagePixels;
    for (size_t i = 0; i < m_testParams.colorUsed.size(); ++i)
        imagePixels.emplace_back(pipeline::readColorAttachment(vk, vkDevice, queue, queueFamilyIndex, allocator,
                                                               *m_colorImages[i], FORMAT_COLOR, m_renderSize)
                                     .release());

    // Verify pixel colors match.
    for (size_t i = 0; i < imagePixels.size(); ++i)
    {
        const tcu::ConstPixelBufferAccess &imageAccess = imagePixels[i]->getAccess();
        const float *refColor = (m_testParams.colorUsed[i] ? m_clearColor.color.float32 : m_initialColor.color.float32);

#ifdef CTS_USES_VULKANSC
        if (m_context.getTestContext().getCommandLine().isSubProcess())
#endif // CTS_USES_VULKANSC
        {
            for (int y = 0; y < imageAccess.getHeight(); ++y)
                for (int x = 0; x < imageAccess.getWidth(); ++x)
                {
                    const tcu::Vec4 color = imageAccess.getPixel(x, y);

                    for (uint32_t cpnt = 0; cpnt < 4; ++cpnt)
                        if (de::abs(color[cpnt] - refColor[cpnt]) > 0.01f)
                        {
                            std::ostringstream msg;

                            msg << "Attachment " << i << " with mismatched pixel (" << x << ", " << y
                                << "): expecting pixel value [";
                            for (uint32_t j = 0; j < 4; ++j)
                                msg << ((j == 0) ? "" : ", ") << refColor[j];
                            msg << "] and found [";
                            for (uint32_t j = 0; j < 4; ++j)
                                msg << ((j == 0) ? "" : ", ") << color[j];
                            msg << "]";

                            return tcu::TestStatus::fail(msg.str());
                        }
                }
        }
    }

    if (hasDepthStencil(m_testParams.depthStencilType))
    {
        const bool depthOnly   = isDepthOnly(m_testParams.depthStencilType);
        const bool stencilOnly = isStencilOnly(m_testParams.depthStencilType);

        const bool checkDepth   = !stencilOnly || m_testParams.clearBothAspects;
        const bool checkStencil = !depthOnly || m_testParams.clearBothAspects;

        if (checkDepth)
        {
            de::MovePtr<tcu::TextureLevel> depthPixels =
                pipeline::readDepthAttachment(vk, vkDevice, queue, queueFamilyIndex, allocator, *m_depthImage,
                                              m_testParams.depthStencilFormat, m_renderSize);
            const tcu::ConstPixelBufferAccess &depthAccess = depthPixels->getAccess();
            const float refDepth =
                ((m_testParams.depthStencilUsed && !stencilOnly) ? m_clearColorDepth.depthStencil.depth :
                                                                   m_initialColorDepth.depthStencil.depth);

#ifdef CTS_USES_VULKANSC
            if (m_context.getTestContext().getCommandLine().isSubProcess())
#endif // CTS_USES_VULKANSC
            {
                for (int y = 0; y < depthAccess.getHeight(); ++y)
                    for (int x = 0; x < depthAccess.getWidth(); ++x)
                    {
                        const float value = depthAccess.getPixDepth(x, y);
                        if (de::abs(value - refDepth) > 0.001f)
                        {
                            std::ostringstream msg;

                            msg << "Depth/stencil attachment with mismatched depth value at pixel (" << x << ", " << y
                                << "): expected value " << refDepth << " and found " << value;
                            return tcu::TestStatus::fail(msg.str());
                        }
                    }
            }
        }

        if (checkStencil)
        {
            // Note read*Attachment leaves the attachment in the VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL layout, so the current layout
            // depends on if we have previously read the depth aspect or not.
            const VkImageLayout currentLayout =
                (checkDepth ? VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL : VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL);
            de::MovePtr<tcu::TextureLevel> stencilPixels =
                pipeline::readStencilAttachment(vk, vkDevice, queue, queueFamilyIndex, allocator, *m_depthImage,
                                                m_testParams.depthStencilFormat, m_renderSize, currentLayout);
            const tcu::ConstPixelBufferAccess &stencilAccess = stencilPixels->getAccess();
            const uint32_t refStencil =
                ((m_testParams.depthStencilUsed && !depthOnly) ? m_clearColorDepth.depthStencil.stencil :
                                                                 m_initialColorDepth.depthStencil.stencil);

#ifdef CTS_USES_VULKANSC
            if (m_context.getTestContext().getCommandLine().isSubProcess())
#endif // CTS_USES_VULKANSC
            {
                for (int y = 0; y < stencilAccess.getHeight(); ++y)
                    for (int x = 0; x < stencilAccess.getWidth(); ++x)
                    {
                        const int value = stencilAccess.getPixStencil(x, y);
                        if (value < 0 || static_cast<uint32_t>(value) != refStencil)
                        {
                            std::ostringstream msg;

                            msg << "Depth/stencil attachment with mismatched stencil value at pixel (" << x << ", " << y
                                << "): expected value " << refStencil << " and found " << value;
                            return tcu::TestStatus::fail(msg.str());
                        }
                    }
            }
        }
    }

    return tcu::TestStatus::pass("Pass");
}

using CallbackFunction = std::function<void(const std::vector<bool> &)>;

void runCallbackOnCombination(std::vector<bool> &array, size_t current_index, CallbackFunction callback)
{
    DE_ASSERT(current_index < array.size());
    for (size_t i = 0; i < DE_LENGTH_OF_ARRAY(DE_BOOL_VALUES); ++i)
    {
        array[current_index] = DE_BOOL_VALUES[i];
        if (current_index == array.size() - 1)
            callback(array);
        else
            runCallbackOnCombination(array, current_index + 1, callback);
    }
}

void runCallbackOnCombination(std::vector<bool> &array, CallbackFunction callback)
{
    runCallbackOnCombination(array, 0, callback);
}

std::string getUsed(bool value)
{
    return (value ? "used" : "unused");
}

std::string getCombName(const std::vector<bool> &array)
{
    std::ostringstream name;
    for (size_t i = 0; i < array.size(); ++i)
        name << ((i == 0) ? "" : "_") << "color" << getUsed(array[i]);
    return name.str();
}

} // namespace

tcu::TestCaseGroup *createRenderPassUnusedClearAttachmentTests(tcu::TestContext &testCtx,
                                                               const SharedGroupParams groupParams)
{
    // Unused attachments with vkCmdClearAttachments
    de::MovePtr<tcu::TestCaseGroup> testGroup(new tcu::TestCaseGroup(testCtx, "unused_clear_attachments"));

    for (int depthStencilType = 0; depthStencilType < DEPTH_STENCIL_MAX_ENUM; ++depthStencilType)
    {
        const DepthStencilType dsType = static_cast<DepthStencilType>(depthStencilType);
        const auto dsFormats          = getFormats(dsType);

        for (const auto dsFormat : dsFormats)
        {
            for (size_t i = 0; i < DE_LENGTH_OF_ARRAY(DE_BOOL_VALUES); ++i)
            {
                const bool depthStencilUse = DE_BOOL_VALUES[i];

                if (groupParams->renderingType == RENDERING_TYPE_DYNAMIC_RENDERING && dsType != DEPTH_STENCIL_NONE &&
                    !depthStencilUse && groupParams->useSecondaryCmdBuffer &&
                    !groupParams->secondaryCmdBufferCompletelyContainsDynamicRenderpass)
                {
                    // In dynamic rendering, we cannot have D/S format set for attachment in secondary command buffer,
                    // while having no attachment in rendering info in primary command buffer.
                    //
                    // Spec:
                    // If vkCmdExecuteCommands is being called within a render pass instance begun with vkCmdBeginRendering and
                    // the VkRenderingInfo::pDepthAttachment->imageView parameter to vkCmdBeginRendering was VK_NULL_HANDLE,
                    // the value of the depthAttachmentFormat member of the VkCommandBufferInheritanceRenderingInfo structure included
                    // in the pNext chain of VkCommandBufferBeginInfo::pInheritanceInfo used to begin recording each element of
                    // pCommandBuffers must be VK_FORMAT_UNDEFINED
                    continue;
                }

                const std::string dsCase = depthStencilTypeName(dsType, dsFormat);
                std::vector<TestParams> testTypes;

                if (hasDepthStencil(dsType))
                    testTypes.emplace_back(0, dsType, depthStencilUse, dsFormat, groupParams); // No color attachments.
                testTypes.emplace_back(1, dsType, depthStencilUse, dsFormat, groupParams); // Single color attachment.
                testTypes.emplace_back(COLOR_ATTACHMENTS_NUMBER, dsType, depthStencilUse, dsFormat,
                                       groupParams); // Multiple color attachments.

                for (auto &params : testTypes)
                {
                    if (!params.colorUsed.empty())
                    {
                        runCallbackOnCombination(params.colorUsed,
                                                 [&](const std::vector<bool> &array)
                                                 {
                                                     std::string name = getCombName(array) + "_" + dsCase;
                                                     if (hasDepthStencil(dsType))
                                                         name += std::string("_") + getUsed(depthStencilUse);
                                                     testGroup->addChild(
                                                         new UnusedClearAttachmentTest(testCtx, name, params));
                                                 });
                    }
                    else
                    {
                        std::string name = dsCase + "_" + getUsed(depthStencilUse);
                        testGroup->addChild(new UnusedClearAttachmentTest(testCtx, name, params));
                    }
                }

                if (!hasDepthStencil(dsType))
                    break;
            }
        }

        if (groupParams->renderingType == RENDERING_TYPE_DYNAMIC_RENDERING &&
            (isDepthOnly(dsType) || isStencilOnly(dsType)))
        {
            for (const VkFormat dsFormat : {VK_FORMAT_D32_SFLOAT_S8_UINT, VK_FORMAT_D24_UNORM_S8_UINT})
            {
                TestParams params(0, dsType, true, dsFormat, groupParams);
                params.clearBothAspects = true;

                const std::string name = depthStencilTypeName(dsType, dsFormat) + "_used_clear_both_aspects";
                testGroup->addChild(new UnusedClearAttachmentTest(testCtx, name, params));
            }
        }
    }

    return testGroup.release();
}

} // namespace renderpass
} // namespace vkt
