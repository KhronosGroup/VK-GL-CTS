/*------------------------------------------------------------------------
 * Vulkan Conformance Tests
 * ------------------------
 *
 * Copyright (c) 2016 The Khronos Group Inc.
 * Copyright (c) 2016 Samsung Electronics Co., Ltd.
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
 * \brief Vulkan Image Clearing Tests
 *//*--------------------------------------------------------------------*/

#include "vktApiImageClearingTests.hpp"

#include "deRandom.hpp"
#include "deMath.h"
#include "deSTLUtil.hpp"
#include "deStringUtil.hpp"
#include "deUniquePtr.hpp"
#include "deArrayUtil.hpp"
#include "deInt32.h"
#include "vkBarrierUtil.hpp"
#include "vkBuilderUtil.hpp"
#include "vkImageUtil.hpp"
#include "vkMemUtil.hpp"
#include "vktTestCase.hpp"
#include "vktTestCaseUtil.hpp"
#include "vktTestGroupUtil.hpp"
#include "vkQueryUtil.hpp"
#include "vkRefUtil.hpp"
#include "vkTypeUtil.hpp"
#include "vkCmdUtil.hpp"
#include "tcuImageCompare.hpp"
#include "tcuTexture.hpp"
#include "tcuTextureUtil.hpp"
#include "tcuVectorType.hpp"
#include "tcuTexture.hpp"
#include "tcuFloat.hpp"
#include "tcuTestLog.hpp"
#include "tcuVectorUtil.hpp"
#include <sstream>
#include <numeric>
#include <cstring>
#include <map>
#include <utility>

namespace vkt::api
{

using namespace vk;
using namespace tcu;

namespace
{

enum AllocationKind
{
    ALLOCATION_KIND_SUBALLOCATED = 0,
    ALLOCATION_KIND_DEDICATED,

    ALLOCATION_KIND_LAST,
};

union Threshold
{
    Vec4 vec4;
    IVec4 ivec4;
    UVec4 uvec4;
};

bool is64Format(const tcu::TextureFormat tcuFormat)
{
    const auto bitDepths = getTextureFormatBitDepth(tcuFormat);
    const bool is64Bit   = tcu::boolAny(tcu::equal(bitDepths, tcu::IVec4(64, 64, 64, 64)));

    return is64Bit;
}

de::MovePtr<Allocation> allocateBuffer(const InstanceInterface &vki, const DeviceInterface &vkd,
                                       const VkPhysicalDevice &physDevice, const VkDevice device,
                                       const VkBuffer &buffer, const MemoryRequirement requirement,
                                       Allocator &allocator, AllocationKind allocationKind)
{
    switch (allocationKind)
    {
    case ALLOCATION_KIND_SUBALLOCATED:
    {
        const VkMemoryRequirements memoryRequirements = getBufferMemoryRequirements(vkd, device, buffer);

        return allocator.allocate(memoryRequirements, requirement);
    }

    case ALLOCATION_KIND_DEDICATED:
    {
        return allocateDedicated(vki, vkd, physDevice, device, buffer, requirement);
    }

    default:
    {
        TCU_THROW(InternalError, "Invalid allocation kind");
    }
    }
}

de::MovePtr<Allocation> allocateImage(const InstanceInterface &vki, const DeviceInterface &vkd,
                                      const VkPhysicalDevice &physDevice, const VkDevice device, const VkImage &image,
                                      const MemoryRequirement requirement, Allocator &allocator,
                                      AllocationKind allocationKind)
{
    switch (allocationKind)
    {
    case ALLOCATION_KIND_SUBALLOCATED:
    {
        const VkMemoryRequirements memoryRequirements = getImageMemoryRequirements(vkd, device, image);

        return allocator.allocate(memoryRequirements, requirement);
    }

    case ALLOCATION_KIND_DEDICATED:
    {
        return allocateDedicated(vki, vkd, physDevice, device, image, requirement);
    }

    default:
    {
        TCU_THROW(InternalError, "Invalid allocation kind");
    }
    }
}

VkExtent3D getMipLevelExtent(VkExtent3D baseExtent, const uint32_t mipLevel)
{
    baseExtent.width  = std::max(baseExtent.width >> mipLevel, 1u);
    baseExtent.height = std::max(baseExtent.height >> mipLevel, 1u);
    baseExtent.depth  = std::max(baseExtent.depth >> mipLevel, 1u);
    return baseExtent;
}

uint32_t getNumMipLevels(const VkExtent3D &baseExtent, const uint32_t maxMipLevels)
{
    const uint32_t widestEdge = std::max(std::max(baseExtent.width, baseExtent.height), baseExtent.depth);
    return std::min(static_cast<uint32_t>(deFloatLog2(static_cast<float>(widestEdge))) + 1u, maxMipLevels);
}

uint32_t greatestCommonDivisor(const uint32_t a, const uint32_t b)
{
    /* Find GCD */
    uint32_t temp;
    uint32_t x = a;
    uint32_t y = b;

    while (x % y != 0)
    {
        temp = y;
        y    = x % y;
        x    = temp;
    }
    return y;
}

uint32_t lowestCommonMultiple(const uint32_t a, const uint32_t b)
{
    return (a * b) / greatestCommonDivisor(a, b);
}

std::vector<uint32_t> getImageMipLevelSizes(const uint32_t pixelSize, const VkExtent3D &baseExtent,
                                            const uint32_t numMipLevels, const uint32_t perLevelAlignment = 1u)
{
    std::vector<uint32_t> results(numMipLevels);

    for (uint32_t mipLevel = 0; mipLevel < numMipLevels; ++mipLevel)
    {
        const VkExtent3D extent = getMipLevelExtent(baseExtent, mipLevel);
        results[mipLevel]       = static_cast<uint32_t>(extent.width * extent.height * extent.depth * pixelSize);
        results[mipLevel]       = ((results[mipLevel] + perLevelAlignment - 1) / perLevelAlignment) * perLevelAlignment;
    }

    return results;
}

struct LayerRange
{
    uint32_t baseArrayLayer;
    uint32_t layerCount;
};

inline bool isInClearRange(const UVec4 &clearCoords, const uint32_t x, const uint32_t y, uint32_t arrayLayer = 0,
                           tcu::Maybe<LayerRange> imageViewLayerRange       = tcu::Maybe<LayerRange>(),
                           tcu::Maybe<LayerRange> attachmentClearLayerRange = tcu::Maybe<LayerRange>())
{
    if (attachmentClearLayerRange)
    {
        // Only layers in range passed to clear command are cleared

        const uint32_t clearBaseLayer =
            (imageViewLayerRange ? imageViewLayerRange->baseArrayLayer : 0) + attachmentClearLayerRange->baseArrayLayer;
        const uint32_t clearLayerCount = (attachmentClearLayerRange->layerCount == VK_REMAINING_ARRAY_LAYERS) ?
                                             imageViewLayerRange->layerCount :
                                             clearBaseLayer + attachmentClearLayerRange->layerCount;

        if ((arrayLayer < clearBaseLayer) || (arrayLayer >= (clearLayerCount)))
        {
            return false;
        }
    }

    if (clearCoords == UVec4())
    {
        return true;
    }

    //! Check if a point lies in a cross-like area.
    return !((x < clearCoords[0] && y < clearCoords[1]) || (x < clearCoords[0] && y >= clearCoords[3]) ||
             (x >= clearCoords[2] && y < clearCoords[1]) || (x >= clearCoords[2] && y >= clearCoords[3]));
}

inline bool isInInitialClearRange(uint32_t mipLevel, uint32_t arrayLayer, LayerRange imageViewLayerRange)
{
    if (mipLevel > 0)
    {
        // intial clear is done using FB bound to level 0 only
        return false;
    }

    // Only layers in range bound to framebuffer are cleared to initial color
    if ((arrayLayer < imageViewLayerRange.baseArrayLayer) ||
        (arrayLayer >= (imageViewLayerRange.baseArrayLayer + imageViewLayerRange.layerCount)))
    {
        return false;
    }

    return true;
}

// This method is copied from the vktRenderPassTests.cpp. It should be moved to a common place.
int calcFloatDiff(float a, float b)
{
    const int asign = Float32(a).sign();
    const int bsign = Float32(b).sign();

    const uint32_t avalue = (Float32(a).bits() & ((0x1u << 31u) - 1u));
    const uint32_t bvalue = (Float32(b).bits() & ((0x1u << 31u) - 1u));

    if (asign != bsign)
        return avalue + bvalue + 1u;
    else if (avalue < bvalue)
        return bvalue - avalue;
    else
        return avalue - bvalue;
}

// This method is copied from the vktRenderPassTests.cpp and extended with the stringResult parameter.
bool comparePixelToDepthClearValue(const ConstPixelBufferAccess &access, int x, int y, int z, float ref,
                                   std::string &stringResult)
{
    const TextureFormat format = getEffectiveDepthStencilTextureFormat(access.getFormat(), Sampler::MODE_DEPTH);
    const TextureChannelClass channelClass = getTextureChannelClass(format.type);

    switch (channelClass)
    {
    case TEXTURECHANNELCLASS_UNSIGNED_FIXED_POINT:
    case TEXTURECHANNELCLASS_SIGNED_FIXED_POINT:
    {
        const int bitDepth    = getTextureFormatBitDepth(format).x();
        const float depth     = access.getPixDepth(x, y, z);
        const float threshold = 2.0f / (float)((1 << bitDepth) - 1);
        const bool result     = deFloatAbs(depth - ref) <= threshold;

        if (!result)
        {
            std::stringstream s;
            s << "Ref:" << ref << " Threshold:" << threshold << " Depth:" << depth;
            stringResult = s.str();
        }

        return result;
    }

    case TEXTURECHANNELCLASS_FLOATING_POINT:
    {
        const float depth      = access.getPixDepth(x, y, z);
        const int mantissaBits = getTextureFormatMantissaBitDepth(format).x();
        const int threshold    = (10 * 1) << (23 - mantissaBits);

        DE_ASSERT(mantissaBits <= 23);

        const bool result = calcFloatDiff(depth, ref) <= threshold;

        if (!result)
        {
            float floatThreshold = Float32((uint32_t)threshold).asFloat();
            std::stringstream s;

            s << "Ref:" << ref << " Threshold:" << floatThreshold << " Depth:" << depth;
            stringResult = s.str();
        }

        return result;
    }

    default:
        DE_FATAL("Invalid channel class");
        return false;
    }
}

// This method is copied from the vktRenderPassTests.cpp and extended with the stringResult parameter.
bool comparePixelToStencilClearValue(const ConstPixelBufferAccess &access, int x, int y, int z, uint32_t ref,
                                     std::string &stringResult)
{
    const uint32_t stencil = access.getPixStencil(x, y, z);
    const bool result      = stencil == ref;

    if (!result)
    {
        std::stringstream s;
        s << "Ref:" << ref << " Threshold:0"
          << " Stencil:" << stencil;
        stringResult = s.str();
    }

    return result;
}

// This method is copied from the vktRenderPassTests.cpp and extended with the stringResult parameter.
bool comparePixelToColorClearValue(const ConstPixelBufferAccess &access, int x, int y, int z,
                                   const VkClearColorValue &ref, std::string &stringResult, const Threshold &threshold,
                                   const BVec4 &channelMask, const TextureChannelClass &channelClass)
{
    const bool is64Bit = is64Format(access.getFormat());

    switch (channelClass)
    {
    case TEXTURECHANNELCLASS_UNSIGNED_FIXED_POINT:
    case TEXTURECHANNELCLASS_SIGNED_FIXED_POINT:
    {
        DE_ASSERT(!is64Bit); // There are no 64-bit fixed point formats.

        const Vec4 resColor(access.getPixel(x, y, z));
        Vec4 refColor(ref.float32[0], ref.float32[1], ref.float32[2], ref.float32[3]);

        if (isSRGB(access.getFormat()))
            refColor = linearToSRGB(refColor);

        const bool result = !(anyNotEqual(
            logicalAnd(lessThanEqual(absDiff(resColor, refColor), threshold.vec4), channelMask), channelMask));

        if (!result)
        {
            std::stringstream s;
            s << "Ref:" << refColor << " Mask:" << channelMask << " Threshold:" << threshold.vec4
              << " Color:" << resColor;
            stringResult = s.str();
        }

        return result;
    }

    case TEXTURECHANNELCLASS_UNSIGNED_INTEGER:
    {
        uint64_t packed[2]{0ull, 0ull};

        std::memcpy(packed + 0, ref.uint32 + 0, sizeof(uint64_t));
        std::memcpy(packed + 1, ref.uint32 + 2, sizeof(uint64_t));

        const U64Vec4 resColor(access.getPixelUint64(x, y, z));
        const U64Vec4 refColor((is64Bit ? packed[0] : static_cast<uint64_t>(ref.uint32[0])),
                               (is64Bit ? packed[1] : static_cast<uint64_t>(ref.uint32[1])),
                               static_cast<uint64_t>(is64Bit ? 0u : ref.uint32[2]),
                               static_cast<uint64_t>(is64Bit ? 0u : ref.uint32[3]));
        const U64Vec4 threshold64(threshold.uvec4[0], threshold.uvec4[1], threshold.uvec4[2], threshold.uvec4[3]);
        const bool result = !(
            anyNotEqual(logicalAnd(lessThanEqual(absDiff(resColor, refColor), threshold64), channelMask), channelMask));

        if (!result)
        {
            std::stringstream s;
            s << "Ref:" << refColor << " Mask:" << channelMask << " Threshold:" << threshold64 << " Color:" << resColor;
            stringResult = s.str();
        }

        return result;
    }

    case TEXTURECHANNELCLASS_SIGNED_INTEGER:
    {
        int64_t packed[2]{0ll, 0ll};

        std::memcpy(packed + 0, ref.int32 + 0, sizeof(int64_t));
        std::memcpy(packed + 1, ref.int32 + 2, sizeof(int64_t));

        const I64Vec4 resColor(access.getPixelInt64(x, y, z));
        const I64Vec4 refColor((is64Bit ? packed[0] : static_cast<int64_t>(ref.int32[0])),
                               (is64Bit ? packed[1] : static_cast<int64_t>(ref.int32[1])),
                               static_cast<int64_t>(is64Bit ? 0 : ref.int32[2]),
                               static_cast<int64_t>(is64Bit ? 0 : ref.int32[3]));
        const I64Vec4 threshold64(threshold.ivec4[0], threshold.ivec4[1], threshold.ivec4[2], threshold.ivec4[3]);
        const bool result = !(
            anyNotEqual(logicalAnd(lessThanEqual(absDiff(resColor, refColor), threshold64), channelMask), channelMask));

        if (!result)
        {
            std::stringstream s;
            s << "Ref:" << refColor << " Mask:" << channelMask << " Threshold:" << threshold64 << " Color:" << resColor;
            stringResult = s.str();
        }

        return result;
    }

    case TEXTURECHANNELCLASS_FLOATING_POINT:
    {
        // Not supported so far. The threshold calculation would need to be adjusted, and the framework currently does not
        // support reading 64-bit floats from pixel buffer accesses (see getPixel below).
        DE_ASSERT(!is64Bit);

        const Vec4 resColor(access.getPixel(x, y, z));
        const Vec4 refColor(ref.float32[0], ref.float32[1], ref.float32[2], ref.float32[3]);
        DE_ASSERT(allEqual(greaterThanEqual(threshold.ivec4, IVec4(0)), BVec4(true)));

        for (int ndx = 0; ndx < 4; ndx++)
        {
            const bool result =
                !(calcFloatDiff(resColor[ndx], refColor[ndx]) > threshold.ivec4[ndx] && channelMask[ndx]);

            if (!result)
            {
                float floatThreshold = Float32((uint32_t)(threshold).ivec4[0]).asFloat();
                Vec4 thresholdVec4(floatThreshold, floatThreshold, floatThreshold, floatThreshold);
                std::stringstream s;
                s << "Ref:" << refColor << " Mask:" << channelMask << " Threshold:" << thresholdVec4
                  << " Color:" << resColor;
                stringResult = s.str();

                return false;
            }
        }

        return true;
    }

    default:
        DE_FATAL("Invalid channel class");
        return false;
    }
}

std::string extentToString(VkExtent3D extent, VkImageType imageType)
{
    // Don't append image dimensions when using the dimensions found in original test cases. This avoids name clashing with the old versions.
    if (imageType == VK_IMAGE_TYPE_1D && extent.width == 256u)
        return "";
    if (imageType == VK_IMAGE_TYPE_2D && extent.width == 256u && extent.height == 256u)
        return "";
    if (imageType == VK_IMAGE_TYPE_3D && extent.width == 256u && extent.height == 256u && extent.depth == 16u)
        return "";

    return (std::string("_") + de::toString(extent.width) + std::string("x") + de::toString(extent.height) +
            (extent.depth != 1 ? (std::string("x") + de::toString(extent.depth)) : ""));
}

enum SeparateDepthStencilLayoutMode
{
    SEPARATE_DEPTH_STENCIL_LAYOUT_MODE_NONE = 0,
    SEPARATE_DEPTH_STENCIL_LAYOUT_MODE_DEPTH,
    SEPARATE_DEPTH_STENCIL_LAYOUT_MODE_STENCIL,
};

struct TestParams
{
    bool useSingleMipLevel; //!< only mip level 0, otherwise up to maxMipLevels
    VkImageType imageType;
    VkFormat imageFormat;
    VkImageTiling imageTiling;
    VkExtent3D imageExtent;
    uint32_t imageLayerCount;
    LayerRange imageViewLayerRange;
    VkClearValue initValue;
    VkClearValue clearValue[2]; //!< the second value is used with more than one mip map
    bool useSeparateExpectedClearValue;
    VkClearValue expectedClearValue[2];
    LayerRange clearLayerRange;
    AllocationKind allocationKind;
    bool isCube;
    SeparateDepthStencilLayoutMode separateDepthStencilLayoutMode;
    bool isColorMultipleSubresourceRangeTest;
    VkSampleCountFlagBits imageSampleCount;
    bool create2DArrayCompatible;
    bool generalLayout = false;
};

VkImageCreateFlags getImageCreateFlags(const TestParams &params)
{
    VkImageCreateFlags imageCreateFlags = 0u;
    if (params.isCube)
        imageCreateFlags |= VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT;
    if (params.create2DArrayCompatible)
        imageCreateFlags |= VK_IMAGE_CREATE_2D_ARRAY_COMPATIBLE_BIT;
    return imageCreateFlags;
}

bool getIsAttachmentFormat(Context &context, const TestParams &params)
{
    const vk::InstanceInterface &vki      = context.getInstanceInterface();
    const VkPhysicalDevice physicalDevice = context.getPhysicalDevice();
    const VkFormatProperties props = vk::getPhysicalDeviceFormatProperties(vki, physicalDevice, params.imageFormat);
    const VkFormatFeatureFlags features =
        params.imageTiling == VK_IMAGE_TILING_OPTIMAL ? props.optimalTilingFeatures : props.linearTilingFeatures;

    return (features &
            (vk::VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT | vk::VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT)) != 0;
}

VkImageUsageFlags getImageUsageFlags(VkFormat format, bool isAttachmentFormat)
{
    VkImageUsageFlags commonFlags = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;

    if (isAttachmentFormat)
    {
        if (isDepthStencilFormat(format))
            return commonFlags | VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;

        return commonFlags | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    }
    return commonFlags;
}

template <typename T>
class ImageClearingTestCase : public vkt::TestCase
{
public:
    ImageClearingTestCase(tcu::TestContext &testCtx, const std::string &name, TestParams params)
        : vkt::TestCase(testCtx, name)
        , m_params(params)
    {
    }

    TestInstance *createInstance(Context &context) const override
    {
        return new T(context, m_params);
    }

    void checkSupport(Context &context) const override;

private:
    TestParams m_params;
};

class ImageClearingTestInstance : public vkt::TestInstance
{
public:
    ImageClearingTestInstance(Context &context, const TestParams &testParams);

    Move<VkCommandPool> createCommandPool(VkCommandPoolCreateFlags commandPoolCreateFlags) const;
    Move<VkCommandBuffer> allocatePrimaryCommandBuffer(VkCommandPool commandPool) const;
    Move<VkImage> createImage(VkImageType imageType, VkFormat format, VkImageTiling tiling, VkExtent3D extent,
                              uint32_t arrayLayerCount, VkImageUsageFlags usage,
                              VkSampleCountFlagBits sampleCount = VK_SAMPLE_COUNT_1_BIT) const;
    Move<VkImageView> createImageView(VkImage image, VkImageViewType viewType, VkFormat format,
                                      VkImageAspectFlags aspectMask, LayerRange layerRange) const;
    Move<VkRenderPass> createRenderPass(VkFormat format, VkSampleCountFlagBits sampleCount) const;
    Move<VkFramebuffer> createFrameBuffer(VkImageView imageView, VkRenderPass renderPass, uint32_t imageWidth,
                                          uint32_t imageHeight, uint32_t imageLayersCount,
                                          VkSampleCountFlagBits sampleCount) const;
    void beginCommandBuffer(VkCommandBufferUsageFlags usageFlags) const;
    void endCommandBuffer(void) const;
    void submitCommandBuffer(void) const;
    void beginRenderPass(VkSubpassContents content, VkClearValue clearValue) const;
    void preClearImage(const uint32_t imageMipLevels, VkExtent3D imageExtent, uint32_t imageLayerCount,
                       Unique<VkCommandBuffer> &commandBuffer) const;
    Move<VkBuffer> createImageClearingBuffer(const DeviceInterface &vkd, const VkDevice device);

    void pipelineImageBarrier(VkPipelineStageFlags srcStageMask, VkPipelineStageFlags dstStageMask,
                              VkAccessFlags srcAccessMask, VkAccessFlags dstAccessMask, VkImageLayout oldLayout,
                              VkImageLayout newLayout, VkImageAspectFlags aspectMask = 0u) const;
    void pipelineMultisampleImageBarrier(VkPipelineStageFlags srcStageMask, VkPipelineStageFlags dstStageMask,
                                         VkAccessFlags srcAccessMask, VkAccessFlags dstAccessMask,
                                         VkImageLayout oldLayout, VkImageLayout newLayout,
                                         VkImageAspectFlags aspectMask = 0u) const;

    de::MovePtr<TextureLevelPyramid> readImage(VkImageAspectFlags aspectMask, uint32_t baseLayer) const;
    tcu::TestStatus verifyResultImage(const std::string &successMessage, const UVec4 &clearCoords = UVec4()) const;

protected:
    enum ViewType
    {
        VIEW_TYPE_SINGLE,
        VIEW_TYPE_ARRAY,
        VIEW_TYPE_CUBE
    };
    VkImageViewType getCorrespondingImageViewType(VkImageType imageType, ViewType viewType) const;
    VkImageUsageFlags getImageUsageFlags(VkFormat format) const;
    VkImageAspectFlags getImageAspectFlags(VkFormat format) const;
    bool getIs3DFormat(VkFormat format, VkImageType type, VkImageTiling tiling, VkImageUsageFlags usage,
                       VkImageCreateFlags flags) const;
    bool getIsStencilFormat(VkFormat format) const;
    bool getIsDepthFormat(VkFormat format) const;
    VkImageFormatProperties getImageFormatProperties(void) const;
    ViewType getViewType(uint32_t imageLayerCount) const;
    de::MovePtr<Allocation> allocateAndBindImageMemory(VkImage image) const;
    de::MovePtr<Allocation> allocateAndBindBufferMemory(VkBuffer buffer) const;
    void pipelineImageBarrierGen(VkImage image, VkPipelineStageFlags srcStageMask, VkPipelineStageFlags dstStageMask,
                                 VkAccessFlags srcAccessMask, VkAccessFlags dstAccessMask, VkImageLayout oldLayout,
                                 VkImageLayout newLayout, VkImageAspectFlags aspectMask = 0u) const;

    const TestParams &m_params;
    const VkDevice m_device;
    const InstanceInterface &m_vki;
    const DeviceInterface &m_vkd;
    const VkQueue m_queue;
    const uint32_t m_queueFamilyIndex;
    Allocator &m_allocator;

    const bool m_isAttachmentFormat;
    const VkImageUsageFlags m_imageUsageFlags;
    const VkImageAspectFlags m_imageAspectFlags;
    const VkImageFormatProperties m_imageFormatProperties;
    const uint32_t m_imageMipLevels;
    const uint32_t m_thresholdMipLevel;

    Unique<VkCommandPool> m_commandPool;
    Unique<VkCommandBuffer> m_commandBuffer;

    const bool m_is3DFormat;
    Unique<VkImage> m_image;
    Move<VkBuffer> m_stagingBuffer;
    de::MovePtr<Allocation> m_stagingBufferMemory;
    de::MovePtr<Allocation> m_imageMemory;
    Unique<VkImageView> m_imageView;
    Unique<VkImage> m_multisampleImage;
    de::MovePtr<Allocation> m_multisampleImageMemory;
    Unique<VkImageView> m_multisampleImageView;
    Move<VkRenderPass> m_renderPass;
    Move<VkFramebuffer> m_frameBuffer;
};

ImageClearingTestInstance::ImageClearingTestInstance(Context &context, const TestParams &params)
    : TestInstance(context)
    , m_params(params)
    , m_device(context.getDevice())
    , m_vki(context.getInstanceInterface())
    , m_vkd(context.getDeviceInterface())
    , m_queue(context.getUniversalQueue())
    , m_queueFamilyIndex(context.getUniversalQueueFamilyIndex())
    , m_allocator(context.getDefaultAllocator())
    , m_isAttachmentFormat(getIsAttachmentFormat(context, params))
    , m_imageUsageFlags(getImageUsageFlags(params.imageFormat))
    , m_imageAspectFlags(getImageAspectFlags(params.imageFormat))
    , m_imageFormatProperties(getImageFormatProperties())
    , m_imageMipLevels(
          params.useSingleMipLevel ? 1u : getNumMipLevels(params.imageExtent, m_imageFormatProperties.maxMipLevels))
    , m_thresholdMipLevel(std::max(m_imageMipLevels / 2u, 1u))
    , m_commandPool(createCommandPool(VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT))
    , m_commandBuffer(allocatePrimaryCommandBuffer(*m_commandPool))
    , m_is3DFormat(getIs3DFormat(params.imageFormat, params.imageType, params.imageTiling,
                                 getImageUsageFlags(params.imageFormat), 0u))

    , m_image(createImage(params.imageType, params.imageFormat, params.imageTiling, params.imageExtent,
                          params.imageLayerCount, m_imageUsageFlags, VK_SAMPLE_COUNT_1_BIT))

    , m_stagingBuffer(createImageClearingBuffer(m_vkd, m_device))
    , m_stagingBufferMemory(allocateAndBindBufferMemory(*m_stagingBuffer))

    , m_imageMemory(allocateAndBindImageMemory(*m_image))
    , m_imageView(
          m_isAttachmentFormat ?
              createImageView(*m_image,
                              getCorrespondingImageViewType(params.imageType, getViewType(params.imageLayerCount)),
                              params.imageFormat, m_imageAspectFlags, params.imageViewLayerRange) :
              vk::Move<VkImageView>())
    , m_multisampleImage((params.imageSampleCount > VK_SAMPLE_COUNT_1_BIT) ?
                             createImage(params.imageType, params.imageFormat, params.imageTiling, params.imageExtent,
                                         params.imageLayerCount, m_imageUsageFlags, params.imageSampleCount) :
                             vk::Move<VkImage>())
    , m_multisampleImageMemory((params.imageSampleCount > VK_SAMPLE_COUNT_1_BIT) ?
                                   allocateAndBindImageMemory(*m_multisampleImage) :
                                   de::MovePtr<Allocation>())
    , m_multisampleImageView(
          (m_isAttachmentFormat && (params.imageSampleCount > VK_SAMPLE_COUNT_1_BIT)) ?
              createImageView(*m_multisampleImage,
                              getCorrespondingImageViewType(params.imageType, getViewType(params.imageLayerCount)),
                              params.imageFormat, m_imageAspectFlags, params.imageViewLayerRange) :
              vk::Move<VkImageView>())

{
    if (!m_is3DFormat)
    {
        if (m_isAttachmentFormat)
        {
            m_renderPass = createRenderPass(params.imageFormat, params.imageSampleCount);

            m_frameBuffer =
                createFrameBuffer(*m_imageView, *m_renderPass, params.imageExtent.width, params.imageExtent.height,
                                  params.imageViewLayerRange.layerCount, m_params.imageSampleCount);
        }
    }
}

ImageClearingTestInstance::ViewType ImageClearingTestInstance::getViewType(uint32_t imageLayerCount) const
{
    if (imageLayerCount > 1u)
        return m_params.isCube ? VIEW_TYPE_CUBE : VIEW_TYPE_ARRAY;
    else
        return VIEW_TYPE_SINGLE;
}

VkImageViewType ImageClearingTestInstance::getCorrespondingImageViewType(VkImageType imageType, ViewType viewType) const
{
    switch (imageType)
    {
    case VK_IMAGE_TYPE_1D:
        return (viewType == VIEW_TYPE_ARRAY) ? VK_IMAGE_VIEW_TYPE_1D_ARRAY : VK_IMAGE_VIEW_TYPE_1D;
    case VK_IMAGE_TYPE_2D:
        if (viewType == VIEW_TYPE_ARRAY)
            return VK_IMAGE_VIEW_TYPE_2D_ARRAY;
        else if (viewType == VIEW_TYPE_CUBE)
            return VK_IMAGE_VIEW_TYPE_CUBE;
        else
            return VK_IMAGE_VIEW_TYPE_2D;
    case VK_IMAGE_TYPE_3D:
        if (viewType != VIEW_TYPE_SINGLE)
        {
            DE_FATAL("Cannot have 3D image array");
        }
        return VK_IMAGE_VIEW_TYPE_3D;
    default:
        DE_FATAL("Unknown image type!");
    }

    return VK_IMAGE_VIEW_TYPE_2D;
}

VkImageUsageFlags ImageClearingTestInstance::getImageUsageFlags(VkFormat format) const
{
    VkImageUsageFlags commonFlags = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;

    if (m_isAttachmentFormat)
    {
        if (isDepthStencilFormat(format))
            return commonFlags | VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;

        return commonFlags | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    }
    return commonFlags;
}

VkImageAspectFlags ImageClearingTestInstance::getImageAspectFlags(VkFormat format) const
{
    VkImageAspectFlags imageAspectFlags = 0;

    if (getIsDepthFormat(format))
        imageAspectFlags |= VK_IMAGE_ASPECT_DEPTH_BIT;

    if (getIsStencilFormat(format))
        imageAspectFlags |= VK_IMAGE_ASPECT_STENCIL_BIT;

    if (imageAspectFlags == 0)
        imageAspectFlags = VK_IMAGE_ASPECT_COLOR_BIT;

    return imageAspectFlags;
}

bool ImageClearingTestInstance::getIs3DFormat(VkFormat format, VkImageType type, VkImageTiling tiling,
                                              VkImageUsageFlags usage, VkImageCreateFlags flags) const
{
    const VkImageFormatProperties props = vk::getPhysicalDeviceImageFormatProperties(
        m_vki, m_context.getPhysicalDevice(), format, type, tiling, usage, flags);

    return props.maxExtent.depth > 1u;
}

bool ImageClearingTestInstance::getIsStencilFormat(VkFormat format) const
{
    const TextureFormat tcuFormat = mapVkFormat(format);
    return (tcuFormat.order == TextureFormat::S || tcuFormat.order == TextureFormat::DS);
}

bool ImageClearingTestInstance::getIsDepthFormat(VkFormat format) const
{
    const TextureFormat tcuFormat = mapVkFormat(format);
    return (tcuFormat.order == TextureFormat::D || tcuFormat.order == TextureFormat::DS);
}

VkImageFormatProperties ImageClearingTestInstance::getImageFormatProperties(void) const
{
    VkImageFormatProperties properties;
    const VkResult result = m_vki.getPhysicalDeviceImageFormatProperties(
        m_context.getPhysicalDevice(), m_params.imageFormat, m_params.imageType, m_params.imageTiling,
        m_imageUsageFlags, getImageCreateFlags(m_params), &properties);

    DE_ASSERT(result != VK_ERROR_FORMAT_NOT_SUPPORTED);
    DE_UNREF(result);

    return properties;
}

de::MovePtr<Allocation> ImageClearingTestInstance::allocateAndBindImageMemory(VkImage image) const
{
    de::MovePtr<Allocation> imageMemory(allocateImage(m_vki, m_vkd, m_context.getPhysicalDevice(), m_device, image,
                                                      MemoryRequirement::Any, m_allocator, m_params.allocationKind));
    VK_CHECK(m_vkd.bindImageMemory(m_device, image, imageMemory->getMemory(), imageMemory->getOffset()));
    return imageMemory;
}

de::MovePtr<Allocation> ImageClearingTestInstance::allocateAndBindBufferMemory(VkBuffer buffer) const
{
    de::MovePtr<Allocation> stagingBufferMemory =
        allocateBuffer(m_vki, m_vkd, m_context.getPhysicalDevice(), m_device, buffer, MemoryRequirement::HostVisible,
                       m_allocator, m_params.allocationKind);
    VK_CHECK(
        m_vkd.bindBufferMemory(m_device, buffer, stagingBufferMemory->getMemory(), stagingBufferMemory->getOffset()));
    return stagingBufferMemory;
}

Move<VkCommandPool> ImageClearingTestInstance::createCommandPool(VkCommandPoolCreateFlags commandPoolCreateFlags) const
{
    return vk::createCommandPool(m_vkd, m_device, commandPoolCreateFlags, m_queueFamilyIndex);
}

Move<VkCommandBuffer> ImageClearingTestInstance::allocatePrimaryCommandBuffer(VkCommandPool commandPool) const
{
    return vk::allocateCommandBuffer(m_vkd, m_device, commandPool, VK_COMMAND_BUFFER_LEVEL_PRIMARY);
}

Move<VkImage> ImageClearingTestInstance::createImage(VkImageType imageType, VkFormat format, VkImageTiling tiling,
                                                     VkExtent3D extent, uint32_t arrayLayerCount,
                                                     VkImageUsageFlags usage, VkSampleCountFlagBits sampleCount) const
{
    const VkImageCreateInfo imageCreateInfo{
        VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, // VkStructureType sType;
        nullptr,                             // const void* pNext;
        getImageCreateFlags(m_params),       // VkImageCreateFlags flags;
        imageType,                           // VkImageType imageType;
        format,                              // VkFormat format;
        extent,                              // VkExtent3D extent;
        m_imageMipLevels,                    // uint32_t mipLevels;
        arrayLayerCount,                     // uint32_t arrayLayers;
        sampleCount,                         // VkSampleCountFlagBits samples;
        tiling,                              // VkImageTiling tiling;
        usage,                               // VkImageUsageFlags usage;
        VK_SHARING_MODE_EXCLUSIVE,           // VkSharingMode sharingMode;
        1u,                                  // uint32_t queueFamilyIndexCount;
        &m_queueFamilyIndex,                 // const uint32_t* pQueueFamilyIndices;
        VK_IMAGE_LAYOUT_UNDEFINED            // VkImageLayout initialLayout;
    };

    return vk::createImage(m_vkd, m_device, &imageCreateInfo, nullptr);
}

Move<VkImageView> ImageClearingTestInstance::createImageView(VkImage image, VkImageViewType viewType, VkFormat format,
                                                             VkImageAspectFlags aspectMask, LayerRange layerRange) const
{
    const VkImageViewCreateInfo imageViewCreateInfo = {
        VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, // VkStructureType sType;
        nullptr,                                  // const void* pNext;
        0u,                                       // VkImageViewCreateFlags flags;
        image,                                    // VkImage image;
        viewType,                                 // VkImageViewType viewType;
        format,                                   // VkFormat format;
        {
            VK_COMPONENT_SWIZZLE_IDENTITY, // VkComponentSwizzle r;
            VK_COMPONENT_SWIZZLE_IDENTITY, // VkComponentSwizzle g;
            VK_COMPONENT_SWIZZLE_IDENTITY, // VkComponentSwizzle b;
            VK_COMPONENT_SWIZZLE_IDENTITY, // VkComponentSwizzle a;
        },                                 // VkComponentMapping components;
        {
            aspectMask,                // VkImageAspectFlags aspectMask;
            0u,                        // uint32_t baseMipLevel;
            1u,                        // uint32_t mipLevels;
            layerRange.baseArrayLayer, // uint32_t baseArrayLayer;
            layerRange.layerCount,     // uint32_t arraySize;
        },                             // VkImageSubresourceRange subresourceRange;
    };

    return vk::createImageView(m_vkd, m_device, &imageViewCreateInfo, nullptr);
}

Move<VkRenderPass> ImageClearingTestInstance::createRenderPass(VkFormat format, VkSampleCountFlagBits sampleCount) const
{
    if (m_params.separateDepthStencilLayoutMode == SEPARATE_DEPTH_STENCIL_LAYOUT_MODE_NONE)
    {
        VkImageLayout imageLayout = VK_IMAGE_LAYOUT_UNDEFINED;

        if (m_params.generalLayout)
            imageLayout = VK_IMAGE_LAYOUT_GENERAL;
        else
        {
            if (isDepthStencilFormat(format))
                imageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
            else
                imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        }

        const VkAttachmentDescription attachmentDesc = {
            0u,                           // VkAttachmentDescriptionFlags flags;
            format,                       // VkFormat format;
            sampleCount,                  // VkSampleCountFlagBits samples;
            VK_ATTACHMENT_LOAD_OP_CLEAR,  // VkAttachmentLoadOp loadOp;
            VK_ATTACHMENT_STORE_OP_STORE, // VkAttachmentStoreOp storeOp;
            VK_ATTACHMENT_LOAD_OP_CLEAR,  // VkAttachmentLoadOp stencilLoadOp;
            VK_ATTACHMENT_STORE_OP_STORE, // VkAttachmentStoreOp stencilStoreOp;
            imageLayout,                  // VkImageLayout initialLayout;
            imageLayout,                  // VkImageLayout finalLayout;
        };

        const VkAttachmentDescription attachmentResolveDesc = {
            0u,                               // VkAttachmentDescriptionFlags flags;
            format,                           // VkFormat format;
            VK_SAMPLE_COUNT_1_BIT,            // VkSampleCountFlagBits samples;
            VK_ATTACHMENT_LOAD_OP_DONT_CARE,  // VkAttachmentLoadOp loadOp;
            VK_ATTACHMENT_STORE_OP_STORE,     // VkAttachmentStoreOp storeOp;
            VK_ATTACHMENT_LOAD_OP_DONT_CARE,  // VkAttachmentLoadOp stencilLoadOp;
            VK_ATTACHMENT_STORE_OP_DONT_CARE, // VkAttachmentStoreOp stencilStoreOp;
            imageLayout,                      // VkImageLayout initialLayout;
            imageLayout,                      // VkImageLayout finalLayout;
        };

        const VkAttachmentDescription attachments[2] = {attachmentDesc, attachmentResolveDesc};

        uint32_t attachmentCount = 1;
        if (sampleCount > VK_SAMPLE_COUNT_1_BIT)
            attachmentCount++;

        const VkAttachmentReference attachmentRef = {
            0u,          // uint32_t attachment;
            imageLayout, // VkImageLayout layout;
        };

        const VkAttachmentReference attachmentResolveRef = {
            1u,          // uint32_t attachment;
            imageLayout, // VkImageLayout layout;
        };

        const VkAttachmentReference *pColorAttachments       = nullptr;
        const VkAttachmentReference *pDepthStencilAttachment = nullptr;
        const VkAttachmentReference *pResolveAttachments     = nullptr;
        uint32_t colorAttachmentCount                        = 1;

        if (isDepthStencilFormat(format))
        {
            colorAttachmentCount    = 0;
            pDepthStencilAttachment = &attachmentRef;
        }
        else
        {
            colorAttachmentCount = 1;
            pColorAttachments    = &attachmentRef;
            if (sampleCount > VK_SAMPLE_COUNT_1_BIT)
                pResolveAttachments = &attachmentResolveRef;
        }

        const VkSubpassDescription subpassDesc[1] = {{
            0u,                              // VkSubpassDescriptionFlags flags;
            VK_PIPELINE_BIND_POINT_GRAPHICS, // VkPipelineBindPoint pipelineBindPoint;
            0u,                              // uint32_t inputAttachmentCount;
            nullptr,                         // const VkAttachmentReference* pInputAttachments;
            colorAttachmentCount,            // uint32_t colorAttachmentCount;
            pColorAttachments,               // const VkAttachmentReference* pColorAttachments;
            pResolveAttachments,             // const VkAttachmentReference* pResolveAttachments;
            pDepthStencilAttachment,         // const VkAttachmentReference* pDepthStencilAttachment;
            0u,                              // uint32_t preserveAttachmentCount;
            nullptr,                         // const VkAttachmentReference* pPreserveAttachments;
        }};

        const VkRenderPassCreateInfo renderPassCreateInfo = {
            VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO, // VkStructureType sType;
            nullptr,                                   // const void* pNext;
            0u,                                        // VkRenderPassCreateFlags flags;
            attachmentCount,                           // uint32_t attachmentCount;
            attachments,                               // const VkAttachmentDescription* pAttachments;
            1u,                                        // uint32_t subpassCount;
            subpassDesc,                               // const VkSubpassDescription* pSubpasses;
            0u,                                        // uint32_t dependencyCount;
            nullptr,                                   // const VkSubpassDependency* pDependencies;
        };

        return vk::createRenderPass(m_vkd, m_device, &renderPassCreateInfo, nullptr);
    }
    else
    {
        VkImageLayout initialLayout                         = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
        VkImageLayout finalLayout                           = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
        VkAttachmentDescriptionStencilLayout stencilLayouts = {
            VK_STRUCTURE_TYPE_ATTACHMENT_DESCRIPTION_STENCIL_LAYOUT,
            nullptr,
            VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
            VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
        };

        VkImageLayout imageLayout;
        VkAttachmentReferenceStencilLayout stencilLayoutRef = {
            VK_STRUCTURE_TYPE_ATTACHMENT_REFERENCE_STENCIL_LAYOUT,
            nullptr,
            VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
        };

        if (m_params.separateDepthStencilLayoutMode == SEPARATE_DEPTH_STENCIL_LAYOUT_MODE_DEPTH)
        {
            initialLayout                       = VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL;
            finalLayout                         = VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL;
            stencilLayouts.stencilInitialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
            stencilLayouts.stencilFinalLayout   = VK_IMAGE_LAYOUT_GENERAL;
            imageLayout                         = VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL;
            stencilLayoutRef.stencilLayout      = VK_IMAGE_LAYOUT_GENERAL;
        }
        else
        {
            initialLayout                       = VK_IMAGE_LAYOUT_UNDEFINED;
            finalLayout                         = VK_IMAGE_LAYOUT_GENERAL;
            stencilLayouts.stencilInitialLayout = VK_IMAGE_LAYOUT_STENCIL_ATTACHMENT_OPTIMAL;
            stencilLayouts.stencilFinalLayout   = VK_IMAGE_LAYOUT_STENCIL_ATTACHMENT_OPTIMAL;
            imageLayout                         = VK_IMAGE_LAYOUT_GENERAL;
            stencilLayoutRef.stencilLayout      = VK_IMAGE_LAYOUT_STENCIL_ATTACHMENT_OPTIMAL;
        }

        const VkAttachmentDescription2 attachmentDesc = {
            VK_STRUCTURE_TYPE_ATTACHMENT_DESCRIPTION_2, // VkStructureType sType;
            &stencilLayouts,                            // const void* pNext;
            0u,                                         // VkAttachmentDescriptionFlags flags;
            format,                                     // VkFormat format;
            VK_SAMPLE_COUNT_1_BIT,                      // VkSampleCountFlagBits samples;
            VK_ATTACHMENT_LOAD_OP_CLEAR,                // VkAttachmentLoadOp loadOp;
            VK_ATTACHMENT_STORE_OP_STORE,               // VkAttachmentStoreOp storeOp;
            VK_ATTACHMENT_LOAD_OP_CLEAR,                // VkAttachmentLoadOp stencilLoadOp;
            VK_ATTACHMENT_STORE_OP_STORE,               // VkAttachmentStoreOp stencilStoreOp;
            initialLayout,                              // VkImageLayout initialLayout;
            finalLayout,                                // VkImageLayout finalLayout;
        };

        const VkAttachmentReference2 attachmentRef = {
            VK_STRUCTURE_TYPE_ATTACHMENT_REFERENCE_2, // VkStructureType sType;
            &stencilLayoutRef,                        // const void* pNext;
            0u,                                       // uint32_t attachment;
            imageLayout,                              // VkImageLayout layout;
            0u,                                       // VkImageAspectFlags aspectMask;
        };

        const VkSubpassDescription2 subpassDesc = {
            VK_STRUCTURE_TYPE_SUBPASS_DESCRIPTION_2, // VkStructureType sType;
            nullptr,                                 // const void* pNext;
            0u,                                      // VkSubpassDescriptionFlags flags;
            VK_PIPELINE_BIND_POINT_GRAPHICS,         // VkPipelineBindPoint pipelineBindPoint;
            0u,                                      // uint32_t viewMask;
            0u,                                      // uint32_t inputAttachmentCount;
            nullptr,                                 // const VkAttachmentReference2KHR* pInputAttachments;
            0u,                                      // uint32_t colorAttachmentCount;
            nullptr,                                 // const VkAttachmentReference2KHR* pColorAttachments;
            nullptr,                                 // const VkAttachmentReference2KHR* pResolveAttachments;
            &attachmentRef,                          // const VkAttachmentReference2KHR* pDepthStencilAttachment;
            0u,                                      // uint32_t preserveAttachmentCount;
            nullptr,                                 // const VkAttachmentReference2KHR* pPreserveAttachments;
        };

        const VkRenderPassCreateInfo2 renderPassCreateInfo = {
            VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO_2, // VkStructureType sType;
            nullptr,                                     // const void* pNext;
            0u,                                          // VkRenderPassCreateFlags flags;
            1u,                                          // uint32_t attachmentCount;
            &attachmentDesc,                             // const VkAttachmentDescription* pAttachments;
            1u,                                          // uint32_t subpassCount;
            &subpassDesc,                                // const VkSubpassDescription* pSubpasses;
            0u,                                          // uint32_t dependencyCount;
            nullptr,                                     // const VkSubpassDependency* pDependencies;
            0u,                                          // uint32_t correlatedViewMaskCount;
            nullptr,                                     // const uint32_t* pCorrelatedViewMasks;
        };

        return vk::createRenderPass2(m_vkd, m_device, &renderPassCreateInfo, nullptr);
    }
}

Move<VkFramebuffer> ImageClearingTestInstance::createFrameBuffer(VkImageView imageView, VkRenderPass renderPass,
                                                                 uint32_t imageWidth, uint32_t imageHeight,
                                                                 uint32_t imageLayersCount,
                                                                 VkSampleCountFlagBits sampleCount) const
{
    std::vector<VkImageView> attachmentViews;

    if (sampleCount > VK_SAMPLE_COUNT_1_BIT)
        attachmentViews.push_back(*m_multisampleImageView);

    attachmentViews.push_back(imageView);

    const VkFramebufferCreateInfo framebufferCreateInfo = {
        VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, // VkStructureType sType;
        nullptr,                                   // const void* pNext;
        0u,                                        // VkFramebufferCreateFlags flags;
        renderPass,                                // VkRenderPass renderPass;
        de::sizeU32(attachmentViews),              // uint32_t attachmentCount;
        de::dataOrNull(attachmentViews),           // const VkImageView* pAttachments;
        imageWidth,                                // uint32_t width;
        imageHeight,                               // uint32_t height;
        imageLayersCount,                          // uint32_t layers;
    };

    return createFramebuffer(m_vkd, m_device, &framebufferCreateInfo, nullptr);
}

void ImageClearingTestInstance::beginCommandBuffer(VkCommandBufferUsageFlags usageFlags) const
{
    vk::beginCommandBuffer(m_vkd, *m_commandBuffer, usageFlags);
}

void ImageClearingTestInstance::endCommandBuffer(void) const
{
    vk::endCommandBuffer(m_vkd, *m_commandBuffer);
}

void ImageClearingTestInstance::submitCommandBuffer(void) const
{
    submitCommandsAndWait(m_vkd, m_device, m_queue, m_commandBuffer.get());
    m_context.resetCommandPoolForVKSC(m_device, *m_commandPool);
}

void ImageClearingTestInstance::pipelineImageBarrierGen(VkImage image, VkPipelineStageFlags srcStageMask,
                                                        VkPipelineStageFlags dstStageMask, VkAccessFlags srcAccessMask,
                                                        VkAccessFlags dstAccessMask, VkImageLayout oldLayout,
                                                        VkImageLayout newLayout, VkImageAspectFlags aspectMask) const
{
    if (!aspectMask || m_params.separateDepthStencilLayoutMode == SEPARATE_DEPTH_STENCIL_LAYOUT_MODE_NONE)
        aspectMask = m_imageAspectFlags;

    const VkImageMemoryBarrier imageBarrier = {
        VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, // VkStructureType sType;
        nullptr,                                // const void* pNext;
        srcAccessMask,                          // VkAccessFlags srcAccessMask;
        dstAccessMask,                          // VkAccessFlags dstAccessMask;
        oldLayout,                              // VkImageLayout oldLayout;
        newLayout,                              // VkImageLayout newLayout;
        VK_QUEUE_FAMILY_IGNORED,                // uint32_t srcQueueFamilyIndex;
        VK_QUEUE_FAMILY_IGNORED,                // uint32_t destQueueFamilyIndex;
        image,                                  // VkImage image;
        {
            aspectMask,                // VkImageAspectFlags aspectMask;
            0u,                        // uint32_t baseMipLevel;
            VK_REMAINING_MIP_LEVELS,   // uint32_t levelCount;
            0u,                        // uint32_t baseArrayLayer;
            VK_REMAINING_ARRAY_LAYERS, // uint32_t layerCount;
        },                             // VkImageSubresourceRange subresourceRange;
    };

    m_vkd.cmdPipelineBarrier(*m_commandBuffer, srcStageMask, dstStageMask, 0, 0, nullptr, 0, nullptr, 1, &imageBarrier);
}

void ImageClearingTestInstance::pipelineImageBarrier(VkPipelineStageFlags srcStageMask,
                                                     VkPipelineStageFlags dstStageMask, VkAccessFlags srcAccessMask,
                                                     VkAccessFlags dstAccessMask, VkImageLayout oldLayout,
                                                     VkImageLayout newLayout, VkImageAspectFlags aspectMask) const
{
    pipelineImageBarrierGen(*m_image, srcStageMask, dstStageMask, srcAccessMask, dstAccessMask, oldLayout, newLayout,
                            aspectMask);
}

void ImageClearingTestInstance::pipelineMultisampleImageBarrier(
    VkPipelineStageFlags srcStageMask, VkPipelineStageFlags dstStageMask, VkAccessFlags srcAccessMask,
    VkAccessFlags dstAccessMask, VkImageLayout oldLayout, VkImageLayout newLayout, VkImageAspectFlags aspectMask) const
{
    pipelineImageBarrierGen(*m_multisampleImage, srcStageMask, dstStageMask, srcAccessMask, dstAccessMask, oldLayout,
                            newLayout, aspectMask);
}

de::MovePtr<TextureLevelPyramid> ImageClearingTestInstance::readImage(VkImageAspectFlags aspectMask,
                                                                      uint32_t arrayLayer) const
{
    const TextureFormat tcuFormat =
        aspectMask == VK_IMAGE_ASPECT_COLOR_BIT   ? mapVkFormat(m_params.imageFormat) :
        aspectMask == VK_IMAGE_ASPECT_DEPTH_BIT   ? getDepthCopyFormat(m_params.imageFormat) :
        aspectMask == VK_IMAGE_ASPECT_STENCIL_BIT ? getStencilCopyFormat(m_params.imageFormat) :
                                                    TextureFormat();
    const uint32_t pixelSize = getPixelSize(tcuFormat);
    uint32_t alignment       = 4; // subsequent mip levels aligned to 4 bytes

    if (!getIsDepthFormat(m_params.imageFormat) && !getIsStencilFormat(m_params.imageFormat))
        alignment = lowestCommonMultiple(pixelSize, alignment); // alignment must be multiple of pixel size, if not D/S.

    const std::vector<uint32_t> mipLevelSizes =
        getImageMipLevelSizes(pixelSize, m_params.imageExtent, m_imageMipLevels, alignment);
    const VkDeviceSize imageTotalSize = std::accumulate(mipLevelSizes.begin(), mipLevelSizes.end(), 0u);

    de::MovePtr<TextureLevelPyramid> result(new TextureLevelPyramid(tcuFormat, m_imageMipLevels));
    Move<VkBuffer> buffer;
    de::MovePtr<Allocation> bufferAlloc;

    // Create destination buffer
    {
        const VkBufferCreateInfo bufferParams = {
            VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, // VkStructureType sType;
            nullptr,                              // const void* pNext;
            0u,                                   // VkBufferCreateFlags flags;
            imageTotalSize,                       // VkDeviceSize size;
            VK_BUFFER_USAGE_TRANSFER_DST_BIT,     // VkBufferUsageFlags usage;
            VK_SHARING_MODE_EXCLUSIVE,            // VkSharingMode sharingMode;
            0u,                                   // uint32_t queueFamilyIndexCount;
            nullptr                               // const uint32_t* pQueueFamilyIndices;
        };

        buffer      = createBuffer(m_vkd, m_device, &bufferParams);
        bufferAlloc = allocateBuffer(m_vki, m_vkd, m_context.getPhysicalDevice(), m_device, *buffer,
                                     MemoryRequirement::HostVisible, m_allocator, m_params.allocationKind);
        VK_CHECK(m_vkd.bindBufferMemory(m_device, *buffer, bufferAlloc->getMemory(), bufferAlloc->getOffset()));
    }

    // Barriers for copying image to buffer

    const VkBufferMemoryBarrier bufferBarrier = {
        VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER, // VkStructureType sType;
        nullptr,                                 // const void* pNext;
        VK_ACCESS_TRANSFER_WRITE_BIT,            // VkAccessFlags srcAccessMask;
        VK_ACCESS_HOST_READ_BIT,                 // VkAccessFlags dstAccessMask;
        VK_QUEUE_FAMILY_IGNORED,                 // uint32_t srcQueueFamilyIndex;
        VK_QUEUE_FAMILY_IGNORED,                 // uint32_t dstQueueFamilyIndex;
        *buffer,                                 // VkBuffer buffer;
        0u,                                      // VkDeviceSize offset;
        imageTotalSize,                          // VkDeviceSize size;
    };

    // Copy image to buffer
    std::vector<VkBufferImageCopy> copyRegions;
    {
        uint32_t offset = 0u;
        for (uint32_t mipLevel = 0; mipLevel < m_imageMipLevels; ++mipLevel)
        {
            const VkExtent3D extent        = getMipLevelExtent(m_params.imageExtent, mipLevel);
            const VkBufferImageCopy region = {
                offset,                                 // VkDeviceSize bufferOffset;
                0u,                                     // uint32_t bufferRowLength;
                0u,                                     // uint32_t bufferImageHeight;
                {aspectMask, mipLevel, arrayLayer, 1u}, // VkImageSubresourceLayers imageSubresource;
                {0, 0, 0},                              // VkOffset3D imageOffset;
                extent                                  // VkExtent3D imageExtent;
            };
            copyRegions.push_back(region);
            offset += mipLevelSizes[mipLevel];
        }
    }

    beginCommandBuffer(0);

    pipelineImageBarrier(VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT,
                         VK_ACCESS_TRANSFER_READ_BIT, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                         aspectMask);

    m_vkd.cmdCopyImageToBuffer(*m_commandBuffer, *m_image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, *buffer,
                               static_cast<uint32_t>(copyRegions.size()), &copyRegions[0]);
    m_vkd.cmdPipelineBarrier(*m_commandBuffer, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT,
                             (VkDependencyFlags)0, 0, nullptr, 1, &bufferBarrier, 0, nullptr);

    pipelineImageBarrier(VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_READ_BIT,
                         VK_ACCESS_TRANSFER_READ_BIT, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_GENERAL,
                         aspectMask);

    endCommandBuffer();
    submitCommandBuffer();

    invalidateAlloc(m_vkd, m_device, *bufferAlloc);

    {
        uint32_t offset = 0u;
        for (uint32_t mipLevel = 0; mipLevel < m_imageMipLevels; ++mipLevel)
        {
            const VkExtent3D extent = getMipLevelExtent(m_params.imageExtent, mipLevel);
            const void *pLevelData =
                static_cast<const void *>(reinterpret_cast<uint8_t *>(bufferAlloc->getHostPtr()) + offset);

            result->allocLevel(mipLevel, extent.width, extent.height, extent.depth);
            copy(result->getLevel(mipLevel),
                 ConstPixelBufferAccess(result->getFormat(), result->getLevel(mipLevel).getSize(), pLevelData));

            offset += mipLevelSizes[mipLevel];
        }
    }

    return result;
}

tcu::TestStatus ImageClearingTestInstance::verifyResultImage(const std::string &successMessage,
                                                             const UVec4 &clearCoords) const
{
    DE_ASSERT((clearCoords == UVec4()) || m_params.imageExtent.depth == 1u);

    tcu::TestStatus result = tcu::TestStatus::pass(successMessage);
    bool errorsPresent     = false;

    if (getIsDepthFormat(m_params.imageFormat) &&
        m_params.separateDepthStencilLayoutMode != SEPARATE_DEPTH_STENCIL_LAYOUT_MODE_STENCIL)
    {
        DE_ASSERT(m_imageMipLevels == 1u);

        for (uint32_t arrayLayer = 0; arrayLayer < m_params.imageLayerCount && !errorsPresent; ++arrayLayer)
        {
            de::MovePtr<TextureLevelPyramid> image = readImage(VK_IMAGE_ASPECT_DEPTH_BIT, arrayLayer);
            std::string message;
            float depthValue;

#ifdef CTS_USES_VULKANSC
            if (!m_context.getTestContext().getCommandLine().isSubProcess())
                continue;
#endif // CTS_USES_VULKANSC

            for (uint32_t z = 0; z < m_params.imageExtent.depth && !errorsPresent; ++z)
                for (uint32_t y = 0; y < m_params.imageExtent.height && !errorsPresent; ++y)
                    for (uint32_t x = 0; x < m_params.imageExtent.width && !errorsPresent; ++x)
                    {
                        if (isInClearRange(clearCoords, x, y, arrayLayer, m_params.imageViewLayerRange,
                                           m_params.clearLayerRange))
                            depthValue = m_params.clearValue[0].depthStencil.depth;
                        else if (isInInitialClearRange(0u /* mipLevel */, arrayLayer, m_params.imageViewLayerRange))
                        {
                            depthValue = m_params.initValue.depthStencil.depth;
                        }
                        else
                            continue;

                        if (!comparePixelToDepthClearValue(image->getLevel(0), x, y, z, depthValue, message))
                        {
                            result        = TestStatus::fail("Depth value mismatch! " + message);
                            errorsPresent = true;
                        }
                    }
        }
    }

    if (getIsStencilFormat(m_params.imageFormat) &&
        m_params.separateDepthStencilLayoutMode != SEPARATE_DEPTH_STENCIL_LAYOUT_MODE_DEPTH)
    {
        DE_ASSERT(m_imageMipLevels == 1u);

        for (uint32_t arrayLayer = 0; arrayLayer < m_params.imageLayerCount && !errorsPresent; ++arrayLayer)
        {
            de::MovePtr<TextureLevelPyramid> image = readImage(VK_IMAGE_ASPECT_STENCIL_BIT, arrayLayer);
            std::string message;
            uint32_t stencilValue;

#ifdef CTS_USES_VULKANSC
            if (!m_context.getTestContext().getCommandLine().isSubProcess())
                continue;
#endif // CTS_USES_VULKANSC

            for (uint32_t z = 0; z < m_params.imageExtent.depth && !errorsPresent; ++z)
                for (uint32_t y = 0; y < m_params.imageExtent.height && !errorsPresent; ++y)
                    for (uint32_t x = 0; x < m_params.imageExtent.width && !errorsPresent; ++x)
                    {
                        if (isInClearRange(clearCoords, x, y, arrayLayer, m_params.imageViewLayerRange,
                                           m_params.clearLayerRange))
                            stencilValue = m_params.clearValue[0].depthStencil.stencil;
                        else if (isInInitialClearRange(0u /* mipLevel */, arrayLayer, m_params.imageViewLayerRange))
                        {
                            stencilValue = m_params.initValue.depthStencil.stencil;
                        }
                        else
                            continue;

                        if (!comparePixelToStencilClearValue(image->getLevel(0), x, y, z, stencilValue, message))
                        {
                            result        = TestStatus::fail("Stencil value mismatch! " + message);
                            errorsPresent = true;
                        }
                    }
        }
    }

    if (!isDepthStencilFormat(m_params.imageFormat))
    {
        const TextureFormat format             = mapVkFormat(m_params.imageFormat);
        const TextureChannelClass channelClass = getTextureChannelClass(format.type);
        const BVec4 channelMask                = getTextureFormatChannelMask(format);
        Threshold threshold{Vec4(0)};
        switch (channelClass)
        {
        case TEXTURECHANNELCLASS_UNSIGNED_FIXED_POINT:
        case TEXTURECHANNELCLASS_SIGNED_FIXED_POINT:
        {
            const IVec4 formatDepth = getTextureFormatBitDepth(format);
            const int modifier      = (channelClass == TEXTURECHANNELCLASS_UNSIGNED_FIXED_POINT) ? 0 : 1;
            threshold.vec4 = {formatDepth[0] > 0 ? 1.0f / ((float)(1 << (formatDepth[0] - modifier)) - 1.0f) : 1.0f,
                              formatDepth[1] > 0 ? 1.0f / ((float)(1 << (formatDepth[1] - modifier)) - 1.0f) : 1.0f,
                              formatDepth[2] > 0 ? 1.0f / ((float)(1 << (formatDepth[2] - modifier)) - 1.0f) : 1.0f,
                              formatDepth[3] > 0 ? 1.0f / ((float)(1 << (formatDepth[3] - modifier)) - 1.0f) : 1.0f};
            break;
        }
        case TEXTURECHANNELCLASS_UNSIGNED_INTEGER:
        {
            threshold.uvec4 = UVec4(1U);
            break;
        }
        case TEXTURECHANNELCLASS_SIGNED_INTEGER:
        {
            threshold.ivec4 = IVec4(1);
            break;
        }
        case TEXTURECHANNELCLASS_FLOATING_POINT:
        {
            const IVec4 &mantissaBits = getTextureFormatMantissaBitDepth(format);
            threshold.ivec4           = IVec4(10 * IVec4(1) << (23 - mantissaBits));
            break;
        }
        default:
            DE_FATAL("Invalid channel class");
        }

        for (uint32_t arrayLayer = 0; arrayLayer < m_params.imageLayerCount && !errorsPresent; ++arrayLayer)
        {
            de::MovePtr<TextureLevelPyramid> image = readImage(VK_IMAGE_ASPECT_COLOR_BIT, arrayLayer);
            std::string message;
            const VkClearColorValue *pColorValue;

#ifdef CTS_USES_VULKANSC
            if (!m_context.getTestContext().getCommandLine().isSubProcess())
                continue;
#endif // CTS_USES_VULKANSC

            for (uint32_t mipLevel = 0; mipLevel < m_imageMipLevels && !errorsPresent; ++mipLevel)
            {
                const int clearColorNdx =
                    ((mipLevel < m_thresholdMipLevel || m_params.isColorMultipleSubresourceRangeTest) ? 0 : 1);
                const VkExtent3D extent = getMipLevelExtent(m_params.imageExtent, mipLevel);
                const VkClearColorValue *pExpectedColorValue =
                    &(m_params.useSeparateExpectedClearValue ? m_params.expectedClearValue :
                                                               m_params.clearValue)[clearColorNdx]
                         .color;
                const auto &pixelBufferAccess = image->getLevel(mipLevel);

                for (uint32_t z = 0; z < extent.depth && !errorsPresent; ++z)
                    for (uint32_t y = 0; y < extent.height && !errorsPresent; ++y)
                        for (uint32_t x = 0; x < extent.width && !errorsPresent; ++x)
                        {
                            if (isInClearRange(clearCoords, x, y, arrayLayer, m_params.imageViewLayerRange,
                                               m_params.clearLayerRange))
                            {
                                pColorValue = pExpectedColorValue;
                            }
                            else
                            {
                                if (isInInitialClearRange(mipLevel, arrayLayer, m_params.imageViewLayerRange))
                                {
                                    pColorValue = &m_params.initValue.color;
                                }
                                else
                                {
                                    continue;
                                }
                            }
                            if (!comparePixelToColorClearValue(pixelBufferAccess, x, y, z, *pColorValue, message,
                                                               threshold, channelMask, channelClass))
                            {
                                errorsPresent = true;
                                result        = TestStatus::fail("Color value mismatch! " + message);
                            }
                        }
            }
        }
    }

    return result;
}

Move<VkBuffer> ImageClearingTestInstance::createImageClearingBuffer(const DeviceInterface &vkd, const VkDevice device)
{
    Move<VkBuffer> stagingBuffer;
    de::MovePtr<Allocation> stagingBufferAlloc;
    const VkDeviceSize stagingBufferSize = m_params.imageExtent.width * m_params.imageExtent.height *
                                           m_params.imageExtent.depth *
                                           getPixelSize(mapVkFormat(m_params.imageFormat)) * m_params.imageLayerCount;
    // Create image clearing buffer
    {
        const VkBufferCreateInfo bufferParams = {
            VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,                                // VkStructureType sType;
            nullptr,                                                             // const void* pNext;
            0u,                                                                  // VkBufferCreateFlags flags;
            stagingBufferSize,                                                   // VkDeviceSize size;
            VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT, // VkBufferUsageFlags usage;
            VK_SHARING_MODE_EXCLUSIVE,                                           // VkSharingMode sharingMode;
            0u,                                                                  // uint32_t queueFamilyIndexCount;
            nullptr                                                              // const uint32_t* pQueueFamilyIndices;
        };
        stagingBuffer = createBuffer(vkd, device, &bufferParams);
    }
    return stagingBuffer;
}

void ImageClearingTestInstance::preClearImage(const uint32_t imageMipLevels, VkExtent3D imageExtent,
                                              uint32_t imageLayerCount, Unique<VkCommandBuffer> &commandBuffer) const
{
    std::vector<VkBufferImageCopy> copyRegions;
    std::vector<VkImageAspectFlags> aspectMasks;

    if (getIsDepthFormat(m_params.imageFormat))
        aspectMasks.push_back(VK_IMAGE_ASPECT_DEPTH_BIT);
    if (getIsStencilFormat(m_params.imageFormat))
        aspectMasks.push_back(VK_IMAGE_ASPECT_STENCIL_BIT);
    if (aspectMasks.empty())
        aspectMasks.push_back(VK_IMAGE_ASPECT_COLOR_BIT);

    for (uint32_t mipLevel = 0; mipLevel < imageMipLevels; ++mipLevel)
    {
        const VkExtent3D extent = getMipLevelExtent(imageExtent, mipLevel);
        for (auto mask : aspectMasks)
        {
            const VkImageSubresourceLayers imageSubResource = {
                mask,           // VkImageAspectFlags        aspectMask
                mipLevel,       // uint32_t                    mipLevel
                0u,             // uint32_t                    baseArrayLayer
                imageLayerCount // uint32_t                    layerCount
            };
            const VkBufferImageCopy region = {
                0u,               // VkDeviceSize bufferOffset;
                0u,               // uint32_t bufferRowLength;
                0u,               // uint32_t bufferImageHeight;
                imageSubResource, // VkImageSubresourceLayers imageSubresource;
                {0, 0, 0},        // VkOffset3D imageOffset;
                extent            // VkExtent3D imageExtent;
            };
            copyRegions.push_back(region);
        }
    }

    m_vkd.cmdFillBuffer(*commandBuffer, *m_stagingBuffer, 0u, VK_WHOLE_SIZE, 0u);

    const vk::VkBufferMemoryBarrier copyBufferBarrier = {
        vk::VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER, // VkStructureType    sType
        nullptr,                                     // const void*        pNext
        VK_ACCESS_TRANSFER_WRITE_BIT,                // VkAccessFlags    srcAccessMask
        VK_ACCESS_TRANSFER_READ_BIT,                 // VkAccessFlags    dstAccessMask
        VK_QUEUE_FAMILY_IGNORED,                     // uint32_t            srcQueueFamilyIndex
        VK_QUEUE_FAMILY_IGNORED,                     // uint32_t            dstQueueFamilyIndex
        *m_stagingBuffer,                            // VkBuffer            buffer
        0u,                                          // VkDeviceSize        offset
        VK_WHOLE_SIZE,                               // VkDeviceSize        size
    };

    m_vkd.cmdPipelineBarrier(*commandBuffer, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                             (VkDependencyFlags)0, 0, nullptr, 1, &copyBufferBarrier, 0, nullptr);

    const auto usedLayout = (m_params.generalLayout ? VK_IMAGE_LAYOUT_GENERAL : VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);

    pipelineImageBarrier(VK_PIPELINE_STAGE_TRANSFER_BIT, // VkPipelineStageFlags        srcStageMask
                         VK_PIPELINE_STAGE_TRANSFER_BIT, // VkPipelineStageFlags        dstStageMask
                         VK_ACCESS_TRANSFER_WRITE_BIT,   // VkAccessFlags            srcAccessMask
                         VK_ACCESS_TRANSFER_WRITE_BIT,   // VkAccessFlags            dstAccessMask
                         usedLayout,                     // VkImageLayout oldLayout;
                         usedLayout);                    // VkImageLayout newLayout;

    m_vkd.cmdCopyBufferToImage(*commandBuffer, *m_stagingBuffer, *m_image, usedLayout,
                               static_cast<uint32_t>(copyRegions.size()), &copyRegions[0]);
}

void ImageClearingTestInstance::beginRenderPass(VkSubpassContents content, VkClearValue clearValue) const
{
    vk::beginRenderPass(m_vkd, *m_commandBuffer, *m_renderPass, *m_frameBuffer,
                        makeRect2D(0, 0, m_params.imageExtent.width, m_params.imageExtent.height), clearValue, content);
}

class ClearColorImageTestInstance : public ImageClearingTestInstance
{
public:
    ClearColorImageTestInstance(Context &context, const TestParams &testParams, bool twoStep = false)
        : ImageClearingTestInstance(context, testParams)
        , m_twoStep(twoStep)
    {
    }
    virtual void preClearMultisampleImage(VkCommandBuffer commandBuffer, VkImageLayout layout) const;
    virtual TestStatus iterate(void);

protected:
    bool m_twoStep;
};

class TwoStepClearColorImageTestInstance : public ClearColorImageTestInstance
{
public:
    TwoStepClearColorImageTestInstance(Context &context, const TestParams &testParams)
        : ClearColorImageTestInstance(context, testParams, true)
    {
    }
};

class ClearColorImageMultipleSubresourceRangeTestInstance : public ClearColorImageTestInstance
{
public:
    ClearColorImageMultipleSubresourceRangeTestInstance(Context &context, const TestParams &testParams)
        : ClearColorImageTestInstance(context, testParams, false)
    {
    }
    virtual TestStatus iterate(void);
};

TestStatus ClearColorImageMultipleSubresourceRangeTestInstance::iterate(void)
{
    std::vector<VkImageSubresourceRange> subresourceRanges;

    DE_ASSERT(m_imageMipLevels > 1u);

    uint32_t mipLevel = 0u;
    // Create a subresource range per mipmap level.
    do
    {
        subresourceRanges.push_back(makeImageSubresourceRange(m_imageAspectFlags, mipLevel++, 1u,
                                                              m_params.clearLayerRange.baseArrayLayer,
                                                              m_params.clearLayerRange.layerCount));
    } while (mipLevel < m_imageMipLevels);

    beginCommandBuffer(0);

    const auto usedLayout = (m_params.generalLayout ? VK_IMAGE_LAYOUT_GENERAL : VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);

    pipelineImageBarrier(VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,  // VkPipelineStageFlags        srcStageMask
                         VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, // VkPipelineStageFlags        dstStageMask
                         0,                                  // VkAccessFlags            srcAccessMask
                         VK_ACCESS_TRANSFER_WRITE_BIT,       // VkAccessFlags            dstAccessMask
                         VK_IMAGE_LAYOUT_UNDEFINED,          // VkImageLayout oldLayout;
                         usedLayout);                        // VkImageLayout newLayout;

    preClearImage(m_imageMipLevels, m_params.imageExtent, m_params.imageLayerCount, m_commandBuffer);

    pipelineImageBarrier(VK_PIPELINE_STAGE_TRANSFER_BIT, // VkPipelineStageFlags        srcStageMask
                         VK_PIPELINE_STAGE_TRANSFER_BIT, // VkPipelineStageFlags        dstStageMask
                         VK_ACCESS_TRANSFER_WRITE_BIT,   // VkAccessFlags            srcAccessMask
                         VK_ACCESS_TRANSFER_WRITE_BIT,   // VkAccessFlags            dstAccessMask
                         usedLayout,                     // VkImageLayout oldLayout;
                         usedLayout);                    // VkImageLayout newLayout;

    // Test clear color in all ranges
    m_vkd.cmdClearColorImage(*m_commandBuffer, *m_image, usedLayout, &m_params.clearValue[0].color,
                             static_cast<uint32_t>(subresourceRanges.size()), subresourceRanges.data());

    pipelineImageBarrier(VK_PIPELINE_STAGE_TRANSFER_BIT, // VkPipelineStageFlags        srcStageMask
                         VK_PIPELINE_STAGE_TRANSFER_BIT, // VkPipelineStageFlags        dstStageMask
                         VK_ACCESS_TRANSFER_WRITE_BIT,   // VkAccessFlags            srcAccessMask
                         VK_ACCESS_TRANSFER_READ_BIT,    // VkAccessFlags            dstAccessMask
                         usedLayout,                     // VkImageLayout oldLayout;
                         VK_IMAGE_LAYOUT_GENERAL);       // VkImageLayout newLayout;

    endCommandBuffer();
    submitCommandBuffer();

    return verifyResultImage("cmdClearColorImage passed");
}

void ClearColorImageTestInstance::preClearMultisampleImage(VkCommandBuffer commandBuffer, VkImageLayout layout) const
{
    // Ideally we would use a buffer like in preClearImage, so as not to use the clear color image command that we will
    // be testing later, but there is no other way to clear a multisample image. vkCmdCopyBufferToImage does not work
    // for multisample images.
    VkClearColorValue clearColor;
    memset(&clearColor, 0, sizeof(clearColor));

    const auto fullRange = makeImageSubresourceRange(VK_IMAGE_ASPECT_COLOR_BIT, 0u, VK_REMAINING_MIP_LEVELS, 0u,
                                                     VK_REMAINING_ARRAY_LAYERS);
    m_vkd.cmdClearColorImage(commandBuffer, *m_multisampleImage, layout, &clearColor, 1u, &fullRange);
}

TestStatus ClearColorImageTestInstance::iterate(void)
{
    std::vector<VkImageSubresourceRange> subresourceRanges;
    std::vector<VkImageSubresourceRange> steptwoRanges;

    if (m_imageMipLevels == 1)
    {
        subresourceRanges.push_back(makeImageSubresourceRange(m_imageAspectFlags, 0u, 1u,
                                                              m_params.clearLayerRange.baseArrayLayer,
                                                              m_twoStep ? 1 : m_params.clearLayerRange.layerCount));
        steptwoRanges.push_back(makeImageSubresourceRange(m_imageAspectFlags, 0u, VK_REMAINING_MIP_LEVELS,
                                                          m_params.clearLayerRange.baseArrayLayer,
                                                          VK_REMAINING_ARRAY_LAYERS));
    }
    else
    {
        subresourceRanges.push_back(makeImageSubresourceRange(m_imageAspectFlags, 0u, m_thresholdMipLevel,
                                                              m_params.clearLayerRange.baseArrayLayer,
                                                              m_params.clearLayerRange.layerCount));
        subresourceRanges.push_back(
            makeImageSubresourceRange(m_imageAspectFlags, m_thresholdMipLevel, VK_REMAINING_MIP_LEVELS,
                                      m_params.clearLayerRange.baseArrayLayer, m_params.clearLayerRange.layerCount));
        steptwoRanges.push_back(makeImageSubresourceRange(m_imageAspectFlags, 0u, m_thresholdMipLevel,
                                                          m_params.clearLayerRange.baseArrayLayer,
                                                          VK_REMAINING_ARRAY_LAYERS));
        steptwoRanges.push_back(
            makeImageSubresourceRange(m_imageAspectFlags, m_thresholdMipLevel, VK_REMAINING_MIP_LEVELS,
                                      m_params.clearLayerRange.baseArrayLayer, VK_REMAINING_ARRAY_LAYERS));
    }

    beginCommandBuffer(0);

    const auto usedLayout = (m_params.generalLayout ? VK_IMAGE_LAYOUT_GENERAL : VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    const auto isMS       = (m_params.imageSampleCount != VK_SAMPLE_COUNT_1_BIT);

    if (isMS)
    {
        pipelineMultisampleImageBarrier(VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,  // VkPipelineStageFlags        srcStageMask
                                        VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, // VkPipelineStageFlags        dstStageMask
                                        0,                                  // VkAccessFlags            srcAccessMask
                                        VK_ACCESS_TRANSFER_WRITE_BIT,       // VkAccessFlags            dstAccessMask
                                        VK_IMAGE_LAYOUT_UNDEFINED,          // VkImageLayout oldLayout;
                                        usedLayout);                        // VkImageLayout newLayout;

        preClearMultisampleImage(*m_commandBuffer, usedLayout);

        pipelineMultisampleImageBarrier(VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                                        VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_TRANSFER_WRITE_BIT, usedLayout,
                                        usedLayout);

        // This will prepare the single-sample image for the resolve call.
        pipelineImageBarrier(VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,  // VkPipelineStageFlags        srcStageMask
                             VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, // VkPipelineStageFlags        dstStageMask
                             0,                                  // VkAccessFlags            srcAccessMask
                             VK_ACCESS_TRANSFER_WRITE_BIT,       // VkAccessFlags            dstAccessMask
                             VK_IMAGE_LAYOUT_UNDEFINED,          // VkImageLayout oldLayout;
                             usedLayout);                        // VkImageLayout newLayout;
    }
    else
    {
        pipelineImageBarrier(VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,  // VkPipelineStageFlags        srcStageMask
                             VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, // VkPipelineStageFlags        dstStageMask
                             0,                                  // VkAccessFlags            srcAccessMask
                             VK_ACCESS_TRANSFER_WRITE_BIT,       // VkAccessFlags            dstAccessMask
                             VK_IMAGE_LAYOUT_UNDEFINED,          // VkImageLayout oldLayout;
                             usedLayout);                        // VkImageLayout newLayout;

        preClearImage(m_imageMipLevels, m_params.imageExtent, m_params.imageLayerCount, m_commandBuffer);

        pipelineImageBarrier(VK_PIPELINE_STAGE_TRANSFER_BIT, // VkPipelineStageFlags        srcStageMask
                             VK_PIPELINE_STAGE_TRANSFER_BIT, // VkPipelineStageFlags        dstStageMask
                             VK_ACCESS_TRANSFER_WRITE_BIT,   // VkAccessFlags            srcAccessMask
                             VK_ACCESS_TRANSFER_WRITE_BIT,   // VkAccessFlags            dstAccessMask
                             usedLayout,                     // VkImageLayout oldLayout;
                             usedLayout);                    // VkImageLayout newLayout;
    }

    // Different clear color per range
    const auto clearedImage = (isMS ? *m_multisampleImage : *m_image);

    for (std::size_t i = 0u; i < subresourceRanges.size(); ++i)
    {
        m_vkd.cmdClearColorImage(*m_commandBuffer, clearedImage, usedLayout, &m_params.clearValue[i].color, 1,
                                 &subresourceRanges[i]);

        if (m_twoStep)
        {
            pipelineImageBarrier(VK_PIPELINE_STAGE_TRANSFER_BIT, // VkPipelineStageFlags        srcStageMask
                                 VK_PIPELINE_STAGE_TRANSFER_BIT, // VkPipelineStageFlags        dstStageMask
                                 VK_ACCESS_TRANSFER_WRITE_BIT,   // VkAccessFlags            srcAccessMask
                                 VK_ACCESS_TRANSFER_WRITE_BIT,   // VkAccessFlags            dstAccessMask
                                 usedLayout,                     // VkImageLayout oldLayout;
                                 usedLayout);                    // VkImageLayout newLayout;

            m_vkd.cmdClearColorImage(*m_commandBuffer, clearedImage, usedLayout, &m_params.clearValue[i].color, 1,
                                     &steptwoRanges[i]);
        }
    }

    if (isMS)
    {
        pipelineMultisampleImageBarrier(VK_PIPELINE_STAGE_TRANSFER_BIT, // VkPipelineStageFlags        srcStageMask
                                        VK_PIPELINE_STAGE_TRANSFER_BIT, // VkPipelineStageFlags        dstStageMask
                                        VK_ACCESS_TRANSFER_WRITE_BIT,   // VkAccessFlags            srcAccessMask
                                        VK_ACCESS_TRANSFER_READ_BIT,    // VkAccessFlags            dstAccessMask
                                        usedLayout,                     // VkImageLayout oldLayout;
                                        VK_IMAGE_LAYOUT_GENERAL);       // VkImageLayout newLayout;

        const auto resolveLayers =
            makeImageSubresourceLayers(VK_IMAGE_ASPECT_COLOR_BIT, 0u, 0u, m_params.imageLayerCount);
        const auto resolveOffset = makeOffset3D(0, 0, 0);
        const auto resolveExtent = m_params.imageExtent;

        const VkImageResolve resolveRegion = {
            resolveLayers, resolveOffset, resolveLayers, resolveOffset, resolveExtent,
        };

        m_vkd.cmdResolveImage(*m_commandBuffer, *m_multisampleImage, VK_IMAGE_LAYOUT_GENERAL, *m_image, usedLayout, 1u,
                              &resolveRegion);
    }

    pipelineImageBarrier(VK_PIPELINE_STAGE_TRANSFER_BIT, // VkPipelineStageFlags        srcStageMask
                         VK_PIPELINE_STAGE_TRANSFER_BIT, // VkPipelineStageFlags        dstStageMask
                         VK_ACCESS_TRANSFER_WRITE_BIT,   // VkAccessFlags            srcAccessMask
                         VK_ACCESS_TRANSFER_READ_BIT,    // VkAccessFlags            dstAccessMask
                         usedLayout,                     // VkImageLayout oldLayout;
                         VK_IMAGE_LAYOUT_GENERAL);       // VkImageLayout newLayout;

    endCommandBuffer();
    submitCommandBuffer();

    return verifyResultImage("cmdClearColorImage passed");
}

class ClearDepthStencilImageTestInstance : public ImageClearingTestInstance
{
public:
    ClearDepthStencilImageTestInstance(Context &context, const TestParams &testParams, bool twoStep = false)
        : ImageClearingTestInstance(context, testParams)
        , m_twoStep(twoStep)
    {
    }
    virtual TestStatus iterate(void);

protected:
    bool m_twoStep;
};

class TwoStepClearDepthStencilImageTestInstance : public ClearDepthStencilImageTestInstance
{
public:
    TwoStepClearDepthStencilImageTestInstance(Context &context, const TestParams &testParams)
        : ClearDepthStencilImageTestInstance(context, testParams, true)
    {
    }
};

class ClearDepthStencilImageMultipleSubresourceRangeTestInstance : public ClearDepthStencilImageTestInstance
{
public:
    ClearDepthStencilImageMultipleSubresourceRangeTestInstance(Context &context, const TestParams &testParams)
        : ClearDepthStencilImageTestInstance(context, testParams, false)
    {
    }
    virtual TestStatus iterate(void);
};

TestStatus ClearDepthStencilImageMultipleSubresourceRangeTestInstance::iterate(void)
{
    VkImageAspectFlags aspectMask = m_imageAspectFlags;

    // Depth/Stencil formats only. No separate layout modes.
    DE_ASSERT(m_params.separateDepthStencilLayoutMode == SEPARATE_DEPTH_STENCIL_LAYOUT_MODE_NONE);

    std::vector<VkImageSubresourceRange> subresourceRanges;

    subresourceRanges.push_back(makeImageSubresourceRange(VK_IMAGE_ASPECT_STENCIL_BIT, 0u, 1u,
                                                          m_params.clearLayerRange.baseArrayLayer,
                                                          m_params.clearLayerRange.layerCount));
    subresourceRanges.push_back(makeImageSubresourceRange(VK_IMAGE_ASPECT_DEPTH_BIT, 0u, 1u,
                                                          m_params.clearLayerRange.baseArrayLayer,
                                                          m_params.clearLayerRange.layerCount));

    beginCommandBuffer(0);

    pipelineImageBarrier(VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,     // VkPipelineStageFlags        srcStageMask
                         VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,    // VkPipelineStageFlags        dstStageMask
                         0,                                     // VkAccessFlags            srcAccessMask
                         VK_ACCESS_TRANSFER_WRITE_BIT,          // VkAccessFlags            dstAccessMask
                         VK_IMAGE_LAYOUT_UNDEFINED,             // VkImageLayout oldLayout;
                         VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL); // VkImageLayout newLayout;

    preClearImage(m_imageMipLevels, m_params.imageExtent, m_params.imageLayerCount, m_commandBuffer);

    pipelineImageBarrier(VK_PIPELINE_STAGE_TRANSFER_BIT,        // VkPipelineStageFlags        srcStageMask
                         VK_PIPELINE_STAGE_TRANSFER_BIT,        // VkPipelineStageFlags        dstStageMask
                         VK_ACCESS_TRANSFER_WRITE_BIT,          // VkAccessFlags            srcAccessMask
                         VK_ACCESS_TRANSFER_WRITE_BIT,          // VkAccessFlags            dstAccessMask
                         VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,  // VkImageLayout oldLayout;
                         VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL); // VkImageLayout newLayout;

    m_vkd.cmdClearDepthStencilImage(*m_commandBuffer, *m_image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                                    &m_params.clearValue[0].depthStencil,
                                    static_cast<uint32_t>(subresourceRanges.size()), subresourceRanges.data());

    pipelineImageBarrier(VK_PIPELINE_STAGE_TRANSFER_BIT,       // VkPipelineStageFlags        srcStageMask
                         VK_PIPELINE_STAGE_TRANSFER_BIT,       // VkPipelineStageFlags        dstStageMask
                         VK_ACCESS_TRANSFER_WRITE_BIT,         // VkAccessFlags            srcAccessMask
                         VK_ACCESS_TRANSFER_READ_BIT,          // VkAccessFlags            dstAccessMask
                         VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, // VkImageLayout oldLayout;
                         VK_IMAGE_LAYOUT_GENERAL,              // VkImageLayout newLayout;
                         aspectMask);                          // VkImageAspectFlags aspectMask;

    endCommandBuffer();
    submitCommandBuffer();

    return verifyResultImage("cmdClearDepthStencilImage passed");
}

TestStatus ClearDepthStencilImageTestInstance::iterate(void)
{
    VkImageAspectFlags aspectMask = m_imageAspectFlags;
    if (m_params.separateDepthStencilLayoutMode == SEPARATE_DEPTH_STENCIL_LAYOUT_MODE_DEPTH)
    {
        aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT;
    }
    else if (m_params.separateDepthStencilLayoutMode == SEPARATE_DEPTH_STENCIL_LAYOUT_MODE_STENCIL)
    {
        aspectMask = VK_IMAGE_ASPECT_STENCIL_BIT;
    }

    const VkImageSubresourceRange subresourceRange =
        makeImageSubresourceRange(aspectMask, 0u, 1u, m_params.clearLayerRange.baseArrayLayer,
                                  m_twoStep ? 1 : m_params.clearLayerRange.layerCount);
    const VkImageSubresourceRange steptwoRange = makeImageSubresourceRange(
        aspectMask, 0u, VK_REMAINING_MIP_LEVELS, m_params.clearLayerRange.baseArrayLayer, VK_REMAINING_ARRAY_LAYERS);

    beginCommandBuffer(0);

    pipelineImageBarrier(VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,     // VkPipelineStageFlags        srcStageMask
                         VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,    // VkPipelineStageFlags        dstStageMask
                         0,                                     // VkAccessFlags            srcAccessMask
                         VK_ACCESS_TRANSFER_WRITE_BIT,          // VkAccessFlags            dstAccessMask
                         VK_IMAGE_LAYOUT_UNDEFINED,             // VkImageLayout oldLayout;
                         VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL); // VkImageLayout newLayout;

    preClearImage(m_imageMipLevels, m_params.imageExtent, m_params.imageLayerCount, m_commandBuffer);

    pipelineImageBarrier(VK_PIPELINE_STAGE_TRANSFER_BIT,        // VkPipelineStageFlags        srcStageMask
                         VK_PIPELINE_STAGE_TRANSFER_BIT,        // VkPipelineStageFlags        dstStageMask
                         VK_ACCESS_TRANSFER_WRITE_BIT,          // VkAccessFlags            srcAccessMask
                         VK_ACCESS_TRANSFER_WRITE_BIT,          // VkAccessFlags            dstAccessMask
                         VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,  // VkImageLayout oldLayout;
                         VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL); // VkImageLayout newLayout;

    m_vkd.cmdClearDepthStencilImage(*m_commandBuffer, *m_image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                                    &m_params.clearValue[0].depthStencil, 1, &subresourceRange);

    if (m_twoStep)
    {
        pipelineImageBarrier(VK_PIPELINE_STAGE_TRANSFER_BIT,        // VkPipelineStageFlags        srcStageMask
                             VK_PIPELINE_STAGE_TRANSFER_BIT,        // VkPipelineStageFlags        dstStageMask
                             VK_ACCESS_TRANSFER_WRITE_BIT,          // VkAccessFlags            srcAccessMask
                             VK_ACCESS_TRANSFER_WRITE_BIT,          // VkAccessFlags            dstAccessMask
                             VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,  // VkImageLayout oldLayout;
                             VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL); // VkImageLayout newLayout;

        m_vkd.cmdClearDepthStencilImage(*m_commandBuffer, *m_image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                                        &m_params.clearValue[0].depthStencil, 1, &steptwoRange);
    }

    pipelineImageBarrier(VK_PIPELINE_STAGE_TRANSFER_BIT,       // VkPipelineStageFlags        srcStageMask
                         VK_PIPELINE_STAGE_TRANSFER_BIT,       // VkPipelineStageFlags        dstStageMask
                         VK_ACCESS_TRANSFER_WRITE_BIT,         // VkAccessFlags            srcAccessMask
                         VK_ACCESS_TRANSFER_READ_BIT,          // VkAccessFlags            dstAccessMask
                         VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, // VkImageLayout oldLayout;
                         VK_IMAGE_LAYOUT_GENERAL,              // VkImageLayout newLayout;
                         aspectMask);                          // VkImageAspectFlags aspectMask;

    endCommandBuffer();
    submitCommandBuffer();

    return verifyResultImage("cmdClearDepthStencilImage passed");
}

class ClearAttachmentTestInstance : public ImageClearingTestInstance
{
public:
    enum ClearType
    {
        FULL_CLEAR,
        PARTIAL_CLEAR,
    };

    ClearAttachmentTestInstance(Context &context, const TestParams &testParams, const ClearType clearType = FULL_CLEAR)
        : ImageClearingTestInstance(context, testParams)
        , m_clearType(clearType)
    {
    }

    TestStatus iterate(void)
    {
        const bool isDepthStencil = isDepthStencilFormat(m_params.imageFormat);
        const VkAccessFlags accessMask =
            (isDepthStencil ? VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT : VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT);
        VkImageLayout attachmentLayout =
            (m_params.generalLayout ? VK_IMAGE_LAYOUT_GENERAL :
                                      (isDepthStencil ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL :
                                                        VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL));
        VkImageAspectFlags aspectMask = m_imageAspectFlags;

        if (m_params.separateDepthStencilLayoutMode == SEPARATE_DEPTH_STENCIL_LAYOUT_MODE_DEPTH)
        {
            attachmentLayout = VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL;
            aspectMask       = VK_IMAGE_ASPECT_DEPTH_BIT;
        }
        else if (m_params.separateDepthStencilLayoutMode == SEPARATE_DEPTH_STENCIL_LAYOUT_MODE_STENCIL)
        {
            attachmentLayout = VK_IMAGE_LAYOUT_STENCIL_ATTACHMENT_OPTIMAL;
            aspectMask       = VK_IMAGE_ASPECT_STENCIL_BIT;
        }

        const VkClearAttachment clearAttachment = {
            aspectMask,            // VkImageAspectFlags aspectMask;
            0u,                    // uint32_t colorAttachment;
            m_params.clearValue[0] // VkClearValue clearValue;
        };

        UVec4 clearCoords;
        std::vector<VkClearRect> clearRects;

        if (m_clearType == FULL_CLEAR)
        {
            const VkClearRect rect = {
                {
                    {0, 0},                                                   // VkOffset2D    offset;
                    {m_params.imageExtent.width, m_params.imageExtent.height} // VkExtent2D    extent;
                },                                                            // VkRect2D rect;
                m_params.clearLayerRange.baseArrayLayer,                      // uint32_t baseArrayLayer;
                m_params.clearLayerRange.layerCount,                          // uint32_t layerCount;
            };

            clearRects.push_back(rect);
        }
        else
        {
            const uint32_t clearX      = m_params.imageExtent.width / 8u;
            const uint32_t clearY      = m_params.imageExtent.height / 8u;
            const uint32_t clearWidth  = m_params.imageExtent.width / 2u;
            const uint32_t clearHeight = m_params.imageExtent.height / 2u;

            clearCoords = UVec4(clearX, clearY, clearX + clearWidth, clearY + clearHeight);

            const VkClearRect rects[2] = {{
                                              {
                                                  {0, static_cast<int32_t>(clearY)},        // VkOffset2D    offset;
                                                  {m_params.imageExtent.width, clearHeight} // VkExtent2D    extent;
                                              },                                            // VkRect2D rect;
                                              m_params.clearLayerRange.baseArrayLayer,      // uint32_t baseArrayLayer;
                                              m_params.clearLayerRange.layerCount           // uint32_t layerCount;
                                          },
                                          {
                                              {
                                                  {static_cast<int32_t>(clearX), 0},        // VkOffset2D    offset;
                                                  {clearWidth, m_params.imageExtent.height} // VkExtent2D    extent;
                                              },                                            // VkRect2D rect;
                                              m_params.clearLayerRange.baseArrayLayer,      // uint32_t baseArrayLayer;
                                              m_params.clearLayerRange.layerCount           // uint32_t layerCount;
                                          }};

            clearRects.push_back(rects[0]);
            clearRects.push_back(rects[1]);
        }

        beginCommandBuffer(0);

        pipelineImageBarrier(VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,  // VkPipelineStageFlags        srcStageMask
                             VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, // VkPipelineStageFlags        dstStageMask
                             0,                                  // VkAccessFlags            srcAccessMask
                             accessMask,                         // VkAccessFlags            dstAccessMask
                             VK_IMAGE_LAYOUT_UNDEFINED,          // VkImageLayout oldLayout;
                             attachmentLayout,                   // VkImageLayout newLayout;
                             aspectMask);                        // VkImageAspectFlags aspectMask;

        if (!isDepthStencil && (m_params.imageSampleCount > VK_SAMPLE_COUNT_1_BIT))
            pipelineMultisampleImageBarrier(VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,  // VkPipelineStageFlags srcStageMask
                                            VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, // VkPipelineStageFlags dstStageMask
                                            0,                                  // VkAccessFlags        srcAccessMask
                                            accessMask,                         // VkAccessFlags        dstAccessMask
                                            VK_IMAGE_LAYOUT_UNDEFINED,          // VkImageLayout        oldLayout;
                                            attachmentLayout,                   // VkImageLayout        newLayout;
                                            aspectMask);                        // VkImageAspectFlags   aspectMask;

        beginRenderPass(VK_SUBPASS_CONTENTS_INLINE, m_params.initValue);
        m_vkd.cmdClearAttachments(*m_commandBuffer, 1, &clearAttachment, static_cast<uint32_t>(clearRects.size()),
                                  &clearRects[0]);
        endRenderPass(m_vkd, *m_commandBuffer);

        pipelineImageBarrier(VK_PIPELINE_STAGE_ALL_GRAPHICS_BIT, // VkPipelineStageFlags        srcStageMask
                             VK_PIPELINE_STAGE_TRANSFER_BIT,     // VkPipelineStageFlags        dstStageMask
                             accessMask,                         // VkAccessFlags            srcAccessMask
                             VK_ACCESS_TRANSFER_READ_BIT,        // VkAccessFlags            dstAccessMask
                             attachmentLayout,                   // VkImageLayout oldLayout;
                             VK_IMAGE_LAYOUT_GENERAL,            // VkImageLayout newLayout;
                             aspectMask);                        // VkImageAspectFlags aspectMask;

        endCommandBuffer();
        submitCommandBuffer();

        return verifyResultImage("cmdClearAttachments passed", clearCoords);
    }

private:
    const ClearType m_clearType;
};

class PartialClearAttachmentTestInstance : public ClearAttachmentTestInstance
{
public:
    PartialClearAttachmentTestInstance(Context &context, const TestParams &testParams)
        : ClearAttachmentTestInstance(context, testParams, PARTIAL_CLEAR)
    {
    }
};

template <typename T>
void ImageClearingTestCase<T>::checkSupport(Context &context) const
{
    const vk::InstanceInterface &vki      = context.getInstanceInterface();
    const VkPhysicalDevice physicalDevice = context.getPhysicalDevice();

#ifndef CTS_USES_VULKANSC
    if (m_params.imageFormat == VK_FORMAT_A8_UNORM_KHR || m_params.imageFormat == VK_FORMAT_A1B5G5R5_UNORM_PACK16_KHR)
        context.requireDeviceFunctionality("VK_KHR_maintenance5");
#endif // CTS_USES_VULKANSC

    if (m_params.allocationKind == ALLOCATION_KIND_DEDICATED)
        context.requireDeviceFunctionality("VK_KHR_dedicated_allocation");

    if (m_params.separateDepthStencilLayoutMode != SEPARATE_DEPTH_STENCIL_LAYOUT_MODE_NONE)
        context.requireDeviceFunctionality("VK_KHR_separate_depth_stencil_layouts");

    {
        const VkFormatProperties props =
            vk::getPhysicalDeviceFormatProperties(vki, physicalDevice, m_params.imageFormat);
        const VkFormatFeatureFlags features =
            m_params.imageTiling == VK_IMAGE_TILING_OPTIMAL ? props.optimalTilingFeatures : props.linearTilingFeatures;

        if ((features & (vk::VK_FORMAT_FEATURE_TRANSFER_SRC_BIT | vk::VK_FORMAT_FEATURE_TRANSFER_DST_BIT)) == 0)
            TCU_THROW(NotSupportedError, "Format not supported for transfer");
    }

    const VkImageCreateFlags imageCreateFlags = getImageCreateFlags(m_params);
    const auto isAttachmentFormat             = getIsAttachmentFormat(context, m_params);
    const auto imageUsageFlags                = getImageUsageFlags(m_params.imageFormat, isAttachmentFormat);

    VkImageFormatProperties properties;
    const VkResult result = vki.getPhysicalDeviceImageFormatProperties(physicalDevice, m_params.imageFormat,
                                                                       m_params.imageType, m_params.imageTiling,
                                                                       imageUsageFlags, imageCreateFlags, &properties);

    if (result == VK_ERROR_FORMAT_NOT_SUPPORTED)
        TCU_THROW(NotSupportedError, "Format not supported");

    if (m_params.imageLayerCount > properties.maxArrayLayers)
        TCU_THROW(NotSupportedError, "Device does not support enough image array layers");

    if ((m_params.imageSampleCount & properties.sampleCounts) == 0)
        TCU_THROW(NotSupportedError, "Device does not support sample count under test");

    const bool is3DFormat = properties.maxExtent.depth > 1u;
    if (!is3DFormat && isAttachmentFormat)
        context.requireDeviceFunctionality("VK_KHR_create_renderpass2");

    if constexpr (std::is_base_of_v<ClearAttachmentTestInstance, T>)
    {
        if (!isAttachmentFormat)
            TCU_THROW(NotSupportedError, "Format not renderable");
    }
}

namespace DepthLevelLayer
{

struct Params
{
    const VkFormat format;

    VkImageAspectFlags getAspectFlags() const
    {
        const auto tcuFormat = mapVkFormat(format);
        const auto flags     = getImageAspectFlags(tcuFormat);
        return flags;
    }

    VkClearDepthStencilValue getInitialValues() const
    {
        return makeClearDepthStencilValue(1.0f, 255u);
    }

    VkClearDepthStencilValue getFastClearValues() const
    {
        return makeClearDepthStencilValue(0.0f, 0u);
    }

    using Key   = std::pair<uint32_t, uint32_t>; // Level, layer.
    using Value = std::pair<float, uint32_t>;    // Depth, stencil.
    std::map<Key, Value> getClearValues() const
    {
        // What triggered an issue for some drivers are fast clear paths, which are hit when clearing to values like
        // 0.0 in depth and 0 in stencil. In the test, at the start, we will clear the whole image to 1.0/255. Here,
        // we will decide if we keep that value or if we do a clear to 0.0/0.
        const auto seed = static_cast<uint32_t>(format);
        de::Random rng(seed);
        std::map<Key, Value> clearValues;
        const auto fastClearValues = getFastClearValues();

        for (;;)
        {

            for (uint32_t level = 0u; level < getMipLevelCount(); ++level)
                for (uint32_t layer = 0u; layer < getLayerCount(); ++layer)
                {
                    const bool zeroOut = rng.getBool();
                    if (zeroOut)
                    {
                        const Key key(level, layer);
                        const Value value(fastClearValues.depth, fastClearValues.stencil);
                        clearValues[key] = value;
                    }
                }

            // We need to clear at least something.
            if (!clearValues.empty())
                break;
        }

        return clearValues;
    }

    bool hasDepth() const
    {
        return ((getAspectFlags() & VK_IMAGE_ASPECT_DEPTH_BIT) != 0u);
    }

    bool hasStencil() const
    {
        return ((getAspectFlags() & VK_IMAGE_ASPECT_STENCIL_BIT) != 0u);
    }

    uint32_t getMipLevelCount() const
    {
        return 4u;
    }

    uint32_t getLayerCount() const
    {
        return 2u;
    }

    VkImageCreateInfo getDepthStencilCreateInfo() const
    {
        const auto levels = getMipLevelCount();
        const auto dim    = (1u << (levels + 2u));
        const auto extent = makeExtent3D(dim, dim, 1u);
        const auto layers = getLayerCount();
        const auto usage =
            static_cast<VkImageUsageFlags>(VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
                                           VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT);

        const VkImageCreateInfo createInfo{
            VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
            nullptr,
            0u,
            VK_IMAGE_TYPE_2D,
            format,
            extent,
            levels,
            layers,
            VK_SAMPLE_COUNT_1_BIT,
            VK_IMAGE_TILING_OPTIMAL,
            usage,
            VK_SHARING_MODE_EXCLUSIVE,
            0u,
            nullptr,
            VK_IMAGE_LAYOUT_UNDEFINED,
        };

        return createInfo;
    }

    // For reading the attachment, see frag shader.
    VkFormat getColorFormat(bool stencil) const
    {
        return (stencil ? VK_FORMAT_R8_UINT : VK_FORMAT_R32_SFLOAT);
    }

    VkImageCreateInfo getColorCreateInfo(bool stencil) const
    {
        const auto levels      = getMipLevelCount();
        const auto layers      = getLayerCount();
        const auto extent      = makeExtent3D(levels, layers, 1u);
        const auto colorFormat = getColorFormat(stencil);
        const auto usage       = static_cast<VkImageUsageFlags>(
            VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT);

        const VkImageCreateInfo createInfo{
            VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
            nullptr,
            0u,
            VK_IMAGE_TYPE_2D,
            colorFormat,
            extent,
            1u,
            1u,
            VK_SAMPLE_COUNT_1_BIT,
            VK_IMAGE_TILING_OPTIMAL,
            usage,
            VK_SHARING_MODE_EXCLUSIVE,
            0u,
            nullptr,
            VK_IMAGE_LAYOUT_UNDEFINED,
        };

        return createInfo;
    }
};
using ParamsPtr = std::shared_ptr<const Params>;

void checkSupport(Context &context, ParamsPtr params)
{
    const auto ctx = context.getContextCommonData();
    VkFormatProperties props;
    ctx.vki.getPhysicalDeviceFormatProperties(ctx.physicalDevice, params->format, &props);

    if ((props.optimalTilingFeatures & VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT) == 0u)
        TCU_THROW(NotSupportedError, "Depth/stencil attachment not supported for format");

    if ((props.optimalTilingFeatures & VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT) == 0u)
        TCU_THROW(NotSupportedError, "Sampling not supported for format");
}

void initPrograms(vk::SourceCollections &dst, ParamsPtr params)
{
    std::ostringstream vert;
    vert << "#version 460\n"
            "void main() {\n"
            "    const vec2 uv = vec2((gl_VertexIndex & 1), ((gl_VertexIndex >> 1) & 1));\n"
            "    gl_Position = vec4(uv * 2.0 - 1.0, 0.0, 1.0);\n"
            "}\n";
    dst.glslSources.add("vert") << glu::VertexSource(vert.str());

    const bool hasDepth   = params->hasDepth();
    const bool hasStencil = params->hasStencil();

    uint32_t idx        = 0u;
    uint32_t depthIdx   = std::numeric_limits<uint32_t>::max();
    uint32_t stencilIdx = std::numeric_limits<uint32_t>::max();

    if (hasDepth)
        depthIdx = idx++;

    if (hasStencil)
        stencilIdx = idx++;

    std::ostringstream frag;
    frag << "#version 460\n"
         << (hasDepth ? "layout (location=" + std::to_string(depthIdx) + ") out vec4 outDepth;\n" : "")
         << (hasStencil ? "layout (location=" + std::to_string(stencilIdx) + ") out uvec4 outStencil;\n" : "")
         << (hasDepth ?
                 "layout (set=0, binding=" + std::to_string(depthIdx) + ") uniform sampler2DArray samplerDepth;\n" :
                 "")
         << (hasStencil ? "layout (set=0, binding=" + std::to_string(stencilIdx) +
                              ") uniform usampler2DArray samplerStencil;\n" :
                          "")
         << "void main(void) {\n"
         << "    const int layer = int(gl_FragCoord.y);\n"
         << "    const ivec3 coords = ivec3(0, 0, layer);\n"
         << "    const int lod = int(gl_FragCoord.x);\n"
         << (hasDepth ? "    outDepth = texelFetch(samplerDepth, coords, lod);\n" : "")
         << (hasStencil ? "    outStencil = texelFetch(samplerStencil, coords, lod);\n" : "") << "}\n";
    dst.glslSources.add("frag") << glu::FragmentSource(frag.str());
}

tcu::TestStatus runTest(Context &context, ParamsPtr params)
{
    const auto ctx          = context.getContextCommonData();
    const auto clearValues  = params->getClearValues();
    const auto dsCreateInfo = params->getDepthStencilCreateInfo();
    const auto depthSRR =
        makeImageSubresourceRange(VK_IMAGE_ASPECT_DEPTH_BIT, 0u, dsCreateInfo.mipLevels, 0u, dsCreateInfo.arrayLayers);
    const auto stencilSRR  = makeImageSubresourceRange(VK_IMAGE_ASPECT_STENCIL_BIT, 0u, dsCreateInfo.mipLevels, 0u,
                                                       dsCreateInfo.arrayLayers);
    const bool hasDepth    = params->hasDepth();
    const bool hasStencil  = params->hasStencil();
    const auto tcuDSFormat = mapVkFormat(params->format);
    const auto allAspects  = getImageAspectFlags(tcuDSFormat);
    const auto fullSRR =
        makeImageSubresourceRange(allAspects, 0u, dsCreateInfo.mipLevels, 0u, dsCreateInfo.arrayLayers);
    const auto initialValues = params->getInitialValues();

    ImageWithMemory dsImage(ctx.vkd, ctx.device, ctx.allocator, dsCreateInfo, MemoryRequirement::Any);

    Move<VkImageView> depthView;
    Move<VkImageView> stencilView;

    if (hasDepth)
        depthView = makeImageView(ctx.vkd, ctx.device, *dsImage, VK_IMAGE_VIEW_TYPE_2D_ARRAY, params->format, depthSRR);

    if (hasStencil)
        stencilView =
            makeImageView(ctx.vkd, ctx.device, *dsImage, VK_IMAGE_VIEW_TYPE_2D_ARRAY, params->format, stencilSRR);

    const VkSamplerCreateInfo samplerCreateInfo = initVulkanStructureConst();
    const auto sampler                          = createSampler(ctx.vkd, ctx.device, &samplerCreateInfo);

    std::unique_ptr<ImageWithBuffer> depthCopyBuffer;
    std::unique_ptr<ImageWithBuffer> stencilCopyBuffer;
    VkImageCreateInfo depthCopyCreateInfo   = initVulkanStructure();
    VkImageCreateInfo stencilCopyCreateInfo = initVulkanStructure();

    if (hasDepth)
    {
        depthCopyCreateInfo = params->getColorCreateInfo(false);
        const auto srr = makeImageSubresourceRange(VK_IMAGE_ASPECT_COLOR_BIT, 0u, depthCopyCreateInfo.mipLevels, 0u,
                                                   depthCopyCreateInfo.arrayLayers);
        depthCopyBuffer.reset(new ImageWithBuffer(ctx.vkd, ctx.device, ctx.allocator, depthCopyCreateInfo.extent,
                                                  depthCopyCreateInfo.format, depthCopyCreateInfo.usage,
                                                  depthCopyCreateInfo.imageType, srr, depthCopyCreateInfo.arrayLayers,
                                                  depthCopyCreateInfo.samples, depthCopyCreateInfo.tiling,
                                                  depthCopyCreateInfo.mipLevels, depthCopyCreateInfo.sharingMode));
    }

    if (hasStencil)
    {
        stencilCopyCreateInfo = params->getColorCreateInfo(true);
        const auto srr = makeImageSubresourceRange(VK_IMAGE_ASPECT_COLOR_BIT, 0u, stencilCopyCreateInfo.mipLevels, 0u,
                                                   stencilCopyCreateInfo.arrayLayers);
        stencilCopyBuffer.reset(new ImageWithBuffer(
            ctx.vkd, ctx.device, ctx.allocator, stencilCopyCreateInfo.extent, stencilCopyCreateInfo.format,
            stencilCopyCreateInfo.usage, stencilCopyCreateInfo.imageType, srr, stencilCopyCreateInfo.arrayLayers,
            stencilCopyCreateInfo.samples, stencilCopyCreateInfo.tiling, stencilCopyCreateInfo.mipLevels,
            stencilCopyCreateInfo.sharingMode));
    }

    const auto descStages = static_cast<VkShaderStageFlags>(VK_SHADER_STAGE_FRAGMENT_BIT);
    const auto descType   = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;

    DescriptorPoolBuilder poolBuilder;
    poolBuilder.addType(descType, static_cast<uint32_t>(hasDepth) + static_cast<uint32_t>(hasStencil));
    const auto descPool = poolBuilder.build(ctx.vkd, ctx.device, VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT, 1u);

    DescriptorSetLayoutBuilder setLayoutBuilder;
    if (hasDepth)
        setLayoutBuilder.addSingleBinding(descType, descStages);
    if (hasStencil)
        setLayoutBuilder.addSingleBinding(descType, descStages);
    const auto setLayout      = setLayoutBuilder.build(ctx.vkd, ctx.device);
    const auto pipelineLayout = makePipelineLayout(ctx.vkd, ctx.device, *setLayout);
    const auto descriptorSet  = makeDescriptorSet(ctx.vkd, ctx.device, *descPool, *setLayout);

    const auto binding    = DescriptorSetUpdateBuilder::Location::binding;
    const auto descLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

    DescriptorSetUpdateBuilder updateBuilder;
    uint32_t setBinding = 0u;
    if (hasDepth)
    {
        const auto descInfo = makeDescriptorImageInfo(*sampler, *depthView, descLayout);
        updateBuilder.writeSingle(*descriptorSet, binding(setBinding++), descType, &descInfo);
    }
    if (hasStencil)
    {
        const auto descInfo = makeDescriptorImageInfo(*sampler, *stencilView, descLayout);
        updateBuilder.writeSingle(*descriptorSet, binding(setBinding++), descType, &descInfo);
    }
    updateBuilder.update(ctx.vkd, ctx.device);

    std::vector<VkAttachmentDescription> attDescs;
    attDescs.reserve(2u);

    const auto attLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    const auto bindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;

    if (hasDepth)
        attDescs.push_back(makeAttachmentDescription(0u, depthCopyCreateInfo.format, depthCopyCreateInfo.samples,
                                                     VK_ATTACHMENT_LOAD_OP_CLEAR, VK_ATTACHMENT_STORE_OP_STORE,
                                                     VK_ATTACHMENT_LOAD_OP_DONT_CARE, VK_ATTACHMENT_STORE_OP_DONT_CARE,
                                                     VK_IMAGE_LAYOUT_UNDEFINED, attLayout));

    if (hasStencil)
        attDescs.push_back(makeAttachmentDescription(0u, stencilCopyCreateInfo.format, stencilCopyCreateInfo.samples,
                                                     VK_ATTACHMENT_LOAD_OP_CLEAR, VK_ATTACHMENT_STORE_OP_STORE,
                                                     VK_ATTACHMENT_LOAD_OP_DONT_CARE, VK_ATTACHMENT_STORE_OP_DONT_CARE,
                                                     VK_IMAGE_LAYOUT_UNDEFINED, attLayout));

    std::vector<VkAttachmentReference> attRefs;
    attRefs.reserve(2u);

    if (hasDepth)
        attRefs.push_back(makeAttachmentReference(de::sizeU32(attRefs), attLayout));

    if (hasStencil)
        attRefs.push_back(makeAttachmentReference(de::sizeU32(attRefs), attLayout));

    const VkSubpassDescription subpass{
        0u, bindPoint, 0u, nullptr, de::sizeU32(attRefs), de::dataOrNull(attRefs), nullptr, nullptr, 0u, nullptr,
    };

    const VkRenderPassCreateInfo rpCreateInfo{
        VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO,
        nullptr,
        0u,
        de::sizeU32(attDescs),
        de::dataOrNull(attDescs),
        1u,
        &subpass,
        0u,
        nullptr,
    };
    const auto renderPass = createRenderPass(ctx.vkd, ctx.device, &rpCreateInfo);

    std::vector<VkImageView> fbViews;
    fbViews.reserve(2u);

    if (hasDepth)
        fbViews.push_back(depthCopyBuffer->getImageView());

    if (hasStencil)
        fbViews.push_back(stencilCopyBuffer->getImageView());

    const VkFramebufferCreateInfo fbCreateInfo{
        VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO,
        nullptr,
        0u,
        *renderPass,
        de::sizeU32(fbViews),
        de::dataOrNull(fbViews),
        std::max(depthCopyCreateInfo.extent.width, stencilCopyCreateInfo.extent.width),
        std::max(depthCopyCreateInfo.extent.height, stencilCopyCreateInfo.extent.height),
        std::max(depthCopyCreateInfo.arrayLayers, stencilCopyCreateInfo.arrayLayers),
    };
    const auto framebuffer = createFramebuffer(ctx.vkd, ctx.device, &fbCreateInfo);

    const auto &binaries  = context.getBinaryCollection();
    const auto vertShader = createShaderModule(ctx.vkd, ctx.device, binaries.get("vert"));
    const auto fragShader = createShaderModule(ctx.vkd, ctx.device, binaries.get("frag"));

    const std::vector<VkViewport> viewports(1u, makeViewport(fbCreateInfo.width, fbCreateInfo.height));
    const std::vector<VkRect2D> scissors(1u, makeRect2D(fbCreateInfo.width, fbCreateInfo.height));

    const VkPipelineVertexInputStateCreateInfo vertexInputStateCreateInfo = initVulkanStructureConst();

    VkPipelineColorBlendAttachmentState blendAttachmentState;
    memset(&blendAttachmentState, 0, sizeof(blendAttachmentState));
    blendAttachmentState.colorWriteMask = 0xFu;

    const std::vector<VkPipelineColorBlendAttachmentState> blendAttStates(de::sizeU32(fbViews), blendAttachmentState);

    const VkPipelineColorBlendStateCreateInfo colorBlendInfo{
        VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
        nullptr,
        0u,
        VK_FALSE,
        VK_LOGIC_OP_CLEAR,
        de::sizeU32(blendAttStates),
        de::dataOrNull(blendAttStates),
        {0.0f, 0.0f, 0.0f, 0.0f},
    };

    const auto pipeline = makeGraphicsPipeline(ctx.vkd, ctx.device, *pipelineLayout, *vertShader, VK_NULL_HANDLE,
                                               VK_NULL_HANDLE, VK_NULL_HANDLE, *fragShader, *renderPass, viewports,
                                               scissors, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP, 0u, 0u,
                                               &vertexInputStateCreateInfo, nullptr, nullptr, nullptr, &colorBlendInfo);

    CommandPoolWithBuffer cmd(ctx.vkd, ctx.device, ctx.qfIndex);
    const auto cmdBuffer = *cmd.cmdBuffer;

    beginCommandBuffer(ctx.vkd, cmdBuffer);

    const auto clearLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;

    // Prepare image for clearing.
    {
        const auto srcAccess = 0u;
        const auto srcStage  = VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT;
        const auto dstAccess = VK_ACCESS_TRANSFER_WRITE_BIT;
        const auto dstStage  = VK_PIPELINE_STAGE_TRANSFER_BIT;
        const auto oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        const auto newLayout = clearLayout;

        const auto barrier = makeImageMemoryBarrier(srcAccess, dstAccess, oldLayout, newLayout, dsImage.get(), fullSRR);
        cmdPipelineImageMemoryBarrier(ctx.vkd, cmdBuffer, srcStage, dstStage, &barrier);
    }

    // Initial clear.
    {
        ctx.vkd.cmdClearDepthStencilImage(cmdBuffer, *dsImage, clearLayout, &initialValues, 1u, &fullSRR);

        // Sync with later clears.
        const auto access  = VK_ACCESS_TRANSFER_WRITE_BIT;
        const auto stage   = VK_PIPELINE_STAGE_TRANSFER_BIT;
        const auto barrier = makeImageMemoryBarrier(access, access, clearLayout, clearLayout, dsImage.get(), fullSRR);
        cmdPipelineImageMemoryBarrier(ctx.vkd, cmdBuffer, stage, stage, &barrier);
    }

    // Clear the levels and layers of the DS image.
    for (const auto &kv : clearValues)
    {
        const auto &key   = kv.first;
        const auto &level = key.first;
        const auto &layer = key.second;

        const auto &value   = kv.second;
        const auto &depth   = value.first;
        const auto &stencil = value.second;

        const auto clearValue = makeClearDepthStencilValue(depth, stencil);
        const VkImageSubresourceRange clearRange{
            fullSRR.aspectMask, level, 1u, layer, 1u,
        };
        ctx.vkd.cmdClearDepthStencilImage(cmdBuffer, *dsImage, clearLayout, &clearValue, 1u, &clearRange);
    }

    // Prepare image for reading.
    {
        const auto srcAccess = VK_ACCESS_TRANSFER_WRITE_BIT;
        const auto srcStage  = VK_PIPELINE_STAGE_TRANSFER_BIT;
        const auto dstAccess = VK_ACCESS_SHADER_READ_BIT;
        const auto dstStage  = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
        const auto oldLayout = clearLayout;
        const auto newLayout = descLayout;

        const auto barrier = makeImageMemoryBarrier(srcAccess, dstAccess, oldLayout, newLayout, dsImage.get(), fullSRR);
        cmdPipelineImageMemoryBarrier(ctx.vkd, cmdBuffer, srcStage, dstStage, &barrier);
    }

    // Read values using a pipeline.
    VkClearValue rpClearValue;
    memset(&rpClearValue, 0, sizeof(rpClearValue));

    const std::vector<VkClearValue> rpClearValues(2u, rpClearValue);
    beginRenderPass(ctx.vkd, cmdBuffer, *renderPass, *framebuffer, scissors.front(), de::sizeU32(rpClearValues),
                    de::dataOrNull(rpClearValues));
    ctx.vkd.cmdBindDescriptorSets(cmdBuffer, bindPoint, *pipelineLayout, 0u, 1u, &descriptorSet.get(), 0u, nullptr);
    ctx.vkd.cmdBindPipeline(cmdBuffer, bindPoint, *pipeline);
    ctx.vkd.cmdDraw(cmdBuffer, 4u, 1u, 0u, 0u);
    endRenderPass(ctx.vkd, cmdBuffer);

    // Copy output colors to their buffers.
    {
        const tcu::IVec2 extent(static_cast<int>(fbCreateInfo.width), static_cast<int>(fbCreateInfo.height));

        if (hasDepth)
            copyImageToBuffer(ctx.vkd, cmdBuffer, depthCopyBuffer->getImage(), depthCopyBuffer->getBuffer(), extent,
                              VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, attLayout, fbCreateInfo.layers);

        if (hasStencil)
            copyImageToBuffer(ctx.vkd, cmdBuffer, stencilCopyBuffer->getImage(), stencilCopyBuffer->getBuffer(), extent,
                              VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, attLayout, fbCreateInfo.layers);
    }

    endCommandBuffer(ctx.vkd, cmdBuffer);
    submitCommandsAndWait(ctx.vkd, ctx.device, ctx.queue, cmdBuffer);

    if (hasDepth)
        invalidateAlloc(ctx.vkd, ctx.device, depthCopyBuffer->getBufferAllocation());

    if (hasStencil)
        invalidateAlloc(ctx.vkd, ctx.device, stencilCopyBuffer->getBufferAllocation());

    const auto depthThreshold = 0.00002f; // 1/65535 < 0.00002 < 2/65535
    auto &log                 = context.getTestContext().getLog();
    bool fail                 = false;

    if (hasDepth)
    {
        const auto tcuDepthCopyFormat = mapVkFormat(depthCopyCreateInfo.format);
        const auto extent             = tcu::UVec3(depthCopyCreateInfo.extent.width, depthCopyCreateInfo.extent.height,
                                                   depthCopyCreateInfo.arrayLayers);
        const auto iExtent            = extent.asInt();

        tcu::TextureLevel refLevel(tcuDepthCopyFormat, iExtent);
        tcu::PixelBufferAccess reference = refLevel.getAccess();

        for (int x = 0; x < iExtent.x(); ++x)
            for (int y = 0; y < iExtent.y(); ++y)
            {
                const auto level = static_cast<uint32_t>(x);
                const auto layer = static_cast<uint32_t>(y);
                const auto key   = std::make_pair(level, layer);
                const auto itr   = clearValues.find(key);
                const auto depth = (itr == clearValues.end() ? initialValues.depth : itr->second.first);
                const tcu::Vec4 color(depth, 0.0f, 0.0f, 0.0f);
                reference.setPixel(color, x, y);
            }

        tcu::ConstPixelBufferAccess result(tcuDepthCopyFormat, iExtent,
                                           depthCopyBuffer->getBufferAllocation().getHostPtr());

        const auto threshold = tcu::Vec4(depthThreshold, 0.0f, 0.0f, 0.0f);
        if (!tcu::floatThresholdCompare(log, "Depth", "", reference, result, threshold, tcu::COMPARE_LOG_ON_ERROR))
            fail = true;
    }

    if (hasStencil)
    {
        const auto tcuStencilCopyFormat = mapVkFormat(stencilCopyCreateInfo.format);
        const auto extent  = tcu::UVec3(stencilCopyCreateInfo.extent.width, stencilCopyCreateInfo.extent.height,
                                        stencilCopyCreateInfo.arrayLayers);
        const auto iExtent = extent.asInt();

        tcu::TextureLevel refLevel(tcuStencilCopyFormat, iExtent);
        tcu::PixelBufferAccess reference = refLevel.getAccess();

        for (int x = 0; x < iExtent.x(); ++x)
            for (int y = 0; y < iExtent.y(); ++y)
            {
                const auto level   = static_cast<uint32_t>(x);
                const auto layer   = static_cast<uint32_t>(y);
                const auto key     = std::make_pair(level, layer);
                const auto itr     = clearValues.find(key);
                const auto stencil = (itr == clearValues.end() ? initialValues.stencil : itr->second.second);
                const tcu::UVec4 color(stencil, 0u, 0u, 0u);
                reference.setPixel(color, x, y);
            }

        tcu::ConstPixelBufferAccess result(tcuStencilCopyFormat, iExtent,
                                           stencilCopyBuffer->getBufferAllocation().getHostPtr());

        const tcu::UVec4 threshold(0u);
        if (!tcu::intThresholdCompare(log, "Stencil", "", reference, result, threshold, tcu::COMPARE_LOG_ON_ERROR))
            fail = true;
    }

    if (fail)
        TCU_FAIL("Unexpected results in output color buffers; check log for details --");

    return tcu::TestStatus::pass("Pass");
}

} // namespace DepthLevelLayer

VkClearValue makeClearColorValue(VkFormat format, float r, float g, float b, float a)
{
    const TextureFormat tcuFormat = mapVkFormat(format);
    VkClearValue clearValue;

    if (getTextureChannelClass(tcuFormat.type) == TEXTURECHANNELCLASS_FLOATING_POINT ||
        getTextureChannelClass(tcuFormat.type) == TEXTURECHANNELCLASS_SIGNED_FIXED_POINT ||
        getTextureChannelClass(tcuFormat.type) == TEXTURECHANNELCLASS_UNSIGNED_FIXED_POINT)
    {
        clearValue.color.float32[0] = r;
        clearValue.color.float32[1] = g;
        clearValue.color.float32[2] = b;
        clearValue.color.float32[3] = a;
    }
    else if (getTextureChannelClass(tcuFormat.type) == TEXTURECHANNELCLASS_UNSIGNED_INTEGER)
    {
        UVec4 maxValues = getFormatMaxUintValue(tcuFormat);

        clearValue.color.uint32[0] = (uint32_t)((float)maxValues[0] * r);
        clearValue.color.uint32[1] = (uint32_t)((float)maxValues[1] * g);
        clearValue.color.uint32[2] = (uint32_t)((float)maxValues[2] * b);
        clearValue.color.uint32[3] = (uint32_t)((float)maxValues[3] * a);
    }
    else if (getTextureChannelClass(tcuFormat.type) == TEXTURECHANNELCLASS_SIGNED_INTEGER)
    {
        IVec4 maxValues = getFormatMaxIntValue(tcuFormat);

        clearValue.color.int32[0] = (uint32_t)((float)maxValues[0] * r);
        clearValue.color.int32[1] = (uint32_t)((float)maxValues[1] * g);
        clearValue.color.int32[2] = (uint32_t)((float)maxValues[2] * b);
        clearValue.color.int32[3] = (uint32_t)((float)maxValues[3] * a);
    }
    else
        DE_FATAL("Unknown channel class");

    return clearValue;
}

enum class ClearColor64BitCase
{
    PACK,
    INIT,
};

// The expected value will always use the packed format, for clarity. We will handle it that way when verifying values.
void makeClearColorValue64(uint32_t level, ClearColor64BitCase case64, VkClearValue *clear,
                           VkClearValue *expected = nullptr)
{
    DE_ASSERT(level <= 1u);

    if (case64 == ClearColor64BitCase::PACK)
    {
        // We can pack 2 colors in the 4 elements.
        const uint32_t lsb[2] = {0x7FFFFFFFu - level, 0x7FFFFFF7u - level}; // Low bits for each number.
        const uint32_t msb[2] = {0xFFFFFFFFu, 0xFFFFFFFFu};                 // High bits for each number.

        const uint64_t colors[2] = {
            ((static_cast<uint64_t>(msb[0]) << 32u) | static_cast<uint64_t>(lsb[0])),
            ((static_cast<uint64_t>(msb[1]) << 32u) | static_cast<uint64_t>(lsb[1])),
        };

        std::memcpy(&(clear->color.uint32[0]), &(colors[0]), sizeof(uint64_t));
        std::memcpy(&(clear->color.uint32[2]), &(colors[1]), sizeof(uint64_t));

        if (expected)
        {
            *expected = *clear;
        }
    }
    else if (case64 == ClearColor64BitCase::INIT)
    {
        std::memset(clear, 0, sizeof(*clear));
        if (expected)
            *expected = *clear;
    }
    else
        DE_ASSERT(false);
}

std::string getFormatCaseName(VkFormat format)
{
    return de::toLower(de::toString(getFormatStr(format)).substr(10));
}

const char *getImageTypeCaseName(VkImageType type)
{
    const char *s_names[] = {"1d", "2d", "3d"};
    return de::getSizedArrayElement<VK_CORE_IMAGE_TYPE_LAST>(s_names, type);
}

const char *getImageTilingCaseName(VkImageTiling tiling)
{
    const char *s_names[] = {
        "optimal",
        "linear",
    };
    return de::getSizedArrayElement<VK_CORE_IMAGE_TILING_LAST>(s_names, tiling);
}

std::string getSampleCountName(VkSampleCountFlagBits count)
{
    return "sample_count_" + std::to_string(static_cast<int>(count));
}

TestCaseGroup *createImageClearingTestsCommon(TestContext &testCtx, tcu::TestCaseGroup *imageClearingTests,
                                              AllocationKind allocationKind)
{
    de::MovePtr<TestCaseGroup> colorImageClearTests(new TestCaseGroup(testCtx, "clear_color_image"));
    de::MovePtr<TestCaseGroup> depthStencilImageClearTests(new TestCaseGroup(testCtx, "clear_depth_stencil_image"));
    de::MovePtr<TestCaseGroup> colorAttachmentClearTests(new TestCaseGroup(testCtx, "clear_color_attachment"));
    de::MovePtr<TestCaseGroup> depthStencilAttachmentClearTests(
        new TestCaseGroup(testCtx, "clear_depth_stencil_attachment"));
    de::MovePtr<TestCaseGroup> partialColorAttachmentClearTests(
        new TestCaseGroup(testCtx, "partial_clear_color_attachment"));
    de::MovePtr<TestCaseGroup> partialDepthStencilAttachmentClearTests(
        new TestCaseGroup(testCtx, "partial_clear_depth_stencil_attachment"));

    // Some formats are commented out due to the tcu::TextureFormat does not support them yet.
    const VkFormat colorImageFormatsToTest[] = {
        VK_FORMAT_R4G4_UNORM_PACK8,
        VK_FORMAT_R4G4B4A4_UNORM_PACK16,
        VK_FORMAT_B4G4R4A4_UNORM_PACK16,
        VK_FORMAT_R5G6B5_UNORM_PACK16,
        VK_FORMAT_B5G6R5_UNORM_PACK16,
        VK_FORMAT_R5G5B5A1_UNORM_PACK16,
        VK_FORMAT_B5G5R5A1_UNORM_PACK16,
        VK_FORMAT_A1R5G5B5_UNORM_PACK16,
#ifndef CTS_USES_VULKANSC
        VK_FORMAT_A1B5G5R5_UNORM_PACK16_KHR,
#endif // CTS_USES_VULKANSC
        VK_FORMAT_R8_UNORM,
        VK_FORMAT_R8_SNORM,
        VK_FORMAT_R8_USCALED,
        VK_FORMAT_R8_SSCALED,
        VK_FORMAT_R8_UINT,
        VK_FORMAT_R8_SINT,
        VK_FORMAT_R8_SRGB,
#ifndef CTS_USES_VULKANSC
        VK_FORMAT_A8_UNORM_KHR,
#endif // CTS_USES_VULKANSC
        VK_FORMAT_R8G8_UNORM,
        VK_FORMAT_R8G8_SNORM,
        VK_FORMAT_R8G8_USCALED,
        VK_FORMAT_R8G8_SSCALED,
        VK_FORMAT_R8G8_UINT,
        VK_FORMAT_R8G8_SINT,
        VK_FORMAT_R8G8_SRGB,
        VK_FORMAT_R8G8B8_UNORM,
        VK_FORMAT_R8G8B8_SNORM,
        VK_FORMAT_R8G8B8_USCALED,
        VK_FORMAT_R8G8B8_SSCALED,
        VK_FORMAT_R8G8B8_UINT,
        VK_FORMAT_R8G8B8_SINT,
        VK_FORMAT_R8G8B8_SRGB,
        VK_FORMAT_B8G8R8_UNORM,
        VK_FORMAT_B8G8R8_SNORM,
        VK_FORMAT_B8G8R8_USCALED,
        VK_FORMAT_B8G8R8_SSCALED,
        VK_FORMAT_B8G8R8_UINT,
        VK_FORMAT_B8G8R8_SINT,
        VK_FORMAT_B8G8R8_SRGB,
        VK_FORMAT_R8G8B8A8_UNORM,
        VK_FORMAT_R8G8B8A8_SNORM,
        VK_FORMAT_R8G8B8A8_USCALED,
        VK_FORMAT_R8G8B8A8_SSCALED,
        VK_FORMAT_R8G8B8A8_UINT,
        VK_FORMAT_R8G8B8A8_SINT,
        VK_FORMAT_R8G8B8A8_SRGB,
        VK_FORMAT_B8G8R8A8_UNORM,
        VK_FORMAT_B8G8R8A8_SNORM,
        VK_FORMAT_B8G8R8A8_USCALED,
        VK_FORMAT_B8G8R8A8_SSCALED,
        VK_FORMAT_B8G8R8A8_UINT,
        VK_FORMAT_B8G8R8A8_SINT,
        VK_FORMAT_B8G8R8A8_SRGB,
        VK_FORMAT_A8B8G8R8_UNORM_PACK32,
        VK_FORMAT_A8B8G8R8_SNORM_PACK32,
        VK_FORMAT_A8B8G8R8_USCALED_PACK32,
        VK_FORMAT_A8B8G8R8_SSCALED_PACK32,
        VK_FORMAT_A8B8G8R8_UINT_PACK32,
        VK_FORMAT_A8B8G8R8_SINT_PACK32,
        VK_FORMAT_A8B8G8R8_SRGB_PACK32,
        VK_FORMAT_A2R10G10B10_UNORM_PACK32,
        VK_FORMAT_A2R10G10B10_SNORM_PACK32,
        VK_FORMAT_A2R10G10B10_USCALED_PACK32,
        VK_FORMAT_A2R10G10B10_SSCALED_PACK32,
        VK_FORMAT_A2R10G10B10_UINT_PACK32,
        VK_FORMAT_A2R10G10B10_SINT_PACK32,
        VK_FORMAT_A2B10G10R10_UNORM_PACK32,
        VK_FORMAT_A2B10G10R10_SNORM_PACK32,
        VK_FORMAT_A2B10G10R10_USCALED_PACK32,
        VK_FORMAT_A2B10G10R10_SSCALED_PACK32,
        VK_FORMAT_A2B10G10R10_UINT_PACK32,
        VK_FORMAT_A2B10G10R10_SINT_PACK32,
        VK_FORMAT_R16_UNORM,
        VK_FORMAT_R16_SNORM,
        VK_FORMAT_R16_USCALED,
        VK_FORMAT_R16_SSCALED,
        VK_FORMAT_R16_UINT,
        VK_FORMAT_R16_SINT,
        VK_FORMAT_R16_SFLOAT,
        VK_FORMAT_R16G16_UNORM,
        VK_FORMAT_R16G16_SNORM,
        VK_FORMAT_R16G16_USCALED,
        VK_FORMAT_R16G16_SSCALED,
        VK_FORMAT_R16G16_UINT,
        VK_FORMAT_R16G16_SINT,
        VK_FORMAT_R16G16_SFLOAT,
        VK_FORMAT_R16G16B16_UNORM,
        VK_FORMAT_R16G16B16_SNORM,
        VK_FORMAT_R16G16B16_USCALED,
        VK_FORMAT_R16G16B16_SSCALED,
        VK_FORMAT_R16G16B16_UINT,
        VK_FORMAT_R16G16B16_SINT,
        VK_FORMAT_R16G16B16_SFLOAT,
        VK_FORMAT_R16G16B16A16_UNORM,
        VK_FORMAT_R16G16B16A16_SNORM,
        VK_FORMAT_R16G16B16A16_USCALED,
        VK_FORMAT_R16G16B16A16_SSCALED,
        VK_FORMAT_R16G16B16A16_UINT,
        VK_FORMAT_R16G16B16A16_SINT,
        VK_FORMAT_R16G16B16A16_SFLOAT,
        VK_FORMAT_R32_UINT,
        VK_FORMAT_R32_SINT,
        VK_FORMAT_R32_SFLOAT,
        VK_FORMAT_R32G32_UINT,
        VK_FORMAT_R32G32_SINT,
        VK_FORMAT_R32G32_SFLOAT,
        VK_FORMAT_R32G32B32_UINT,
        VK_FORMAT_R32G32B32_SINT,
        VK_FORMAT_R32G32B32_SFLOAT,
        VK_FORMAT_R32G32B32A32_UINT,
        VK_FORMAT_R32G32B32A32_SINT,
        VK_FORMAT_R32G32B32A32_SFLOAT,
        VK_FORMAT_R64_UINT,
        VK_FORMAT_R64_SINT,
        //        VK_FORMAT_R64_SFLOAT,
        VK_FORMAT_R64G64_UINT,
        VK_FORMAT_R64G64_SINT,
        //        VK_FORMAT_R64G64_SFLOAT,
        //        VK_FORMAT_R64G64B64_UINT,
        //        VK_FORMAT_R64G64B64_SINT,
        //        VK_FORMAT_R64G64B64_SFLOAT,
        //        VK_FORMAT_R64G64B64A64_UINT,
        //        VK_FORMAT_R64G64B64A64_SINT,
        //        VK_FORMAT_R64G64B64A64_SFLOAT,
        VK_FORMAT_B10G11R11_UFLOAT_PACK32,
        VK_FORMAT_E5B9G9R9_UFLOAT_PACK32,
        //        VK_FORMAT_BC1_RGB_UNORM_BLOCK,
        //        VK_FORMAT_BC1_RGB_SRGB_BLOCK,
        //        VK_FORMAT_BC1_RGBA_UNORM_BLOCK,
        //        VK_FORMAT_BC1_RGBA_SRGB_BLOCK,
        //        VK_FORMAT_BC2_UNORM_BLOCK,
        //        VK_FORMAT_BC2_SRGB_BLOCK,
        //        VK_FORMAT_BC3_UNORM_BLOCK,
        //        VK_FORMAT_BC3_SRGB_BLOCK,
        //        VK_FORMAT_BC4_UNORM_BLOCK,
        //        VK_FORMAT_BC4_SNORM_BLOCK,
        //        VK_FORMAT_BC5_UNORM_BLOCK,
        //        VK_FORMAT_BC5_SNORM_BLOCK,
        //        VK_FORMAT_BC6H_UFLOAT_BLOCK,
        //        VK_FORMAT_BC6H_SFLOAT_BLOCK,
        //        VK_FORMAT_BC7_UNORM_BLOCK,
        //        VK_FORMAT_BC7_SRGB_BLOCK,
        //        VK_FORMAT_ETC2_R8G8B8_UNORM_BLOCK,
        //        VK_FORMAT_ETC2_R8G8B8_SRGB_BLOCK,
        //        VK_FORMAT_ETC2_R8G8B8A1_UNORM_BLOCK,
        //        VK_FORMAT_ETC2_R8G8B8A1_SRGB_BLOCK,
        //        VK_FORMAT_ETC2_R8G8B8A8_UNORM_BLOCK,
        //        VK_FORMAT_ETC2_R8G8B8A8_SRGB_BLOCK,
        //        VK_FORMAT_EAC_R11_UNORM_BLOCK,
        //        VK_FORMAT_EAC_R11_SNORM_BLOCK,
        //        VK_FORMAT_EAC_R11G11_UNORM_BLOCK,
        //        VK_FORMAT_EAC_R11G11_SNORM_BLOCK,
        //        VK_FORMAT_ASTC_4x4_UNORM_BLOCK,
        //        VK_FORMAT_ASTC_4x4_SRGB_BLOCK,
        //        VK_FORMAT_ASTC_5x4_UNORM_BLOCK,
        //        VK_FORMAT_ASTC_5x4_SRGB_BLOCK,
        //        VK_FORMAT_ASTC_5x5_UNORM_BLOCK,
        //        VK_FORMAT_ASTC_5x5_SRGB_BLOCK,
        //        VK_FORMAT_ASTC_6x5_UNORM_BLOCK,
        //        VK_FORMAT_ASTC_6x5_SRGB_BLOCK,
        //        VK_FORMAT_ASTC_6x6_UNORM_BLOCK,
        //        VK_FORMAT_ASTC_6x6_SRGB_BLOCK,
        //        VK_FORMAT_ASTC_8x5_UNORM_BLOCK,
        //        VK_FORMAT_ASTC_8x5_SRGB_BLOCK,
        //        VK_FORMAT_ASTC_8x6_UNORM_BLOCK,
        //        VK_FORMAT_ASTC_8x6_SRGB_BLOCK,
        //        VK_FORMAT_ASTC_8x8_UNORM_BLOCK,
        //        VK_FORMAT_ASTC_8x8_SRGB_BLOCK,
        //        VK_FORMAT_ASTC_10x5_UNORM_BLOCK,
        //        VK_FORMAT_ASTC_10x5_SRGB_BLOCK,
        //        VK_FORMAT_ASTC_10x6_UNORM_BLOCK,
        //        VK_FORMAT_ASTC_10x6_SRGB_BLOCK,
        //        VK_FORMAT_ASTC_10x8_UNORM_BLOCK,
        //        VK_FORMAT_ASTC_10x8_SRGB_BLOCK,
        //        VK_FORMAT_ASTC_10x10_UNORM_BLOCK,
        //        VK_FORMAT_ASTC_10x10_SRGB_BLOCK,
        //        VK_FORMAT_ASTC_12x10_UNORM_BLOCK,
        //        VK_FORMAT_ASTC_12x10_SRGB_BLOCK,
        //        VK_FORMAT_ASTC_12x12_UNORM_BLOCK,
        //        VK_FORMAT_ASTC_12x12_SRGB_BLOCK,

        VK_FORMAT_A4R4G4B4_UNORM_PACK16_EXT,
        VK_FORMAT_A4B4G4R4_UNORM_PACK16_EXT,
    };
    const size_t numOfColorImageFormatsToTest = DE_LENGTH_OF_ARRAY(colorImageFormatsToTest);

    const VkFormat depthStencilImageFormatsToTest[] = {
        VK_FORMAT_D16_UNORM,         VK_FORMAT_X8_D24_UNORM_PACK32, VK_FORMAT_D32_SFLOAT,        VK_FORMAT_S8_UINT,
        VK_FORMAT_D16_UNORM_S8_UINT, VK_FORMAT_D24_UNORM_S8_UINT,   VK_FORMAT_D32_SFLOAT_S8_UINT};
    const size_t numOfDepthStencilImageFormatsToTest = DE_LENGTH_OF_ARRAY(depthStencilImageFormatsToTest);

    struct ClearTestColorParams
    {
        bool matchTextureChannelClass;
        TextureChannelClass textureChannelClass;
        const char *testNameSuffix;
        float clearColors[2][4];
        bool useSeparateExpectedColors;
        float expectedColors[2][4];
    };
    const ClearTestColorParams clearColorsToTest[] = {{
                                                          false,                    // matchTextureChannelClass
                                                          TEXTURECHANNELCLASS_LAST, // textureChannelClass
                                                          "",                       // testNameSuffix
                                                          {
                                                              {0.1f, 0.5f, 0.3f, 0.9f}, // clearColors[0]
                                                              {0.3f, 0.6f, 0.2f, 0.7f}, // clearColors[1]
                                                          },
                                                          false, // useSeparateExpectedColors
                                                          {}     // expectedColors
                                                      },
                                                      {true, // matchTextureChannelClass
                                                       TEXTURECHANNELCLASS_UNSIGNED_FIXED_POINT, // textureChannelClass
                                                       "_clamp_input",                           // testNameSuffix
                                                       {
                                                           {-0.1f, -1e6f, -0.3f, -1.5f}, // clearColors[0]
                                                           {-1.5f, -0.6f, -1e6f, -0.7f}, // clearColors[1]
                                                       },
                                                       true, // useSeparateExpectedColors
                                                       {
                                                           {0.0f, 0.0f, 0.0f, 0.0f}, // expectedColors[0]
                                                           {0.0f, 0.0f, 0.0f, 0.0f}, // expectedColors[1]
                                                       }}};
    const size_t numOfClearColorsToTest            = DE_LENGTH_OF_ARRAY(clearColorsToTest);

    std::vector<VkSampleCountFlagBits> sampleCountsToTest = {VK_SAMPLE_COUNT_2_BIT,  VK_SAMPLE_COUNT_4_BIT,
                                                             VK_SAMPLE_COUNT_8_BIT,  VK_SAMPLE_COUNT_16_BIT,
                                                             VK_SAMPLE_COUNT_32_BIT, VK_SAMPLE_COUNT_64_BIT};

    struct ImageLayerParams
    {
        uint32_t imageLayerCount;
        LayerRange imageViewRange;
        LayerRange clearLayerRange;
        bool twoStep;
        const char *testName;
        bool isCube;
    };
    const ImageLayerParams imageLayerParamsToTest[] = {{
                                                           1u,             // imageLayerCount
                                                           {0u, 1u},       // imageViewRange
                                                           {0u, 1u},       // clearLayerRange
                                                           false,          // twoStep
                                                           "single_layer", // testName
                                                           false           // isCube
                                                       },
                                                       {
                                                           16u,               // imageLayerCount
                                                           {3u, 12u},         // imageViewRange
                                                           {2u, 5u},          // clearLayerRange
                                                           false,             // twoStep
                                                           "multiple_layers", // testName
                                                           false              // isCube
                                                       },
                                                       {
                                                           15u,           // imageLayerCount
                                                           {3u, 6u},      // imageViewRange
                                                           {2u, 1u},      // clearLayerRange
                                                           false,         // twoStep
                                                           "cube_layers", // testName
                                                           true           // isCube
                                                       },
                                                       {
                                                           16u,                             // imageLayerCount
                                                           {3u, 12u},                       // imageViewRange
                                                           {8u, VK_REMAINING_ARRAY_LAYERS}, // clearLayerRange
                                                           false,                           // twoStep
                                                           "remaining_array_layers",        // testName
                                                           false                            // isCube
                                                       },
                                                       {
                                                           16u,                              // imageLayerCount
                                                           {3u, 12u},                        // imageViewRange
                                                           {8u, VK_REMAINING_ARRAY_LAYERS},  // clearLayerRange
                                                           true,                             // twoStep
                                                           "remaining_array_layers_twostep", // testName
                                                           false                             // isCube
                                                       }};

    // Include test cases with VK_REMAINING_ARRAY_LAYERS when using vkCmdClearColorImage
    const size_t numOfImageLayerParamsToTest = DE_LENGTH_OF_ARRAY(imageLayerParamsToTest);

    // Exclude test cases with VK_REMAINING_ARRAY_LAYERS when using vkCmdClearAttachments
    const size_t numOfAttachmentLayerParamsToTest = numOfImageLayerParamsToTest - 2;

    const VkExtent3D imageDimensions[] = {{256, 1, 1},   {256, 256, 1},  {256, 256, 16}, {200, 1, 1},
                                          {200, 180, 1}, {200, 180, 16}, {71, 1, 1},     {1, 33, 1},
                                          {55, 21, 11},  {64, 11, 1},    {33, 128, 1},   {32, 29, 3}};

    // Clear color image
    {
        const VkImageType imageTypesToTest[] = {VK_IMAGE_TYPE_1D, VK_IMAGE_TYPE_2D, VK_IMAGE_TYPE_3D};
        const size_t numOfImageTypesToTest   = DE_LENGTH_OF_ARRAY(imageTypesToTest);

        const VkImageTiling imageTilingsToTest[] = {
            VK_IMAGE_TILING_OPTIMAL,
            VK_IMAGE_TILING_LINEAR,
        };
        const size_t numOfImageTilingsToTest = DE_LENGTH_OF_ARRAY(imageTilingsToTest);

        for (size_t imageTypeIndex = 0; imageTypeIndex < numOfImageTypesToTest; ++imageTypeIndex)
        {
            de::MovePtr<TestCaseGroup> imageTypeGroup(
                new TestCaseGroup(testCtx, getImageTypeCaseName(imageTypesToTest[imageTypeIndex])));

            for (size_t imageTilingIndex = 0; imageTilingIndex < numOfImageTilingsToTest; ++imageTilingIndex)
            {
                de::MovePtr<TestCaseGroup> imageTilingGroup(
                    new TestCaseGroup(testCtx, getImageTilingCaseName(imageTilingsToTest[imageTilingIndex])));

                for (size_t imageLayerParamsIndex = 0; imageLayerParamsIndex < numOfImageLayerParamsToTest;
                     ++imageLayerParamsIndex)
                {
                    // 3D ARRAY images are not supported
                    if (imageLayerParamsToTest[imageLayerParamsIndex].imageLayerCount > 1u &&
                        imageTypesToTest[imageTypeIndex] == VK_IMAGE_TYPE_3D)
                        continue;

                    // CUBE images are not tested in clear image tests (they are tested in clear attachment tests)
                    if (imageLayerParamsToTest[imageLayerParamsIndex].isCube)
                        continue;

                    de::MovePtr<TestCaseGroup> imageLayersGroup(
                        new TestCaseGroup(testCtx, imageLayerParamsToTest[imageLayerParamsIndex].testName));

                    for (size_t imageDimensionsIndex = 0; imageDimensionsIndex < DE_LENGTH_OF_ARRAY(imageDimensions);
                         ++imageDimensionsIndex)
                    {
                        const VkExtent3D dimensions = imageDimensions[imageDimensionsIndex];
                        const std::string dimensionsString =
                            extentToString(dimensions, imageTypesToTest[imageTypeIndex]);

                        if (imageTypesToTest[imageTypeIndex] == VK_IMAGE_TYPE_1D && dimensions.height > 1)
                            continue;
                        if (imageTypesToTest[imageTypeIndex] == VK_IMAGE_TYPE_2D &&
                            (dimensions.depth > 1 || dimensions.height == 1))
                            continue;
                        if (imageTypesToTest[imageTypeIndex] == VK_IMAGE_TYPE_3D && dimensions.depth == 1)
                            continue;

                        for (size_t imageFormatIndex = 0; imageFormatIndex < numOfColorImageFormatsToTest;
                             ++imageFormatIndex)
                        {
                            const VkFormat format                  = colorImageFormatsToTest[imageFormatIndex];
                            const TextureFormat tcuFormat          = mapVkFormat(format);
                            const TextureChannelClass channelClass = getTextureChannelClass(tcuFormat.type);
                            const bool is64Bit                     = is64Format(tcuFormat);

                            if (!is64Bit)
                            {
                                for (size_t clearColorIndex = 0; clearColorIndex < numOfClearColorsToTest;
                                     ++clearColorIndex)
                                {
                                    const ClearTestColorParams &colorParams = clearColorsToTest[clearColorIndex];

                                    if (colorParams.matchTextureChannelClass &&
                                        channelClass != colorParams.textureChannelClass)
                                        continue;

                                    VkClearValue clearColors[2] = {
                                        makeClearColorValue(
                                            format, colorParams.clearColors[0][0], colorParams.clearColors[0][1],
                                            colorParams.clearColors[0][2], colorParams.clearColors[0][3]),
                                        makeClearColorValue(
                                            format, colorParams.clearColors[1][0], colorParams.clearColors[1][1],
                                            colorParams.clearColors[1][2], colorParams.clearColors[1][3]),
                                    };
                                    VkClearValue expectedColors[2];
                                    if (clearColorsToTest[clearColorIndex].useSeparateExpectedColors)
                                    {
                                        expectedColors[0] = makeClearColorValue(
                                            format, colorParams.expectedColors[0][0], colorParams.expectedColors[0][1],
                                            colorParams.expectedColors[0][2], colorParams.expectedColors[0][3]);
                                        expectedColors[1] = makeClearColorValue(
                                            format, colorParams.expectedColors[1][0], colorParams.expectedColors[1][1],
                                            colorParams.expectedColors[1][2], colorParams.expectedColors[1][3]);
                                    }
                                    else
                                    {
                                        expectedColors[0] = clearColors[0];
                                        expectedColors[1] = clearColors[1];
                                    }

                                    std::string testCaseName =
                                        getFormatCaseName(format) + dimensionsString + colorParams.testNameSuffix;

                                    const auto imageType   = imageTypesToTest[imageTypeIndex];
                                    const auto imageTiling = imageTilingsToTest[imageTilingIndex];

                                    TestParams testParams = {
                                        false,       // bool useSingleMipLevel;
                                        imageType,   // VkImageType imageType;
                                        format,      // VkFormat imageFormat;
                                        imageTiling, // VkImageTiling imageTiling;
                                        dimensions,  // VkExtent3D imageExtent;
                                        imageLayerParamsToTest[imageLayerParamsIndex]
                                            .imageLayerCount, // uint32_t imageLayerCount;
                                        {0u, imageLayerParamsToTest[imageLayerParamsIndex]
                                                 .imageLayerCount}, // LayerRange imageViewLayerRange;
                                        makeClearColorValue(format, 0.0f, 0.0f, 0.0f, 0.0f), // VkClearValue initValue;
                                        {
                                            clearColors[0], // VkClearValue clearValue[0];
                                            clearColors[1], // VkClearValue clearValue[1];
                                        },
                                        clearColorsToTest[clearColorIndex]
                                            .useSeparateExpectedColors, // bool useSeparateExpectedClearValue;
                                        {
                                            expectedColors[0], // VkClearValue expectedClearValue[0];
                                            expectedColors[1], // VkClearValue expectedClearValue[1];
                                        },
                                        imageLayerParamsToTest[imageLayerParamsIndex]
                                            .clearLayerRange, // LayerRange clearLayerRange;
                                        allocationKind,       // AllocationKind allocationKind;
                                        false,                // bool isCube;
                                        SEPARATE_DEPTH_STENCIL_LAYOUT_MODE_NONE, // SeparateDepthStencilLayoutMode separateDepthStencilLayoutMode;
                                        false,                 // bool isColorMultipleSubresourceRangeTest;
                                        VK_SAMPLE_COUNT_1_BIT, // VkSampleCountFlagBits            imageSampleCount
                                        false                  // create2DArrayCompatible
                                    };

                                    if (!imageLayerParamsToTest[imageLayerParamsIndex].twoStep)
                                    {
                                        // Randomly set VK_IMAGE_CREATE_2D_ARRAY_COMPATIBLE_BIT for some of the tests
                                        if (imageTypesToTest[imageTypeIndex] == VK_IMAGE_TYPE_3D &&
                                            ((imageTypeIndex + imageTilingIndex + imageLayerParamsIndex +
                                              imageDimensionsIndex + imageFormatIndex + clearColorIndex) %
                                                 7 >
                                             3))
                                        {
                                            testParams.create2DArrayCompatible = true;
                                        }

                                        // Some cases will use the general layout.
                                        if (imageTypesToTest[imageTypeIndex] == VK_IMAGE_TYPE_2D &&
                                            ((imageTypeIndex + imageTilingIndex + imageLayerParamsIndex +
                                              imageDimensionsIndex + imageFormatIndex + clearColorIndex) %
                                                 5 >
                                             2))
                                        {
                                            testParams.generalLayout = true;
                                        }

                                        // Clear Color Image
                                        imageLayersGroup->addChild(
                                            new ImageClearingTestCase<ClearColorImageTestInstance>(
                                                testCtx, testCaseName, testParams));

                                        // Removing linear images as the miplevels may be 1
                                        if (imageTiling == VK_IMAGE_TILING_OPTIMAL)
                                        {
                                            TestParams otherParams                          = testParams;
                                            otherParams.isColorMultipleSubresourceRangeTest = true;
                                            const auto otherCaseName = testCaseName + "_multiple_subresourcerange";

                                            // Clear Color Image with two ranges
                                            imageLayersGroup->addChild(
                                                new ImageClearingTestCase<
                                                    ClearColorImageMultipleSubresourceRangeTestInstance>(
                                                    testCtx, otherCaseName, otherParams));
                                        }

                                        if (imageType == VK_IMAGE_TYPE_2D && imageTiling == VK_IMAGE_TILING_OPTIMAL &&
                                            dimensions.width == 256u)
                                        {
                                            const auto sampleCount = VK_SAMPLE_COUNT_4_BIT;
                                            TestParams otherParams = testParams;
                                            //for (const auto &sampleCount : sampleCountsToTest)
                                            {
                                                const std::string msaaTestCaseName =
                                                    testCaseName + "_" + getSampleCountName(sampleCount);
                                                otherParams.imageSampleCount  = sampleCount;
                                                otherParams.useSingleMipLevel = true; // MS images can only have 1 mip.

                                                // Decrease the number of layers to make these tests faster.
                                                const auto maxLayers     = 8u;
                                                const auto capLayerValue = [](uint32_t &value, uint32_t max)
                                                {
                                                    if (value != VK_REMAINING_ARRAY_LAYERS)
                                                        value = std::min(value, max);
                                                };

                                                capLayerValue(otherParams.imageLayerCount, maxLayers);
                                                capLayerValue(otherParams.imageViewLayerRange.baseArrayLayer,
                                                              maxLayers - 1u);
                                                capLayerValue(otherParams.imageViewLayerRange.layerCount, maxLayers);
                                                capLayerValue(otherParams.clearLayerRange.baseArrayLayer,
                                                              maxLayers - 1u);
                                                capLayerValue(otherParams.clearLayerRange.layerCount, maxLayers);

                                                imageLayersGroup->addChild(
                                                    new ImageClearingTestCase<ClearColorImageTestInstance>(
                                                        testCtx, msaaTestCaseName, otherParams));
                                            }
                                        }
                                    }
                                    else
                                    {
                                        // Clear Color Image
                                        imageLayersGroup->addChild(
                                            new ImageClearingTestCase<TwoStepClearColorImageTestInstance>(
                                                testCtx, testCaseName, testParams));
                                    }
                                }
                            }
                            else
                            {
                                {
                                    // The expected values will be packed, so we cannot verify more than 2 channels.
                                    const auto numUsedChannels = tcu::getNumUsedChannels(tcuFormat.order);
                                    DE_UNREF(numUsedChannels); // For release builds.
                                    DE_ASSERT(numUsedChannels <= 2);
                                }

                                {
                                    VkClearValue initValue;
                                    std::memset(&initValue, 0, sizeof(initValue));
                                    makeClearColorValue64(0u, ClearColor64BitCase::INIT, &initValue);

                                    VkClearValue clearColors[2];
                                    VkClearValue expectedColors[2];

                                    std::memset(clearColors, 0, sizeof(clearColors));
                                    std::memset(expectedColors, 0, sizeof(expectedColors));

                                    for (size_t i = 0; i < de::arrayLength(clearColors); ++i)
                                        makeClearColorValue64(static_cast<uint32_t>(i), ClearColor64BitCase::PACK,
                                                              clearColors + i, expectedColors + i);

                                    std::string testCaseName = getFormatCaseName(format) + dimensionsString;
                                    TestParams testParams    = {
                                        false,                                // bool useSingleMipLevel;
                                        imageTypesToTest[imageTypeIndex],     // VkImageType imageType;
                                        format,                               // VkFormat imageFormat;
                                        imageTilingsToTest[imageTilingIndex], // VkImageTiling imageTiling;
                                        dimensions,                           // VkExtent3D imageExtent;
                                        imageLayerParamsToTest[imageLayerParamsIndex]
                                            .imageLayerCount, // uint32_t imageLayerCount;
                                        {0u, imageLayerParamsToTest[imageLayerParamsIndex]
                                                    .imageLayerCount}, // LayerRange imageViewLayerRange;
                                        initValue,                  // VkClearValue initValue;
                                        {
                                            clearColors[0], // VkClearValue clearValue[0];
                                            clearColors[1], // VkClearValue clearValue[1];
                                        },
                                        true, // bool useSeparateExpectedClearValue;
                                        {
                                            expectedColors[0], // VkClearValue expectedClearValue[0];
                                            expectedColors[1], // VkClearValue expectedClearValue[1];
                                        },
                                        imageLayerParamsToTest[imageLayerParamsIndex]
                                            .clearLayerRange, // LayerRange clearLayerRange;
                                        allocationKind,       // AllocationKind allocationKind;
                                        false,                // bool isCube;
                                        SEPARATE_DEPTH_STENCIL_LAYOUT_MODE_NONE, // SeparateDepthStencilLayoutMode separateDepthStencilLayoutMode;
                                        false,                 // bool isColorMultipleSubresourceRangeTest;
                                        VK_SAMPLE_COUNT_1_BIT, // VkSampleCountFlagBits            imageSampleCount
                                        false                  // create2DArrayCompatible
                                    };

                                    if (!imageLayerParamsToTest[imageLayerParamsIndex].twoStep)
                                    {
                                        // Clear Color Image
                                        imageLayersGroup->addChild(
                                            new ImageClearingTestCase<ClearColorImageTestInstance>(
                                                testCtx, testCaseName, testParams));

                                        // Removing linear images as the miplevels may be 1
                                        if (imageTilingsToTest[imageTilingIndex] == VK_IMAGE_TILING_OPTIMAL)
                                        {
                                            testParams.isColorMultipleSubresourceRangeTest = true;
                                            testCaseName += "_multiple_subresourcerange";
                                            // Clear Color Image with two ranges
                                            imageLayersGroup->addChild(
                                                new ImageClearingTestCase<
                                                    ClearColorImageMultipleSubresourceRangeTestInstance>(
                                                    testCtx, testCaseName, testParams));
                                        }
                                    }
                                    else
                                    {
                                        // Clear Color Image
                                        imageLayersGroup->addChild(
                                            new ImageClearingTestCase<TwoStepClearColorImageTestInstance>(
                                                testCtx, testCaseName, testParams));
                                    }
                                }
                            }
                        }
                    }
                    imageTilingGroup->addChild(imageLayersGroup.release());
                }
                imageTypeGroup->addChild(imageTilingGroup.release());
            }
            colorImageClearTests->addChild(imageTypeGroup.release());
        }
        imageClearingTests->addChild(colorImageClearTests.release());
    }

    // Clear depth/stencil image
    {
        const VkImageType imageTypesToTest[]{VK_IMAGE_TYPE_2D, VK_IMAGE_TYPE_3D};
        const size_t numOfImageTypesToTest = DE_LENGTH_OF_ARRAY(imageTypesToTest);

        for (size_t imageTypeIndex = 0; imageTypeIndex < numOfImageTypesToTest; ++imageTypeIndex)
        {
            de::MovePtr<TestCaseGroup> imageTypeGroup(
                new TestCaseGroup(testCtx, getImageTypeCaseName(imageTypesToTest[imageTypeIndex])));

            for (size_t imageLayerParamsIndex = 0; imageLayerParamsIndex < numOfImageLayerParamsToTest;
                 ++imageLayerParamsIndex)
            {
                // CUBE images are not tested in clear image tests (they are tested in clear attachment tests)
                if (imageLayerParamsToTest[imageLayerParamsIndex].isCube)
                    continue;

                de::MovePtr<TestCaseGroup> imageLayersGroup(
                    new TestCaseGroup(testCtx, imageLayerParamsToTest[imageLayerParamsIndex].testName));

                for (size_t imageDimensionsIndex = 0; imageDimensionsIndex < DE_LENGTH_OF_ARRAY(imageDimensions);
                     ++imageDimensionsIndex)
                {
                    const VkImageType imageType        = imageTypesToTest[imageTypeIndex];
                    const VkExtent3D dimensions        = imageDimensions[imageDimensionsIndex];
                    const std::string dimensionsString = extentToString(dimensions, imageType);

                    if (imageType == VK_IMAGE_TYPE_2D && (dimensions.depth > 1 || dimensions.height == 1))
                        continue;
                    if (imageType == VK_IMAGE_TYPE_3D && dimensions.depth == 1)
                        continue;

                    for (size_t imageFormatIndex = 0; imageFormatIndex < numOfDepthStencilImageFormatsToTest;
                         ++imageFormatIndex)
                    {
                        const VkFormat format              = depthStencilImageFormatsToTest[imageFormatIndex];
                        const bool hasDepth                = tcu::hasDepthComponent(mapVkFormat(format).order);
                        const bool hasStencil              = tcu::hasStencilComponent(mapVkFormat(format).order);
                        const int separateLayoutsLoopCount = (hasDepth && hasStencil) ? 3 : 1;

                        for (int separateDepthStencilLayoutMode = 0;
                             separateDepthStencilLayoutMode < separateLayoutsLoopCount;
                             ++separateDepthStencilLayoutMode)
                        {
                            const std::string testCaseName =
                                getFormatCaseName(format) +
                                ((separateDepthStencilLayoutMode == SEPARATE_DEPTH_STENCIL_LAYOUT_MODE_DEPTH) ?
                                     "_separate_layouts_depth" :
                                 (separateDepthStencilLayoutMode == SEPARATE_DEPTH_STENCIL_LAYOUT_MODE_STENCIL) ?
                                     "_separate_layouts_stencil" :
                                     "") +
                                dimensionsString;
                            TestParams testParams{
                                true,                    // bool useSingleMipLevel;
                                imageType,               // VkImageType imageType;
                                format,                  // VkFormat format;
                                VK_IMAGE_TILING_OPTIMAL, // VkImageTiling tiling;
                                dimensions,              // VkExtent3D extent;
                                imageLayerParamsToTest[imageLayerParamsIndex]
                                    .imageLayerCount, // uint32_t imageLayerCount;
                                {0u, imageLayerParamsToTest[imageLayerParamsIndex]
                                         .imageLayerCount},           // LayerRange imageViewLayerRange;
                                makeClearValueDepthStencil(0.0f, 0u), // VkClearValue                        initValue
                                {
                                    makeClearValueDepthStencil(0.1f, 0x06), // VkClearValue clearValue[0];
                                    makeClearValueDepthStencil(0.3f, 0x04), // VkClearValue clearValue[1];
                                },
                                false, // bool useSeparateExpectedClearValue;
                                {},    // VkClearValue[2] expectedClearValue;
                                imageLayerParamsToTest[imageLayerParamsIndex]
                                    .clearLayerRange, // LayerRange clearLayerRange;
                                allocationKind,       // AllocationKind allocationKind;
                                false,                // bool isCube;
                                SeparateDepthStencilLayoutMode(
                                    separateDepthStencilLayoutMode), // SeparateDepthStencilLayoutMode separateDepthStencilLayoutMode;
                                false,                               // bool isColorMultipleSubresourceRangeTest;
                                VK_SAMPLE_COUNT_1_BIT, // VkSampleCountFlagBits            imageSampleCount
                                false                  // create2DArrayCompatible
                            };

                            if (!imageLayerParamsToTest[imageLayerParamsIndex].twoStep)
                            {
                                // Clear Depth/Stencil Image
                                imageLayersGroup->addChild(
                                    new ImageClearingTestCase<ClearDepthStencilImageTestInstance>(testCtx, testCaseName,
                                                                                                  testParams));

                                if (separateDepthStencilLayoutMode == SEPARATE_DEPTH_STENCIL_LAYOUT_MODE_NONE &&
                                    hasDepth && hasStencil)
                                {
                                    const std::string testCaseNameRanges =
                                        getFormatCaseName(format) + dimensionsString + "_multiple_subresourcerange";
                                    // Clear Depth/Stencil Image with ranges
                                    imageLayersGroup->addChild(
                                        new ImageClearingTestCase<
                                            ClearDepthStencilImageMultipleSubresourceRangeTestInstance>(
                                            testCtx, testCaseNameRanges, testParams));
                                }
                            }
                            else
                            {
                                // Clear Depth/Stencil Image
                                imageLayersGroup->addChild(
                                    new ImageClearingTestCase<TwoStepClearDepthStencilImageTestInstance>(
                                        testCtx, testCaseName, testParams));
                            }
                        }
                    }
                }
                imageTypeGroup->addChild(imageLayersGroup.release());
            }
            depthStencilImageClearTests->addChild(imageTypeGroup.release());
        }
        if (allocationKind == ALLOCATION_KIND_SUBALLOCATED)
        {
            depthStencilImageClearTests->addChild(createTestGroup2(
                testCtx, "separate_level_layer",
                [](tcu::TestCaseGroup *separateGroup)
                {
                    const std::vector<VkFormat> dsFormats{VK_FORMAT_D16_UNORM,         VK_FORMAT_X8_D24_UNORM_PACK32,
                                                          VK_FORMAT_D32_SFLOAT,        VK_FORMAT_S8_UINT,
                                                          VK_FORMAT_D16_UNORM_S8_UINT, VK_FORMAT_D24_UNORM_S8_UINT,
                                                          VK_FORMAT_D32_SFLOAT_S8_UINT};
                    for (const auto &format : dsFormats)
                    {
                        DepthLevelLayer::ParamsPtr params(new DepthLevelLayer::Params{format});
                        const auto testName = getFormatSimpleName(format);
                        addFunctionCaseWithPrograms(separateGroup, testName, DepthLevelLayer::checkSupport,
                                                    DepthLevelLayer::initPrograms, DepthLevelLayer::runTest, params);
                    }
                }));
        }
        imageClearingTests->addChild(depthStencilImageClearTests.release());
    }

    // Clear color attachment
    {
        for (size_t imageLayerParamsIndex = 0; imageLayerParamsIndex < numOfAttachmentLayerParamsToTest;
             ++imageLayerParamsIndex)
        {
            if (!imageLayerParamsToTest[imageLayerParamsIndex].twoStep)
            {
                de::MovePtr<TestCaseGroup> colorAttachmentClearLayersGroup(
                    new TestCaseGroup(testCtx, imageLayerParamsToTest[imageLayerParamsIndex].testName));
                de::MovePtr<TestCaseGroup> partialColorAttachmentClearLayersGroup(
                    new TestCaseGroup(testCtx, imageLayerParamsToTest[imageLayerParamsIndex].testName));

                for (size_t imageDimensionsIndex = 0; imageDimensionsIndex < DE_LENGTH_OF_ARRAY(imageDimensions);
                     ++imageDimensionsIndex)
                {
                    const VkExtent3D dimensions        = imageDimensions[imageDimensionsIndex];
                    const std::string dimensionsString = extentToString(dimensions, VK_IMAGE_TYPE_2D);

                    if (dimensions.height == 1 || dimensions.depth > 1)
                        continue;

                    if (imageLayerParamsToTest[imageLayerParamsIndex].isCube && dimensions.width != dimensions.height)
                        continue;

                    for (size_t imageFormatIndex = 0; imageFormatIndex < numOfColorImageFormatsToTest;
                         ++imageFormatIndex)
                    {
                        const VkFormat format                  = colorImageFormatsToTest[imageFormatIndex];
                        const TextureFormat tcuFormat          = mapVkFormat(format);
                        const TextureChannelClass channelClass = getTextureChannelClass(tcuFormat.type);
                        const bool is64Bit                     = is64Format(tcuFormat);

                        // We will not check color attachments.
                        if (is64Bit)
                            continue;

                        for (size_t clearColorIndex = 0; clearColorIndex < numOfClearColorsToTest; ++clearColorIndex)
                        {
                            const ClearTestColorParams &colorParams = clearColorsToTest[clearColorIndex];

                            if (colorParams.matchTextureChannelClass && channelClass != colorParams.textureChannelClass)
                                continue;

                            VkClearValue clearColors[2] = {
                                makeClearColorValue(format, colorParams.clearColors[0][0],
                                                    colorParams.clearColors[0][1], colorParams.clearColors[0][2],
                                                    colorParams.clearColors[0][3]),
                                makeClearColorValue(format, colorParams.clearColors[1][0],
                                                    colorParams.clearColors[1][1], colorParams.clearColors[1][2],
                                                    colorParams.clearColors[1][3]),
                            };
                            VkClearValue expectedColors[2];
                            if (clearColorsToTest[clearColorIndex].useSeparateExpectedColors)
                            {
                                expectedColors[0] = makeClearColorValue(
                                    format, colorParams.expectedColors[0][0], colorParams.expectedColors[0][1],
                                    colorParams.expectedColors[0][2], colorParams.expectedColors[0][3]);
                                expectedColors[1] = makeClearColorValue(
                                    format, colorParams.expectedColors[1][0], colorParams.expectedColors[1][1],
                                    colorParams.expectedColors[1][2], colorParams.expectedColors[1][3]);
                            }
                            else
                            {
                                expectedColors[0] = clearColors[0];
                                expectedColors[1] = clearColors[1];
                            }

                            std::string testCaseName =
                                getFormatCaseName(format) + dimensionsString + colorParams.testNameSuffix;
                            TestParams testParams = {
                                true,                    // bool useSingleMipLevel;
                                VK_IMAGE_TYPE_2D,        // VkImageType imageType;
                                format,                  // VkFormat format;
                                VK_IMAGE_TILING_OPTIMAL, // VkImageTiling tiling;
                                dimensions,              // VkExtent3D extent;
                                imageLayerParamsToTest[imageLayerParamsIndex]
                                    .imageLayerCount, // uint32_t imageLayerCount;
                                imageLayerParamsToTest[imageLayerParamsIndex]
                                    .imageViewRange, // LayerRange imageViewLayerRange;
                                makeClearColorValue(format, 0.2f, 0.1f, 0.7f,
                                                    0.8f), // VkClearValue                        initValue
                                {
                                    clearColors[0], // VkClearValue clearValue[0];
                                    clearColors[1]  // VkClearValue clearValue[1];
                                },
                                colorParams.useSeparateExpectedColors, // bool useSeparateExpectedClearValue;
                                {
                                    expectedColors[0], // VkClearValue expectedClearValue[0];
                                    expectedColors[1]  // VkClearValue expectedClearValue[1];
                                },
                                imageLayerParamsToTest[imageLayerParamsIndex]
                                    .clearLayerRange,                                 // LayerRange clearLayerRange;
                                allocationKind,                                       // AllocationKind allocationKind;
                                imageLayerParamsToTest[imageLayerParamsIndex].isCube, // bool isCube;
                                SEPARATE_DEPTH_STENCIL_LAYOUT_MODE_NONE, // SeparateDepthStencilLayoutMode separateDepthStencilLayoutMode;
                                false,                                   // bool isColorMultipleSubresourceRangeTest;
                                VK_SAMPLE_COUNT_1_BIT, // VkSampleCountFlagBits            imageSampleCount
                                false                  // create2DArrayCompatible
                            };

                            if ((imageFormatIndex + imageDimensionsIndex + clearColorIndex) % 5 > 2)
                            {
                                testParams.generalLayout = true;
                            }

                            // Clear Color Attachment
                            colorAttachmentClearLayersGroup->addChild(
                                new ImageClearingTestCase<ClearAttachmentTestInstance>(testCtx, testCaseName,
                                                                                       testParams));
                            if (dimensions.width > 1)
                                // Partial Clear Color Attachment
                                partialColorAttachmentClearLayersGroup->addChild(
                                    new ImageClearingTestCase<PartialClearAttachmentTestInstance>(testCtx, testCaseName,
                                                                                                  testParams));

                            if (!imageLayerParamsToTest[imageLayerParamsIndex].isCube &&
                                !(imageLayerParamsToTest[imageLayerParamsIndex].clearLayerRange.layerCount ==
                                  VK_REMAINING_ARRAY_LAYERS) &&
                                (dimensions.width > dimensions.height))
                            {
                                for (const auto &sampleCount : sampleCountsToTest)
                                {
                                    const std::string msaaTestCaseName =
                                        testCaseName + "_" + getSampleCountName(sampleCount);
                                    testParams.imageSampleCount = sampleCount;
                                    // Clear Multisample Color Attachment
                                    colorAttachmentClearLayersGroup->addChild(
                                        new ImageClearingTestCase<ClearAttachmentTestInstance>(
                                            testCtx, msaaTestCaseName, testParams));
                                }
                            }
                        }
                    }
                }
                colorAttachmentClearTests->addChild(colorAttachmentClearLayersGroup.release());
                partialColorAttachmentClearTests->addChild(partialColorAttachmentClearLayersGroup.release());
            }
        }
        imageClearingTests->addChild(colorAttachmentClearTests.release());
        imageClearingTests->addChild(partialColorAttachmentClearTests.release());
    }

    // Clear depth/stencil attachment
    {
        for (size_t imageLayerParamsIndex = 0; imageLayerParamsIndex < numOfAttachmentLayerParamsToTest;
             ++imageLayerParamsIndex)
        {
            if (!imageLayerParamsToTest[imageLayerParamsIndex].twoStep)
            {
                de::MovePtr<TestCaseGroup> depthStencilLayersGroup(
                    new TestCaseGroup(testCtx, imageLayerParamsToTest[imageLayerParamsIndex].testName));
                de::MovePtr<TestCaseGroup> partialDepthStencilLayersGroup(
                    new TestCaseGroup(testCtx, imageLayerParamsToTest[imageLayerParamsIndex].testName));

                for (size_t imageDimensionsIndex = 0; imageDimensionsIndex < DE_LENGTH_OF_ARRAY(imageDimensions);
                     ++imageDimensionsIndex)
                {
                    const VkExtent3D dimensions        = imageDimensions[imageDimensionsIndex];
                    const std::string dimensionsString = extentToString(dimensions, VK_IMAGE_TYPE_2D);

                    if (dimensions.height == 1 || dimensions.depth > 1)
                        continue;

                    if (imageLayerParamsToTest[imageLayerParamsIndex].isCube && dimensions.width != dimensions.height)
                        continue;

                    for (size_t imageFormatIndex = 0; imageFormatIndex < numOfDepthStencilImageFormatsToTest;
                         ++imageFormatIndex)
                    {
                        const VkFormat format              = depthStencilImageFormatsToTest[imageFormatIndex];
                        const bool hasDepth                = tcu::hasDepthComponent(mapVkFormat(format).order);
                        const bool hasStencil              = tcu::hasStencilComponent(mapVkFormat(format).order);
                        const int separateLayoutsLoopCount = (hasDepth && hasStencil) ? 3 : 1;

                        for (int separateDepthStencilLayoutMode = 0;
                             separateDepthStencilLayoutMode < separateLayoutsLoopCount;
                             ++separateDepthStencilLayoutMode)
                        {
                            const std::string testCaseName =
                                getFormatCaseName(format) +
                                ((separateDepthStencilLayoutMode == SEPARATE_DEPTH_STENCIL_LAYOUT_MODE_DEPTH) ?
                                     "_separate_layouts_depth" :
                                 (separateDepthStencilLayoutMode == SEPARATE_DEPTH_STENCIL_LAYOUT_MODE_STENCIL) ?
                                     "_separate_layouts_stencil" :
                                     "") +
                                dimensionsString;

                            const TestParams testParams = {
                                true,                    // bool useSingleMipLevel;
                                VK_IMAGE_TYPE_2D,        // VkImageType imageType;
                                format,                  // VkFormat format;
                                VK_IMAGE_TILING_OPTIMAL, // VkImageTiling tiling;
                                dimensions,              // VkExtent3D extent;
                                imageLayerParamsToTest[imageLayerParamsIndex]
                                    .imageLayerCount, // uint32_t imageLayerCount;
                                imageLayerParamsToTest[imageLayerParamsIndex]
                                    .imageViewRange,                  // LayerRange imageViewLayerRange;
                                makeClearValueDepthStencil(0.0f, 0u), // VkClearValue                        initValue
                                {
                                    makeClearValueDepthStencil(0.1f, 0x06), // VkClearValue clearValue[0];
                                    makeClearValueDepthStencil(0.3f, 0x04), // VkClearValue clearValue[1];
                                },
                                false, // bool useSeparateExpectedClearValue;
                                {},    // VkClearValue[2] expectedClearValue;
                                imageLayerParamsToTest[imageLayerParamsIndex]
                                    .clearLayerRange,                                 // LayerRange clearLayerRange;
                                allocationKind,                                       // AllocationKind allocationKind;
                                imageLayerParamsToTest[imageLayerParamsIndex].isCube, // bool isCube;
                                SeparateDepthStencilLayoutMode(
                                    separateDepthStencilLayoutMode), // SeparateDepthStencilLayoutMode separateDepthStencilLayoutMode;
                                false,                               // bool isColorMultipleSubresourceRangeTest;
                                VK_SAMPLE_COUNT_1_BIT, // VkSampleCountFlagBits            imageSampleCount
                                false                  // create2DArrayCompatible
                            };
                            // Clear Depth/Stencil Attachment
                            depthStencilLayersGroup->addChild(new ImageClearingTestCase<ClearAttachmentTestInstance>(
                                testCtx, testCaseName, testParams));
                            if (dimensions.width > 1)
                                // Partial Clear Depth/Stencil Attachment
                                partialDepthStencilLayersGroup->addChild(
                                    new ImageClearingTestCase<PartialClearAttachmentTestInstance>(testCtx, testCaseName,
                                                                                                  testParams));
                        }
                    }
                }
                depthStencilAttachmentClearTests->addChild(depthStencilLayersGroup.release());
                partialDepthStencilAttachmentClearTests->addChild(partialDepthStencilLayersGroup.release());
            }
        }
        imageClearingTests->addChild(depthStencilAttachmentClearTests.release());
        imageClearingTests->addChild(partialDepthStencilAttachmentClearTests.release());
    }

    return imageClearingTests;
}

void createCoreImageClearingTests(tcu::TestCaseGroup *group)
{
    createImageClearingTestsCommon(group->getTestContext(), group, ALLOCATION_KIND_SUBALLOCATED);
}

void createDedicatedAllocationImageClearingTests(tcu::TestCaseGroup *group)
{
    createImageClearingTestsCommon(group->getTestContext(), group, ALLOCATION_KIND_DEDICATED);
}

} // namespace

TestCaseGroup *createImageClearingTests(TestContext &testCtx)
{
    de::MovePtr<TestCaseGroup> imageClearingTests(new TestCaseGroup(testCtx, "image_clearing"));

    // Core Image Clearing Tests
    imageClearingTests->addChild(createTestGroup(testCtx, "core", createCoreImageClearingTests));
    // Image Clearing Tests For Dedicated Memory Allocation
    imageClearingTests->addChild(
        createTestGroup(testCtx, "dedicated_allocation", createDedicatedAllocationImageClearingTests));

    return imageClearingTests.release();
}

} // namespace vkt::api
