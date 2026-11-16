/*------------------------------------------------------------------------
 * Vulkan Conformance Tests
 * ------------------------
 *
 * Copyright (c) 2026 The Khronos Group Inc.
 * Copyright (c) 2026 Valve Corporation.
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
 * \brief Image layout changes on transfer and compute queues after queue family ownership transfers
 *//*--------------------------------------------------------------------*/
#include "vktApiCopyLayoutChangeAfterQfotTests.hpp"

#include "vktTestCaseUtil.hpp"
#include "vktTestGroupUtil.hpp"

#include "vkBarrierUtil.hpp"
#include "vkBufferWithMemory.hpp"
#include "vkCmdUtil.hpp"
#include "vkImageUtil.hpp"
#include "vkImageWithMemory.hpp"
#include "vkObjUtil.hpp"
#include "vkQueryUtil.hpp"
#include "vkRefUtil.hpp"
#include "vkStrUtil.hpp"
#include "vkTypeUtil.hpp"

#include "tcuImageCompare.hpp"
#include "tcuTestLog.hpp"
#include "tcuTexture.hpp"
#include "tcuTextureUtil.hpp"
#include "tcuVectorType.hpp"

#include <algorithm>
#include <cstring>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

namespace vkt
{

namespace api
{

namespace
{

using namespace vk;

// TEST MECHANISM:
//
// Implementations may keep image contents compressed with driver-internal metadata (for example, DCC or HTILE in RADV)
// in some layouts and queue families but not in others. When an image changes to a layout that cannot use compression,
// the implementation must decompress it, and that may be hard to do on queues without graphics support.
// Implementations may perform layout changes that happen in queue family ownership transfers (QFOTs) on the queue with
// the most capabilities. These tests check the case where the QFOT keeps the layout unchanged and the layout change
// happens later in a separate barrier on the queue without graphics, which then needs to deal with the compressed image
// on its own.
//
// FromGraphics direction:
//
//     Universal queue:
//         barrier(UNDEFINED -> TRANSFER_DST_OPTIMAL)
//         vkCmdCopyBufferToImage(garbage pattern)  // So a missing decompression cannot read zeros from fresh memory.
//         barrier(TRANSFER_DST_OPTIMAL -> attachment layout)
//         render pass(LOAD_OP_CLEAR, optional partial draws)
//         release(attachment layout -> attachment layout, universal -> other)
//     Transfer or compute queue:
//         acquire(attachment layout -> attachment layout, universal -> other)
//         barrier(attachment layout -> copy layout)  // Layout change after the QFOT on the queue without graphics.
//         vkCmdCopyImageToBuffer and verify
//
// ToGraphics direction:
//
//     Transfer or compute queue:
//         barrier(UNDEFINED -> copy layout)
//         vkCmdCopyBufferToImage(pattern)
//         barrier(copy layout -> attachment layout)  // Layout change before the QFOT on the queue without graphics.
//         release(attachment layout -> attachment layout, other -> universal)
//     Universal queue:
//         acquire(attachment layout -> attachment layout, other -> universal)
//         render pass(LOAD_OP_LOAD, optional partial draws)
//         barrier(attachment layout -> TRANSFER_SRC_OPTIMAL)
//         vkCmdCopyImageToBuffer and verify
//
// Partial draws cover two overlapping scissored quads with edges not aligned to typical compression tiles, so the image
// contains a mix of cleared (or loaded) and drawn areas, and some tiles contain both:
//
//     Color: each quad writes a constant color from push constants. The second quad overwrites the first one.
//     Depth: the depth value comes from the viewport (minDepth == maxDepth == value), with VK_COMPARE_OP_LESS.
//     Stencil: VK_STENCIL_OP_INCREMENT_AND_CLAMP with VK_COMPARE_OP_ALWAYS, so the overlap is incremented twice.
//
// Exact results:
//
//     Every value is chosen so the spec guarantees an exact result, and verification first compares memory directly.
//     Float to UNORM conversions are only guaranteed to be exact for 0.0 and 1.0, so those are the only values drawn
//     into UNORM color and depth attachments. Float formats use values that are exactly representable (e.g. 0.25).
//
//     Clear values use only zeros and ones, which implementations commonly fast clear: color (0, 0, 0, 1) for
//     R8G8B8A8_UNORM and (1, 1, 1, 1) for R16G16B16A16_SFLOAT, depth 1.0 and stencil 0, so clear-only cases may leave
//     just clear metadata.
//     The garbage pattern (0xA5 bytes, or 0.4375 for float depth) never matches the expected values.
//
// Variants:
//
//     - Format and aspect: color, depth and stencil formats, with each aspect of depth/stencil formats tested on its
//       own. Images are large for color (1024x1024, since some implementations only compress large color images,
//       for example RADV needs more than 512x512 to use DCC) and smaller for depth/stencil (100x76, not a multiple of
//       typical 8x8 compression tiles).
//     - Direction: FromGraphics or ToGraphics, as described above.
//     - Other queue: transfer-only or compute-only queue family.
//     - Graphics work: render pass load operation only, or with partial draws.
//     - Depth/stencil attachment layout: DEPTH_STENCIL_ATTACHMENT_OPTIMAL for all aspects (combined), or
//       DEPTH_ATTACHMENT_OPTIMAL and STENCIL_ATTACHMENT_OPTIMAL for each aspect (separate).
//     - Copy layout on the other queue: GENERAL or TRANSFER_SRC/DST_OPTIMAL.

// Queue family on the other side of the ownership transfer. The universal (graphics) queue is always the other end.
enum class OtherQueue
{
    Transfer = 0, // Transfer-only queue family (no graphics or compute).
    Compute,      // Compute-only queue family (no graphics).
};

enum class Direction
{
    FromGraphics = 0, // Render on the universal queue, change layout and copy on the other queue (see above).
    ToGraphics,       // Copy and change layout on the other queue, render and copy on the universal queue.
};

// Work done inside the render pass besides the load operation.
enum class GraphicsWork
{
    LoadOpOnly = 0, // Just the load (clear or load) and store operations.
    PartialDraw,    // Also draw two partial quads (see above).
};

// Image states in the test, mapped to layouts by LayoutChangeAfterQfotParams::getLayout().
enum class ImageState
{
    Undefined = 0, // Initial state.
    Prefill,       // Receiving the garbage pattern (FromGraphics only).
    Attachment,    // Attachment layout used in the render pass and kept unchanged by the QFOT.
    Copy,          // Layout used for copies on the other queue.
    Readback,      // Layout used for the final copy on the universal queue (ToGraphics only).
};

struct LayoutChangeAfterQfotParams
{
    VkFormat format;              // Color, depth, stencil or depth/stencil format.
    VkImageAspectFlagBits aspect; // COLOR, DEPTH or STENCIL: written, transferred and verified.
    OtherQueue otherQueue;
    Direction direction;
    GraphicsWork graphicsWork;
    bool separateLayouts; // Depth/stencil only: DEPTH_ATTACHMENT_OPTIMAL and STENCIL_ATTACHMENT_OPTIMAL instead of
                          // DEPTH_STENCIL_ATTACHMENT_OPTIMAL. Must be false for color.
    bool generalLayout;   // GENERAL instead of TRANSFER_SRC/DST_OPTIMAL as the copy layout on the other queue.

    bool isColor() const
    {
        return (aspect == VK_IMAGE_ASPECT_COLOR_BIT);
    }

    bool isFromGraphics() const
    {
        return (direction == Direction::FromGraphics);
    }

    bool hasDraws() const
    {
        return (graphicsWork == GraphicsWork::PartialDraw);
    }

    // All aspects of the image format, which are always transferred and transitioned together.
    VkImageAspectFlags getFormatAspects() const
    {
        return getImageAspectFlags(mapVkFormat(format));
    }

    // Color images need to be large for some implementations to enable compression (for example, RADV needs more than
    // 512x512 for DCC/CMASK). Depth/stencil compression is usually enabled for much smaller images (for example, RADV
    // uses HTILE from 8x8), and partial tiles are more interesting there.
    VkExtent3D getExtent() const
    {
        return (isColor() ? makeExtent3D(1024u, 1024u, 1u) : makeExtent3D(100u, 76u, 1u));
    }

    VkImageLayout getLayout(ImageState state, VkImageAspectFlagBits layoutAspect) const
    {
        switch (state)
        {
        case ImageState::Undefined:
            return VK_IMAGE_LAYOUT_UNDEFINED;
        case ImageState::Prefill:
            return VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        case ImageState::Attachment:
            if (isColor())
                return VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            if (!separateLayouts)
                return VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
            return ((layoutAspect == VK_IMAGE_ASPECT_DEPTH_BIT) ? VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL :
                                                                  VK_IMAGE_LAYOUT_STENCIL_ATTACHMENT_OPTIMAL);
        case ImageState::Copy:
            if (generalLayout)
                return VK_IMAGE_LAYOUT_GENERAL;
            return (isFromGraphics() ? VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL : VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
        case ImageState::Readback:
            return VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        default:
            DE_ASSERT(false);
            break;
        }
        return VK_IMAGE_LAYOUT_UNDEFINED;
    }

    VkImageUsageFlags getAttachmentUsage() const
    {
        return (isColor() ? static_cast<VkImageUsageFlags>(VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT) :
                            static_cast<VkImageUsageFlags>(VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT));
    }

    VkPipelineStageFlags getAttachmentStages() const
    {
        return (isColor() ? static_cast<VkPipelineStageFlags>(VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT) :
                            static_cast<VkPipelineStageFlags>(VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT |
                                                              VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT));
    }

    VkAccessFlags getAttachmentWriteAccess() const
    {
        return (isColor() ? static_cast<VkAccessFlags>(VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT) :
                            static_cast<VkAccessFlags>(VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT));
    }

    VkAccessFlags getAttachmentAccess() const
    {
        return (isColor() ? static_cast<VkAccessFlags>(VK_ACCESS_COLOR_ATTACHMENT_READ_BIT |
                                                       VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT) :
                            static_cast<VkAccessFlags>(VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT |
                                                       VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT));
    }

    // Exclusive sharing, since QFOTs are the point of the test. No storage usage, since it may disable compression.
    std::unique_ptr<VkImageCreateInfo> getImageCreateInfo() const
    {
        const auto usage = (getAttachmentUsage() | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT);

        std::unique_ptr<VkImageCreateInfo> createInfo(new VkImageCreateInfo(initVulkanStructure()));
        createInfo->imageType     = VK_IMAGE_TYPE_2D;
        createInfo->format        = format;
        createInfo->extent        = getExtent();
        createInfo->mipLevels     = 1u;
        createInfo->arrayLayers   = 1u;
        createInfo->samples       = VK_SAMPLE_COUNT_1_BIT;
        createInfo->tiling        = VK_IMAGE_TILING_OPTIMAL;
        createInfo->usage         = usage;
        createInfo->sharingMode   = VK_SHARING_MODE_EXCLUSIVE;
        createInfo->initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        return createInfo;
    }

    // Format of the tested aspect in buffer memory, for buffer<->image copies.
    tcu::TextureFormat getCopyFormat() const
    {
        switch (aspect)
        {
        case VK_IMAGE_ASPECT_COLOR_BIT:
            return mapVkFormat(format);
        case VK_IMAGE_ASPECT_DEPTH_BIT:
            return getDepthCopyFormat(format);
        case VK_IMAGE_ASPECT_STENCIL_BIT:
            return getStencilCopyFormat(format);
        default:
            DE_ASSERT(false);
            break;
        }
        return tcu::TextureFormat();
    }

    bool isFloatDepth() const
    {
        return (aspect == VK_IMAGE_ASPECT_DEPTH_BIT && getCopyFormat().type == tcu::TextureFormat::FLOAT);
    }

    // Fast clears are often limited to values made of zeros and ones, so these values make it likely that the image
    // holds only clear metadata in the clear-only variants. R16G16B16A16_SFLOAT uses all ones because some hardware
    // only fast clears it with all components equal (for example, fp16 (0, 0, 0, 1) is not a fast clear value for RADV
    // on GFX11 without comp-to-single).
    VkClearValue getClearValue() const
    {
        if (!isColor())
            return makeClearValueDepthStencil(1.0f, 0u);
        if (format == VK_FORMAT_R8G8B8A8_UNORM)
            return makeClearValueColorF32(0.0f, 0.0f, 0.0f, 1.0f);
        DE_ASSERT(format == VK_FORMAT_R16G16B16A16_SFLOAT);
        return makeClearValueColorF32(1.0f, 1.0f, 1.0f, 1.0f);
    }

    // Color written by each partial draw. UNORM colors only use 0.0 and 1.0, which convert exactly.
    std::vector<tcu::Vec4> getDrawColors() const
    {
        if (format == VK_FORMAT_R8G8B8A8_UNORM)
            return std::vector<tcu::Vec4>{tcu::Vec4(1.0f, 0.0f, 1.0f, 1.0f), tcu::Vec4(0.0f, 1.0f, 1.0f, 1.0f)};
        DE_ASSERT(format == VK_FORMAT_R16G16B16A16_SFLOAT);
        return std::vector<tcu::Vec4>{tcu::Vec4(0.25f, 0.5f, 2.0f, 1.0f), tcu::Vec4(0.5f, 2.0f, 0.25f, 1.0f)};
    }

    // Depth written by each partial draw. UNORM depth only uses 0.0, which converts exactly.
    std::vector<float> getDrawDepths() const
    {
        if (isFloatDepth())
            return std::vector<float>{0.25f, 0.75f};
        return std::vector<float>{0.0f, 0.0f};
    }

    // Scissors of the partial draws, overlapping and with edges not aligned to 8 pixels.
    std::vector<VkRect2D> getDrawRects() const
    {
        const auto extent = getExtent();
        const auto w      = static_cast<int32_t>(extent.width);
        const auto h      = static_cast<int32_t>(extent.height);

        const auto makeRect = [](int32_t x0, int32_t y0, int32_t x1, int32_t y1)
        { return makeRect2D(x0, y0, static_cast<uint32_t>(x1 - x0), static_cast<uint32_t>(y1 - y0)); };

        return std::vector<VkRect2D>{
            makeRect(w / 8 + 1, h / 8 + 1, w / 2 + 3, h / 2 + 5),
            makeRect(w * 3 / 8 + 3, h * 3 / 8 + 3, w * 7 / 8 + 1, h * 7 / 8 + 1),
        };
    }
};

using LayoutChangeAfterQfotParamsPtr = std::shared_ptr<const LayoutChangeAfterQfotParams>;

// Garbage written to the whole image before the clear in FromGraphics cases, so a skipped decompression cannot go
// unnoticed even with zero clear values: fresh memory is often zeroed.
constexpr uint8_t kGarbageByte = 0xA5u;
constexpr float kGarbageDepth  = 0.4375f; // Float depth copies need values in the [0, 1] range.

uint32_t getOtherQueueFamilyIndex(Context &context, OtherQueue otherQueue)
{
    const auto index = ((otherQueue == OtherQueue::Transfer) ? context.getTransferQueueFamilyIndex() :
                                                               context.getComputeQueueFamilyIndex());
    return static_cast<uint32_t>(index);
}

// Throws NotSupportedError if the device does not have the queue.
VkQueue getOtherQueue(Context &context, OtherQueue otherQueue)
{
    return ((otherQueue == OtherQueue::Transfer) ? context.getTransferQueue() : context.getComputeQueue());
}

void checkSupport(Context &context, LayoutChangeAfterQfotParamsPtr params)
{
    const auto ctx = context.getContextCommonData();

    getOtherQueue(context, params->otherQueue);

    const auto queueFamilies = getPhysicalDeviceQueueFamilyProperties(ctx.vki, ctx.physicalDevice);
    if ((queueFamilies.at(ctx.qfIndex).queueFlags & VK_QUEUE_GRAPHICS_BIT) == 0u)
        TCU_THROW(NotSupportedError, "Universal queue does not support graphics");

    context.requireDeviceFunctionality("VK_KHR_create_renderpass2");

    // separateDepthStencilLayouts is mandatory with the extension and with Vulkan 1.2.
    if (params->separateLayouts)
        context.requireDeviceFunctionality("VK_KHR_separate_depth_stencil_layouts");

    const auto createInfo = params->getImageCreateInfo();
    VkImageFormatProperties formatProperties;
    const auto res = ctx.vki.getPhysicalDeviceImageFormatProperties(
        ctx.physicalDevice, createInfo->format, createInfo->imageType, createInfo->tiling, createInfo->usage,
        createInfo->flags, &formatProperties);
    if (res == VK_ERROR_FORMAT_NOT_SUPPORTED)
        TCU_THROW(NotSupportedError, "Format not supported for the required usage");

    // Depth/stencil buffer<->image copies on queues without graphics need maintenance10 (its feature is mandatory for
    // the extension) and per-format support. Both directions copy on the other queue.
    if (!params->isColor())
    {
        context.requireDeviceFunctionality("VK_KHR_maintenance10");

#ifndef CTS_USES_VULKANSC
        const bool isDepth   = (params->aspect == VK_IMAGE_ASPECT_DEPTH_BIT);
        const bool isXfer    = (params->otherQueue == OtherQueue::Transfer);
        const auto wantedBit = (isDepth ? (isXfer ? VK_FORMAT_FEATURE_2_DEPTH_COPY_ON_TRANSFER_QUEUE_BIT_KHR :
                                                    VK_FORMAT_FEATURE_2_DEPTH_COPY_ON_COMPUTE_QUEUE_BIT_KHR) :
                                          (isXfer ? VK_FORMAT_FEATURE_2_STENCIL_COPY_ON_TRANSFER_QUEUE_BIT_KHR :
                                                    VK_FORMAT_FEATURE_2_STENCIL_COPY_ON_COMPUTE_QUEUE_BIT_KHR));

        const auto formatProperties3 = context.getFormatProperties(params->format);
        if ((formatProperties3.optimalTilingFeatures & wantedBit) == 0u)
            TCU_THROW(NotSupportedError, "Copies of the tested aspect not supported on the other queue");
#endif // CTS_USES_VULKANSC
    }
}

// The vertex shader draws a full-screen quad at depth 0, so the viewport decides the final depth value, and scissors
// limit the drawn area. Color attachments get their color from push constants. Depth/stencil attachments do not need a
// fragment shader.
void initPrograms(SourceCollections &dst, LayoutChangeAfterQfotParamsPtr params)
{
    std::ostringstream vert;
    vert << "#version 460\n"
         << "void main (void) {\n"
         << "    const vec2 pos = vec2(float(gl_VertexIndex & 1), float((gl_VertexIndex >> 1) & 1));\n"
         << "    gl_Position = vec4(pos * 2.0 - 1.0, 0.0, 1.0);\n"
         << "}\n";
    dst.glslSources.add("vert") << glu::VertexSource(vert.str());

    if (params->isColor())
    {
        std::ostringstream frag;
        frag << "#version 460\n"
             << "layout (push_constant, std430) uniform PushConstantBlock { vec4 color; } pc;\n"
             << "layout (location=0) out vec4 outColor;\n"
             << "void main (void) {\n"
             << "    outColor = pc.color;\n"
             << "}\n";
        dst.glslSources.add("frag") << glu::FragmentSource(frag.str());
    }
}

// Single-attachment render pass. The tested aspect is cleared or loaded and stored. In FromGraphics cases the other
// aspect of depth/stencil formats is cleared and stored too. In ToGraphics cases it was never written, so its contents
// do not matter. With separate layouts, stencil layouts are given explicitly.
Move<VkRenderPass> makeTestRenderPass(const DeviceInterface &vkd, VkDevice device,
                                      const LayoutChangeAfterQfotParams &params)
{
    const auto tcuFormat    = mapVkFormat(params.format);
    const bool hasStencil   = tcu::hasStencilComponent(tcuFormat.order);
    const bool fromGraphics = params.isFromGraphics();
    const auto isTested     = [&](VkImageAspectFlagBits aspect) { return (params.aspect == aspect); };
    const auto getLoadOp    = [&](VkImageAspectFlagBits aspect)
    {
        return (fromGraphics     ? VK_ATTACHMENT_LOAD_OP_CLEAR :
                isTested(aspect) ? VK_ATTACHMENT_LOAD_OP_LOAD :
                                   VK_ATTACHMENT_LOAD_OP_DONT_CARE);
    };
    const auto getStoreOp = [&](VkImageAspectFlagBits aspect)
    { return ((fromGraphics || isTested(aspect)) ? VK_ATTACHMENT_STORE_OP_STORE : VK_ATTACHMENT_STORE_OP_DONT_CARE); };

    // The main load/store ops apply to color or depth, and the main layout to color, depth or stencil-only formats.
    const auto mainAspect =
        (params.isColor() ?
             VK_IMAGE_ASPECT_COLOR_BIT :
             (tcu::hasDepthComponent(tcuFormat.order) ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_STENCIL_BIT));
    const auto mainLayout    = params.getLayout(ImageState::Attachment, mainAspect);
    const auto stencilLayout = params.getLayout(ImageState::Attachment, VK_IMAGE_ASPECT_STENCIL_BIT);

    // Separate stencil layouts are only needed with both aspects. Stencil-only formats use STENCIL_ATTACHMENT_OPTIMAL
    // as the main layout, which is not allowed when the stencil layout structures are present (VUID 06251).
    const bool useStencilLayoutStructs =
        (params.separateLayouts && hasStencil && mainAspect != VK_IMAGE_ASPECT_STENCIL_BIT);

    VkAttachmentDescriptionStencilLayout attStencilLayout = initVulkanStructure();
    attStencilLayout.stencilInitialLayout                 = stencilLayout;
    attStencilLayout.stencilFinalLayout                   = stencilLayout;

    VkAttachmentDescription2 attachment = initVulkanStructure(useStencilLayoutStructs ? &attStencilLayout : nullptr);
    attachment.format                   = params.format;
    attachment.samples                  = VK_SAMPLE_COUNT_1_BIT;
    attachment.loadOp                   = getLoadOp(mainAspect);
    attachment.storeOp                  = getStoreOp(mainAspect);
    attachment.stencilLoadOp = (hasStencil ? getLoadOp(VK_IMAGE_ASPECT_STENCIL_BIT) : VK_ATTACHMENT_LOAD_OP_DONT_CARE);
    attachment.stencilStoreOp =
        (hasStencil ? getStoreOp(VK_IMAGE_ASPECT_STENCIL_BIT) : VK_ATTACHMENT_STORE_OP_DONT_CARE);
    attachment.initialLayout = mainLayout;
    attachment.finalLayout   = mainLayout;

    VkAttachmentReferenceStencilLayout refStencilLayout = initVulkanStructure();
    refStencilLayout.stencilLayout                      = stencilLayout;

    VkAttachmentReference2 attachmentRef = initVulkanStructure(useStencilLayoutStructs ? &refStencilLayout : nullptr);
    attachmentRef.attachment             = 0u;
    attachmentRef.layout                 = mainLayout;
    attachmentRef.aspectMask             = 0u; // Only used for input attachments.

    VkSubpassDescription2 subpass   = initVulkanStructure();
    subpass.pipelineBindPoint       = VK_PIPELINE_BIND_POINT_GRAPHICS;
    subpass.colorAttachmentCount    = (params.isColor() ? 1u : 0u);
    subpass.pColorAttachments       = (params.isColor() ? &attachmentRef : nullptr);
    subpass.pDepthStencilAttachment = (params.isColor() ? nullptr : &attachmentRef);

    VkRenderPassCreateInfo2 createInfo = initVulkanStructure();
    createInfo.attachmentCount         = 1u;
    createInfo.pAttachments            = &attachment;
    createInfo.subpassCount            = 1u;
    createInfo.pSubpasses              = &subpass;

    return createRenderPass2(vkd, device, &createInfo);
}

// Image barriers covering all aspects of the image. With separate depth/stencil layouts, each aspect gets its own
// barrier, since DEPTH_* layouts cannot be used with the stencil aspect and vice versa.
std::vector<VkImageMemoryBarrier> makeImageBarriers(const LayoutChangeAfterQfotParams &params, VkImage image,
                                                    VkAccessFlags srcAccess, VkAccessFlags dstAccess,
                                                    ImageState oldState, ImageState newState,
                                                    uint32_t srcQueueFamily = VK_QUEUE_FAMILY_IGNORED,
                                                    uint32_t dstQueueFamily = VK_QUEUE_FAMILY_IGNORED)
{
    const auto formatAspects = params.getFormatAspects();
    std::vector<VkImageMemoryBarrier> barriers;

    const auto addBarrier = [&](VkImageAspectFlags rangeAspects, VkImageAspectFlagBits layoutAspect)
    {
        const auto range = makeImageSubresourceRange(rangeAspects, 0u, 1u, 0u, 1u);
        barriers.push_back(makeImageMemoryBarrier(srcAccess, dstAccess, params.getLayout(oldState, layoutAspect),
                                                  params.getLayout(newState, layoutAspect), image, range,
                                                  srcQueueFamily, dstQueueFamily));
    };

    if (params.separateLayouts)
    {
        for (const auto aspect : {VK_IMAGE_ASPECT_DEPTH_BIT, VK_IMAGE_ASPECT_STENCIL_BIT})
        {
            if ((formatAspects & aspect) != 0u)
                addBarrier(aspect, aspect);
        }
    }
    else
        addBarrier(formatAspects, params.aspect);

    return barriers;
}

void recordImageBarriers(const DeviceInterface &vkd, VkCommandBuffer cmdBuffer, VkPipelineStageFlags srcStages,
                         VkPipelineStageFlags dstStages, const std::vector<VkImageMemoryBarrier> &barriers)
{
    cmdPipelineImageMemoryBarrier(vkd, cmdBuffer, srcStages, dstStages, de::dataOrNull(barriers), barriers.size());
}

// The 8 most significant bits of X8_D24 texels in buffer memory are padding: copies write undefined values to X bits
// (see the copies chapter), and tcu leaves them untouched in the reference, so clear them in both before comparing.
void clearD24Padding(const tcu::PixelBufferAccess &access)
{
    const auto format = access.getFormat();
    if (format.order != tcu::TextureFormat::D || format.type != tcu::TextureFormat::UNSIGNED_INT_24_8_REV)
        return;

    for (int y = 0; y < access.getHeight(); ++y)
        for (int x = 0; x < access.getWidth(); ++x)
        {
            const auto texelPtr = reinterpret_cast<uint32_t *>(access.getPixelPtr(x, y));
            *texelPtr &= 0x00FFFFFFu;
        }
}

// Data uploaded to the image: garbage in FromGraphics cases, or a pattern of exact values in ToGraphics cases.
tcu::TextureLevel makeUploadData(const LayoutChangeAfterQfotParams &params)
{
    const auto extent = params.getExtent();
    const auto width  = static_cast<int>(extent.width);
    const auto height = static_cast<int>(extent.height);
    tcu::TextureLevel level(params.getCopyFormat(), width, height);
    const auto access = level.getAccess();

    if (params.isFromGraphics())
    {
        if (params.isFloatDepth())
            tcu::clearDepth(access, kGarbageDepth);
        else
        {
            const auto dataSize = static_cast<size_t>(width * height * tcu::getPixelSize(access.getFormat()));
            std::memset(access.getDataPtr(), kGarbageByte, dataSize);
        }
    }
    else
    {
        // Float values are converted to texels here on the host, and copies preserve those bits, so the exact rounding
        // does not matter: the reference starts from the same bytes. Only device-side conversions (clears and draws)
        // are limited to values the spec guarantees to be exact.
        for (int y = 0; y < height; ++y)
            for (int x = 0; x < width; ++x)
            {
                const int k = x * 3 + y * 5;
                switch (params.aspect)
                {
                case VK_IMAGE_ASPECT_COLOR_BIT:
                {
                    const tcu::Vec4 unormColor(static_cast<float>(k % 256) / 255.0f,
                                               static_cast<float>((k / 7) % 256) / 255.0f,
                                               static_cast<float>((x ^ y) % 256) / 255.0f, 1.0f);
                    const tcu::Vec4 floatColor(static_cast<float>(k % 64) / 16.0f,
                                               static_cast<float>((k / 7) % 64) / 16.0f,
                                               static_cast<float>((x ^ y) % 64) / 16.0f, 1.0f);
                    access.setPixel((params.format == VK_FORMAT_R8G8B8A8_UNORM) ? unormColor : floatColor, x, y);
                    break;
                }
                case VK_IMAGE_ASPECT_DEPTH_BIT:
                {
                    // UNORM depth gets codes k / maxCode. Float depth gets k / 64 in [0, 1], the range required by
                    // buffer to image copies into D32_SFLOAT without VK_EXT_depth_range_unrestricted.
                    const bool isD16   = (access.getFormat().type == tcu::TextureFormat::UNORM_INT16);
                    const auto maxCode = (isD16 ? 65535.0f : 16777215.0f);
                    const auto depth   = (params.isFloatDepth() ? static_cast<float>(k % 65) / 64.0f :
                                                                  static_cast<float>(k % 1021) / maxCode);
                    access.setPixDepth(depth, x, y);
                    break;
                }
                case VK_IMAGE_ASPECT_STENCIL_BIT:
                    access.setPixStencil(k % 256, x, y);
                    break;
                default:
                    DE_ASSERT(false);
                    break;
                }
            }
    }

    return level;
}

// Expected contents of the tested aspect after the render pass.
tcu::TextureLevel makeExpectedData(const LayoutChangeAfterQfotParams &params, const tcu::TextureLevel &uploadData)
{
    const auto extent = params.getExtent();
    tcu::TextureLevel expected(params.getCopyFormat(), static_cast<int>(extent.width), static_cast<int>(extent.height));
    const auto access = expected.getAccess();

    if (params.isFromGraphics())
    {
        const auto clearValue = params.getClearValue();
        switch (params.aspect)
        {
        case VK_IMAGE_ASPECT_COLOR_BIT:
            tcu::clear(access, tcu::Vec4(clearValue.color.float32));
            break;
        case VK_IMAGE_ASPECT_DEPTH_BIT:
            tcu::clearDepth(access, clearValue.depthStencil.depth);
            break;
        case VK_IMAGE_ASPECT_STENCIL_BIT:
            tcu::clearStencil(access, static_cast<int>(clearValue.depthStencil.stencil));
            break;
        default:
            DE_ASSERT(false);
            break;
        }
    }
    else
    {
        const auto dataSize =
            static_cast<size_t>(access.getWidth() * access.getHeight() * tcu::getPixelSize(access.getFormat()));
        std::memcpy(access.getDataPtr(), uploadData.getAccess().getDataPtr(), dataSize);
    }

    if (params.hasDraws())
    {
        const auto rects  = params.getDrawRects();
        const auto colors = (params.isColor() ? params.getDrawColors() : std::vector<tcu::Vec4>());
        const auto depths = (params.isColor() ? std::vector<float>() : params.getDrawDepths());

        for (size_t i = 0; i < rects.size(); ++i)
        {
            const auto &rect = rects.at(i);
            const auto xEnd  = rect.offset.x + static_cast<int>(rect.extent.width);
            const auto yEnd  = rect.offset.y + static_cast<int>(rect.extent.height);

            for (int y = rect.offset.y; y < yEnd; ++y)
                for (int x = rect.offset.x; x < xEnd; ++x)
                {
                    switch (params.aspect)
                    {
                    case VK_IMAGE_ASPECT_COLOR_BIT:
                        access.setPixel(colors.at(i), x, y);
                        break;
                    case VK_IMAGE_ASPECT_DEPTH_BIT:
                        // VK_COMPARE_OP_LESS. No rounding is involved: UNORM formats draw 0.0, so only zero codes fail,
                        // and float formats compare exact values (k / 64 against 0.25 and 0.75).
                        if (depths.at(i) < access.getPixDepth(x, y))
                            access.setPixDepth(depths.at(i), x, y);
                        break;
                    case VK_IMAGE_ASPECT_STENCIL_BIT:
                        // VK_STENCIL_OP_INCREMENT_AND_CLAMP.
                        access.setPixStencil(std::min(access.getPixStencil(x, y) + 1, 255), x, y);
                        break;
                    default:
                        DE_ASSERT(false);
                        break;
                    }
                }
        }
    }

    clearD24Padding(access);
    return expected;
}

// Records the render pass with the optional partial draws. Graphics resources are created by the caller.
void recordRenderPass(const DeviceInterface &vkd, VkCommandBuffer cmdBuffer, const LayoutChangeAfterQfotParams &params,
                      VkRenderPass renderPass, VkFramebuffer framebuffer, VkPipeline pipeline,
                      VkPipelineLayout pipelineLayout)
{
    const auto extent     = params.getExtent();
    const auto renderArea = makeRect2D(extent.width, extent.height);
    const auto clearValue = params.getClearValue();

    beginRenderPass(vkd, cmdBuffer, renderPass, framebuffer, renderArea, 1u, &clearValue);

    if (params.hasDraws())
    {
        const auto rects  = params.getDrawRects();
        const auto colors = (params.isColor() ? params.getDrawColors() : std::vector<tcu::Vec4>());
        const auto depths = (params.isColor() ? std::vector<float>() : params.getDrawDepths());

        vkd.cmdBindPipeline(cmdBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
        for (size_t i = 0; i < rects.size(); ++i)
        {
            // The vertex shader uses depth 0, so minDepth == maxDepth decides the depth value without interpolation.
            const auto depth    = (params.isColor() ? 0.0f : depths.at(i));
            const auto viewport = makeViewport(0.0f, 0.0f, static_cast<float>(extent.width),
                                               static_cast<float>(extent.height), depth, depth);

            vkd.cmdSetViewport(cmdBuffer, 0u, 1u, &viewport);
            vkd.cmdSetScissor(cmdBuffer, 0u, 1u, &rects.at(i));
            if (params.isColor())
                vkd.cmdPushConstants(cmdBuffer, pipelineLayout, VK_SHADER_STAGE_FRAGMENT_BIT, 0u,
                                     DE_SIZEOF32(tcu::Vec4), &colors.at(i));
            vkd.cmdDraw(cmdBuffer, 4u, 1u, 0u, 0u);
        }
    }

    endRenderPass(vkd, cmdBuffer);
}

Move<VkPipeline> makeTestPipeline(const DeviceInterface &vkd, VkDevice device,
                                  const LayoutChangeAfterQfotParams &params, const BinaryCollection &binaries,
                                  VkPipelineLayout pipelineLayout, VkRenderPass renderPass)
{
    const auto vertModule = createShaderModule(vkd, device, binaries.get("vert"));
    const auto fragModule =
        (params.isColor() ? createShaderModule(vkd, device, binaries.get("frag")) : Move<VkShaderModule>());

    const VkPipelineVertexInputStateCreateInfo vertexInputState = initVulkanStructure();

    // makeGraphicsPipeline() enables rasterizer discard by default without fragment shaders.
    VkPipelineRasterizationStateCreateInfo rasterizationState = initVulkanStructure();
    rasterizationState.rasterizerDiscardEnable                = VK_FALSE;
    rasterizationState.polygonMode                            = VK_POLYGON_MODE_FILL;
    rasterizationState.cullMode                               = VK_CULL_MODE_NONE;
    rasterizationState.lineWidth                              = 1.0f;

    // Depth/stencil-only render passes have no color attachments.
    const VkPipelineColorBlendStateCreateInfo noColorBlendState = initVulkanStructure();
    const auto colorBlendStatePtr                               = (params.isColor() ? nullptr : &noColorBlendState);

    // Only the tested aspect is drawn to.
    const bool testDepth   = (params.aspect == VK_IMAGE_ASPECT_DEPTH_BIT);
    const bool testStencil = (params.aspect == VK_IMAGE_ASPECT_STENCIL_BIT);

    const VkStencilOpState stencilOpState = {
        VK_STENCIL_OP_KEEP,                // failOp
        VK_STENCIL_OP_INCREMENT_AND_CLAMP, // passOp
        VK_STENCIL_OP_KEEP,                // depthFailOp
        VK_COMPARE_OP_ALWAYS,              // compareOp
        0xFFu,                             // compareMask
        0xFFu,                             // writeMask
        0u,                                // reference
    };

    VkPipelineDepthStencilStateCreateInfo depthStencilState = initVulkanStructure();
    depthStencilState.depthTestEnable                       = makeVkBool(testDepth);
    depthStencilState.depthWriteEnable                      = makeVkBool(testDepth);
    depthStencilState.depthCompareOp                        = VK_COMPARE_OP_LESS;
    depthStencilState.stencilTestEnable                     = makeVkBool(testStencil);
    depthStencilState.front                                 = stencilOpState;
    depthStencilState.back                                  = stencilOpState;
    const auto depthStencilStatePtr                         = (params.isColor() ? nullptr : &depthStencilState);

    const std::vector<VkDynamicState> dynamicStates{VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo dynamicState = initVulkanStructure();
    dynamicState.dynamicStateCount                = de::sizeU32(dynamicStates);
    dynamicState.pDynamicStates                   = de::dataOrNull(dynamicStates);

    const std::vector<VkViewport> noViewports;
    const std::vector<VkRect2D> noScissors;

    return makeGraphicsPipeline(vkd, device, pipelineLayout, *vertModule, VK_NULL_HANDLE, VK_NULL_HANDLE,
                                VK_NULL_HANDLE, *fragModule, renderPass, noViewports, noScissors,
                                VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP, 0u, 0u, &vertexInputState, &rasterizationState,
                                nullptr, depthStencilStatePtr, colorBlendStatePtr, &dynamicState);
}

void verifyResults(tcu::TestLog &log, const LayoutChangeAfterQfotParams &params,
                   const tcu::ConstPixelBufferAccess &reference, const tcu::ConstPixelBufferAccess &result)
{
    const auto dataSize =
        static_cast<size_t>(reference.getWidth() * reference.getHeight() * tcu::getPixelSize(reference.getFormat()));

    // Expected values are exact, so compare memory first and only use the slower comparisons, which log the images,
    // when there are differences or when logging all images.
    if (!log.logAllImages() && std::memcmp(reference.getDataPtr(), result.getDataPtr(), dataSize) == 0)
        return;

    const auto logMode = tcu::COMPARE_LOG_ON_ERROR;
    bool ok            = false;

    if (params.isColor())
        ok = tcu::floatThresholdCompare(log, "Result", "", reference, result, tcu::Vec4(0.0f), logMode);
    else
        ok = tcu::dsThresholdCompare(log, "Result", "", reference, result, 0.0f, logMode);

    if (!ok)
        TCU_FAIL("Unexpected results found; check log for details --");
}

tcu::TestStatus layoutChangeAfterQfotTest(Context &context, LayoutChangeAfterQfotParamsPtr params)
{
    const auto ctx            = context.getContextCommonData();
    const auto &binaries      = context.getBinaryCollection();
    const auto extent         = params->getExtent();
    const auto copyFormat     = params->getCopyFormat();
    const auto otherQueue     = getOtherQueue(context, params->otherQueue);
    const auto otherQF        = getOtherQueueFamilyIndex(context, params->otherQueue);
    const auto universalQF    = ctx.qfIndex;
    const bool fromGraphics   = params->isFromGraphics();
    const auto attStages      = params->getAttachmentStages();
    const auto attAccess      = params->getAttachmentAccess();
    const auto attWriteAccess = params->getAttachmentWriteAccess();
    const auto copyAspect     = static_cast<VkImageAspectFlags>(params->aspect);

    // Image and view.
    const auto imageCreateInfo = params->getImageCreateInfo();
    ImageWithMemory image(ctx.vkd, ctx.device, ctx.allocator, *imageCreateInfo, MemoryRequirement::Any);
    const auto viewRange = makeImageSubresourceRange(params->getFormatAspects(), 0u, 1u, 0u, 1u);
    const auto imageView = makeImageView(ctx.vkd, ctx.device, *image, VK_IMAGE_VIEW_TYPE_2D, params->format, viewRange);

    // Buffers for the upload and the readback, with the same size.
    const auto bufferSize =
        static_cast<VkDeviceSize>(extent.width * extent.height * static_cast<uint32_t>(tcu::getPixelSize(copyFormat)));
    const auto uploadData = makeUploadData(*params);
    const auto expected   = makeExpectedData(*params, uploadData);

    const auto uploadBufferInfo = makeBufferCreateInfo(bufferSize, VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
    BufferWithMemory uploadBuffer(ctx.vkd, ctx.device, ctx.allocator, uploadBufferInfo, HostIntent::W);
    uploadBuffer.writeData(uploadData.getAccess().getDataPtr(), static_cast<size_t>(bufferSize));

    const auto readbackBufferInfo = makeBufferCreateInfo(bufferSize, VK_BUFFER_USAGE_TRANSFER_DST_BIT);
    BufferWithMemory readbackBuffer(ctx.vkd, ctx.device, ctx.allocator, readbackBufferInfo, HostIntent::R);

    const auto copyRegion = makeBufferImageCopy(extent, makeImageSubresourceLayers(copyAspect, 0u, 0u, 1u));

    // Graphics resources.
    const auto renderPass  = makeTestRenderPass(ctx.vkd, ctx.device, *params);
    const auto framebuffer = makeFramebuffer(ctx.vkd, ctx.device, *renderPass, *imageView, extent.width, extent.height);
    const auto pcRange     = makePushConstantRange(VK_SHADER_STAGE_FRAGMENT_BIT, 0u, DE_SIZEOF32(tcu::Vec4));
    const auto pipelineLayout =
        makePipelineLayout(ctx.vkd, ctx.device, VK_NULL_HANDLE, (params->isColor() ? &pcRange : nullptr));
    const auto pipeline = makeTestPipeline(ctx.vkd, ctx.device, *params, binaries, *pipelineLayout, *renderPass);

    // Command buffers.
    const auto universalCmdPool = makeCommandPool(ctx.vkd, ctx.device, universalQF);
    const auto universalCmdBuffer =
        allocateCommandBuffer(ctx.vkd, ctx.device, *universalCmdPool, VK_COMMAND_BUFFER_LEVEL_PRIMARY);
    const auto otherCmdPool = makeCommandPool(ctx.vkd, ctx.device, otherQF);
    const auto otherCmdBuffer =
        allocateCommandBuffer(ctx.vkd, ctx.device, *otherCmdPool, VK_COMMAND_BUFFER_LEVEL_PRIMARY);

    const auto recordReadback = [&](VkCommandBuffer cmdBuffer, ImageState state)
    {
        ctx.vkd.cmdCopyImageToBuffer(cmdBuffer, *image, params->getLayout(state, params->aspect), *readbackBuffer, 1u,
                                     &copyRegion);
        const auto hostBarrier = makeMemoryBarrier(VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_HOST_READ_BIT);
        cmdPipelineMemoryBarrier(ctx.vkd, cmdBuffer, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT,
                                 &hostBarrier);
    };

    // Each submission is waited on before the next one, which orders the release before the acquire.
    if (fromGraphics)
    {
        {
            const auto cmdBuffer = *universalCmdBuffer;
            beginCommandBuffer(ctx.vkd, cmdBuffer);

            recordImageBarriers(ctx.vkd, cmdBuffer, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                                makeImageBarriers(*params, *image, 0u, VK_ACCESS_TRANSFER_WRITE_BIT,
                                                  ImageState::Undefined, ImageState::Prefill));
            ctx.vkd.cmdCopyBufferToImage(cmdBuffer, *uploadBuffer, *image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1u,
                                         &copyRegion);
            recordImageBarriers(ctx.vkd, cmdBuffer, VK_PIPELINE_STAGE_TRANSFER_BIT, attStages,
                                makeImageBarriers(*params, *image, VK_ACCESS_TRANSFER_WRITE_BIT, attAccess,
                                                  ImageState::Prefill, ImageState::Attachment));

            recordRenderPass(ctx.vkd, cmdBuffer, *params, *renderPass, *framebuffer, *pipeline, *pipelineLayout);

            // Release keeping the attachment layout.
            recordImageBarriers(ctx.vkd, cmdBuffer, attStages, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,
                                makeImageBarriers(*params, *image, attWriteAccess, 0u, ImageState::Attachment,
                                                  ImageState::Attachment, universalQF, otherQF));

            endCommandBuffer(ctx.vkd, cmdBuffer);
            submitCommandsAndWait(ctx.vkd, ctx.device, ctx.queue, cmdBuffer);
        }
        {
            const auto cmdBuffer = *otherCmdBuffer;
            beginCommandBuffer(ctx.vkd, cmdBuffer);

            // Acquire keeping the attachment layout.
            const auto transferAccess = (VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT);
            recordImageBarriers(ctx.vkd, cmdBuffer, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                                makeImageBarriers(*params, *image, 0u, transferAccess, ImageState::Attachment,
                                                  ImageState::Attachment, universalQF, otherQF));

            // Layout change on the queue without graphics, chained to the acquire through the transfer stage. The
            // acquire already made the attachment writes visible, so no source access is needed.
            recordImageBarriers(ctx.vkd, cmdBuffer, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                                makeImageBarriers(*params, *image, 0u, VK_ACCESS_TRANSFER_READ_BIT,
                                                  ImageState::Attachment, ImageState::Copy));

            recordReadback(cmdBuffer, ImageState::Copy);

            endCommandBuffer(ctx.vkd, cmdBuffer);
            submitCommandsAndWait(ctx.vkd, ctx.device, otherQueue, cmdBuffer);
        }
    }
    else
    {
        {
            const auto cmdBuffer = *otherCmdBuffer;
            beginCommandBuffer(ctx.vkd, cmdBuffer);

            recordImageBarriers(ctx.vkd, cmdBuffer, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                                makeImageBarriers(*params, *image, 0u, VK_ACCESS_TRANSFER_WRITE_BIT,
                                                  ImageState::Undefined, ImageState::Copy));
            ctx.vkd.cmdCopyBufferToImage(cmdBuffer, *uploadBuffer, *image,
                                         params->getLayout(ImageState::Copy, params->aspect), 1u, &copyRegion);

            // Layout change on the queue without graphics.
            recordImageBarriers(ctx.vkd, cmdBuffer, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                                makeImageBarriers(*params, *image, VK_ACCESS_TRANSFER_WRITE_BIT, 0u, ImageState::Copy,
                                                  ImageState::Attachment));

            // Release keeping the attachment layout, chained to the layout change through the transfer stage. The
            // layout change already made the copy available, so no source access is needed.
            recordImageBarriers(ctx.vkd, cmdBuffer, VK_PIPELINE_STAGE_TRANSFER_BIT,
                                VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,
                                makeImageBarriers(*params, *image, 0u, 0u, ImageState::Attachment,
                                                  ImageState::Attachment, otherQF, universalQF));

            endCommandBuffer(ctx.vkd, cmdBuffer);
            submitCommandsAndWait(ctx.vkd, ctx.device, otherQueue, cmdBuffer);
        }
        {
            const auto cmdBuffer = *universalCmdBuffer;
            beginCommandBuffer(ctx.vkd, cmdBuffer);

            // Acquire keeping the attachment layout.
            recordImageBarriers(ctx.vkd, cmdBuffer, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, attStages,
                                makeImageBarriers(*params, *image, 0u, attAccess, ImageState::Attachment,
                                                  ImageState::Attachment, otherQF, universalQF));

            recordRenderPass(ctx.vkd, cmdBuffer, *params, *renderPass, *framebuffer, *pipeline, *pipelineLayout);

            recordImageBarriers(ctx.vkd, cmdBuffer, attStages, VK_PIPELINE_STAGE_TRANSFER_BIT,
                                makeImageBarriers(*params, *image, attWriteAccess, VK_ACCESS_TRANSFER_READ_BIT,
                                                  ImageState::Attachment, ImageState::Readback));
            recordReadback(cmdBuffer, ImageState::Readback);

            endCommandBuffer(ctx.vkd, cmdBuffer);
            submitCommandsAndWait(ctx.vkd, ctx.device, ctx.queue, cmdBuffer);
        }
    }

    tcu::TextureLevel result(copyFormat, static_cast<int>(extent.width), static_cast<int>(extent.height));
    readbackBuffer.readData(result.getAccess().getDataPtr(), static_cast<size_t>(bufferSize));
    clearD24Padding(result.getAccess());

    verifyResults(context.getTestContext().getLog(), *params, expected.getAccess(), result.getAccess());
    return tcu::TestStatus::pass("Pass");
}

void addFormatCases(tcu::TestCaseGroup *formatGroup, VkFormat format, VkImageAspectFlagBits aspect)
{
    const bool isColor = (aspect == VK_IMAGE_ASPECT_COLOR_BIT);

    const struct
    {
        Direction direction;
        OtherQueue otherQueue;
        const char *name;
    } transferCases[] = {
        {Direction::FromGraphics, OtherQueue::Transfer, "from_graphics_transfer"},
        {Direction::FromGraphics, OtherQueue::Compute, "from_graphics_compute"},
        {Direction::ToGraphics, OtherQueue::Transfer, "to_graphics_transfer"},
        {Direction::ToGraphics, OtherQueue::Compute, "to_graphics_compute"},
    };

    const struct
    {
        GraphicsWork graphicsWork;
        const char *name;
    } workCases[] = {
        {GraphicsWork::LoadOpOnly, "load_op_only"},
        {GraphicsWork::PartialDraw, "partial_draw"},
    };

    const struct
    {
        bool separateLayouts;
        const char *suffix;
    } attLayoutCases[] = {
        {false, "_combined"},
        {true, "_separate"},
    };

    const struct
    {
        bool generalLayout;
        const char *suffix;
    } copyLayoutCases[] = {
        {true, "_general"},
        {false, "_optimal"},
    };

    for (const auto &transferCase : transferCases)
    {
        addTestGroup2(formatGroup, transferCase.name,
                      [=](tcu::TestCaseGroup *transferGroup)
                      {
                          for (const auto &workCase : workCases)
                              for (const auto &attLayoutCase : attLayoutCases)
                                  for (const auto &copyLayoutCase : copyLayoutCases)
                                  {
                                      // Color attachments have a single layout.
                                      if (isColor && attLayoutCase.separateLayouts)
                                          continue;

                                      const LayoutChangeAfterQfotParamsPtr params(new LayoutChangeAfterQfotParams{
                                          format,
                                          aspect,
                                          transferCase.otherQueue,
                                          transferCase.direction,
                                          workCase.graphicsWork,
                                          attLayoutCase.separateLayouts,
                                          copyLayoutCase.generalLayout,
                                      });

                                      const auto testName = std::string(workCase.name) +
                                                            (isColor ? "" : attLayoutCase.suffix) +
                                                            copyLayoutCase.suffix;

                                      addFunctionCaseWithPrograms(transferGroup, testName, checkSupport, initPrograms,
                                                                  layoutChangeAfterQfotTest, params);
                                  }
                      });
    }
}

} // namespace

tcu::TestCaseGroup *createCopyLayoutChangeAfterQfotTests(tcu::TestContext &testCtx)
{
    return createTestGroup2(
        testCtx, "layout_change_after_qfot",
        [](tcu::TestCaseGroup *mainGroup)
        {
            const std::vector<VkFormat> formats{
                VK_FORMAT_R8G8B8A8_UNORM,      VK_FORMAT_R16G16B16A16_SFLOAT, VK_FORMAT_D16_UNORM,
                VK_FORMAT_X8_D24_UNORM_PACK32, VK_FORMAT_D32_SFLOAT,          VK_FORMAT_S8_UINT,
                VK_FORMAT_D16_UNORM_S8_UINT,   VK_FORMAT_D24_UNORM_S8_UINT,   VK_FORMAT_D32_SFLOAT_S8_UINT,
            };

            for (const auto format : formats)
            {
                const auto tcuFormat  = mapVkFormat(format);
                const bool hasDepth   = tcu::hasDepthComponent(tcuFormat.order);
                const bool hasStencil = tcu::hasStencilComponent(tcuFormat.order);

                std::vector<VkImageAspectFlagBits> aspects;
                if (!hasDepth && !hasStencil)
                    aspects.push_back(VK_IMAGE_ASPECT_COLOR_BIT);
                if (hasDepth)
                    aspects.push_back(VK_IMAGE_ASPECT_DEPTH_BIT);
                if (hasStencil)
                    aspects.push_back(VK_IMAGE_ASPECT_STENCIL_BIT);

                for (const auto aspect : aspects)
                {
                    // Only formats with both depth and stencil need a suffix to tell the aspects apart.
                    const auto suffix =
                        ((hasDepth && hasStencil) ?
                             ((aspect == VK_IMAGE_ASPECT_DEPTH_BIT) ? std::string("_depth") : std::string("_stencil")) :
                             std::string());

                    addTestGroup2(mainGroup, getFormatSimpleName(format) + suffix,
                                  [format, aspect](tcu::TestCaseGroup *formatGroup)
                                  { addFormatCases(formatGroup, format, aspect); });
                }
            }
        });
}

} // namespace api
} // namespace vkt
