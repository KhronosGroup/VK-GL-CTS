/*------------------------------------------------------------------------
 * Vulkan Conformance Tests
 * ------------------------
 *
 * Copyright (c) 2021 The Khronos Group Inc.
 * Copyright (c) 2023 LunarG, Inc.
 * Copyright (c) 2023 Nintendo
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
 * \brief Tests for VK_EXT_multisampled_render_to_single_sampled
 *//*--------------------------------------------------------------------*/

#include "vktPipelineMultisampledRenderToSingleSampledTests.hpp"
#include "vktPipelineMakeUtil.hpp"
#include "vktTestCase.hpp"
#include "vktTestCaseUtil.hpp"
#include "vktTestGroupUtil.hpp"

#include "vkCmdUtil.hpp"
#include "vkObjUtil.hpp"
#include "vkMemUtil.hpp"
#include "vkQueryUtil.hpp"
#include "vkTypeUtil.hpp"
#include "vkRefUtil.hpp"
#include "vkBuilderUtil.hpp"
#include "vkPrograms.hpp"
#include "vkImageUtil.hpp"
#include "vkPipelineConstructionUtil.hpp"
#include "vkBarrierUtil.hpp"

#include "../util/vktExternalMemoryUtil.hpp"

#include "deUniquePtr.hpp"
#include "deSharedPtr.hpp"
#include "deRandom.hpp"

#include "tcuVector.hpp"
#include "tcuTestLog.hpp"
#include "tcuImageCompare.hpp"
#include "tcuTextureUtil.hpp"

#include <string>
#include <vector>
#include <cstring>

// For testing, logs
#define DEBUG_LOGS 0

#if DEBUG_LOGS
#define DBG(...) fprintf(stderr, __VA_ARGS__)
#else
#define DBG(...) ((void)0)
#endif

namespace vkt
{
namespace pipeline
{
namespace
{
using namespace vk;
using namespace ExternalMemoryUtil;
using de::MovePtr;
using de::SharedPtr;
using de::UniquePtr;
using tcu::IVec2;
using tcu::IVec4;
using tcu::UVec2;
using tcu::UVec4;
using tcu::Vec2;
using tcu::Vec4;

enum ImageMemoryType
{
    IMAGE_MEMORY_DEFAULT,
    IMAGE_MEMORY_AHB_COLOR,
    IMAGE_MEMORY_AHB_DS,
};

VkImageAspectFlags getDepthStencilAspectFlags(const VkFormat format)
{
    const tcu::TextureFormat tcuFormat = mapVkFormat(format);

    if (tcuFormat.order == tcu::TextureFormat::DS)
        return VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT;
    else if (tcuFormat.order == tcu::TextureFormat::D)
        return VK_IMAGE_ASPECT_DEPTH_BIT;
    else if (tcuFormat.order == tcu::TextureFormat::S)
        return VK_IMAGE_ASPECT_STENCIL_BIT;

    DE_ASSERT(false);
    return 0u;
}

inline bool isDepthFormat(const VkFormat format)
{
    return (getDepthStencilAspectFlags(format) & VK_IMAGE_ASPECT_DEPTH_BIT) != 0;
}

inline bool isStencilFormat(const VkFormat format)
{
    return (getDepthStencilAspectFlags(format) & VK_IMAGE_ASPECT_STENCIL_BIT) != 0;
}

using PipelineSp = SharedPtr<Unique<VkPipeline>>;

// How many regions to render to in multi-pass tests
constexpr uint32_t RegionCount = 4;

struct DrawPushConstants
{
    Vec4 color1Data[2];
    Vec4 color2Data[2];
    IVec4 color3Data[2];
    Vec2 depthData;
};

struct VerifyPushConstants
{
    Vec4 color1Data[2]   = {Vec4(0, 0, 0, 0), Vec4(0, 0, 0, 0)};
    Vec4 color2Data[2]   = {Vec4(0, 0, 0, 0), Vec4(0, 0, 0, 0)};
    IVec4 color3Data[2]  = {IVec4(0, 0, 0, 0), IVec4(0, 0, 0, 0)};
    float depthData      = 0;
    uint32_t stencilData = 0;
};

struct VerificationResults
{
    uint32_t color1Verification;
    uint32_t color2Verification;
    uint32_t color3Verification;
    uint32_t depthVerification;
    uint32_t stencilVerification;
};

struct VerifySingleFloatPushConstants
{
    UVec4 area;
    Vec4 color;
    uint32_t attachmentNdx;
};

struct VerifySingleIntPushConstants
{
    UVec4 area;
    IVec4 color;
    uint32_t attachmentNdx;
};

struct VerifySingleDepthPushConstants
{
    UVec4 area;
    float depthData;
};

struct VerifySingleStencilPushConstants
{
    UVec4 area;
    uint32_t stencilData;
};

//! The parameters that define a test case
struct TestParams
{
    VkSampleCountFlagBits numFloatColor1Samples;  //!< VkAttachmentDescription::samples and VkImageCreateInfo::samples
    VkSampleCountFlagBits numFloatColor2Samples;  //!< VkAttachmentDescription::samples and VkImageCreateInfo::samples
    VkSampleCountFlagBits numIntColorSamples;     //!< VkAttachmentDescription::samples and VkImageCreateInfo::samples
    VkSampleCountFlagBits numDepthStencilSamples; //!< VkAttachmentDescription::samples and VkImageCreateInfo::samples

    VkFormat floatColor1Format;  //!< Color attachment format
    VkFormat floatColor2Format;  //!< Color attachment format
    VkFormat intColorFormat;     //!< Color attachment format
    VkFormat depthStencilFormat; //!< D/S attachment format. Will test both aspects if it's a mixed format

    VkClearValue clearValues[4];

    VerifyPushConstants verifyConstants[RegionCount];

    //!< Whether the test should use VK_EXT_multisampled_render_to_single_sampled or normal multisampling
    bool isMultisampledRenderToSingleSampled;
    //!< Whether loadOp=CLEAR should be used, or clear is done before render pass and loadOp=LOAD is used
    bool clearBeforeRenderPass;
    //!< Whether the test should render to the whole framebuffer.
    bool renderToWholeFramebuffer;
    //!< Whether the test blends colors or overwrites them.  Tests don't adapt to this automatically, it's informative for shader generation.
    bool testBlendsColors;
    //!< Whether the test should use dynamic rendering.
    bool dynamicRendering;
    //!< Whether the resolve attachment is also used as input attachment in the pass
    bool resolveUsedAsInput = false;
    //!< Whether VK_EXT_shader_stencil_export should be used to unresolve stencil
    bool useShaderStencilExport = false;
    //!< Whether depth/stencil input attachments should also be tested
    bool useDepthStencilInputAttachments = false;
    //!< Whether the test uses garbage attachments.
    bool useGarbageAttachment = false;
    //!< Whether the test renders to input attachment in previous subpass or if it's initialize outside of render pass
    bool renderToAttachment;
    //!< Whether the attachments are the first face of a cube compatible image instead of a plain 2D image
    bool useCubemapImages;
    //!< Whether VK_EXT_descriptor_heap is used
    bool useDescriptorHeap = false;
    bool useMultiview;
    bool useMultilayer;

    ImageMemoryType imageMemoryType; //!< Whether the test use AHB images

    struct PerPass
    {
        VkSampleCountFlagBits numSamples; //!< Pipeline samples

        int32_t floatColor1Location;
        int32_t floatColor2Location;
        int32_t intColorLocation;
        bool hasDepthStencil;

        bool resolveFloatColor1;
        bool resolveFloatColor2;
        bool resolveIntColor;
        bool resolveDepthStencil;

        VkResolveModeFlagBits depthStencilResolveMode;

        DrawPushConstants drawConstantsWithDepthWrite[RegionCount];
        DrawPushConstants drawConstantsWithDepthTest[RegionCount];
    };

    std::vector<PerPass> perPass;

    // Used to carry forward the rng seed from test generation to test run.
    uint32_t rngSeed;

    PipelineConstructionType pipelineConstructionType;

    uint32_t getLayerCount() const
    {
        return (useMultiview || useMultilayer) ? 2u : 1u;
    }

    uint32_t getViewMask() const
    {
        return useMultiview ? 3u : 0u;
    }

    uint32_t getFramebufferLayerCount() const
    {
        return useMultilayer ? getLayerCount() : 1u;
    }

    uint32_t getDrawInstanceCount() const
    {
        return useMultilayer ? getLayerCount() : 1u;
    }

    bool usesColor1InPass(const size_t passNdx) const
    {
        return perPass[passNdx].floatColor1Location >= 0;
    }
    bool usesColor2InPass(const size_t passNdx) const
    {
        return perPass[passNdx].floatColor2Location >= 0;
    }
    bool usesColor3InPass(const size_t passNdx) const
    {
        return perPass[passNdx].intColorLocation >= 0;
    }
    bool usesDepthStencilInPass(const size_t passNdx) const
    {
        return perPass[passNdx].hasDepthStencil;
    }

    bool usesColor1InAnyPass() const
    {
        for (size_t i = 0; i < perPass.size(); ++i)
        {
            if (usesColor1InPass(i))
                return true;
        }
        return false;
    }

    bool usesColor2InAnyPass() const
    {
        for (size_t i = 0; i < perPass.size(); ++i)
        {
            if (usesColor2InPass(i))
                return true;
        }
        return false;
    }

    bool usesColor3InAnyPass() const
    {
        for (size_t i = 0; i < perPass.size(); ++i)
        {
            if (usesColor3InPass(i))
                return true;
        }
        return false;
    }

    bool usesDepthStencilInAnyPass() const
    {
        for (size_t i = 0; i < perPass.size(); ++i)
        {
            if (usesDepthStencilInPass(i))
                return true;
        }
        return false;
    }
};

struct Image
{
    Move<VkImage> image;
    MovePtr<Allocation> alloc;
    Move<VkImageView> view;

    de::MovePtr<NativeHandle> nativeHandle;
    Move<VkDeviceMemory> memory; // Used with ahb images

    void allocate(const DeviceInterface &vk, const VkDevice device, const MovePtr<Allocator> &allocator,
                  const VkFormat format, const UVec2 &size, const VkSampleCountFlagBits samples,
                  const VkImageUsageFlags usage, const VkImageAspectFlags aspect, const uint32_t layerCount,
                  const bool usedForMSRTSS, const bool cubemap = false);
    void allocateAhb(AndroidHardwareBufferExternalApi *ahbApi, const DeviceInterface &vk, const VkDevice device,
                     const VkFormat format, const UVec2 &size, const VkSampleCountFlagBits samples,
                     const VkImageUsageFlags usage, const VkImageAspectFlags aspect, const uint32_t layerCount,
                     const bool usedForMSRTSS);
    Move<VkImageView> makeView(const DeviceInterface &vk, const VkDevice device, const VkFormat format,
                               const VkImageAspectFlags aspect, const uint32_t layerCount);
};

//! Common data used by the test
struct WorkingData
{
    UVec2 framebufferSize; //!< Size of the framebuffer
    UVec4 renderArea;      //!< Render area

    // The layouts to use for the attachments.  In some tests, the attachments are simultaneously
    // used as input attachments, so they need a different layout.
    //
    // Only used with dynamic rendering.
    VkImageLayout colorLayout               = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    VkImageLayout depthStencilLayout        = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
    VkImageLayout resolveColorLayout        = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    VkImageLayout resolveDepthStencilLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;

    Move<VkBuffer> vertexBuffer;                 //!< Contains a fullscreen triangle
    MovePtr<Allocation> vertexBufferAlloc;       //!< Storage for vertexBuffer
    Move<VkBuffer> verificationBuffer;           //!< Buffer used for validation
    MovePtr<Allocation> verificationBufferAlloc; //!< Storage for verificationBuffer
    Move<VkBuffer> singleVerificationBuffer;     //!< Buffer used for validation of attachments outside the render area
    MovePtr<Allocation> singleVerificationBufferAlloc; //!< Storage for singleVerificationBuffer

    //!< Color and depth/stencil attachments
    Image floatColor1;
    Image floatColor2;
    Image intColor;
    Image depthStencil;
    Move<VkImageView> depthOnlyImageView;
    Move<VkImageView> stencilOnlyImageView;

    // Use when not rendering directly to input attachment
    Image dataColor1;
    Move<VkBuffer> dataBuffer;
    MovePtr<Allocation> dataBufferAlloc;

    //!< Resolve attachments
    Image floatResolve1;
    Image floatResolve2;
    Image intResolve;
    Image depthStencilResolve;
    Move<VkImageView> depthOnlyResolveImageView;
    Move<VkImageView> stencilOnlyResolveImageView;

    //!< Verification results for logging (an array of 5 to avoid hitting maxPerStageDescriptorStorageImages limit of 4.
    Image verify;

    WorkingData(void)
    {
    }

    Move<VkImage> &getResolvedFloatColorImage1(const TestParams &params)
    {
        return params.numFloatColor1Samples != VK_SAMPLE_COUNT_1_BIT ? floatResolve1.image : floatColor1.image;
    }
    Move<VkImage> &getResolvedFloatColorImage2(const TestParams &params)
    {
        return params.numFloatColor2Samples != VK_SAMPLE_COUNT_1_BIT ? floatResolve2.image : floatColor2.image;
    }
    Move<VkImage> &getResolvedIntColorImage(const TestParams &params)
    {
        return params.numIntColorSamples != VK_SAMPLE_COUNT_1_BIT ? intResolve.image : intColor.image;
    }
    Move<VkImage> &getResolvedDepthStencilImage(const TestParams &params)
    {
        return params.numDepthStencilSamples != VK_SAMPLE_COUNT_1_BIT ? depthStencilResolve.image : depthStencil.image;
    }

    Move<VkImageView> &getResolvedFloatColorImage1View(const TestParams &params)
    {
        return params.numFloatColor1Samples != VK_SAMPLE_COUNT_1_BIT ? floatResolve1.view : floatColor1.view;
    }
    Move<VkImageView> &getResolvedFloatColorImage2View(const TestParams &params)
    {
        return params.numFloatColor2Samples != VK_SAMPLE_COUNT_1_BIT ? floatResolve2.view : floatColor2.view;
    }
    Move<VkImageView> &getResolvedIntColorImageView(const TestParams &params)
    {
        return params.numIntColorSamples != VK_SAMPLE_COUNT_1_BIT ? intResolve.view : intColor.view;
    }
    Move<VkImageView> &getResolvedDepthOnlyImageView(const TestParams &params)
    {
        // If no depth aspect, return the stencil view just to have something bound in the desc set
        if (!isDepthFormat(params.depthStencilFormat))
            return getResolvedStencilOnlyImageView(params);
        return params.numDepthStencilSamples != VK_SAMPLE_COUNT_1_BIT ? depthOnlyResolveImageView : depthOnlyImageView;
    }
    Move<VkImageView> &getResolvedStencilOnlyImageView(const TestParams &params)
    {
        // If no stencil aspect, return the depth view just to have something bound in the desc set
        if (!isStencilFormat(params.depthStencilFormat))
            return getResolvedDepthOnlyImageView(params);
        return params.numDepthStencilSamples != VK_SAMPLE_COUNT_1_BIT ? stencilOnlyResolveImageView :
                                                                        stencilOnlyImageView;
    }
};

struct HeapObjects
{
    Move<VkBuffer> buffer;
    MovePtr<Allocation> alloc;
    VkBindHeapInfoEXT bindInfo;

    std::vector<VkDescriptorSetAndBindingMappingEXT> unresolveMappings;
    std::vector<VkDescriptorSetAndBindingMappingEXT> drawMappings;
    VkShaderDescriptorSetAndBindingMappingInfoEXT unresolveMappingInfo;
    VkShaderDescriptorSetAndBindingMappingInfoEXT drawMappingInfo;
};

// Accumulate objects throughout the test to avoid them getting deleted before the command buffer is submitted and waited on.
// Speeds up the test by avoiding making multiple submissions and waits.
class TestObjects
{
public:
    TestObjects(Context &contextIn);

    void beginCommandBuffer();
    void submitCommandsAndWait();

    const Unique<VkCommandPool> cmdPool;
    const Unique<VkCommandBuffer> cmdBuffer;
    std::vector<PipelineSp> computePipelines;
    std::vector<MovePtr<GraphicsPipelineWrapper>> graphicsPipelines;
    std::vector<Move<VkDescriptorPool>> descriptorPools;
    std::vector<Move<VkDescriptorSet>> descriptorSets;
    std::vector<RenderPassWrapper> renderPassFramebuffers;
    RenderPassWrapper dataRenderPassFramebuffer;
    HeapObjects descriptorHeap;

private:
    Context &context;
};

const VkImageUsageFlags commonImageUsageFlags =
    VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
const VkImageUsageFlags colorImageUsageFlags =
    commonImageUsageFlags | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_INPUT_ATTACHMENT_BIT;
const VkImageUsageFlags depthStencilImageUsageFlags =
    commonImageUsageFlags | VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_INPUT_ATTACHMENT_BIT;

Move<VkImage> makeImage(const DeviceInterface &vk, const VkDevice device, const VkFormat format, const UVec2 &size,
                        const uint32_t layerCount, const VkSampleCountFlagBits samples, const VkImageUsageFlags usage,
                        const bool usedForMSRTSS, const bool cubemap)
{
    VkImageCreateFlags createFlags = 0u;
    if (samples == VK_SAMPLE_COUNT_1_BIT && usedForMSRTSS)
        createFlags |= VK_IMAGE_CREATE_MULTISAMPLED_RENDER_TO_SINGLE_SAMPLED_BIT_EXT;
    if (cubemap)
        createFlags |= VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT;

    const uint32_t arrayLayers = cubemap ? 6u : layerCount;

    const VkImageCreateInfo imageParams = {
        VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, // VkStructureType sType;
        nullptr,                             // const void* pNext;
        createFlags,                         // VkImageCreateFlags flags;
        VK_IMAGE_TYPE_2D,                    // VkImageType imageType;
        format,                              // VkFormat format;
        makeExtent3D(size.x(), size.y(), 1), // VkExtent3D extent;
        1u,                                  // uint32_t mipLevels;
        arrayLayers,                         // uint32_t arrayLayers;
        samples,                             // VkSampleCountFlagBits samples;
        VK_IMAGE_TILING_OPTIMAL,             // VkImageTiling tiling;
        usage,                               // VkImageUsageFlags usage;
        VK_SHARING_MODE_EXCLUSIVE,           // VkSharingMode sharingMode;
        0u,                                  // uint32_t queueFamilyIndexCount;
        nullptr,                             // const uint32_t* pQueueFamilyIndices;
        VK_IMAGE_LAYOUT_UNDEFINED,           // VkImageLayout initialLayout;
    };
    return createImage(vk, device, &imageParams);
}

void Image::allocate(const DeviceInterface &vk, const VkDevice device, const MovePtr<Allocator> &allocator,
                     const VkFormat format, const UVec2 &size, const VkSampleCountFlagBits samples,
                     const VkImageUsageFlags usage, const VkImageAspectFlags aspect, const uint32_t layerCount,
                     const bool usedForMSRTSS, const bool cubemap)
{
    image = makeImage(vk, device, format, size, layerCount, samples, usage, usedForMSRTSS, cubemap);
    alloc = bindImage(vk, device, *allocator, *image, MemoryRequirement::Any);
    view  = makeView(vk, device, format, aspect, layerCount);
}

void Image::allocateAhb(AndroidHardwareBufferExternalApi *ahbApi, const DeviceInterface &vk, const VkDevice device,
                        const VkFormat format, const UVec2 &size, const VkSampleCountFlagBits samples,
                        const VkImageUsageFlags usage, const VkImageAspectFlags aspect, const uint32_t layerCount,
                        const bool usedForMSRTSS)
{
    DE_ASSERT(samples == VK_SAMPLE_COUNT_1_BIT);
    uint64_t requiredAhbUsage = 0u;
    if (usage & VK_IMAGE_USAGE_SAMPLED_BIT)
        requiredAhbUsage |= ahbApi->vkUsageToAhbUsage(VK_IMAGE_USAGE_SAMPLED_BIT);
    if (usage & VK_IMAGE_USAGE_INPUT_ATTACHMENT_BIT)
        requiredAhbUsage |= ahbApi->vkUsageToAhbUsage(VK_IMAGE_USAGE_INPUT_ATTACHMENT_BIT);
    if (usage & VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT)
        requiredAhbUsage |= ahbApi->vkUsageToAhbUsage(VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT);
    if (usage & VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT)
        requiredAhbUsage |= ahbApi->vkUsageToAhbUsage(VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT);

    const uint32_t width  = size.x();
    const uint32_t height = size.y();
    pt::AndroidHardwareBufferPtr ahb =
        ahbApi->allocate(width, height, 1u, ahbApi->vkFormatToAhbFormat(format), requiredAhbUsage);

    if (ahb.internal == nullptr)
        TCU_THROW(NotSupportedError, "Android Hardware Buffer for requested format and usage not supported");

    nativeHandle = de::MovePtr<NativeHandle>(new NativeHandle(ahb));

    const VkImageCreateFlags createFlags = samples == VK_SAMPLE_COUNT_1_BIT && usedForMSRTSS ?
                                               VK_IMAGE_CREATE_MULTISAMPLED_RENDER_TO_SINGLE_SAMPLED_BIT_EXT :
                                               0;

    const vk::VkExternalMemoryImageCreateInfo externalCreateInfo = {
        vk::VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO, nullptr,
        (vk::VkExternalMemoryHandleTypeFlags)VK_EXTERNAL_MEMORY_HANDLE_TYPE_ANDROID_HARDWARE_BUFFER_BIT_ANDROID};
    const vk::VkImageCreateInfo createInfo = {vk::VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
                                              &externalCreateInfo,
                                              createFlags,
                                              vk::VK_IMAGE_TYPE_2D,
                                              format,
                                              {
                                                  width,
                                                  height,
                                                  1u,
                                              },
                                              1u,
                                              layerCount,
                                              samples,
                                              VK_IMAGE_TILING_OPTIMAL,
                                              usage,
                                              vk::VK_SHARING_MODE_EXCLUSIVE,
                                              0,
                                              nullptr,
                                              vk::VK_IMAGE_LAYOUT_UNDEFINED};

    image = vk::createImage(vk, device, &createInfo);

    uint32_t ahbFormat = 0;
    ahbApi->describe(nativeHandle->getAndroidHardwareBuffer(), nullptr, nullptr, nullptr, &ahbFormat, nullptr, nullptr);

    VkAndroidHardwareBufferPropertiesANDROID ahbProperties = {
        VK_STRUCTURE_TYPE_ANDROID_HARDWARE_BUFFER_PROPERTIES_ANDROID, // VkStructureType    sType
        nullptr,                                                      // void*              pNext
        0u,                                                           // VkDeviceSize       allocationSize
        0u                                                            // uint32_t           memoryTypeBits
    };

    vk.getAndroidHardwareBufferPropertiesANDROID(device, nativeHandle->getAndroidHardwareBuffer(), &ahbProperties);

    const VkImportAndroidHardwareBufferInfoANDROID importInfo = {
        VK_STRUCTURE_TYPE_IMPORT_ANDROID_HARDWARE_BUFFER_INFO_ANDROID, // VkStructureType            sType
        nullptr,                                                       // const void*                pNext
        nativeHandle->getAndroidHardwareBuffer()                       // struct AHardwareBuffer*    buffer
    };

    const VkMemoryDedicatedAllocateInfo dedicatedInfo = {
        VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO_KHR, // VkStructureType    sType
        &importInfo,                                          // const void*        pNext
        *image,                                               // VkImage            image
        VK_NULL_HANDLE,                                       // VkBuffer           buffer
    };

    const VkMemoryAllocateInfo allocateInfo = {
        VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,        // VkStructureType    sType
        (const void *)&dedicatedInfo,                  // const void*        pNext
        ahbProperties.allocationSize,                  // VkDeviceSize       allocationSize
        chooseMemoryType(ahbProperties.memoryTypeBits) // uint32_t           memoryTypeIndex
    };

    memory = allocateMemory(vk, device, &allocateInfo);
    VK_CHECK(vk.bindImageMemory(device, *image, *memory, 0u));

    view = makeView(vk, device, format, aspect, layerCount);
}

Move<VkImageView> Image::makeView(const DeviceInterface &vk, const VkDevice device, const VkFormat format,
                                  const VkImageAspectFlags aspect, const uint32_t layerCount)
{
    return makeImageView(vk, device, *image, layerCount > 1 ? VK_IMAGE_VIEW_TYPE_2D_ARRAY : VK_IMAGE_VIEW_TYPE_2D,
                         format, makeImageSubresourceRange(aspect, 0u, 1u, 0u, layerCount));
}

enum class Blend
{
    Yes,
    No,
};

enum class DepthTest
{
    No,
    Greater,
    AlwaysAndWrite,
};

enum class StencilTest
{
    No,
    IncrementAndClamp,
    Replace,
};

constexpr uint32_t kAllStencilBits = ~0u;

//! Create a test-specific MSAA pipeline
MovePtr<GraphicsPipelineWrapper> makeGraphicsPipeline(
    const InstanceInterface &vki, const DeviceInterface &vk, const VkPhysicalDevice physicalDevice,
    const VkDevice device, const std::vector<std::string> &deviceExtensions,
    const PipelineConstructionType pipelineConstructionType, const PipelineLayoutWrapper &pipelineLayout,
    const VkRenderPass renderPass, VkPipelineRenderingCreateInfoKHR *pipelineRenderingCreateInfo,
    VkRenderingInputAttachmentIndexInfo *renderingInputCreateInfo, const ShaderWrapper vertexModule,
    const ShaderWrapper fragmentModule, const Blend blend, const DepthTest depth, const StencilTest stencil,
    const uint32_t stencilWriteMask, const uint32_t intWriteMask, const uint32_t subpassNdx,
    const int32_t integerAttachmentLocation, const UVec4 &viewportIn, const UVec4 &scissorIn,
    const VkSampleCountFlagBits numSamples, const bool garbageAttachment, const bool singleAttachment = false,
    const VkShaderDescriptorSetAndBindingMappingInfoEXT *heapMappings = nullptr)
{
    std::vector<VkVertexInputBindingDescription> vertexInputBindingDescriptions;
    std::vector<VkVertexInputAttributeDescription> vertexInputAttributeDescriptions;

    // Vertex attributes: position
    vertexInputBindingDescriptions.push_back(
        makeVertexInputBindingDescription(0u, sizeof(Vec4), VK_VERTEX_INPUT_RATE_VERTEX));
    vertexInputAttributeDescriptions.push_back(
        makeVertexInputAttributeDescription(0u, 0u, VK_FORMAT_R32G32B32A32_SFLOAT, 0u));

    const VkPipelineVertexInputStateCreateInfo vertexInputStateInfo = {
        VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO,    // VkStructureType sType;
        nullptr,                                                      // const void* pNext;
        (VkPipelineVertexInputStateCreateFlags)0,                     // VkPipelineVertexInputStateCreateFlags flags;
        static_cast<uint32_t>(vertexInputBindingDescriptions.size()), // uint32_t vertexBindingDescriptionCount;
        dataOrNullPtr(
            vertexInputBindingDescriptions), // const VkVertexInputBindingDescription* pVertexBindingDescriptions;
        static_cast<uint32_t>(vertexInputAttributeDescriptions.size()), // uint32_t vertexAttributeDescriptionCount;
        dataOrNullPtr(
            vertexInputAttributeDescriptions), // const VkVertexInputAttributeDescription* pVertexAttributeDescriptions;
    };

    const VkPipelineInputAssemblyStateCreateInfo pipelineInputAssemblyStateInfo = {
        VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO, // VkStructureType sType;
        nullptr,                                                     // const void* pNext;
        (VkPipelineInputAssemblyStateCreateFlags)0,                  // VkPipelineInputAssemblyStateCreateFlags flags;
        VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST,                         // VkPrimitiveTopology topology;
        VK_FALSE,                                                    // VkBool32 primitiveRestartEnable;
    };

    const std::vector<VkViewport> viewports{{
        static_cast<float>(viewportIn.x()), static_cast<float>(viewportIn.y()), // x, y
        static_cast<float>(viewportIn.z()), static_cast<float>(viewportIn.w()), // width, height
        0.0f, 1.0f                                                              // minDepth, maxDepth
    }};

    const std::vector<VkRect2D> scissors = {{
        makeOffset2D(scissorIn.x(), scissorIn.y()),
        makeExtent2D(scissorIn.z(), scissorIn.w()),
    }};

    const VkPipelineRasterizationStateCreateInfo pipelineRasterizationStateInfo = {
        VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO, // VkStructureType sType;
        nullptr,                                                    // const void* pNext;
        (VkPipelineRasterizationStateCreateFlags)0,                 // VkPipelineRasterizationStateCreateFlags flags;
        VK_FALSE,                                                   // VkBool32 depthClampEnable;
        VK_FALSE,                                                   // VkBool32 rasterizerDiscardEnable;
        VK_POLYGON_MODE_FILL,                                       // VkPolygonMode polygonMode;
        VK_CULL_MODE_NONE,                                          // VkCullModeFlags cullMode;
        VK_FRONT_FACE_COUNTER_CLOCKWISE,                            // VkFrontFace frontFace;
        VK_FALSE,                                                   // VkBool32 depthBiasEnable;
        0.0f,                                                       // float depthBiasConstantFactor;
        0.0f,                                                       // float depthBiasClamp;
        0.0f,                                                       // float depthBiasSlopeFactor;
        1.0f,                                                       // float lineWidth;
    };

    VkPipelineMultisampleStateCreateInfo pipelineMultisampleStateInfo = {
        VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO, // VkStructureType sType;
        nullptr,                                                  // const void* pNext;
        (VkPipelineMultisampleStateCreateFlags)0,                 // VkPipelineMultisampleStateCreateFlags flags;
        numSamples,                                               // VkSampleCountFlagBits rasterizationSamples;
        VK_TRUE,                                                  // VkBool32 sampleShadingEnable;
        1.0f,                                                     // float minSampleShading;
        nullptr,                                                  // const VkSampleMask* pSampleMask;
        VK_FALSE,                                                 // VkBool32 alphaToCoverageEnable;
        VK_FALSE                                                  // VkBool32 alphaToOneEnable;
    };

    const VkStencilOpState stencilOpState =
        makeStencilOpState(VK_STENCIL_OP_KEEP, // stencil fail
                           stencil == StencilTest::IncrementAndClamp ? VK_STENCIL_OP_INCREMENT_AND_CLAMP :
                                                                       VK_STENCIL_OP_REPLACE, // depth & stencil pass
                           VK_STENCIL_OP_KEEP,                                                // depth only fail
                           VK_COMPARE_OP_ALWAYS,                                              // compare op
                           ~0u,                                                               // compare mask
                           stencilWriteMask,                                                  // write mask
                           stencilWriteMask);                                                 // reference

    // Enable depth write and test if needed
    VkPipelineDepthStencilStateCreateInfo pipelineDepthStencilStateInfo = {
        VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO, // VkStructureType sType;
        nullptr,                                                    // const void* pNext;
        (VkPipelineDepthStencilStateCreateFlags)0,                  // VkPipelineDepthStencilStateCreateFlags flags;
        VK_TRUE,                                                    // VkBool32 depthTestEnable;
        depth == DepthTest::AlwaysAndWrite,                         // VkBool32 depthWriteEnable;
        depth == DepthTest::Greater ? VK_COMPARE_OP_GREATER : VK_COMPARE_OP_ALWAYS, // VkCompareOp depthCompareOp;
        VK_FALSE,                                                                   // VkBool32 depthBoundsTestEnable;
        stencil != StencilTest::No,                                                 // VkBool32 stencilTestEnable;
        stencilOpState,                                                             // VkStencilOpState front;
        stencilOpState,                                                             // VkStencilOpState back;
        0.0f,                                                                       // float minDepthBounds;
        1.0f,                                                                       // float maxDepthBounds;
    };

    // Always blend by addition.  This is used to verify the combination of multiple draw calls.
    const VkColorComponentFlags colorComponentsAll =
        VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
    VkPipelineColorBlendAttachmentState defaultBlendAttachmentState = {
        blend == Blend::Yes ? VK_TRUE : VK_FALSE, // VkBool32 blendEnable;
        VK_BLEND_FACTOR_ONE,                      // VkBlendFactor srcColorBlendFactor;
        VK_BLEND_FACTOR_ONE,                      // VkBlendFactor dstColorBlendFactor;
        VK_BLEND_OP_ADD,                          // VkBlendOp colorBlendOp;
        VK_BLEND_FACTOR_ONE,                      // VkBlendFactor srcAlphaBlendFactor;
        VK_BLEND_FACTOR_ONE,                      // VkBlendFactor dstAlphaBlendFactor;
        VK_BLEND_OP_ADD,                          // VkBlendOp alphaBlendOp;
        colorComponentsAll,                       // VkColorComponentFlags colorWriteMask;
    };

    VkPipelineColorBlendAttachmentState blendAttachmentStates[4] = {
        defaultBlendAttachmentState,
        defaultBlendAttachmentState,
        defaultBlendAttachmentState,
        defaultBlendAttachmentState,
    };

    if (blend == Blend::Yes && integerAttachmentLocation >= 0)
    {
        // Disable blend for the integer attachment unconditionally
        blendAttachmentStates[integerAttachmentLocation].blendEnable = VK_FALSE;
        // But emulate it by outputting to one channel only.
        blendAttachmentStates[integerAttachmentLocation].colorWriteMask =
            ((intWriteMask & 1) != 0 ? VK_COLOR_COMPONENT_R_BIT : 0) |
            ((intWriteMask & 2) != 0 ? VK_COLOR_COMPONENT_G_BIT : 0) |
            ((intWriteMask & 4) != 0 ? VK_COLOR_COMPONENT_B_BIT : 0) |
            ((intWriteMask & 8) != 0 ? VK_COLOR_COMPONENT_A_BIT : 0);
        DE_ASSERT(blendAttachmentStates[integerAttachmentLocation].colorWriteMask != 0);
    }

    const VkPipelineColorBlendStateCreateInfo pipelineColorBlendStateInfo = {
        VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO, // VkStructureType sType;
        nullptr,                                                  // const void* pNext;
        (VkPipelineColorBlendStateCreateFlags)0,                  // VkPipelineColorBlendStateCreateFlags flags;
        VK_FALSE,                                                 // VkBool32 logicOpEnable;
        VK_LOGIC_OP_COPY,                                         // VkLogicOp logicOp;
        singleAttachment ? 1u : 4u,                               // uint32_t attachmentCount;
        blendAttachmentStates,    // const VkPipelineColorBlendAttachmentState* pAttachments;
        {0.0f, 0.0f, 0.0f, 0.0f}, // float blendConstants[4];
    };

    VkPipelineRenderingCreateInfo pipelineRenderingCreateInfoWithGarbage;
    std::vector<VkFormat> garbageFormats;

    if (garbageAttachment)
    {
        DE_ASSERT(pipelineRenderingCreateInfo);

        for (int i = 0; i < 10; i++)
            garbageFormats.push_back(VK_FORMAT_UNDEFINED);

        pipelineRenderingCreateInfoWithGarbage = *pipelineRenderingCreateInfo;
        // Just set a bunch of VK_FORMAT_UNDEFINED for garbage_color_attachment tests to make the validation happy.
        pipelineRenderingCreateInfoWithGarbage.colorAttachmentCount    = static_cast<uint32_t>(garbageFormats.size());
        pipelineRenderingCreateInfoWithGarbage.pColorAttachmentFormats = garbageFormats.data();
    }

    MovePtr<GraphicsPipelineWrapper> graphicsPipeline = MovePtr<GraphicsPipelineWrapper>(
        new GraphicsPipelineWrapper(vki, vk, physicalDevice, device, deviceExtensions, pipelineConstructionType, 0u));

    if (heapMappings)
    {
        if (!isConstructionTypeShaderObject(pipelineConstructionType))
            graphicsPipeline->setPipelineCreateFlags2(VK_PIPELINE_CREATE_2_DESCRIPTOR_HEAP_BIT_EXT);
        else
            graphicsPipeline->setShaderCreateFlags(VK_SHADER_CREATE_DESCRIPTOR_HEAP_BIT_EXT);

        graphicsPipeline->setFragmentShaderStagePnext(heapMappings);
    }

    graphicsPipeline.get()
        ->setMonolithicPipelineLayout(pipelineLayout)
        .setupVertexInputState(&vertexInputStateInfo, &pipelineInputAssemblyStateInfo)
        .setupPreRasterizationShaderState(
            viewports, scissors, pipelineLayout, renderPass, subpassNdx, vertexModule, &pipelineRasterizationStateInfo,
            ShaderWrapper(), ShaderWrapper(), ShaderWrapper(), nullptr, nullptr,
            garbageAttachment ? &pipelineRenderingCreateInfoWithGarbage : pipelineRenderingCreateInfo)
        .setupFragmentShaderState2(
            pipelineLayout, renderPass, subpassNdx, fragmentModule, 0, &pipelineDepthStencilStateInfo,
            &pipelineMultisampleStateInfo, nullptr, VK_NULL_HANDLE, {},
            renderingInputCreateInfo ? renderingInputCreateInfo : RenderingInputAttachmentIndexInfoWrapper())
        .setRenderingColorAttachmentsInfo(pipelineRenderingCreateInfo)
        .setupFragmentOutputState(renderPass, subpassNdx, &pipelineColorBlendStateInfo, &pipelineMultisampleStateInfo)
        .buildPipeline();

    return graphicsPipeline;
}

void logTestImages(Context &context, const TestParams &params, WorkingData &wd, const bool drawsToColor1,
                   const bool drawsToColor2, const bool drawsToColor3, const bool drawsToDepthStencil)
{
    const DeviceInterface &vk    = context.getDeviceInterface();
    const VkDevice device        = context.getDevice();
    MovePtr<Allocator> allocator = MovePtr<Allocator>(new SimpleAllocator(
        vk, device, getPhysicalDeviceMemoryProperties(context.getInstanceInterface(), context.getPhysicalDevice())));
    tcu::TestLog &log            = context.getTestContext().getLog();

    const uint32_t layerCount = params.getLayerCount();

    const VkDeviceSize bufferSize[4] = {
        wd.framebufferSize.x() * wd.framebufferSize.y() * layerCount *
            tcu::getPixelSize(mapVkFormat(params.floatColor1Format)),
        wd.framebufferSize.x() * wd.framebufferSize.y() * layerCount *
            tcu::getPixelSize(mapVkFormat(params.floatColor2Format)),
        wd.framebufferSize.x() * wd.framebufferSize.y() * layerCount *
            tcu::getPixelSize(mapVkFormat(params.intColorFormat)),
        wd.framebufferSize.x() * wd.framebufferSize.y() * layerCount *
            tcu::getPixelSize(mapVkFormat(params.depthStencilFormat)),
    };
    const Move<VkBuffer> buffer[5] = {
        makeBuffer(vk, device, bufferSize[0], VK_BUFFER_USAGE_TRANSFER_DST_BIT),
        makeBuffer(vk, device, bufferSize[1], VK_BUFFER_USAGE_TRANSFER_DST_BIT),
        makeBuffer(vk, device, bufferSize[2], VK_BUFFER_USAGE_TRANSFER_DST_BIT),
        makeBuffer(vk, device, bufferSize[3], VK_BUFFER_USAGE_TRANSFER_DST_BIT),
        makeBuffer(vk, device, bufferSize[3], VK_BUFFER_USAGE_TRANSFER_DST_BIT),
    };
    const MovePtr<Allocation> bufferAlloc[5] = {
        bindBuffer(vk, device, *allocator, *buffer[0], MemoryRequirement::HostVisible),
        bindBuffer(vk, device, *allocator, *buffer[1], MemoryRequirement::HostVisible),
        bindBuffer(vk, device, *allocator, *buffer[2], MemoryRequirement::HostVisible),
        bindBuffer(vk, device, *allocator, *buffer[3], MemoryRequirement::HostVisible),
        bindBuffer(vk, device, *allocator, *buffer[4], MemoryRequirement::HostVisible),
    };

    for (uint32_t bufferNdx = 0; bufferNdx < 5; ++bufferNdx)
        invalidateAlloc(vk, device, *bufferAlloc[bufferNdx]);

    const Unique<VkCommandPool> cmdPool(createCommandPool(vk, device, VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT,
                                                          context.getUniversalQueueFamilyIndex()));
    const Unique<VkCommandBuffer> cmdBuffer(makeCommandBuffer(vk, device, *cmdPool));

    beginCommandBuffer(vk, *cmdBuffer);

    const IVec2 size(wd.framebufferSize.x(), wd.framebufferSize.y());
    {
        if (drawsToColor1)
            copyImageToBuffer(vk, *cmdBuffer, *wd.getResolvedFloatColorImage1(params), *buffer[0], size,
                              VK_ACCESS_SHADER_WRITE_BIT, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, layerCount);
        if (drawsToColor2)
            copyImageToBuffer(vk, *cmdBuffer, *wd.getResolvedFloatColorImage2(params), *buffer[1], size,
                              VK_ACCESS_SHADER_WRITE_BIT, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, layerCount);
        if (drawsToColor3)
            copyImageToBuffer(vk, *cmdBuffer, *wd.getResolvedIntColorImage(params), *buffer[2], size,
                              VK_ACCESS_SHADER_WRITE_BIT, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, layerCount);

        VkImageLayout depthStencilLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;
        if (drawsToDepthStencil && isDepthFormat(params.depthStencilFormat))
        {
            copyImageToBuffer(vk, *cmdBuffer, *wd.getResolvedDepthStencilImage(params), *buffer[3], size,
                              VK_ACCESS_SHADER_WRITE_BIT, depthStencilLayout, layerCount,
                              getDepthStencilAspectFlags(params.depthStencilFormat), VK_IMAGE_ASPECT_DEPTH_BIT);
            depthStencilLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        }
        if (drawsToDepthStencil && isStencilFormat(params.depthStencilFormat))
        {
            copyImageToBuffer(vk, *cmdBuffer, *wd.getResolvedDepthStencilImage(params), *buffer[4], size,
                              VK_ACCESS_SHADER_WRITE_BIT, depthStencilLayout, layerCount,
                              getDepthStencilAspectFlags(params.depthStencilFormat), VK_IMAGE_ASPECT_STENCIL_BIT);
        }
    }

    endCommandBuffer(vk, *cmdBuffer);
    submitCommandsAndWait(vk, device, context.getUniversalQueue(), *cmdBuffer);

    // For the D32 depth formats, we specify the texture format directly as tcu::getEffectiveDepthStencilAccess assumes stencil data is interleaved.
    // For the D24 format however, we have to use tcu::getEffectiveDepthStencilAccess to correctly account for the 8-bit padding.
    const tcu::TextureFormat copiedDepthFormat = tcu::TextureFormat(
        tcu::TextureFormat::D,
        params.depthStencilFormat == VK_FORMAT_D16_UNORM ? tcu::TextureFormat::UNORM_INT16 : tcu::TextureFormat::FLOAT);
    const tcu::TextureFormat copiedStencilFormat =
        tcu::TextureFormat(tcu::TextureFormat::S, tcu::TextureFormat::UNSIGNED_INT8);

    const int layers = static_cast<int>(layerCount);

    const tcu::ConstPixelBufferAccess testImageData[5] = {
        {mapVkFormat(params.floatColor1Format), size.x(), size.y(), layers, bufferAlloc[0]->getHostPtr()},
        {mapVkFormat(params.floatColor2Format), size.x(), size.y(), layers, bufferAlloc[1]->getHostPtr()},
        {mapVkFormat(params.intColorFormat), size.x(), size.y(), layers, bufferAlloc[2]->getHostPtr()},
        {copiedDepthFormat, size.x(), size.y(), layers, bufferAlloc[3]->getHostPtr()},
        {copiedStencilFormat, size.x(), size.y(), layers, bufferAlloc[4]->getHostPtr()},
    };

    const tcu::ConstPixelBufferAccess testImageDataD24 = tcu::getEffectiveDepthStencilAccess(
        tcu::ConstPixelBufferAccess(mapVkFormat(params.depthStencilFormat), size.x(), size.y(), layers,
                                    bufferAlloc[3]->getHostPtr()),
        tcu::Sampler::MODE_DEPTH);

    const tcu::ConstPixelBufferAccess &depthImageData =
        params.depthStencilFormat == VK_FORMAT_D24_UNORM_S8_UINT ? testImageDataD24 : testImageData[3];

    log << tcu::TestLog::ImageSet("attachments", "attachments");
    for (uint32_t layerNdx = 0; layerNdx < layerCount; ++layerNdx)
    {
        const std::string type = layerCount > 1 ? " (layer " + de::toString(layerNdx) + ")" : "";
        const int layer        = static_cast<int>(layerNdx);

        if (drawsToColor1)
            log << tcu::TestLog::Image("Color attachment 1" + type, "Color attachment 1" + type,
                                       tcu::getSubregion(testImageData[0], 0, 0, layer, size.x(), size.y(), 1));
        if (drawsToColor2)
            log << tcu::TestLog::Image("Color attachment 2" + type, "Color attachment 2" + type,
                                       tcu::getSubregion(testImageData[1], 0, 0, layer, size.x(), size.y(), 1));
        if (drawsToColor3)
            log << tcu::TestLog::Image("Color attachment 3" + type, "Color attachment 3" + type,
                                       tcu::getSubregion(testImageData[2], 0, 0, layer, size.x(), size.y(), 1));
        if (isDepthFormat(params.depthStencilFormat))
            log << tcu::TestLog::Image("Depth attachment" + type, "Depth attachment" + type,
                                       tcu::getSubregion(depthImageData, 0, 0, layer, size.x(), size.y(), 1));
        if (isStencilFormat(params.depthStencilFormat))
            log << tcu::TestLog::Image("Stencil attachment" + type, "Stencil attachment" + type,
                                       tcu::getSubregion(testImageData[4], 0, 0, layer, size.x(), size.y(), 1));
    }
    log << tcu::TestLog::EndImageSet;
}

void logVerifyImages(Context &context, const TestParams &params, WorkingData &wd, const bool drawsToColor1,
                     const bool drawsToColor2, const bool drawsToColor3, const bool drawsToDepthStencil)
{
    const DeviceInterface &vk    = context.getDeviceInterface();
    const VkDevice device        = context.getDevice();
    MovePtr<Allocator> allocator = MovePtr<Allocator>(new SimpleAllocator(
        vk, device, getPhysicalDeviceMemoryProperties(context.getInstanceInterface(), context.getPhysicalDevice())));
    tcu::TestLog &log            = context.getTestContext().getLog();

    const uint32_t layerCount     = params.getLayerCount();
    const uint32_t verifyLayers   = 5 * layerCount;
    const VkDeviceSize bufferSize = wd.framebufferSize.x() * wd.framebufferSize.y() * verifyLayers *
                                    tcu::getPixelSize(mapVkFormat(VK_FORMAT_R8G8B8A8_UNORM));
    const Move<VkBuffer> buffer           = makeBuffer(vk, device, bufferSize, VK_BUFFER_USAGE_TRANSFER_DST_BIT);
    const MovePtr<Allocation> bufferAlloc = bindBuffer(vk, device, *allocator, *buffer, MemoryRequirement::HostVisible);

    invalidateAlloc(vk, device, *bufferAlloc);

    const Unique<VkCommandPool> cmdPool(createCommandPool(vk, device, VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT,
                                                          context.getUniversalQueueFamilyIndex()));
    const Unique<VkCommandBuffer> cmdBuffer(makeCommandBuffer(vk, device, *cmdPool));

    beginCommandBuffer(vk, *cmdBuffer);

    copyImageToBuffer(vk, *cmdBuffer, *wd.verify.image, *buffer, IVec2(wd.framebufferSize.x(), wd.framebufferSize.y()),
                      VK_ACCESS_SHADER_WRITE_BIT, VK_IMAGE_LAYOUT_GENERAL, verifyLayers);

    endCommandBuffer(vk, *cmdBuffer);
    submitCommandsAndWait(vk, device, context.getUniversalQueue(), *cmdBuffer);

    const tcu::ConstPixelBufferAccess verifyImageData(mapVkFormat(VK_FORMAT_R8G8B8A8_UNORM), wd.framebufferSize.x(),
                                                      wd.framebufferSize.y(), verifyLayers, bufferAlloc->getHostPtr());

    log << tcu::TestLog::ImageSet("attachment error mask", "attachment error mask");
    for (uint32_t layerNdx = 0; layerNdx < layerCount; ++layerNdx)
    {
        const std::string type = layerCount > 1 ? " (layer " + de::toString(layerNdx) + ")" : "";
        const int layerBase    = static_cast<int>(5 * layerNdx);

        if (drawsToColor1)
            log << tcu::TestLog::Image("ErrorMask color attachment 1" + type, "Error mask color attachment 1" + type,
                                       tcu::getSubregion(verifyImageData, 0, 0, layerBase + 0, wd.framebufferSize.x(),
                                                         wd.framebufferSize.y(), 1));
        if (drawsToColor2)
            log << tcu::TestLog::Image("ErrorMask color attachment 2" + type, "Error mask color attachment 2" + type,
                                       tcu::getSubregion(verifyImageData, 0, 0, layerBase + 1, wd.framebufferSize.x(),
                                                         wd.framebufferSize.y(), 1));
        if (drawsToColor3)
            log << tcu::TestLog::Image("ErrorMask color attachment 3" + type, "Error mask color attachment 3" + type,
                                       tcu::getSubregion(verifyImageData, 0, 0, layerBase + 2, wd.framebufferSize.x(),
                                                         wd.framebufferSize.y(), 1));
        if (drawsToDepthStencil && isDepthFormat(params.depthStencilFormat))
            log << tcu::TestLog::Image("ErrorMask depth attachment" + type, "Error mask depth attachment" + type,
                                       tcu::getSubregion(verifyImageData, 0, 0, layerBase + 3, wd.framebufferSize.x(),
                                                         wd.framebufferSize.y(), 1));
        if (drawsToDepthStencil && isStencilFormat(params.depthStencilFormat))
            log << tcu::TestLog::Image("ErrorMask stencil attachment" + type, "Error mask stencil attachment" + type,
                                       tcu::getSubregion(verifyImageData, 0, 0, layerBase + 4, wd.framebufferSize.x(),
                                                         wd.framebufferSize.y(), 1));
    }
    log << tcu::TestLog::EndImageSet;
}

bool checkAndReportError(Context &context, const uint32_t verifiedPixelCount, const uint32_t expectedPixelCount,
                         const std::string &attachment)
{
    tcu::TestLog &log = context.getTestContext().getLog();

    bool passed = verifiedPixelCount == expectedPixelCount;

    if (passed)
        log << tcu::TestLog::Message << "Verification passed for " << attachment << tcu::TestLog::EndMessage;
    else
        log << tcu::TestLog::Message << "Verification failed for " << attachment << " for "
            << (expectedPixelCount - verifiedPixelCount) << " pixel(s)" << tcu::TestLog::EndMessage;

    return passed;
}

void checkSampleRequirements(Context &context, const VkSampleCountFlagBits numSamples, const bool checkColor,
                             const bool checkDepth, const bool checkStencil)
{
    const VkPhysicalDeviceLimits &limits = context.getDeviceProperties().limits;

    if (checkColor && (limits.framebufferColorSampleCounts & numSamples) == 0u)
        TCU_THROW(NotSupportedError, "framebufferColorSampleCounts: sample count not supported");

    if (checkDepth && (limits.framebufferDepthSampleCounts & numSamples) == 0u)
        TCU_THROW(NotSupportedError, "framebufferDepthSampleCounts: sample count not supported");

    if (checkStencil && (limits.framebufferStencilSampleCounts & numSamples) == 0u)
        TCU_THROW(NotSupportedError, "framebufferStencilSampleCounts: sample count not supported");
}

void checkImageRequirements(Context &context, const VkFormat format, const VkFormatFeatureFlags requiredFeatureFlags,
                            const VkImageUsageFlags requiredUsageFlags, const VkSampleCountFlagBits requiredSampleCount,
                            const uint32_t requiredArrayLayers, VkImageFormatProperties &imageProperties)
{
    const InstanceInterface &vki          = context.getInstanceInterface();
    const VkPhysicalDevice physicalDevice = context.getPhysicalDevice();

    const VkFormatProperties formatProperties = getPhysicalDeviceFormatProperties(vki, physicalDevice, format);

    if ((formatProperties.optimalTilingFeatures & requiredFeatureFlags) != requiredFeatureFlags)
        TCU_THROW(NotSupportedError, (de::toString(format) + ": format features not supported").c_str());

    const VkImageCreateFlags createFlags = requiredSampleCount == VK_SAMPLE_COUNT_1_BIT ?
                                               VK_IMAGE_CREATE_MULTISAMPLED_RENDER_TO_SINGLE_SAMPLED_BIT_EXT :
                                               0;

    const VkResult result =
        vki.getPhysicalDeviceImageFormatProperties(physicalDevice, format, VK_IMAGE_TYPE_2D, VK_IMAGE_TILING_OPTIMAL,
                                                   requiredUsageFlags, createFlags, &imageProperties);

    if (result == VK_ERROR_FORMAT_NOT_SUPPORTED)
        TCU_THROW(NotSupportedError, (de::toString(format) + ": format not supported").c_str());

    if ((imageProperties.sampleCounts & requiredSampleCount) != requiredSampleCount)
        TCU_THROW(NotSupportedError, (de::toString(format) + ": sample count not supported").c_str());

    if (imageProperties.maxArrayLayers < requiredArrayLayers)
        TCU_THROW(NotSupportedError, (de::toString(format) + ": array layer count not supported").c_str());
}

bool checkCubeImageRequirements(Context &context, const VkFormat format, const VkImageUsageFlags requiredUsageFlags,
                                const VkSampleCountFlagBits requiredSampleCount, std::string &msg)
{
    const InstanceInterface &vki          = context.getInstanceInterface();
    const VkPhysicalDevice physicalDevice = context.getPhysicalDevice();

    VkImageCreateFlags createFlags = VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT;
    if (requiredSampleCount == VK_SAMPLE_COUNT_1_BIT)
        createFlags |= VK_IMAGE_CREATE_MULTISAMPLED_RENDER_TO_SINGLE_SAMPLED_BIT_EXT;

    VkImageFormatProperties imageProperties;
    const VkResult result =
        vki.getPhysicalDeviceImageFormatProperties(physicalDevice, format, VK_IMAGE_TYPE_2D, VK_IMAGE_TILING_OPTIMAL,
                                                   requiredUsageFlags, createFlags, &imageProperties);

    if (result == VK_ERROR_FORMAT_NOT_SUPPORTED)
    {
        msg = "vkGetPhysicalDeviceImageFormatProperties() returned VK_ERROR_FORMAT_NOT_SUPPORTED after "
              "adding VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT flag for format ";
        msg += getFormatName(format);
        return false;
    }

    if (imageProperties.sampleCounts == VK_SAMPLE_COUNT_1_BIT)
    {
        msg = "vkGetPhysicalDeviceImageFormatProperties() returned only VK_SAMPLE_COUNT_1_BIT in sampleCounts after "
              "adding VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT flag for format ";
        msg += getFormatName(format);
        return false;
    }

    return true;
}

TestObjects::TestObjects(Context &contextIn)
    : cmdPool(createCommandPool(contextIn.getDeviceInterface(), contextIn.getDevice(),
                                VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT,
                                contextIn.getUniversalQueueFamilyIndex()))
    , cmdBuffer(makeCommandBuffer(contextIn.getDeviceInterface(), contextIn.getDevice(), *cmdPool))
    , context(contextIn)
{
}

void TestObjects::beginCommandBuffer()
{
    const DeviceInterface &vk = context.getDeviceInterface();

    vk::beginCommandBuffer(vk, *cmdBuffer);
}

void TestObjects::submitCommandsAndWait()
{
    const DeviceInterface &vk = context.getDeviceInterface();
    const VkDevice device     = context.getDevice();

    VK_CHECK(vk.endCommandBuffer(*cmdBuffer));
    vk::submitCommandsAndWait(vk, device, context.getUniversalQueue(), *cmdBuffer);
}

void initializeAttachments(const TestParams &params, WorkingData &wd, std::vector<VkImage> &images,
                           std::vector<VkImageView> &attachments, const size_t passNdx, int32_t attachmentNdxes[8])
{
    const bool includeAll = passNdx >= params.perPass.size();
    int32_t currentNdx    = 0;

    // Output attachments
    if (includeAll || params.usesColor1InPass(passNdx))
    {
        images.push_back(wd.floatColor1.image.get());
        attachments.push_back(wd.floatColor1.view.get());
        attachmentNdxes[0] = currentNdx++;
    }
    if (includeAll || params.usesColor2InPass(passNdx))
    {
        images.push_back(wd.floatColor2.image.get());
        attachments.push_back(wd.floatColor2.view.get());
        attachmentNdxes[1] = currentNdx++;
    }
    if (includeAll || params.usesColor3InPass(passNdx))
    {
        images.push_back(wd.intColor.image.get());
        attachments.push_back(wd.intColor.view.get());
        attachmentNdxes[2] = currentNdx++;
    }
    if (includeAll || params.usesDepthStencilInPass(passNdx))
    {
        images.push_back(wd.depthStencil.image.get());
        attachments.push_back(wd.depthStencil.view.get());
        attachmentNdxes[3] = currentNdx++;
    }

    // Resolve attachments
    if (params.numFloatColor1Samples != VK_SAMPLE_COUNT_1_BIT && (includeAll || params.usesColor1InPass(passNdx)))
    {
        images.push_back(wd.floatResolve1.image.get());
        attachments.push_back(wd.floatResolve1.view.get());
        attachmentNdxes[4] = currentNdx++;
    }
    if (params.numFloatColor2Samples != VK_SAMPLE_COUNT_1_BIT && (includeAll || params.usesColor2InPass(passNdx)))
    {
        images.push_back(wd.floatResolve2.image.get());
        attachments.push_back(wd.floatResolve2.view.get());
        attachmentNdxes[5] = currentNdx++;
    }
    if (params.numIntColorSamples != VK_SAMPLE_COUNT_1_BIT && (includeAll || params.usesColor3InPass(passNdx)))
    {
        images.push_back(wd.intResolve.image.get());
        attachments.push_back(wd.intResolve.view.get());
        attachmentNdxes[6] = currentNdx++;
    }
    if (params.numDepthStencilSamples != VK_SAMPLE_COUNT_1_BIT &&
        (includeAll || params.usesDepthStencilInPass(passNdx)))
    {
        images.push_back(wd.depthStencilResolve.image.get());
        attachments.push_back(wd.depthStencilResolve.view.get());
        attachmentNdxes[7] = currentNdx++;
    }
}

void initializeAttachmentDescriptions(const TestParams &params, std::vector<VkAttachmentDescription2> &descs,
                                      const bool preCleared, const int32_t attachmentNdxes[8],
                                      uint32_t &attachmentUseMask, bool preTransitioned = false)
{
    // The attachments are either cleared already or should be cleared now.  If an attachment was used in a previous render pass,
    // it will override these values to always LOAD and use the SHADER_READ_ONLY layout.  It's SHADER_READ_ONLY because final layout
    // is always that for simplicity.
    const VkAttachmentLoadOp loadOp = preCleared ? VK_ATTACHMENT_LOAD_OP_LOAD : VK_ATTACHMENT_LOAD_OP_CLEAR;
    const VkImageLayout preClearedColorLayout =
        (preTransitioned ? VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL : VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    const VkImageLayout preClearedDSLayout =
        (preTransitioned ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL : VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    const VkImageLayout initialLayoutColor = (preCleared ? preClearedColorLayout : VK_IMAGE_LAYOUT_UNDEFINED);
    const VkImageLayout initialLayoutDS    = (preCleared ? preClearedDSLayout : VK_IMAGE_LAYOUT_UNDEFINED);

    // Output attachments
    if (attachmentNdxes[0] >= 0)
    {
        descs.push_back(VkAttachmentDescription2{
            VK_STRUCTURE_TYPE_ATTACHMENT_DESCRIPTION_2, // VkStructureType                  sType;
            nullptr,                                    // const void*                      pNext;
            (VkAttachmentDescriptionFlags)0,            // VkAttachmentDescriptionFlags flags;
            params.floatColor1Format,                   // VkFormat format;
            params.numFloatColor1Samples,               // VkSampleCountFlagBits samples;
            (attachmentUseMask & (1 << 0)) != 0 ? VK_ATTACHMENT_LOAD_OP_LOAD : loadOp, // VkAttachmentLoadOp loadOp;
            VK_ATTACHMENT_STORE_OP_STORE,                                              // VkAttachmentStoreOp storeOp;
            VK_ATTACHMENT_LOAD_OP_DONT_CARE,  // VkAttachmentLoadOp stencilLoadOp;
            VK_ATTACHMENT_STORE_OP_DONT_CARE, // VkAttachmentStoreOp stencilStoreOp;
            (attachmentUseMask & (1 << 0)) != 0 ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL :
                                                  initialLayoutColor, // VkImageLayout initialLayout;
            VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL                  // VkImageLayout finalLayout;
        });
        attachmentUseMask |= 1 << 0;
    }

    if (attachmentNdxes[1] >= 0)
    {
        descs.push_back(VkAttachmentDescription2{
            VK_STRUCTURE_TYPE_ATTACHMENT_DESCRIPTION_2, // VkStructureType                  sType;
            nullptr,                                    // const void*                      pNext;
            (VkAttachmentDescriptionFlags)0,            // VkAttachmentDescriptionFlags flags;
            params.floatColor2Format,                   // VkFormat format;
            params.numFloatColor2Samples,               // VkSampleCountFlagBits samples;
            (attachmentUseMask & (1 << 1)) != 0 ? VK_ATTACHMENT_LOAD_OP_LOAD : loadOp, // VkAttachmentLoadOp loadOp;
            VK_ATTACHMENT_STORE_OP_STORE,                                              // VkAttachmentStoreOp storeOp;
            VK_ATTACHMENT_LOAD_OP_DONT_CARE,  // VkAttachmentLoadOp stencilLoadOp;
            VK_ATTACHMENT_STORE_OP_DONT_CARE, // VkAttachmentStoreOp stencilStoreOp;
            (attachmentUseMask & (1 << 1)) != 0 ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL :
                                                  initialLayoutColor, // VkImageLayout initialLayout;
            VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL                  // VkImageLayout finalLayout;
        });
        attachmentUseMask |= 1 << 1;
    }

    if (attachmentNdxes[2] >= 0)
    {
        descs.push_back(VkAttachmentDescription2{
            VK_STRUCTURE_TYPE_ATTACHMENT_DESCRIPTION_2, // VkStructureType                  sType;
            nullptr,                                    // const void*                      pNext;
            (VkAttachmentDescriptionFlags)0,            // VkAttachmentDescriptionFlags flags;
            params.intColorFormat,                      // VkFormat format;
            params.numIntColorSamples,                  // VkSampleCountFlagBits samples;
            (attachmentUseMask & (1 << 2)) != 0 ? VK_ATTACHMENT_LOAD_OP_LOAD : loadOp, // VkAttachmentLoadOp loadOp;
            VK_ATTACHMENT_STORE_OP_STORE,                                              // VkAttachmentStoreOp storeOp;
            VK_ATTACHMENT_LOAD_OP_DONT_CARE,  // VkAttachmentLoadOp stencilLoadOp;
            VK_ATTACHMENT_STORE_OP_DONT_CARE, // VkAttachmentStoreOp stencilStoreOp;
            (attachmentUseMask & (1 << 2)) != 0 ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL :
                                                  initialLayoutColor, // VkImageLayout initialLayout;
            VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL                  // VkImageLayout finalLayout;
        });
        attachmentUseMask |= 1 << 2;
    }

    if (attachmentNdxes[3] >= 0)
    {
        descs.push_back(VkAttachmentDescription2{
            VK_STRUCTURE_TYPE_ATTACHMENT_DESCRIPTION_2, // VkStructureType                  sType;
            nullptr,                                    // const void*                      pNext;
            (VkAttachmentDescriptionFlags)0,            // VkAttachmentDescriptionFlags flags;
            params.depthStencilFormat,                  // VkFormat format;
            params.numDepthStencilSamples,              // VkSampleCountFlagBits samples;
            (attachmentUseMask & (1 << 3)) != 0 ? VK_ATTACHMENT_LOAD_OP_LOAD : loadOp, // VkAttachmentLoadOp loadOp;
            VK_ATTACHMENT_STORE_OP_STORE,                                              // VkAttachmentStoreOp storeOp;
            (attachmentUseMask & (1 << 3)) != 0 ? VK_ATTACHMENT_LOAD_OP_LOAD :
                                                  loadOp, // VkAttachmentLoadOp stencilLoadOp;
            VK_ATTACHMENT_STORE_OP_STORE,                 // VkAttachmentStoreOp stencilStoreOp;
            (attachmentUseMask & (1 << 3)) != 0 ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL :
                                                  initialLayoutDS, // VkImageLayout initialLayout;
            VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL        // VkImageLayout finalLayout;
        });
        attachmentUseMask |= 1 << 3;
    }

    // Resolve attachments
    if (attachmentNdxes[4] >= 0)
        descs.push_back(VkAttachmentDescription2{
            VK_STRUCTURE_TYPE_ATTACHMENT_DESCRIPTION_2, // VkStructureType                  sType;
            nullptr,                                    // const void*                      pNext;
            (VkAttachmentDescriptionFlags)0,            // VkAttachmentDescriptionFlags flags;
            params.floatColor1Format,                   // VkFormat format;
            VK_SAMPLE_COUNT_1_BIT,                      // VkSampleCountFlagBits samples;
            VK_ATTACHMENT_LOAD_OP_DONT_CARE,            // VkAttachmentLoadOp loadOp;
            VK_ATTACHMENT_STORE_OP_STORE,               // VkAttachmentStoreOp storeOp;
            VK_ATTACHMENT_LOAD_OP_DONT_CARE,            // VkAttachmentLoadOp stencilLoadOp;
            VK_ATTACHMENT_STORE_OP_DONT_CARE,           // VkAttachmentStoreOp stencilStoreOp;
            VK_IMAGE_LAYOUT_UNDEFINED,                  // VkImageLayout initialLayout;
            VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL    // VkImageLayout finalLayout;
        });

    if (attachmentNdxes[5] >= 0)
        descs.push_back(VkAttachmentDescription2{
            VK_STRUCTURE_TYPE_ATTACHMENT_DESCRIPTION_2, // VkStructureType                  sType;
            nullptr,                                    // const void*                      pNext;
            (VkAttachmentDescriptionFlags)0,            // VkAttachmentDescriptionFlags flags;
            params.floatColor2Format,                   // VkFormat format;
            VK_SAMPLE_COUNT_1_BIT,                      // VkSampleCountFlagBits samples;
            VK_ATTACHMENT_LOAD_OP_DONT_CARE,            // VkAttachmentLoadOp loadOp;
            VK_ATTACHMENT_STORE_OP_STORE,               // VkAttachmentStoreOp storeOp;
            VK_ATTACHMENT_LOAD_OP_DONT_CARE,            // VkAttachmentLoadOp stencilLoadOp;
            VK_ATTACHMENT_STORE_OP_DONT_CARE,           // VkAttachmentStoreOp stencilStoreOp;
            VK_IMAGE_LAYOUT_UNDEFINED,                  // VkImageLayout initialLayout;
            VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL    // VkImageLayout finalLayout;
        });

    if (attachmentNdxes[6] >= 0)
        descs.push_back(VkAttachmentDescription2{
            VK_STRUCTURE_TYPE_ATTACHMENT_DESCRIPTION_2, // VkStructureType                  sType;
            nullptr,                                    // const void*                      pNext;
            (VkAttachmentDescriptionFlags)0,            // VkAttachmentDescriptionFlags flags;
            params.intColorFormat,                      // VkFormat format;
            VK_SAMPLE_COUNT_1_BIT,                      // VkSampleCountFlagBits samples;
            VK_ATTACHMENT_LOAD_OP_DONT_CARE,            // VkAttachmentLoadOp loadOp;
            VK_ATTACHMENT_STORE_OP_STORE,               // VkAttachmentStoreOp storeOp;
            VK_ATTACHMENT_LOAD_OP_DONT_CARE,            // VkAttachmentLoadOp stencilLoadOp;
            VK_ATTACHMENT_STORE_OP_DONT_CARE,           // VkAttachmentStoreOp stencilStoreOp;
            VK_IMAGE_LAYOUT_UNDEFINED,                  // VkImageLayout initialLayout;
            VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL    // VkImageLayout finalLayout;
        });

    if (attachmentNdxes[7] >= 0)
        descs.push_back(VkAttachmentDescription2{
            VK_STRUCTURE_TYPE_ATTACHMENT_DESCRIPTION_2,     // VkStructureType                  sType;
            nullptr,                                        // const void*                      pNext;
            (VkAttachmentDescriptionFlags)0,                // VkAttachmentDescriptionFlags flags;
            params.depthStencilFormat,                      // VkFormat format;
            VK_SAMPLE_COUNT_1_BIT,                          // VkSampleCountFlagBits samples;
            VK_ATTACHMENT_LOAD_OP_DONT_CARE,                // VkAttachmentLoadOp loadOp;
            VK_ATTACHMENT_STORE_OP_STORE,                   // VkAttachmentStoreOp storeOp;
            VK_ATTACHMENT_LOAD_OP_DONT_CARE,                // VkAttachmentLoadOp stencilLoadOp;
            VK_ATTACHMENT_STORE_OP_STORE,                   // VkAttachmentStoreOp stencilStoreOp;
            VK_IMAGE_LAYOUT_UNDEFINED,                      // VkImageLayout initialLayout;
            VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL // VkImageLayout finalLayout;
        });
}

enum class ResolveUse
{
    Auto,
    AsInput,
};

void initializeRenderingAttachmentInfos(const TestParams &params, WorkingData &wd,
                                        std::vector<VkRenderingAttachmentInfo> &colorAttachmentInfos,
                                        VkRenderingAttachmentInfo &depthStencilAttachmentInfo,
                                        std::vector<VkFormat> &colorAttachmentFormats, const int32_t attachmentNdxes[8],
                                        uint32_t &attachmentUseMask, uint32_t passNdx, ResolveUse resolveUse)
{
    // The attachments are either cleared already or should be cleared now. If an attachment was used in a previous render pass,
    // it will override these values to always LOAD and use the SHADER_READ_ONLY layout. It's SHADER_READ_ONLY because final layout
    // is always that for simplicity.
    //
    // For the resolveUsedAsInput tests, use LOAD_OP_DONT_CARE because the MSAA data is populated
    // from the resolve attachment.
    const bool resolveUsedAsInput = resolveUse == ResolveUse::AsInput;
    const VkAttachmentLoadOp loadOp =
        params.clearBeforeRenderPass ?
            resolveUsedAsInput ? VK_ATTACHMENT_LOAD_OP_DONT_CARE : VK_ATTACHMENT_LOAD_OP_LOAD :
            VK_ATTACHMENT_LOAD_OP_CLEAR;
    const TestParams::PerPass &perPass = params.perPass[passNdx];

    const VkRenderingAttachmentInfo emptyRenderingAttachmentInfo = {
        VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO, // VkStructureType            sType
        nullptr,                                     // const void*                pNext
        VK_NULL_HANDLE,                              // VkImageView                imageView
        VK_IMAGE_LAYOUT_UNDEFINED,                   // VkImageLayout            imageLayout
        VK_RESOLVE_MODE_NONE,                        // VkResolveModeFlagBits    resolveMode
        VK_NULL_HANDLE,                              // VkImageView                resolveImageView
        VK_IMAGE_LAYOUT_UNDEFINED,                   // VkImageLayout            resolveImageLayout
        VK_ATTACHMENT_LOAD_OP_DONT_CARE,             // VkAttachmentLoadOp        loadOp
        VK_ATTACHMENT_STORE_OP_DONT_CARE,            // VkAttachmentStoreOp        storeOp
        params.clearValues[0]                        // VkClearValue                clearValue
    };

    for (auto &colorAttachmentInfo : colorAttachmentInfos)
    {
        colorAttachmentInfo = emptyRenderingAttachmentInfo;
    }

    // Output attachments
    if (attachmentNdxes[0] >= 0)
    {
        VkRenderingAttachmentInfo renderingAttachmentInfo = {
            VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO, // VkStructureType            sType
            nullptr,                                     // const void*                pNext
            wd.floatColor1.view.get(),                   // VkImageView                imageView
            wd.colorLayout,                              // VkImageLayout            imageLayout
            VK_RESOLVE_MODE_NONE,                        // VkResolveModeFlagBits    resolveMode
            VK_NULL_HANDLE,                              // VkImageView                resolveImageView
            VK_IMAGE_LAYOUT_UNDEFINED,                   // VkImageLayout            resolveImageLayout
            (attachmentUseMask & (1 << 0)) != 0 ? VK_ATTACHMENT_LOAD_OP_LOAD :
                                                  loadOp, // VkAttachmentLoadOp        loadOp
            VK_ATTACHMENT_STORE_OP_STORE,                 // VkAttachmentStoreOp        storeOp
            params.clearValues[0]                         // VkClearValue                clearValue
        };

        // Enable resolve image if it's used.
        if (!resolveUsedAsInput)
        {
            if (attachmentNdxes[4] >= 0)
            {
                renderingAttachmentInfo.resolveMode        = VK_RESOLVE_MODE_AVERAGE_BIT;
                renderingAttachmentInfo.resolveImageView   = wd.floatResolve1.view.get();
                renderingAttachmentInfo.resolveImageLayout = wd.resolveColorLayout;
            }
            else if (params.numFloatColor1Samples == VK_SAMPLE_COUNT_1_BIT)
            {
                renderingAttachmentInfo.resolveMode = VK_RESOLVE_MODE_AVERAGE_BIT;
            }
        }

        colorAttachmentInfos[perPass.floatColor1Location]   = renderingAttachmentInfo;
        colorAttachmentFormats[perPass.floatColor1Location] = params.floatColor1Format;
        attachmentUseMask |= 1 << 0;
    }

    if (attachmentNdxes[1] >= 0)
    {
        VkRenderingAttachmentInfo renderingAttachmentInfo = {
            VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO, // VkStructureType            sType
            nullptr,                                     // const void*                pNext
            wd.floatColor2.view.get(),                   // VkImageView                imageView
            wd.colorLayout,                              // VkImageLayout            imageLayout
            VK_RESOLVE_MODE_NONE,                        // VkResolveModeFlagBits    resolveMode
            VK_NULL_HANDLE,                              // VkImageView                resolveImageView
            VK_IMAGE_LAYOUT_UNDEFINED,                   // VkImageLayout            resolveImageLayout
            (attachmentUseMask & (1 << 1)) != 0 ? VK_ATTACHMENT_LOAD_OP_LOAD :
                                                  loadOp, // VkAttachmentLoadOp        loadOp
            VK_ATTACHMENT_STORE_OP_STORE,                 // VkAttachmentStoreOp        storeOp
            params.clearValues[1]                         // VkClearValue                clearValue
        };

        if (!resolveUsedAsInput)
        {
            if (attachmentNdxes[5] >= 0)
            {
                renderingAttachmentInfo.resolveMode        = VK_RESOLVE_MODE_AVERAGE_BIT;
                renderingAttachmentInfo.resolveImageView   = wd.floatResolve2.view.get();
                renderingAttachmentInfo.resolveImageLayout = wd.resolveColorLayout;
            }
            else if (params.numFloatColor2Samples == VK_SAMPLE_COUNT_1_BIT)
            {
                renderingAttachmentInfo.resolveMode = VK_RESOLVE_MODE_AVERAGE_BIT;
            }
        }

        colorAttachmentInfos[perPass.floatColor2Location]   = renderingAttachmentInfo;
        colorAttachmentFormats[perPass.floatColor2Location] = params.floatColor2Format;
        attachmentUseMask |= 1 << 1;
    }

    if (attachmentNdxes[2] >= 0)
    {
        VkRenderingAttachmentInfo renderingAttachmentInfo = {
            VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO, // VkStructureType            sType
            nullptr,                                     // const void*                pNext
            wd.intColor.view.get(),                      // VkImageView                imageView
            wd.colorLayout,                              // VkImageLayout            imageLayout
            VK_RESOLVE_MODE_NONE,                        // VkResolveModeFlagBits    resolveMode
            VK_NULL_HANDLE,                              // VkImageView                resolveImageView
            VK_IMAGE_LAYOUT_UNDEFINED,                   // VkImageLayout            resolveImageLayout
            (attachmentUseMask & (1 << 2)) != 0 ? VK_ATTACHMENT_LOAD_OP_LOAD :
                                                  loadOp, // VkAttachmentLoadOp        loadOp
            VK_ATTACHMENT_STORE_OP_STORE,                 // VkAttachmentStoreOp        storeOp
            params.clearValues[2]                         // VkClearValue                clearValue
        };

        if (!resolveUsedAsInput)
        {
            if (attachmentNdxes[6] >= 0)
            {
                renderingAttachmentInfo.resolveMode        = VK_RESOLVE_MODE_SAMPLE_ZERO_BIT;
                renderingAttachmentInfo.resolveImageView   = wd.intResolve.view.get();
                renderingAttachmentInfo.resolveImageLayout = wd.resolveColorLayout;
            }
            else if (params.numIntColorSamples == VK_SAMPLE_COUNT_1_BIT)
            {
                renderingAttachmentInfo.resolveMode = VK_RESOLVE_MODE_SAMPLE_ZERO_BIT;
            }
        }

        colorAttachmentInfos[perPass.intColorLocation]   = renderingAttachmentInfo;
        colorAttachmentFormats[perPass.intColorLocation] = params.intColorFormat;
        attachmentUseMask |= 1 << 2;
    }

    if (attachmentNdxes[3] >= 0)
    {

        VkRenderingAttachmentInfo renderingAttachmentInfo = {
            VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO, // VkStructureType            sType
            nullptr,                                     // const void*                pNext
            wd.depthStencil.view.get(),                  // VkImageView                imageView
            wd.depthStencilLayout,                       // VkImageLayout            imageLayout
            VK_RESOLVE_MODE_NONE,                        // VkResolveModeFlagBits    resolveMode
            VK_NULL_HANDLE,                              // VkImageView                resolveImageView
            VK_IMAGE_LAYOUT_UNDEFINED,                   // VkImageLayout            resolveImageLayout
            (attachmentUseMask & (1 << 3)) != 0 ? VK_ATTACHMENT_LOAD_OP_LOAD :
                                                  loadOp, // VkAttachmentLoadOp        loadOp
            VK_ATTACHMENT_STORE_OP_STORE,                 // VkAttachmentStoreOp        storeOp
            params.clearValues[3]                         // VkClearValue                clearValue
        };

        if (!resolveUsedAsInput)
        {
            if (attachmentNdxes[7] >= 0)
            {
                renderingAttachmentInfo.resolveMode        = params.perPass[passNdx].depthStencilResolveMode;
                renderingAttachmentInfo.resolveImageView   = wd.depthStencilResolve.view.get();
                renderingAttachmentInfo.resolveImageLayout = wd.resolveDepthStencilLayout;
            }
            else if (params.numDepthStencilSamples == VK_SAMPLE_COUNT_1_BIT)
            {
                renderingAttachmentInfo.resolveMode = params.perPass[passNdx].depthStencilResolveMode;
            }
        }

        depthStencilAttachmentInfo = renderingAttachmentInfo;
        attachmentUseMask |= 1 << 3;
    }
}

void initResolveImageLayouts(Context &context, const TestParams &params, WorkingData &wd, TestObjects &testObjects)
{
    const DeviceInterface &vk                                 = context.getDeviceInterface();
    const VkImageMemoryBarrier imageBarrierTemplatePreCleared = {
        VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, // VkStructureType            sType
        nullptr,                                // const void*                pNext
        VK_ACCESS_TRANSFER_WRITE_BIT,           // VkAccessFlags              srcAccessMask;
        VK_ACCESS_INPUT_ATTACHMENT_READ_BIT,    // VkAccessFlags            dstAccessMask
        VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,   // VkImageLayout              oldLayout;
        wd.resolveColorLayout,                  // VkImageLayout            newLayout
        VK_QUEUE_FAMILY_IGNORED,                // uint32_t                    srcQueueFamilyIndex
        VK_QUEUE_FAMILY_IGNORED,                // uint32_t                    dstQueueFamilyIndex
        VK_NULL_HANDLE,                         // VkImage                    image
        makeImageSubresourceRange(VK_IMAGE_ASPECT_COLOR_BIT, 0u, 1u, 0u,
                                  1u), // VkImageSubresourceRange    subresourceRange
    };

    const VkImageMemoryBarrier imageBarrierTemplateUndefined = {
        VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, // VkStructureType            sType
        nullptr,                                // const void*                pNext
        0,                                      // VkAccessFlags              srcAccessMask;
        VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
            VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT, // VkAccessFlags            dstAccessMask
        VK_IMAGE_LAYOUT_UNDEFINED,                        // VkImageLayout              oldLayout;
        wd.resolveColorLayout,                            // VkImageLayout            newLayout
        VK_QUEUE_FAMILY_IGNORED,                          // uint32_t                    srcQueueFamilyIndex
        VK_QUEUE_FAMILY_IGNORED,                          // uint32_t                    dstQueueFamilyIndex
        VK_NULL_HANDLE,                                   // VkImage                    image
        makeImageSubresourceRange(VK_IMAGE_ASPECT_COLOR_BIT, 0u, 1u, 0u,
                                  params.getLayerCount()), // VkImageSubresourceRange    subresourceRange
    };

    auto issueBarriers = [&](bool clearedAndUnresolveSource)
    {
        std::vector<VkImageMemoryBarrier> barriers;
        const VkImageMemoryBarrier &barrierTemplate =
            clearedAndUnresolveSource ? imageBarrierTemplatePreCleared : imageBarrierTemplateUndefined;

        if (wd.floatResolve1.image)
        {
            barriers.push_back(barrierTemplate);
            barriers.back().image = *wd.floatResolve1.image;
        }

        if (wd.floatResolve2.image)
        {
            barriers.push_back(barrierTemplate);
            barriers.back().image = *wd.floatResolve2.image;
        }

        if (wd.intResolve.image)
        {
            barriers.push_back(barrierTemplate);
            barriers.back().image = *wd.intResolve.image;
        }

        if (wd.depthStencilResolve.image)
        {
            barriers.push_back(barrierTemplate);
            barriers.back().image                       = *wd.depthStencilResolve.image;
            barriers.back().newLayout                   = wd.resolveDepthStencilLayout;
            barriers.back().subresourceRange.aspectMask = getDepthStencilAspectFlags(params.depthStencilFormat);
        }

        if (!barriers.empty())
        {
            vk.cmdPipelineBarrier(
                *testObjects.cmdBuffer,
                clearedAndUnresolveSource ? VK_PIPELINE_STAGE_TRANSFER_BIT : VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                clearedAndUnresolveSource ?
                    VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT :
                    VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
                0u, 0u, nullptr, 0u, nullptr, static_cast<uint32_t>(barriers.size()), barriers.data());
        }
    };

    // Resolve images are always output only, unless they are simultaneously used as input (and are
    // therefore also cleared).
    issueBarriers(params.resolveUsedAsInput);
}

void preRenderingImageLayoutTransition(Context &context, const TestParams &params, WorkingData &wd,
                                       TestObjects &testObjects, bool inputAttachmentsCase = false)
{
    const DeviceInterface &vk = context.getDeviceInterface();
    const bool preCleared     = params.clearBeforeRenderPass;

    const VkImageMemoryBarrier imageBarrierTemplate = {
        VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, // VkStructureType            sType;
        nullptr,                                // const void*                pNext;
        preCleared ? (VkAccessFlags)VK_ACCESS_TRANSFER_WRITE_BIT :
                     (VkAccessFlags)0, // VkAccessFlags              srcAccessMask;
        VK_ACCESS_COLOR_ATTACHMENT_READ_BIT |
            VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, // VkAccessFlags              dstAccessMask;
        preCleared ? VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL :
                     VK_IMAGE_LAYOUT_UNDEFINED, // VkImageLayout              oldLayout;
        wd.colorLayout,                         // VkImageLayout              newLayout;
        VK_QUEUE_FAMILY_IGNORED,                // uint32_t                   srcQueueFamilyIndex;
        VK_QUEUE_FAMILY_IGNORED,                // uint32_t                   dstQueueFamilyIndex;
        VK_NULL_HANDLE,                         // VkImage                    image;
        makeImageSubresourceRange(VK_IMAGE_ASPECT_COLOR_BIT, 0u, 1u, 0u,
                                  params.getLayerCount()), // VkImageSubresourceRange    subresourceRange;
    };

    std::vector<VkImageMemoryBarrier> barriers;
    barriers.reserve(5u);

    for (int i = 0; i < 4; ++i)
        barriers.push_back(imageBarrierTemplate);

    barriers[0].image = *wd.floatColor1.image;
    if (inputAttachmentsCase && !params.renderToAttachment)
        barriers[0].oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    barriers[1].image = *wd.floatColor2.image;
    barriers[2].image = *wd.intColor.image;
    barriers[3].image = *wd.depthStencil.image;
    barriers[3].dstAccessMask =
        VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    barriers[3].newLayout                   = wd.depthStencilLayout;
    barriers[3].subresourceRange.aspectMask = getDepthStencilAspectFlags(params.depthStencilFormat);

    if (inputAttachmentsCase && !params.renderToAttachment)
    {
        barriers.push_back(imageBarrierTemplate);
        barriers.back().image = *wd.dataColor1.image;
    }

    vk.cmdPipelineBarrier(*testObjects.cmdBuffer,
                          preCleared ? VK_PIPELINE_STAGE_TRANSFER_BIT : VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                          VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT |
                              VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
                          0u, 0u, nullptr, 0u, nullptr, de::sizeU32(barriers), de::dataOrNull(barriers));
}

// Prepare images for the compute pass.
void postRenderingImageLayoutTransition(Context &context, const TestParams &params, WorkingData &wd,
                                        TestObjects &testObjects, bool includeAll = true)
{
    const DeviceInterface &vk = context.getDeviceInterface();

    const VkImageMemoryBarrier imageBarrierTemplate = {
        VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, // VkStructureType            sType;
        nullptr,                                // const void*                pNext;
        VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
            VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT, // VkAccessFlags            srcAccessMask
        VK_ACCESS_SHADER_READ_BIT,                        // VkAccessFlags            dstAccessMask
        wd.colorLayout,                                   // VkImageLayout            oldLayout
        VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,         // VkImageLayout            newLayout
        VK_QUEUE_FAMILY_IGNORED,                          // uint32_t                   srcQueueFamilyIndex;
        VK_QUEUE_FAMILY_IGNORED,                          // uint32_t                   dstQueueFamilyIndex;
        VK_NULL_HANDLE,                                   // VkImage                    image;
        makeImageSubresourceRange(VK_IMAGE_ASPECT_COLOR_BIT, 0u, 1u, 0u,
                                  params.getLayerCount()), // VkImageSubresourceRange    subresourceRange;
    };

    std::vector<VkImageMemoryBarrier> barriers;
    barriers.reserve(4u);

    // includeAll is typically set for dynamic rendering, which means we have to transition all images to the
    // appropriate layout for the compute pass, because there are no automatic layout transitions.
    //
    // if not (typically for classic render passes), we only need to transition those images that have not been used
    // by any render pass or subpass, and are still in the pre-pass layout.
    if (includeAll || !params.usesColor1InAnyPass())
    {
        barriers.push_back(imageBarrierTemplate);
        barriers.back().image = *wd.floatColor1.image;
    }

    if (includeAll || !params.usesColor2InAnyPass())
    {
        barriers.push_back(imageBarrierTemplate);
        barriers.back().image = *wd.floatColor2.image;
    }

    if (includeAll || !params.usesColor3InAnyPass())
    {
        barriers.push_back(imageBarrierTemplate);
        barriers.back().image = *wd.intColor.image;
    }

    if (includeAll || !params.usesDepthStencilInAnyPass())
    {
        barriers.push_back(imageBarrierTemplate);
        barriers.back().image                       = *wd.depthStencil.image;
        barriers.back().srcAccessMask               = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
        barriers.back().oldLayout                   = wd.depthStencilLayout;
        barriers.back().newLayout                   = VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;
        barriers.back().subresourceRange.aspectMask = getDepthStencilAspectFlags(params.depthStencilFormat);
    }

    vk.cmdPipelineBarrier(*testObjects.cmdBuffer,
                          VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT |
                              VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
                          VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0u, 0u, nullptr, 0u, nullptr, de::sizeU32(barriers),
                          de::dataOrNull(barriers));
}

void postRenderingResolveImageLayoutTransition(Context &context, const TestParams &params, WorkingData &wd,
                                               TestObjects &testObjects)
{
    const DeviceInterface &vk                       = context.getDeviceInterface();
    const VkImageMemoryBarrier imageBarrierTemplate = {
        VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, // VkStructureType            sType
        nullptr,                                // const void*                pNext
        VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
            VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT, // VkAccessFlags            srcAccessMask
        VK_ACCESS_SHADER_READ_BIT,                        // VkAccessFlags            dstAccessMask
        wd.resolveColorLayout,                            // VkImageLayout            oldLayout
        VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,         // VkImageLayout            newLayout
        VK_QUEUE_FAMILY_IGNORED,                          // uint32_t                    srcQueueFamilyIndex
        VK_QUEUE_FAMILY_IGNORED,                          // uint32_t                    dstQueueFamilyIndex
        VK_NULL_HANDLE,                                   // VkImage                    image
        makeImageSubresourceRange(VK_IMAGE_ASPECT_COLOR_BIT, 0u, 1u, 0u,
                                  params.getLayerCount()), // VkImageSubresourceRange    subresourceRange
    };

    std::vector<VkImageMemoryBarrier> barriers;

    if (wd.floatResolve1.image)
    {
        barriers.push_back(imageBarrierTemplate);
        barriers.back().image = *wd.floatResolve1.image;
    }

    if (wd.floatResolve2.image)
    {
        barriers.push_back(imageBarrierTemplate);
        barriers.back().image = *wd.floatResolve2.image;
    }

    if (wd.intResolve.image)
    {
        barriers.push_back(imageBarrierTemplate);
        barriers.back().image = *wd.intResolve.image;
    }

    if (wd.depthStencilResolve.image)
    {
        barriers.push_back(imageBarrierTemplate);
        barriers.back().image                       = *wd.depthStencilResolve.image;
        barriers.back().oldLayout                   = wd.resolveDepthStencilLayout;
        barriers.back().newLayout                   = VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;
        barriers.back().subresourceRange.aspectMask = getDepthStencilAspectFlags(params.depthStencilFormat);
    }

    if (!barriers.empty())
    {
        vk.cmdPipelineBarrier(*testObjects.cmdBuffer,
                              VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
                              VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0u, 0u, nullptr, 0u, nullptr,
                              static_cast<uint32_t>(barriers.size()), barriers.data());
    }
}

void preinitializeAttachmentReferences(std::vector<VkAttachmentReference2> &references, const uint32_t count)
{
    references.resize(count, VkAttachmentReference2{
                                 VK_STRUCTURE_TYPE_ATTACHMENT_REFERENCE_2, // VkStructureType       sType;
                                 nullptr,                                  // const void*           pNext;
                                 VK_ATTACHMENT_UNUSED,                     // uint32_t              attachment;
                                 VK_IMAGE_LAYOUT_UNDEFINED,                // VkImageLayout         layout;
                                 0,                                        // VkImageAspectFlags    aspectMask;
                             });
}

void initializeAttachmentReference(VkAttachmentReference2 &reference, uint32_t attachment,
                                   const VkFormat depthStencilFormat, const bool isInputAttachment)
{
    const bool isColor = depthStencilFormat == VK_FORMAT_UNDEFINED;

    reference.attachment = attachment;
    reference.layout     = isInputAttachment ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL :
                           isColor           ? VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL :
                                               VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
    reference.aspectMask =
        isColor ? VkImageAspectFlags(VK_IMAGE_ASPECT_COLOR_BIT) : getDepthStencilAspectFlags(depthStencilFormat);
}

bool isInAttachmentReferences(const std::vector<VkAttachmentReference2> &references, const int32_t attachment)
{
    for (const VkAttachmentReference2 &reference : references)
        if (reference.attachment == static_cast<uint32_t>(attachment))
            return true;

    return false;
}

bool subpassUsesAttachment(const VkSubpassDescription2 &subpass, const uint32_t attachment)
{
    for (uint32_t i = 0; i < subpass.inputAttachmentCount; ++i)
        if (subpass.pInputAttachments[i].attachment == attachment)
            return true;

    for (uint32_t i = 0; i < subpass.colorAttachmentCount; ++i)
        if (subpass.pColorAttachments[i].attachment == attachment ||
            (subpass.pResolveAttachments && subpass.pResolveAttachments[i].attachment == attachment))
            return true;

    if (subpass.pDepthStencilAttachment && subpass.pDepthStencilAttachment->attachment == attachment)
        return true;

    const auto dsResolve = findStructure<VkSubpassDescriptionDepthStencilResolve>(subpass.pNext);
    return dsResolve && dsResolve->pDepthStencilResolveAttachment &&
           dsResolve->pDepthStencilResolveAttachment->attachment == attachment;
}

void addSubpassDescription(
    const TestParams &params, const uint32_t passNdx, std::vector<VkAttachmentReference2> &attachmentReferences,
    std::vector<VkAttachmentReference2> &resolveAttachmentReferences,
    VkSubpassDescriptionDepthStencilResolve &depthStencilResolve, std::vector<uint32_t> *preserveAttachments,
    VkMultisampledRenderToSingleSampledInfoEXT &msrtss, std::vector<VkSubpassDescription2> &subpasses,
    const std::vector<VkAttachmentReference2> &inputAttachmentReferences, const int32_t attachmentNdxes[8])
{
    const TestParams::PerPass &perPass   = params.perPass[passNdx];
    bool anySingleSampledAttachmentsUsed = false;

    // Maximum 4 attachment references for color and 1 for depth
    preinitializeAttachmentReferences(attachmentReferences, 5);
    preinitializeAttachmentReferences(resolveAttachmentReferences, 5);

    if (!params.renderToAttachment && passNdx == 0)
    {
        attachmentReferences[0].layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    }

    if (perPass.floatColor1Location >= 0)
    {
        initializeAttachmentReference(attachmentReferences[perPass.floatColor1Location], attachmentNdxes[0],
                                      VK_FORMAT_UNDEFINED, false);
        anySingleSampledAttachmentsUsed =
            anySingleSampledAttachmentsUsed || params.numFloatColor1Samples == VK_SAMPLE_COUNT_1_BIT;
    }
    else if (preserveAttachments && !isInAttachmentReferences(inputAttachmentReferences, attachmentNdxes[0]))
    {
        if (attachmentNdxes[0] != -1)
            preserveAttachments->push_back(attachmentNdxes[0]);
    }
    if (perPass.floatColor2Location >= 0)
    {
        initializeAttachmentReference(attachmentReferences[perPass.floatColor2Location], attachmentNdxes[1],
                                      VK_FORMAT_UNDEFINED, false);
        anySingleSampledAttachmentsUsed =
            anySingleSampledAttachmentsUsed || params.numFloatColor2Samples == VK_SAMPLE_COUNT_1_BIT;
    }
    else if (preserveAttachments && !isInAttachmentReferences(inputAttachmentReferences, attachmentNdxes[1]))
    {
        if (attachmentNdxes[1] != -1)
            preserveAttachments->push_back(attachmentNdxes[1]);
    }
    if (perPass.intColorLocation >= 0)
    {
        initializeAttachmentReference(attachmentReferences[perPass.intColorLocation], attachmentNdxes[2],
                                      VK_FORMAT_UNDEFINED, false);
        anySingleSampledAttachmentsUsed =
            anySingleSampledAttachmentsUsed || params.numIntColorSamples == VK_SAMPLE_COUNT_1_BIT;
    }
    else if (preserveAttachments && !isInAttachmentReferences(inputAttachmentReferences, attachmentNdxes[2]))
    {
        if (attachmentNdxes[2] != -1)
            preserveAttachments->push_back(attachmentNdxes[2]);
    }
    if (perPass.hasDepthStencil)
    {
        initializeAttachmentReference(attachmentReferences.back(), attachmentNdxes[3], params.depthStencilFormat,
                                      false);
        anySingleSampledAttachmentsUsed =
            anySingleSampledAttachmentsUsed || params.numDepthStencilSamples == VK_SAMPLE_COUNT_1_BIT;
    }
    else if (preserveAttachments && !isInAttachmentReferences(inputAttachmentReferences, attachmentNdxes[3]))
    {
        if (attachmentNdxes[3] != -1)
            preserveAttachments->push_back(attachmentNdxes[3]);
    }

    // Resolve attachments
    if (perPass.resolveFloatColor1)
    {
        initializeAttachmentReference(resolveAttachmentReferences[perPass.floatColor1Location], attachmentNdxes[4],
                                      VK_FORMAT_UNDEFINED, false);
    }
    else if (preserveAttachments && !isInAttachmentReferences(inputAttachmentReferences, attachmentNdxes[4]))
    {
        if (attachmentNdxes[4] != -1)
            preserveAttachments->push_back(attachmentNdxes[4]);
    }
    if (perPass.resolveFloatColor2)
    {
        initializeAttachmentReference(resolveAttachmentReferences[perPass.floatColor2Location], attachmentNdxes[5],
                                      VK_FORMAT_UNDEFINED, false);
    }
    else if (preserveAttachments && !isInAttachmentReferences(inputAttachmentReferences, attachmentNdxes[5]))
    {
        if (attachmentNdxes[5] != -1)
            preserveAttachments->push_back(attachmentNdxes[5]);
    }
    if (perPass.resolveIntColor)
    {
        initializeAttachmentReference(resolveAttachmentReferences[perPass.intColorLocation], attachmentNdxes[6],
                                      VK_FORMAT_UNDEFINED, false);
    }
    else if (preserveAttachments && !isInAttachmentReferences(inputAttachmentReferences, attachmentNdxes[6]))
    {
        if (attachmentNdxes[6] != -1)
            preserveAttachments->push_back(attachmentNdxes[6]);
    }

    // Account for single-sampled attachments in input attachments as well.
    if (!inputAttachmentReferences.empty())
    {
        if (attachmentNdxes[0] >= 0 && isInAttachmentReferences(inputAttachmentReferences, attachmentNdxes[0]))
            anySingleSampledAttachmentsUsed =
                anySingleSampledAttachmentsUsed || params.numFloatColor1Samples == VK_SAMPLE_COUNT_1_BIT;
        if (attachmentNdxes[1] >= 0 && isInAttachmentReferences(inputAttachmentReferences, attachmentNdxes[1]))
            anySingleSampledAttachmentsUsed =
                anySingleSampledAttachmentsUsed || params.numFloatColor2Samples == VK_SAMPLE_COUNT_1_BIT;
        if (attachmentNdxes[2] >= 0 && isInAttachmentReferences(inputAttachmentReferences, attachmentNdxes[2]))
            anySingleSampledAttachmentsUsed =
                anySingleSampledAttachmentsUsed || params.numIntColorSamples == VK_SAMPLE_COUNT_1_BIT;
        if (attachmentNdxes[3] >= 0 && isInAttachmentReferences(inputAttachmentReferences, attachmentNdxes[3]))
            anySingleSampledAttachmentsUsed =
                anySingleSampledAttachmentsUsed || params.numDepthStencilSamples == VK_SAMPLE_COUNT_1_BIT;
    }

    const bool needsMsrtss = anySingleSampledAttachmentsUsed && perPass.numSamples != VK_SAMPLE_COUNT_1_BIT;
    const bool needsDepthStencilResolve =
        perPass.resolveDepthStencil ||
        (needsMsrtss && params.numDepthStencilSamples == VK_SAMPLE_COUNT_1_BIT && perPass.hasDepthStencil);

    if (needsDepthStencilResolve)
    {
        if (perPass.resolveDepthStencil)
        {
            initializeAttachmentReference(resolveAttachmentReferences.back(), attachmentNdxes[7],
                                          params.depthStencilFormat, false);
        }
        depthStencilResolve = VkSubpassDescriptionDepthStencilResolve{
            VK_STRUCTURE_TYPE_SUBPASS_DESCRIPTION_DEPTH_STENCIL_RESOLVE, // VkStructureType                  sType;
            nullptr,                                                     // const void*                      pNext;
            perPass.depthStencilResolveMode, // VkResolveModeFlagBits            depthResolveMode;
            perPass.depthStencilResolveMode, // VkResolveModeFlagBits            stencilResolveMode;
            perPass.resolveDepthStencil ? &resolveAttachmentReferences.back() :
                                          nullptr, // const VkAttachmentReference2*    pDepthStencilResolveAttachment;
        };
    }
    else if (preserveAttachments && !isInAttachmentReferences(inputAttachmentReferences, attachmentNdxes[7]))
    {
        if (attachmentNdxes[7] != -1)
            preserveAttachments->push_back(attachmentNdxes[7]);
    }

    // An attachment can only be preserved after a prior subpass used it (VUID-VkRenderPassCreateInfo2-None-10916)
    if (preserveAttachments)
    {
        const auto notUsedBefore = [&subpasses](const uint32_t attachment)
        {
            for (const VkSubpassDescription2 &prior : subpasses)
                if (subpassUsesAttachment(prior, attachment))
                    return false;
            return true;
        };
        preserveAttachments->erase(
            std::remove_if(preserveAttachments->begin(), preserveAttachments->end(), notUsedBefore),
            preserveAttachments->end());
    }

    VkSubpassDescription2 subpassDescription = {
        VK_STRUCTURE_TYPE_SUBPASS_DESCRIPTION_2,                   // VkStructureType                 sType;
        needsDepthStencilResolve ? &depthStencilResolve : nullptr, // const void*                     pNext;
        (VkSubpassDescriptionFlags)0,                              // VkSubpassDescriptionFlags       flags;
        VK_PIPELINE_BIND_POINT_GRAPHICS,                           // VkPipelineBindPoint             pipelineBindPoint;
        params.getViewMask(),                                      // uint32_t                        viewMask;
        static_cast<uint32_t>(
            inputAttachmentReferences.size()),      // uint32_t                        inputAttachmentCount;
        dataOrNullPtr(inputAttachmentReferences),   // const VkAttachmentReference2*   pInputAttachments;
        4u,                                         // uint32_t                        colorAttachmentCount;
        dataOrNullPtr(attachmentReferences),        // const VkAttachmentReference2*   pColorAttachments;
        dataOrNullPtr(resolveAttachmentReferences), // const VkAttachmentReference2*   pResolveAttachments;
        perPass.hasDepthStencil ? &attachmentReferences.back() :
                                  nullptr, // const VkAttachmentReference2*   pDepthStencilAttachment;
        preserveAttachments ? static_cast<uint32_t>(preserveAttachments->size()) :
                              0, // uint32_t                        preserveAttachmentCount;
        preserveAttachments ? dataOrNullPtr(*preserveAttachments) :
                              nullptr, // const uint32_t*                 pPreserveAttachments;
    };

    // Append MSRTSS to subpass desc
    msrtss = VkMultisampledRenderToSingleSampledInfoEXT{
        VK_STRUCTURE_TYPE_MULTISAMPLED_RENDER_TO_SINGLE_SAMPLED_INFO_EXT, // VkStructureType            sType
        subpassDescription.pNext,                                         // const void*                pNext
        VK_TRUE,            // VkBool32                    multisampledRenderToSingleSampledEnable
        perPass.numSamples, // VkSampleCountFlagBits    rasterizationSamples
    };
    if (needsMsrtss)
        subpassDescription.pNext = &msrtss;

    subpasses.push_back(subpassDescription);
}

void addSubpassDependency(const uint32_t subpassNdx, std::vector<VkSubpassDependency2> &subpassDependencies)
{
    subpassDependencies.push_back(VkSubpassDependency2{
        VK_STRUCTURE_TYPE_SUBPASS_DEPENDENCY_2, // VkStructureType         sType;
        nullptr,                                // const void*             pNext;
        subpassNdx - 1,                         // uint32_t                srcSubpass;
        subpassNdx,                             // uint32_t                dstSubpass;

        VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
            VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT, // VkPipelineStageFlags    srcStageMask;

        VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
            VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT, // VkPipelineStageFlags    dstStageMask;

        VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
            VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT, // VkAccessFlags           srcAccessMask;

        VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_COLOR_ATTACHMENT_READ_BIT |
            VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT |
            VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT, // VkAccessFlags           dstAccessMask;

        VK_DEPENDENCY_BY_REGION_BIT, // VkDependencyFlags       dependencyFlags;
        0,                           // int32_t                 viewOffset;
    });
}

void createRenderPassAndFramebuffer(Context &context, WorkingData &wd, TestObjects &testObjects,
                                    const PipelineConstructionType pipelineConstructionType,
                                    const std::vector<VkImage> &images, const std::vector<VkImageView> &attachments,
                                    const std::vector<VkAttachmentDescription2> &attachmentDescriptions,
                                    const std::vector<VkSubpassDescription2> &subpasses,
                                    const std::vector<VkSubpassDependency2> &subpassDependencies,
                                    const uint32_t layers = 1u)
{
    const DeviceInterface &vk = context.getDeviceInterface();
    const VkDevice device     = context.getDevice();

    const VkRenderPassCreateInfo2 renderPassInfo = {
        VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO_2,          // VkStructureType sType;
        nullptr,                                              // const void* pNext;
        (VkRenderPassCreateFlags)0,                           // VkRenderPassCreateFlags flags;
        static_cast<uint32_t>(attachmentDescriptions.size()), // uint32_t attachmentCount;
        dataOrNullPtr(attachmentDescriptions),                // const VkAttachmentDescription2* pAttachments;
        static_cast<uint32_t>(subpasses.size()),              // uint32_t subpassCount;
        dataOrNullPtr(subpasses),                             // const VkSubpassDescription2* pSubpasses;
        static_cast<uint32_t>(subpassDependencies.size()),    // uint32_t dependencyCount;
        dataOrNullPtr(subpassDependencies),                   // const VkSubpassDependency2* pDependencies;
        0u,      // uint32_t                         correlatedViewMaskCount;
        nullptr, // const uint32_t*                  pCorrelatedViewMasks;
    };

    testObjects.renderPassFramebuffers.emplace_back(
        RenderPassWrapper(pipelineConstructionType, vk, device, &renderPassInfo));
    testObjects.renderPassFramebuffers.back().createFramebuffer(vk, device, static_cast<uint32_t>(attachments.size()),
                                                                dataOrNullPtr(images), dataOrNullPtr(attachments),
                                                                wd.framebufferSize.x(), wd.framebufferSize.y(), layers);
}

void createWorkingData(Context &context, const TestParams &params, WorkingData &wd)
{
    const DeviceInterface &vk    = context.getDeviceInterface();
    const VkDevice device        = context.getDevice();
    MovePtr<Allocator> allocator = MovePtr<Allocator>(new SimpleAllocator(
        vk, device, getPhysicalDeviceMemoryProperties(context.getInstanceInterface(), context.getPhysicalDevice())));

    const uint32_t layerCount = params.getLayerCount();

    // Create images
    {
        if (params.imageMemoryType == IMAGE_MEMORY_AHB_COLOR || params.imageMemoryType == IMAGE_MEMORY_AHB_DS)
        {
            AndroidHardwareBufferExternalApi *ahbApi = AndroidHardwareBufferExternalApi::getInstance();
            if (!ahbApi)
                TCU_THROW(NotSupportedError, "Android Hardware Buffer not supported");

            context.requireDeviceFunctionality("VK_ANDROID_external_memory_android_hardware_buffer");

            if (params.imageMemoryType == IMAGE_MEMORY_AHB_COLOR)
            {
                wd.floatColor1.allocateAhb(ahbApi, vk, device, params.floatColor1Format, wd.framebufferSize,
                                           params.numFloatColor1Samples, colorImageUsageFlags,
                                           VK_IMAGE_ASPECT_COLOR_BIT, 1, true);

                wd.floatColor2.allocateAhb(ahbApi, vk, device, params.floatColor2Format, wd.framebufferSize,
                                           params.numFloatColor2Samples, colorImageUsageFlags,
                                           VK_IMAGE_ASPECT_COLOR_BIT, 1, true);
            }

            if (params.imageMemoryType == IMAGE_MEMORY_AHB_DS)
            {
                wd.depthStencil.allocateAhb(ahbApi, vk, device, params.depthStencilFormat, wd.framebufferSize,
                                            params.numDepthStencilSamples, depthStencilImageUsageFlags,
                                            getDepthStencilAspectFlags(params.depthStencilFormat), 1, true);
            }
        }

        // TODO: change image types to be nonuniform, for example: mip 1 of 2D image, mip 2/level 3 of 2D array image, etc.
        if (params.imageMemoryType != IMAGE_MEMORY_AHB_COLOR)
        {
            wd.floatColor1.allocate(vk, device, allocator, params.floatColor1Format, wd.framebufferSize,
                                    params.numFloatColor1Samples, colorImageUsageFlags, VK_IMAGE_ASPECT_COLOR_BIT,
                                    layerCount, true, params.useCubemapImages);
            wd.floatColor2.allocate(vk, device, allocator, params.floatColor2Format, wd.framebufferSize,
                                    params.numFloatColor2Samples, colorImageUsageFlags, VK_IMAGE_ASPECT_COLOR_BIT,
                                    layerCount, true, params.useCubemapImages);
        }
        wd.intColor.allocate(vk, device, allocator, params.intColorFormat, wd.framebufferSize,
                             params.numIntColorSamples, colorImageUsageFlags, VK_IMAGE_ASPECT_COLOR_BIT, layerCount,
                             true, params.useCubemapImages);
        if (params.imageMemoryType != IMAGE_MEMORY_AHB_DS)
        {
            wd.depthStencil.allocate(vk, device, allocator, params.depthStencilFormat, wd.framebufferSize,
                                     params.numDepthStencilSamples, depthStencilImageUsageFlags,
                                     getDepthStencilAspectFlags(params.depthStencilFormat), layerCount, true,
                                     params.useCubemapImages);
        }

        if (!params.renderToAttachment)
        {
            wd.dataColor1.allocate(vk, device, allocator, params.floatColor1Format, wd.framebufferSize,
                                   params.numFloatColor1Samples, colorImageUsageFlags, VK_IMAGE_ASPECT_COLOR_BIT,
                                   layerCount, true, params.useCubemapImages);
            VkDeviceSize bufferSize = static_cast<VkDeviceSize>(wd.framebufferSize.x() * wd.framebufferSize.y() * 4u);
            wd.dataBuffer =
                makeBuffer(vk, device, bufferSize, VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT);
            wd.dataBufferAlloc = bindBuffer(vk, device, *allocator, *wd.dataBuffer, MemoryRequirement::HostVisible);
        }

        if (isDepthFormat(params.depthStencilFormat))
            wd.depthOnlyImageView =
                wd.depthStencil.makeView(vk, device, params.depthStencilFormat, VK_IMAGE_ASPECT_DEPTH_BIT, layerCount);

        if (isStencilFormat(params.depthStencilFormat))
            wd.stencilOnlyImageView = wd.depthStencil.makeView(vk, device, params.depthStencilFormat,
                                                               VK_IMAGE_ASPECT_STENCIL_BIT, layerCount);

        if (params.numFloatColor1Samples != VK_SAMPLE_COUNT_1_BIT)
        {
            wd.floatResolve1.allocate(vk, device, allocator, params.floatColor1Format, wd.framebufferSize,
                                      VK_SAMPLE_COUNT_1_BIT, colorImageUsageFlags, VK_IMAGE_ASPECT_COLOR_BIT,
                                      layerCount, false);
        }

        if (params.numFloatColor2Samples != VK_SAMPLE_COUNT_1_BIT)
        {
            wd.floatResolve2.allocate(vk, device, allocator, params.floatColor2Format, wd.framebufferSize,
                                      VK_SAMPLE_COUNT_1_BIT, colorImageUsageFlags, VK_IMAGE_ASPECT_COLOR_BIT,
                                      layerCount, false);
        }

        if (params.numIntColorSamples != VK_SAMPLE_COUNT_1_BIT)
        {
            wd.intResolve.allocate(vk, device, allocator, params.intColorFormat, wd.framebufferSize,
                                   VK_SAMPLE_COUNT_1_BIT, colorImageUsageFlags, VK_IMAGE_ASPECT_COLOR_BIT, layerCount,
                                   false);
        }

        if (params.numDepthStencilSamples != VK_SAMPLE_COUNT_1_BIT)
        {
            wd.depthStencilResolve.allocate(vk, device, allocator, params.depthStencilFormat, wd.framebufferSize,
                                            VK_SAMPLE_COUNT_1_BIT, depthStencilImageUsageFlags,
                                            getDepthStencilAspectFlags(params.depthStencilFormat), layerCount, false);

            if (isDepthFormat(params.depthStencilFormat))
                wd.depthOnlyResolveImageView = wd.depthStencilResolve.makeView(vk, device, params.depthStencilFormat,
                                                                               VK_IMAGE_ASPECT_DEPTH_BIT, layerCount);

            if (isStencilFormat(params.depthStencilFormat))
                wd.stencilOnlyResolveImageView = wd.depthStencilResolve.makeView(
                    vk, device, params.depthStencilFormat, VK_IMAGE_ASPECT_STENCIL_BIT, layerCount);
        }

        wd.verify.allocate(vk, device, allocator, VK_FORMAT_R8G8B8A8_UNORM, wd.framebufferSize, VK_SAMPLE_COUNT_1_BIT,
                           VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
                               VK_IMAGE_USAGE_TRANSFER_DST_BIT,
                           VK_IMAGE_ASPECT_COLOR_BIT, 5 * layerCount, false);
    }

    // Create vertex and verification buffers
    {
        // A fullscreen triangle
        const std::vector<Vec4> vertices = {
            Vec4(-1.0f, -1.0f, 0.7f, 1.0f),
            Vec4(3.0f, -1.0f, 0.7f, 1.0f),
            Vec4(-1.0f, 3.0f, 0.7f, 1.0f),
        };

        const VkDeviceSize vertexBufferSize = static_cast<VkDeviceSize>(sizeof(vertices[0]) * vertices.size());
        wd.vertexBuffer      = makeBuffer(vk, device, vertexBufferSize, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT);
        wd.vertexBufferAlloc = bindBuffer(vk, device, *allocator, *wd.vertexBuffer, MemoryRequirement::HostVisible);

        std::memcpy(wd.vertexBufferAlloc->getHostPtr(), dataOrNullPtr(vertices),
                    static_cast<std::size_t>(vertexBufferSize));
        flushMappedMemoryRange(vk, device, wd.vertexBufferAlloc->getMemory(), wd.vertexBufferAlloc->getOffset(),
                               VK_WHOLE_SIZE);

        // Initialize the verification data with 0.
        const VerificationResults results = {};

        wd.verificationBuffer = makeBuffer(vk, device, sizeof(results), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
        wd.verificationBufferAlloc =
            bindBuffer(vk, device, *allocator, *wd.verificationBuffer, MemoryRequirement::HostVisible);

        std::memcpy(wd.verificationBufferAlloc->getHostPtr(), &results, sizeof(results));
        flushMappedMemoryRange(vk, device, wd.verificationBufferAlloc->getMemory(),
                               wd.verificationBufferAlloc->getOffset(), VK_WHOLE_SIZE);

        wd.singleVerificationBuffer = makeBuffer(vk, device, sizeof(results), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
        wd.singleVerificationBufferAlloc =
            bindBuffer(vk, device, *allocator, *wd.singleVerificationBuffer, MemoryRequirement::HostVisible);

        std::memcpy(wd.singleVerificationBufferAlloc->getHostPtr(), &results, sizeof(results));
        flushMappedMemoryRange(vk, device, wd.singleVerificationBufferAlloc->getMemory(),
                               wd.singleVerificationBufferAlloc->getOffset(), VK_WHOLE_SIZE);
    }
}

void checkRequirements(Context &context, TestParams params)
{
    const VkPhysicalDevice physicalDevice          = context.getPhysicalDevice();
    const vk::InstanceInterface &instanceInterface = context.getInstanceInterface();

    checkPipelineConstructionRequirements(instanceInterface, physicalDevice, params.pipelineConstructionType);

    context.requireDeviceFunctionality("VK_KHR_depth_stencil_resolve");
    context.requireDeviceFunctionality("VK_KHR_create_renderpass2");

    if (params.dynamicRendering)
    {
        context.requireDeviceFunctionality("VK_KHR_dynamic_rendering");
        if (params.resolveUsedAsInput)
        {
            context.requireDeviceFunctionality("VK_KHR_dynamic_rendering_local_read");
            if (params.useShaderStencilExport)
            {
                context.requireDeviceFunctionality("VK_EXT_shader_stencil_export");
            }

            if (params.useDepthStencilInputAttachments)
            {
                // After promoting DRLR to vk1.4, reading depth/stencil is guarded by a property
                if (context.getEquivalentApiVersion() >= VK_API_VERSION_1_4 &&
                    !context.getDeviceVulkan14Properties().dynamicRenderingLocalReadDepthStencilAttachments)
                {
                    TCU_THROW(NotSupportedError, "dynamicRenderingLocalReadDepthStencilAttachments not supported");
                }
            }
        }
    }

    if (params.useDescriptorHeap)
    {
        context.requireDeviceFunctionality("VK_EXT_descriptor_heap");
    }

    if (params.useMultiview)
        context.requireDeviceFunctionality("VK_KHR_multiview");

    if (params.useMultilayer && !context.getDeviceVulkan12Features().shaderOutputLayer)
        TCU_THROW(NotSupportedError, "shaderOutputLayer not supported");

    if (params.isMultisampledRenderToSingleSampled)
    {
        context.requireDeviceFunctionality("VK_EXT_multisampled_render_to_single_sampled");

        // Check extension feature
        {
            VkPhysicalDeviceMultisampledRenderToSingleSampledFeaturesEXT msrtssFeatures = {
                VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MULTISAMPLED_RENDER_TO_SINGLE_SAMPLED_FEATURES_EXT,
                nullptr,
                VK_FALSE,
            };
            VkPhysicalDeviceFeatures2 physicalDeviceFeatures = {
                VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2,
                &msrtssFeatures,
                {},
            };

            instanceInterface.getPhysicalDeviceFeatures2(physicalDevice, &physicalDeviceFeatures);

            if (msrtssFeatures.multisampledRenderToSingleSampled != VK_TRUE)
            {
                TCU_THROW(NotSupportedError, "multisampledRenderToSingleSampled not supported");
            }
        }
    }

    // Check whether formats are supported with the requested usage and sample counts.
    {
        VkImageFormatProperties imageProperties;
        checkImageRequirements(context, params.floatColor1Format,
                               VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT | VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BLEND_BIT |
                                   VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT,
                               colorImageUsageFlags, params.numFloatColor1Samples, params.getLayerCount(),
                               imageProperties);
        if (params.numFloatColor1Samples == VK_SAMPLE_COUNT_1_BIT)
            for (const TestParams::PerPass &perPass : params.perPass)
                if (perPass.floatColor1Location >= 0 &&
                    (imageProperties.sampleCounts & perPass.numSamples) != perPass.numSamples)
                    TCU_THROW(NotSupportedError,
                              (de::toString(params.floatColor1Format) + ": sample count not supported").c_str());
    }
    {
        VkImageFormatProperties imageProperties;
        checkImageRequirements(context, params.floatColor2Format,
                               VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT | VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BLEND_BIT |
                                   VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT,
                               colorImageUsageFlags, params.numFloatColor2Samples, params.getLayerCount(),
                               imageProperties);
        if (params.numFloatColor1Samples == VK_SAMPLE_COUNT_1_BIT)
            for (const TestParams::PerPass &perPass : params.perPass)
                if (perPass.floatColor2Location >= 0 &&
                    (imageProperties.sampleCounts & perPass.numSamples) != perPass.numSamples)
                    TCU_THROW(NotSupportedError,
                              (de::toString(params.floatColor2Format) + ": sample count not supported").c_str());
    }
    {
        VkImageFormatProperties imageProperties;
        checkImageRequirements(context, params.intColorFormat,
                               VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT,
                               colorImageUsageFlags, params.numIntColorSamples, params.getLayerCount(),
                               imageProperties);
        if (params.numFloatColor1Samples == VK_SAMPLE_COUNT_1_BIT)
            for (const TestParams::PerPass &perPass : params.perPass)
                if (perPass.intColorLocation >= 0 &&
                    (imageProperties.sampleCounts & perPass.numSamples) != perPass.numSamples)
                    TCU_THROW(NotSupportedError,
                              (de::toString(params.intColorFormat) + ": sample count not supported").c_str());
    }
    {
        VkImageFormatProperties imageProperties;
        checkImageRequirements(context, params.depthStencilFormat,
                               VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT,
                               depthStencilImageUsageFlags, params.numDepthStencilSamples, params.getLayerCount(),
                               imageProperties);
        if (params.numFloatColor1Samples == VK_SAMPLE_COUNT_1_BIT)
            for (const TestParams::PerPass &perPass : params.perPass)
                if (perPass.hasDepthStencil &&
                    (imageProperties.sampleCounts & perPass.numSamples) != perPass.numSamples)
                    TCU_THROW(NotSupportedError,
                              (de::toString(params.depthStencilFormat) + ": sample count not supported").c_str());
    }

    // Perform query to get supported depth/stencil resolve modes.
    VkPhysicalDeviceDepthStencilResolveProperties dsResolveProperties = {};
    dsResolveProperties.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DEPTH_STENCIL_RESOLVE_PROPERTIES;

    VkPhysicalDeviceProperties2 deviceProperties = {};
    deviceProperties.sType                       = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2;
    deviceProperties.pNext                       = &dsResolveProperties;

    instanceInterface.getPhysicalDeviceProperties2(physicalDevice, &deviceProperties);

    for (const TestParams::PerPass &perPass : params.perPass)
    {
        // Check whether sample counts used for rendering are acceptable
        const bool checkColor =
            perPass.floatColor1Location >= 0 || perPass.floatColor2Location >= 0 || perPass.intColorLocation >= 0;
        const bool checkDepth   = perPass.hasDepthStencil && isDepthFormat(params.depthStencilFormat);
        const bool checkStencil = perPass.hasDepthStencil && isStencilFormat(params.depthStencilFormat);
        checkSampleRequirements(context, perPass.numSamples, checkColor, checkDepth, checkStencil);

        // Check whether depth/stencil resolve mode is supported
        if (perPass.depthStencilResolveMode != VK_RESOLVE_MODE_NONE &&
            ((dsResolveProperties.supportedDepthResolveModes & perPass.depthStencilResolveMode) == 0 ||
             (dsResolveProperties.supportedStencilResolveModes & perPass.depthStencilResolveMode) == 0))
        {
            TCU_THROW(NotSupportedError, "Depth/stencil resolve mode not supported");
        }
    }

    context.requireDeviceCoreFeature(DEVICE_CORE_FEATURE_SAMPLE_RATE_SHADING);
}

void checkHasMsrtss(Context &context, VkFormat)
{
    context.requireDeviceFunctionality("VK_EXT_multisampled_render_to_single_sampled");
}

void generateRandomClearValues(de::Random &rng, const TestParams &params, VkClearValue clearValues[4], bool smallValues)
{
    const bool usesSignedIntFormat = params.intColorFormat == VK_FORMAT_R16G16B16A16_SINT;

    const float minFloatValue      = 0.05f;
    const float maxFloatValue      = smallValues ? 0.1f : 0.95f;
    const uint32_t minIntValue     = smallValues ? 20 : 5000;
    const uint32_t maxIntValue     = smallValues ? 100 : 10000;
    const float minDepthValue      = 0.05f;
    const float maxDepthValue      = smallValues ? 0.1f : 0.5f;
    const uint32_t minStencilValue = 0x10;
    const uint32_t maxStencilValue = 0x20;

    clearValues[0].color.float32[0]     = rng.getFloat(minFloatValue, maxFloatValue);
    clearValues[0].color.float32[1]     = rng.getFloat(minFloatValue, maxFloatValue);
    clearValues[0].color.float32[2]     = rng.getFloat(minFloatValue, maxFloatValue);
    clearValues[0].color.float32[3]     = rng.getFloat(minFloatValue, maxFloatValue);
    clearValues[1].color.float32[0]     = rng.getFloat(minFloatValue, maxFloatValue);
    clearValues[1].color.float32[1]     = rng.getFloat(minFloatValue, maxFloatValue);
    clearValues[1].color.float32[2]     = rng.getFloat(minFloatValue, maxFloatValue);
    clearValues[1].color.float32[3]     = rng.getFloat(minFloatValue, maxFloatValue);
    clearValues[2].color.int32[0]       = (usesSignedIntFormat ? -1 : 1) * rng.getInt(minIntValue, maxIntValue);
    clearValues[2].color.int32[1]       = (usesSignedIntFormat ? -1 : 1) * rng.getInt(minIntValue, maxIntValue);
    clearValues[2].color.int32[2]       = (usesSignedIntFormat ? -1 : 1) * rng.getInt(minIntValue, maxIntValue);
    clearValues[2].color.int32[3]       = (usesSignedIntFormat ? -1 : 1) * rng.getInt(minIntValue, maxIntValue);
    clearValues[3].depthStencil.depth   = rng.getFloat(minDepthValue, maxDepthValue);
    clearValues[3].depthStencil.stencil = rng.getInt(minStencilValue, maxStencilValue);
}

void clearImagesBeforeDraw(Context &context, const TestParams &params, WorkingData &wd, TestObjects &testObjects)
{
    const DeviceInterface &vk = context.getDeviceInterface();

    const VkImageMemoryBarrier imageBarrierTemplate = {
        VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, // VkStructureType            sType;
        nullptr,                                // const void*                pNext;
        0,                                      // VkAccessFlags              srcAccessMask;
        VK_ACCESS_TRANSFER_WRITE_BIT,           // VkAccessFlags              dstAccessMask;
        VK_IMAGE_LAYOUT_UNDEFINED,              // VkImageLayout              oldLayout;
        VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,   // VkImageLayout              newLayout;
        VK_QUEUE_FAMILY_IGNORED,                // uint32_t                   srcQueueFamilyIndex;
        VK_QUEUE_FAMILY_IGNORED,                // uint32_t                   dstQueueFamilyIndex;
        VK_NULL_HANDLE,                         // VkImage                    image;
        makeImageSubresourceRange(VK_IMAGE_ASPECT_COLOR_BIT, 0u, 1u, 0u,
                                  params.getLayerCount()), // VkImageSubresourceRange    subresourceRange;
    };

    VkImage firstImage = params.renderToAttachment ? *wd.floatColor1.image : *wd.dataColor1.image;

    VkImageMemoryBarrier preClearBarriers[4]        = {imageBarrierTemplate, imageBarrierTemplate, imageBarrierTemplate,
                                                       imageBarrierTemplate};
    preClearBarriers[0].image                       = firstImage;
    preClearBarriers[1].image                       = *wd.floatColor2.image;
    preClearBarriers[2].image                       = *wd.intColor.image;
    preClearBarriers[3].image                       = *wd.depthStencil.image;
    preClearBarriers[3].subresourceRange.aspectMask = getDepthStencilAspectFlags(params.depthStencilFormat);

    vk.cmdPipelineBarrier(*testObjects.cmdBuffer, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0u,
                          0u, nullptr, 0u, nullptr, DE_LENGTH_OF_ARRAY(preClearBarriers), preClearBarriers);

    if (params.resolveUsedAsInput)
    {
        preClearBarriers[0].image = *wd.floatResolve1.image;
        preClearBarriers[1].image = *wd.floatResolve2.image;
        preClearBarriers[2].image = *wd.intResolve.image;
        preClearBarriers[3].image = *wd.depthStencilResolve.image;

        vk.cmdPipelineBarrier(*testObjects.cmdBuffer, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                              0u, 0u, nullptr, 0u, nullptr, DE_LENGTH_OF_ARRAY(preClearBarriers), preClearBarriers);
    }

    // When the attachments are initialized from the resolve attachment, clear them to some garbage
    // value.
    VkClearValue toBeOverwritten     = {};
    toBeOverwritten.color.float32[0] = 0.1234f;
    toBeOverwritten.color.float32[1] = 0.2345f;
    toBeOverwritten.color.float32[2] = 0.3456f;
    toBeOverwritten.color.float32[3] = 0.4567f;

    vk.cmdClearColorImage(*testObjects.cmdBuffer, firstImage, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                          params.resolveUsedAsInput ? &toBeOverwritten.color : &params.clearValues[0].color, 1,
                          &preClearBarriers[0].subresourceRange);
    vk.cmdClearColorImage(*testObjects.cmdBuffer, *wd.floatColor2.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                          params.resolveUsedAsInput ? &toBeOverwritten.color : &params.clearValues[1].color, 1,
                          &preClearBarriers[1].subresourceRange);
    vk.cmdClearColorImage(*testObjects.cmdBuffer, *wd.intColor.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                          params.resolveUsedAsInput ? &toBeOverwritten.color : &params.clearValues[2].color, 1,
                          &preClearBarriers[2].subresourceRange);
    vk.cmdClearDepthStencilImage(*testObjects.cmdBuffer, *wd.depthStencil.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                                 params.resolveUsedAsInput && params.useDepthStencilInputAttachments ?
                                     &toBeOverwritten.depthStencil :
                                     &params.clearValues[3].depthStencil,
                                 1, &preClearBarriers[3].subresourceRange);

    if (params.resolveUsedAsInput)
    {
        vk.cmdClearColorImage(*testObjects.cmdBuffer, preClearBarriers[0].image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                              &params.clearValues[0].color, 1, &preClearBarriers[0].subresourceRange);
        vk.cmdClearColorImage(*testObjects.cmdBuffer, preClearBarriers[1].image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                              &params.clearValues[1].color, 1, &preClearBarriers[1].subresourceRange);
        vk.cmdClearColorImage(*testObjects.cmdBuffer, preClearBarriers[2].image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                              &params.clearValues[2].color, 1, &preClearBarriers[2].subresourceRange);
        vk.cmdClearDepthStencilImage(*testObjects.cmdBuffer, preClearBarriers[3].image,
                                     VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &params.clearValues[3].depthStencil, 1,
                                     &preClearBarriers[3].subresourceRange);
    }

    const VkMemoryBarrier postClearBarrier = {
        VK_STRUCTURE_TYPE_MEMORY_BARRIER, // VkStructureType    sType;
        nullptr,                          // const void*        pNext;
        VK_ACCESS_TRANSFER_WRITE_BIT,     // VkAccessFlags      srcAccessMask;
        VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
            VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT |
            VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT, // VkAccessFlags      dstAccessMask;
    };

    vk.cmdPipelineBarrier(*testObjects.cmdBuffer, VK_PIPELINE_STAGE_TRANSFER_BIT,
                          VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT |
                              VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
                          0u, 1u, &postClearBarrier, 0u, nullptr, 0u, nullptr);
}

void getDrawRegions(WorkingData &wd, UVec4 regions[RegionCount])
{
    static_assert(RegionCount == 4, "Update this function to generate the correct number of regions");

    UVec2 oneThirdRenderAreaSize(wd.renderArea.z() / 3, wd.renderArea.w() / 3);
    UVec2 twoThirdsRenderAreaSize(wd.renderArea.z() - oneThirdRenderAreaSize.x(),
                                  wd.renderArea.w() - oneThirdRenderAreaSize.y());
    UVec2 renderAreaSplit(wd.renderArea.x() + oneThirdRenderAreaSize.x(),
                          wd.renderArea.y() + oneThirdRenderAreaSize.y());

    regions[0] = UVec4(wd.renderArea.x(), wd.renderArea.y(), oneThirdRenderAreaSize.x(), oneThirdRenderAreaSize.y());
    regions[1] = UVec4(renderAreaSplit.x(), wd.renderArea.y(), twoThirdsRenderAreaSize.x(), oneThirdRenderAreaSize.y());
    regions[2] = UVec4(wd.renderArea.x(), renderAreaSplit.y(), oneThirdRenderAreaSize.x(), twoThirdsRenderAreaSize.y());
    regions[3] =
        UVec4(renderAreaSplit.x(), renderAreaSplit.y(), twoThirdsRenderAreaSize.x(), twoThirdsRenderAreaSize.y());
}

void startRenderPass(Context &context, WorkingData &wd, TestObjects &testObjects, const uint32_t clearValueCount,
                     const VkClearValue *clearValues)
{
    const DeviceInterface &vk = context.getDeviceInterface();

    const VkRect2D renderArea = {{static_cast<int32_t>(wd.renderArea.x()), static_cast<int32_t>(wd.renderArea.y())},
                                 {wd.renderArea.z(), wd.renderArea.w()}};

    testObjects.renderPassFramebuffers.back().begin(vk, *testObjects.cmdBuffer, renderArea, clearValueCount,
                                                    clearValues);
}

void startRendering(Context &context, const TestParams &params, WorkingData &wd, TestObjects &testObjects,
                    uint32_t colorAttachmentCount, const std::vector<VkRenderingAttachmentInfo> &colorAttachmentInfos,
                    const VkRenderingAttachmentInfo &depthAttachmentInfo,
                    const VkRenderingAttachmentInfo &stencilAttachmentInfo, uint32_t renderPassNdx)
{
    const DeviceInterface &vk          = context.getDeviceInterface();
    const TestParams::PerPass &perPass = params.perPass[renderPassNdx];

    bool anySingleSampledAttachmentsUsed = false;
    if (perPass.floatColor1Location >= 0)
    {
        anySingleSampledAttachmentsUsed =
            anySingleSampledAttachmentsUsed || params.numFloatColor1Samples == VK_SAMPLE_COUNT_1_BIT;
    }
    if (perPass.floatColor2Location >= 0)
    {
        anySingleSampledAttachmentsUsed =
            anySingleSampledAttachmentsUsed || params.numFloatColor2Samples == VK_SAMPLE_COUNT_1_BIT;
    }
    if (perPass.intColorLocation >= 0)
    {
        anySingleSampledAttachmentsUsed =
            anySingleSampledAttachmentsUsed || params.numIntColorSamples == VK_SAMPLE_COUNT_1_BIT;
    }
    if (perPass.hasDepthStencil)
    {
        anySingleSampledAttachmentsUsed =
            anySingleSampledAttachmentsUsed || params.numDepthStencilSamples == VK_SAMPLE_COUNT_1_BIT;
    }

    // Append MSRTSS to subpass desc
    VkMultisampledRenderToSingleSampledInfoEXT msrtss = {
        VK_STRUCTURE_TYPE_MULTISAMPLED_RENDER_TO_SINGLE_SAMPLED_INFO_EXT, // VkStructureType            sType
        nullptr,                                                          // const void*                pNext
        VK_TRUE,           // VkBool32                    multisampledRenderToSingleSampledEnable
        perPass.numSamples // VkSampleCountFlagBits    rasterizationSamples
    };

    const VkRect2D renderArea = {{static_cast<int32_t>(wd.renderArea.x()), static_cast<int32_t>(wd.renderArea.y())},
                                 {wd.renderArea.z(), wd.renderArea.w()}};

    const bool useDepthStencil = params.usesDepthStencilInPass(renderPassNdx);

    VkRenderingInfo renderingInfo = {
        VK_STRUCTURE_TYPE_RENDERING_INFO,  // VkStructureType                        sType
        nullptr,                           // const void*                            pNext
        (VkRenderingFlags)0,               // VkRenderingFlags                        flags
        renderArea,                        // VkRect2D                                renderArea
        params.getFramebufferLayerCount(), // uint32_t                                layerCount
        params.getViewMask(),              // uint32_t                                viewMask
        colorAttachmentCount,              // uint32_t                                colorAttachmentCount
        colorAttachmentInfos.data(),       // const VkRenderingAttachmentInfo*        pColorAttachments
        useDepthStencil && isDepthFormat(params.depthStencilFormat) ?
            &depthAttachmentInfo :
            nullptr, // const VkRenderingAttachmentInfo*        pDepthAttachment
        useDepthStencil && isStencilFormat(params.depthStencilFormat) ?
            &stencilAttachmentInfo :
            nullptr // const VkRenderingAttachmentInfo*        pStencilAttachment
    };

    if (anySingleSampledAttachmentsUsed && perPass.numSamples != VK_SAMPLE_COUNT_1_BIT)
        renderingInfo.pNext = &msrtss;

    vk.cmdBeginRendering(*testObjects.cmdBuffer, &renderingInfo);
}

void postDrawBarrier(Context &context, TestObjects &testObjects)
{
    const DeviceInterface &vk = context.getDeviceInterface();

    const VkMemoryBarrier barrier = {
        VK_STRUCTURE_TYPE_MEMORY_BARRIER, // VkStructureType    sType;
        nullptr,                          // const void*        pNext;
        VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
            VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT, // VkAccessFlags      srcAccessMask;
        VK_ACCESS_SHADER_READ_BIT,                        // VkAccessFlags      dstAccessMask;
    };

    vk.cmdPipelineBarrier(*testObjects.cmdBuffer,
                          VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
                              VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
                          VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0u, 1u, &barrier, 0u, nullptr, 0u, nullptr);
}

void setupVerifyDescriptorSetAndPipeline(Context &context, const TestParams &params, WorkingData &wd,
                                         TestObjects &testObjects, const VkPushConstantRange *pushConstantRange,
                                         Move<VkPipelineLayout> &verifyPipelineLayout)
{
    const DeviceInterface &vk = context.getDeviceInterface();
    const VkDevice device     = context.getDevice();

    const Unique<VkDescriptorSetLayout> descriptorSetLayout(
        DescriptorSetLayoutBuilder()
            .addSingleBinding(VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, VK_SHADER_STAGE_COMPUTE_BIT)
            .addSingleBinding(VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, VK_SHADER_STAGE_COMPUTE_BIT)
            .addSingleBinding(VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, VK_SHADER_STAGE_COMPUTE_BIT)
            .addSingleBinding(VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, VK_SHADER_STAGE_COMPUTE_BIT)
            .addSingleBinding(VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, VK_SHADER_STAGE_COMPUTE_BIT)
            .addSingleBinding(VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, VK_SHADER_STAGE_COMPUTE_BIT)
            .addSingleBinding(VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, VK_SHADER_STAGE_COMPUTE_BIT)
            .build(vk, device));

    testObjects.descriptorPools.emplace_back(
        DescriptorPoolBuilder()
            .addType(VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1u)
            .addType(VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 5u)
            .addType(VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1u)
            .build(vk, device, VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT, 1u));

    testObjects.descriptorSets.emplace_back(
        makeDescriptorSet(vk, device, *testObjects.descriptorPools.back(), *descriptorSetLayout));

    const VkDescriptorBufferInfo resultBufferInfo =
        makeDescriptorBufferInfo(*wd.verificationBuffer, 0ull, sizeof(VerificationResults));
    const VkDescriptorImageInfo color1ImageInfo = makeDescriptorImageInfo(
        VK_NULL_HANDLE, *wd.getResolvedFloatColorImage1View(params), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    const VkDescriptorImageInfo color2ImageInfo = makeDescriptorImageInfo(
        VK_NULL_HANDLE, *wd.getResolvedFloatColorImage2View(params), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    const VkDescriptorImageInfo color3ImageInfo = makeDescriptorImageInfo(
        VK_NULL_HANDLE, *wd.getResolvedIntColorImageView(params), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    const VkDescriptorImageInfo depthImageInfo = makeDescriptorImageInfo(
        VK_NULL_HANDLE, *wd.getResolvedDepthOnlyImageView(params), VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL);
    const VkDescriptorImageInfo stencilImageInfo = makeDescriptorImageInfo(
        VK_NULL_HANDLE, *wd.getResolvedStencilOnlyImageView(params), VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL);
    const VkDescriptorImageInfo verifyImageInfo =
        makeDescriptorImageInfo(VK_NULL_HANDLE, *wd.verify.view, VK_IMAGE_LAYOUT_GENERAL);

    DescriptorSetUpdateBuilder builder;

    builder.writeSingle(*testObjects.descriptorSets.back(), DescriptorSetUpdateBuilder::Location::binding(0u),
                        VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, &resultBufferInfo);
    builder.writeSingle(*testObjects.descriptorSets.back(), DescriptorSetUpdateBuilder::Location::binding(1u),
                        VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, &color1ImageInfo);
    builder.writeSingle(*testObjects.descriptorSets.back(), DescriptorSetUpdateBuilder::Location::binding(2u),
                        VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, &color2ImageInfo);
    builder.writeSingle(*testObjects.descriptorSets.back(), DescriptorSetUpdateBuilder::Location::binding(3u),
                        VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, &color3ImageInfo);
    builder.writeSingle(*testObjects.descriptorSets.back(), DescriptorSetUpdateBuilder::Location::binding(4u),
                        VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, &depthImageInfo);
    builder.writeSingle(*testObjects.descriptorSets.back(), DescriptorSetUpdateBuilder::Location::binding(5u),
                        VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, &stencilImageInfo);
    builder.writeSingle(*testObjects.descriptorSets.back(), DescriptorSetUpdateBuilder::Location::binding(6u),
                        VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, &verifyImageInfo);

    builder.update(vk, device);

    const Unique<VkShaderModule> verifyModule(
        createShaderModule(vk, device, context.getBinaryCollection().get("comp"), 0u));

    verifyPipelineLayout = makePipelineLayout(vk, device, 1, &*descriptorSetLayout, 1, pushConstantRange);

    testObjects.computePipelines.push_back(
        PipelineSp(new Unique<VkPipeline>(makeComputePipeline(vk, device, *verifyPipelineLayout, *verifyModule))));

    vk.cmdBindPipeline(*testObjects.cmdBuffer, VK_PIPELINE_BIND_POINT_COMPUTE, **testObjects.computePipelines.back());
    vk.cmdBindDescriptorSets(*testObjects.cmdBuffer, VK_PIPELINE_BIND_POINT_COMPUTE, *verifyPipelineLayout, 0u, 1u,
                             &testObjects.descriptorSets.back().get(), 0u, nullptr);
}

void postVerifyBarrier(Context &context, TestObjects &testObjects, const Move<VkBuffer> &verificationBuffer)
{
    const DeviceInterface &vk = context.getDeviceInterface();

    const VkBufferMemoryBarrier barrier = {
        VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER, // VkStructureType    sType;
        nullptr,                                 // const void*        pNext;
        VK_ACCESS_SHADER_WRITE_BIT,              // VkAccessFlags      srcAccessMask;
        VK_ACCESS_HOST_READ_BIT,                 // VkAccessFlags      dstAccessMask;
        VK_QUEUE_FAMILY_IGNORED,                 // uint32_t           srcQueueFamilyIndex;
        VK_QUEUE_FAMILY_IGNORED,                 // uint32_t           dstQueueFamilyIndex;
        *verificationBuffer,                     // VkBuffer           buffer;
        0ull,                                    // VkDeviceSize       offset;
        VK_WHOLE_SIZE,                           // VkDeviceSize       size;
    };

    vk.cmdPipelineBarrier(*testObjects.cmdBuffer, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0u,
                          0u, nullptr, 1u, &barrier, 0u, nullptr);
}

void dispatchVerifyConstantColor(Context &context, TestObjects &testObjects, const Move<VkImageView> &imageView,
                                 const VkImageLayout layout, const Move<VkImageView> &verifyImageView,
                                 const Move<VkBuffer> &verificationBuffer, const uint32_t pushConstantSize,
                                 const void *pushConstants, const std::string &shaderName,
                                 const uint32_t layerCount = 1u)
{
    const DeviceInterface &vk = context.getDeviceInterface();
    const VkDevice device     = context.getDevice();

    // Set up descriptor set
    const Unique<VkDescriptorSetLayout> descriptorSetLayout(
        DescriptorSetLayoutBuilder()
            .addSingleBinding(VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, VK_SHADER_STAGE_COMPUTE_BIT)
            .addSingleBinding(VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, VK_SHADER_STAGE_COMPUTE_BIT)
            .addSingleBinding(VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, VK_SHADER_STAGE_COMPUTE_BIT)
            .build(vk, device));

    testObjects.descriptorPools.emplace_back(
        DescriptorPoolBuilder()
            .addType(VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1u)
            .addType(VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 1u)
            .addType(VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1u)
            .build(vk, device, VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT, 1u));

    testObjects.descriptorSets.emplace_back(
        makeDescriptorSet(vk, device, *testObjects.descriptorPools.back(), *descriptorSetLayout));

    const VkDescriptorBufferInfo resultBufferInfo =
        makeDescriptorBufferInfo(*verificationBuffer, 0ull, sizeof(VerificationResults));
    const VkDescriptorImageInfo imageInfo = makeDescriptorImageInfo(VK_NULL_HANDLE, *imageView, layout);
    const VkDescriptorImageInfo verifyImageInfo =
        makeDescriptorImageInfo(VK_NULL_HANDLE, *verifyImageView, VK_IMAGE_LAYOUT_GENERAL);

    DescriptorSetUpdateBuilder builder;

    builder.writeSingle(*testObjects.descriptorSets.back(), DescriptorSetUpdateBuilder::Location::binding(0u),
                        VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, &resultBufferInfo);
    builder.writeSingle(*testObjects.descriptorSets.back(), DescriptorSetUpdateBuilder::Location::binding(1u),
                        VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, &imageInfo);
    builder.writeSingle(*testObjects.descriptorSets.back(), DescriptorSetUpdateBuilder::Location::binding(2u),
                        VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, &verifyImageInfo);

    builder.update(vk, device);

    // Setup pipeline
    const VkPushConstantRange &verifyPushConstantRange = {
        VK_SHADER_STAGE_COMPUTE_BIT, // VkShaderStageFlags    stageFlags;
        0,                           // uint32_t              offset;
        pushConstantSize,            // uint32_t              size;
    };

    const Unique<VkShaderModule> verifyModule(
        createShaderModule(vk, device, context.getBinaryCollection().get(shaderName), 0u));
    const Unique<VkPipelineLayout> verifyPipelineLayout(
        makePipelineLayout(vk, device, 1, &*descriptorSetLayout, 1, &verifyPushConstantRange));

    testObjects.computePipelines.push_back(
        PipelineSp(new Unique<VkPipeline>(makeComputePipeline(vk, device, *verifyPipelineLayout, *verifyModule))));

    vk.cmdBindPipeline(*testObjects.cmdBuffer, VK_PIPELINE_BIND_POINT_COMPUTE, **testObjects.computePipelines.back());
    vk.cmdBindDescriptorSets(*testObjects.cmdBuffer, VK_PIPELINE_BIND_POINT_COMPUTE, *verifyPipelineLayout, 0u, 1u,
                             &testObjects.descriptorSets.back().get(), 0u, nullptr);

    const VkMemoryBarrier preVerifyBarrier = {
        VK_STRUCTURE_TYPE_MEMORY_BARRIER,                       // VkStructureType    sType;
        nullptr,                                                // const void*        pNext;
        VK_ACCESS_SHADER_WRITE_BIT,                             // VkAccessFlags      srcAccessMask;
        VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT, // VkAccessFlags      dstAccessMask;
    };

    vk.cmdPipelineBarrier(*testObjects.cmdBuffer, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                          VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, (VkDependencyFlags)0, 1u, &preVerifyBarrier, 0u,
                          nullptr, 0u, nullptr);

    // Area is always the first uvec4
    const UVec4 *area = static_cast<const UVec4 *>(pushConstants);

    vk.cmdPushConstants(*testObjects.cmdBuffer, *verifyPipelineLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0, pushConstantSize,
                        pushConstants);
    vk.cmdDispatch(*testObjects.cmdBuffer, (area->z() + 7) / 8, (area->w() + 7) / 8, layerCount);

    postVerifyBarrier(context, testObjects, verificationBuffer);
}

void testStart(Context &context, const TestParams &params, WorkingData &wd, TestObjects &testObjects)
{
    de::Random rng(params.rngSeed);

    wd.framebufferSize = UVec2(rng.getInt(60, 80), rng.getInt(48, 64));
    if (params.useCubemapImages)
        wd.framebufferSize.y() = wd.framebufferSize.x();
    wd.renderArea = UVec4(0, 0, wd.framebufferSize.x(), wd.framebufferSize.y());
    if (!params.renderToWholeFramebuffer)
    {
        wd.renderArea.x() += rng.getInt(5, 15);
        wd.renderArea.y() += rng.getInt(5, 15);
        wd.renderArea.z() -= wd.renderArea.x() + rng.getInt(2, 12);
        wd.renderArea.w() -= wd.renderArea.y() + rng.getInt(2, 12);
    }

    createWorkingData(context, params, wd);

    testObjects.beginCommandBuffer();

    const DeviceInterface &vk = context.getDeviceInterface();

    // Clear verify image
    {
        VkImageMemoryBarrier clearBarrier = {
            VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, // VkStructureType            sType;
            nullptr,                                // const void*                pNext;
            0,                                      // VkAccessFlags              srcAccessMask;
            VK_ACCESS_TRANSFER_WRITE_BIT,           // VkAccessFlags              dstAccessMask;
            VK_IMAGE_LAYOUT_UNDEFINED,              // VkImageLayout              oldLayout;
            VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,   // VkImageLayout              newLayout;
            VK_QUEUE_FAMILY_IGNORED,                // uint32_t                   srcQueueFamilyIndex;
            VK_QUEUE_FAMILY_IGNORED,                // uint32_t                   dstQueueFamilyIndex;
            *wd.verify.image,                       // VkImage                    image;
            makeImageSubresourceRange(VK_IMAGE_ASPECT_COLOR_BIT, 0u, 1u, 0u,
                                      5u * params.getLayerCount()), // VkImageSubresourceRange    subresourceRange;
        };

        vk.cmdPipelineBarrier(*testObjects.cmdBuffer, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                              0u, 0u, nullptr, 0u, nullptr, 1u, &clearBarrier);

        VkClearColorValue clearToBlack;
        clearToBlack.float32[0] = 0;
        clearToBlack.float32[1] = 0;
        clearToBlack.float32[2] = 0;
        clearToBlack.float32[3] = 1.0;
        vk.cmdClearColorImage(*testObjects.cmdBuffer, *wd.verify.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                              &clearToBlack, 1, &clearBarrier.subresourceRange);
    }

    // Transition it to GENERAL
    {
        VkImageMemoryBarrier verifyBarrier = {
            VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, // VkStructureType            sType;
            nullptr,                                // const void*                pNext;
            VK_ACCESS_TRANSFER_WRITE_BIT,           // VkAccessFlags              srcAccessMask;
            VK_ACCESS_SHADER_WRITE_BIT,             // VkAccessFlags              dstAccessMask;
            VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,   // VkImageLayout              oldLayout;
            VK_IMAGE_LAYOUT_GENERAL,                // VkImageLayout              newLayout;
            VK_QUEUE_FAMILY_IGNORED,                // uint32_t                   srcQueueFamilyIndex;
            VK_QUEUE_FAMILY_IGNORED,                // uint32_t                   dstQueueFamilyIndex;
            *wd.verify.image,                       // VkImage                    image;
            makeImageSubresourceRange(VK_IMAGE_ASPECT_COLOR_BIT, 0u, 1u, 0u,
                                      5u * params.getLayerCount()), // VkImageSubresourceRange    subresourceRange;
        };

        vk.cmdPipelineBarrier(*testObjects.cmdBuffer, VK_PIPELINE_STAGE_TRANSFER_BIT,
                              VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0u, 0u, nullptr, 0u, nullptr, 1u, &verifyBarrier);
    }
}

void testEnd(Context &context, const TestParams &params, WorkingData &wd, TestObjects &testObjects)
{
    const DeviceInterface &vk = context.getDeviceInterface();
    const VkDevice device     = context.getDevice();

    // If not rendering to the whole framebuffer and the images were cleared before the render pass, verify that the area outside the render pass is untouched.
    const bool verifyOutsideRenderArea = params.clearBeforeRenderPass && !params.renderToWholeFramebuffer;
    if (verifyOutsideRenderArea)
    {
        const UVec4 verifyAreas[] = {
            UVec4(0, 0, wd.framebufferSize.x(), wd.renderArea.y()),
            UVec4(0, wd.renderArea.y(), wd.renderArea.x(), wd.renderArea.w()),
            UVec4(wd.renderArea.x() + wd.renderArea.z(), wd.renderArea.y(),
                  wd.framebufferSize.x() - wd.renderArea.x() - wd.renderArea.z(), wd.renderArea.w()),
            UVec4(0, wd.renderArea.y() + wd.renderArea.w(), wd.framebufferSize.x(),
                  wd.framebufferSize.y() - wd.renderArea.y() - wd.renderArea.w()),
        };

        for (uint32_t areaNdx = 0; areaNdx < DE_LENGTH_OF_ARRAY(verifyAreas); ++areaNdx)
        {
            if (params.numFloatColor1Samples == VK_SAMPLE_COUNT_1_BIT)
            {
                const VerifySingleFloatPushConstants verifyColor1 = {
                    verifyAreas[areaNdx],
                    Vec4(params.clearValues[0].color.float32[0], params.clearValues[0].color.float32[1],
                         params.clearValues[0].color.float32[2], params.clearValues[0].color.float32[3]),
                    0,
                };
                dispatchVerifyConstantColor(context, testObjects, wd.getResolvedFloatColorImage1View(params),
                                            VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, wd.verify.view,
                                            wd.singleVerificationBuffer, static_cast<uint32_t>(sizeof(verifyColor1)),
                                            &verifyColor1, "comp_singleFloat", params.getLayerCount());
            }

            if (params.numFloatColor2Samples == VK_SAMPLE_COUNT_1_BIT)
            {
                const VerifySingleFloatPushConstants verifyColor2 = {
                    verifyAreas[areaNdx],
                    Vec4(params.clearValues[1].color.float32[0], params.clearValues[1].color.float32[1],
                         params.clearValues[1].color.float32[2], params.clearValues[1].color.float32[3]),
                    1,
                };
                dispatchVerifyConstantColor(context, testObjects, wd.getResolvedFloatColorImage2View(params),
                                            VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, wd.verify.view,
                                            wd.singleVerificationBuffer, static_cast<uint32_t>(sizeof(verifyColor2)),
                                            &verifyColor2, "comp_singleFloat", params.getLayerCount());
            }

            if (params.numIntColorSamples == VK_SAMPLE_COUNT_1_BIT)
            {
                const VerifySingleIntPushConstants verifyColor3 = {
                    verifyAreas[areaNdx],
                    IVec4(params.clearValues[2].color.int32[0], params.clearValues[2].color.int32[1],
                          params.clearValues[2].color.int32[2], params.clearValues[2].color.int32[3]),
                    2,
                };
                dispatchVerifyConstantColor(context, testObjects, wd.getResolvedIntColorImageView(params),
                                            VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, wd.verify.view,
                                            wd.singleVerificationBuffer, static_cast<uint32_t>(sizeof(verifyColor3)),
                                            &verifyColor3, "comp_singleInt", params.getLayerCount());
            }

            if (params.numDepthStencilSamples == VK_SAMPLE_COUNT_1_BIT && isDepthFormat(params.depthStencilFormat))
            {
                const VerifySingleDepthPushConstants verifyDepth = {
                    verifyAreas[areaNdx],
                    params.clearValues[3].depthStencil.depth,
                };
                dispatchVerifyConstantColor(context, testObjects, wd.getResolvedDepthOnlyImageView(params),
                                            VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL, wd.verify.view,
                                            wd.singleVerificationBuffer, static_cast<uint32_t>(sizeof(verifyDepth)),
                                            &verifyDepth, "comp_singleDepth", params.getLayerCount());
            }

            if (params.numDepthStencilSamples == VK_SAMPLE_COUNT_1_BIT && isStencilFormat(params.depthStencilFormat))
            {
                const VerifySingleStencilPushConstants verifyStencil = {
                    verifyAreas[areaNdx],
                    params.clearValues[3].depthStencil.stencil,
                };
                dispatchVerifyConstantColor(context, testObjects, wd.getResolvedStencilOnlyImageView(params),
                                            VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL, wd.verify.view,
                                            wd.singleVerificationBuffer, static_cast<uint32_t>(sizeof(verifyStencil)),
                                            &verifyStencil, "comp_singleStencil", params.getLayerCount());
            }
        }
    }

    testObjects.submitCommandsAndWait();

    invalidateAlloc(vk, device, *wd.verificationBufferAlloc);

    if (verifyOutsideRenderArea)
    {
        invalidateAlloc(vk, device, *wd.singleVerificationBufferAlloc);
    }
}

tcu::TestStatus verify(Context &context, const TestParams &params, WorkingData &wd)
{
    bool drawsToColor1       = false;
    bool drawsToColor2       = false;
    bool drawsToColor3       = false;
    bool drawsToDepthStencil = false;
    for (const TestParams::PerPass &perPass : params.perPass)
    {
        if (perPass.floatColor1Location >= 0)
            drawsToColor1 = true;
        if (perPass.floatColor2Location >= 0)
            drawsToColor2 = true;
        if (perPass.intColorLocation >= 0)
            drawsToColor3 = true;
        if (perPass.hasDepthStencil)
            drawsToDepthStencil = true;
    }

    logTestImages(context, params, wd, drawsToColor1, drawsToColor2, drawsToColor3, drawsToDepthStencil);

    // Verify draw call results
    {
        const VerificationResults *const results =
            static_cast<const VerificationResults *>(wd.verificationBufferAlloc->getHostPtr());
        const uint32_t totalPixels = wd.renderArea.z() * wd.renderArea.w() * params.getLayerCount();
        bool allOk                 = true;
        const char *errorDelim     = "";
        std::string errorMsg       = "Incorrect multisampled rendering for ";

        if (drawsToColor1)
            if (!checkAndReportError(context, results->color1Verification, totalPixels, "color attachment 1"))
            {
                errorMsg += errorDelim;
                errorMsg += "color attachment 1";
                errorDelim = ", ";
                allOk      = false;
            }

        if (drawsToColor2)
            if (!checkAndReportError(context, results->color2Verification, totalPixels, "color attachment 2"))
            {
                errorMsg += errorDelim;
                errorMsg += "color attachment 2";
                errorDelim = ", ";
                allOk      = false;
            }

        if (drawsToColor3)
            if (!checkAndReportError(context, results->color3Verification, totalPixels, "color attachment 3"))
            {
                errorMsg += errorDelim;
                errorMsg += "color attachment 3";
                errorDelim = ", ";
                allOk      = false;
            }

        if (drawsToDepthStencil && isDepthFormat(params.depthStencilFormat))
            if (!checkAndReportError(context, results->depthVerification, totalPixels, "depth attachment"))
            {
                errorMsg += errorDelim;
                errorMsg += "depth attachment";
                errorDelim = ", ";
                allOk      = false;
            }

        if (drawsToDepthStencil && isStencilFormat(params.depthStencilFormat))
            if (!checkAndReportError(context, results->stencilVerification, totalPixels, "stencil attachment"))
            {
                errorMsg += errorDelim;
                errorMsg += "stencil attachment";
                errorDelim = ", ";
                allOk      = false;
            }

        if (!allOk)
        {
            logVerifyImages(context, params, wd, drawsToColor1, drawsToColor2, drawsToColor3, drawsToDepthStencil);
            return tcu::TestStatus::fail(errorMsg);
        }
    }

    const bool verifyOutsideRenderArea = params.clearBeforeRenderPass && !params.renderToWholeFramebuffer;
    if (verifyOutsideRenderArea)
    {
        const VerificationResults *const results =
            static_cast<const VerificationResults *>(wd.singleVerificationBufferAlloc->getHostPtr());
        const uint32_t totalPixels =
            (wd.framebufferSize.x() * wd.framebufferSize.y() - wd.renderArea.z() * wd.renderArea.w()) *
            params.getLayerCount();
        bool allOk = true;

        if (params.numFloatColor1Samples == VK_SAMPLE_COUNT_1_BIT)
            allOk = checkAndReportError(context, results->color1Verification, totalPixels,
                                        "color attachment 1 (outside render area)") &&
                    allOk;
        if (params.numFloatColor2Samples == VK_SAMPLE_COUNT_1_BIT)
            allOk = checkAndReportError(context, results->color2Verification, totalPixels,
                                        "color attachment 2 (outside render area)") &&
                    allOk;
        if (params.numIntColorSamples == VK_SAMPLE_COUNT_1_BIT)
            allOk = checkAndReportError(context, results->color3Verification, totalPixels,
                                        "color attachment 3 (outside render area)") &&
                    allOk;
        if (params.numDepthStencilSamples == VK_SAMPLE_COUNT_1_BIT && isDepthFormat(params.depthStencilFormat))
            allOk = checkAndReportError(context, results->depthVerification, totalPixels,
                                        "depth attachment (outside render area)") &&
                    allOk;
        if (params.numDepthStencilSamples == VK_SAMPLE_COUNT_1_BIT && isStencilFormat(params.depthStencilFormat))
            allOk = checkAndReportError(context, results->stencilVerification, totalPixels,
                                        "stencil attachment (outside render area)") &&
                    allOk;

        if (!allOk)
        {
            logVerifyImages(context, params, wd, drawsToColor1, drawsToColor2, drawsToColor3, drawsToDepthStencil);
            return tcu::TestStatus::fail("Detected corruption outside render area");
        }
    }

    return tcu::TestStatus::pass("Pass");
}

void initConstantColorVerifyPrograms(SourceCollections &programCollection, const TestParams params)
{
    const bool usesSignedIntFormat = params.intColorFormat == VK_FORMAT_R16G16B16A16_SINT;
    const bool layered             = params.getLayerCount() > 1u;
    const char *texType            = layered ? "texture2DArray" : "texture2D";
    const char *fetchCoords        = layered ? "ivec3(coords, layer)" : "ivec2(coords)";
    const char *layerDecl = layered ? "    int layer = int(gl_GlobalInvocationID.z);\n" : "    const int layer = 0;\n";

    // Compute shader - Verify outside render area is intact (float colors)
    {
        std::ostringstream src;
        src << glu::getGLSLVersionDeclaration(glu::GLSL_VERSION_450) << "\n"
            << "#extension GL_EXT_samplerless_texture_functions : require\n"
            << "\n"
            << "layout(push_constant) uniform PushConstants {\n"
            << "    uvec4 area;\n"
            << "    vec4 color;\n"
            << "    uint attachmentNdx;\n"
            << "} params;\n"
            << "\n"
            << "layout(local_size_x = 8, local_size_y = 8) in;\n"
            << "layout(set = 0, binding = 0, std430) writeonly buffer Output {\n"
            << "    uint colorVerification[3];\n"
            << "    uint depthVerification;\n"
            << "    uint stencilVerification;\n"
            << "} sb_out;\n"
            << "layout(set = 0, binding = 1) uniform " << texType << " colorImage;\n"
            << "layout(set = 0, binding = 2, rgba8) uniform writeonly image2DArray verify;\n"
            << "\n"
            << "bool v4matches(vec4 a, vec4 b, float error)\n"
            << "{\n"
            << "    return all(lessThan(abs(a - b), vec4(error)));\n"
            << "}\n"
            << "\n"
            << "void main (void)\n"
            << "{\n"
            << "    if (any(greaterThanEqual(gl_GlobalInvocationID.xy, params.area.zw)))\n"
            << "        return;\n"
            << "\n"
            << "    uvec2 coords = params.area.xy + gl_GlobalInvocationID.xy;\n"
            << layerDecl << "\n"
            << "    vec4 result = vec4(1, 0, 0, 1);\n"
            << "    vec4 color = texelFetch(colorImage, " << fetchCoords << ", 0);\n"
            << "    if (v4matches(color, params.color, 0.01))\n"
            << "    {\n"
            << "        atomicAdd(sb_out.colorVerification[params.attachmentNdx], 1);\n"
            << "        result = vec4(0, 1, 0, 1);\n"
            << "    }\n"
            << "    imageStore(verify, ivec3(coords, 5 * layer + int(params.attachmentNdx)), result);\n"
            << "}\n";

        programCollection.glslSources.add("comp_singleFloat") << glu::ComputeSource(src.str());
    }

    // Compute shader - Verify outside render area is intact (int colors)
    {
        std::ostringstream src;
        src << glu::getGLSLVersionDeclaration(glu::GLSL_VERSION_450) << "\n"
            << "#extension GL_EXT_samplerless_texture_functions : require\n"
            << "\n"
            << "layout(push_constant) uniform PushConstants {\n"
            << "    uvec4 area;\n"
            << "    ivec4 color;\n"
            << "    uint attachmentNdx;\n"
            << "} params;\n"
            << "\n"
            << "layout(local_size_x = 8, local_size_y = 8) in;\n"
            << "layout(set = 0, binding = 0, std430) writeonly buffer Output {\n"
            << "    uint colorVerification[3];\n"
            << "    uint depthVerification;\n"
            << "    uint stencilVerification;\n"
            << "} sb_out;\n"
            << "layout(set = 0, binding = 1) uniform " << (usesSignedIntFormat ? "i" : "u") << texType
            << " colorImage;\n"
            << "layout(set = 0, binding = 2, rgba8) uniform writeonly image2DArray verify;\n"
            << "\n"
            << "bool i4matches(ivec4 a, ivec4 b, int error)\n"
            << "{\n"
            << "    return all(lessThanEqual(abs(a - b), ivec4(error)));\n"
            << "}\n"
            << "\n"
            << "void main (void)\n"
            << "{\n"
            << "    if (any(greaterThanEqual(gl_GlobalInvocationID.xy, params.area.zw)))\n"
            << "        return;\n"
            << "\n"
            << "    uvec2 coords = params.area.xy + gl_GlobalInvocationID.xy;\n"
            << layerDecl << "\n"
            << "    vec4 result = vec4(1, 0, 0, 1);\n"
            << "    ivec4 color = ivec4(texelFetch(colorImage, " << fetchCoords << ", 0));\n"
            << "    if (i4matches(color, params.color, 0))\n"
            << "    {\n"
            << "        atomicAdd(sb_out.colorVerification[params.attachmentNdx], 1);\n"
            << "        result = vec4(0, 1, 0, 1);\n"
            << "    }\n"
            << "    imageStore(verify, ivec3(coords, 5 * layer + int(params.attachmentNdx)), result);\n"
            << "}\n";

        programCollection.glslSources.add("comp_singleInt") << glu::ComputeSource(src.str());
    }

    // Compute shader - Verify outside render area is intact (depth)
    {
        std::ostringstream src;
        src << glu::getGLSLVersionDeclaration(glu::GLSL_VERSION_450) << "\n"
            << "#extension GL_EXT_samplerless_texture_functions : require\n"
            << "\n"
            << "layout(push_constant) uniform PushConstants {\n"
            << "    uvec4 area;\n"
            << "    float depthData;\n"
            << "} params;\n"
            << "\n"
            << "layout(local_size_x = 8, local_size_y = 8) in;\n"
            << "layout(set = 0, binding = 0, std430) writeonly buffer Output {\n"
            << "    uint colorVerification[3];\n"
            << "    uint depthVerification;\n"
            << "    uint stencilVerification;\n"
            << "} sb_out;\n"
            << "layout(set = 0, binding = 1) uniform " << texType << " depthImage;\n"
            << "layout(set = 0, binding = 2, rgba8) uniform writeonly image2DArray verify;\n"
            << "\n"
            << "bool fmatches(float a, float b, float error)\n"
            << "{\n"
            << "    return abs(a - b) < error;\n"
            << "}\n"
            << "\n"
            << "void main (void)\n"
            << "{\n"
            << "    if (any(greaterThanEqual(gl_GlobalInvocationID.xy, params.area.zw)))\n"
            << "        return;\n"
            << "\n"
            << "    uvec2 coords = params.area.xy + gl_GlobalInvocationID.xy;\n"
            << layerDecl << "\n"
            << "    vec4 result = vec4(1, 0, 0, 1);\n"
            << "    float depth  = texelFetch(depthImage, " << fetchCoords << ", 0).r;\n"
            << "    if (fmatches(depth, params.depthData, 0.01))\n"
            << "    {\n"
            << "        atomicAdd(sb_out.depthVerification, 1);\n"
            << "        result = vec4(0, 1, 0, 1);\n"
            << "    }\n"
            << "    imageStore(verify, ivec3(coords, 5 * layer + 3), result);\n"
            << "}\n";

        programCollection.glslSources.add("comp_singleDepth") << glu::ComputeSource(src.str());
    }

    // Compute shader - Verify outside render area is intact (stencil)
    {
        std::ostringstream src;
        src << glu::getGLSLVersionDeclaration(glu::GLSL_VERSION_450) << "\n"
            << "#extension GL_EXT_samplerless_texture_functions : require\n"
            << "\n"
            << "layout(push_constant) uniform PushConstants {\n"
            << "    uvec4 area;\n"
            << "    uint stencilData;\n"
            << "} params;\n"
            << "\n"
            << "layout(local_size_x = 8, local_size_y = 8) in;\n"
            << "layout(set = 0, binding = 0, std430) writeonly buffer Output {\n"
            << "    uint colorVerification[3];\n"
            << "    uint depthVerification;\n"
            << "    uint stencilVerification;\n"
            << "} sb_out;\n"
            << "layout(set = 0, binding = 1) uniform u" << texType << " stencilImage;\n"
            << "layout(set = 0, binding = 2, rgba8) uniform writeonly image2DArray verify;\n"
            << "\n"
            << "bool umatches(uint a, uint b, uint error)\n"
            << "{\n"
            << "    return abs(a - b) <= error;\n"
            << "}\n"
            << "\n"
            << "void main (void)\n"
            << "{\n"
            << "    if (any(greaterThanEqual(gl_GlobalInvocationID.xy, params.area.zw)))\n"
            << "        return;\n"
            << "\n"
            << "    uvec2 coords = params.area.xy + gl_GlobalInvocationID.xy;\n"
            << layerDecl << "\n"
            << "    vec4 result = vec4(1, 0, 0, 1);\n"
            << "    uint stencil = texelFetch(stencilImage, " << fetchCoords << ", 0).r;\n"
            << "    if (umatches(stencil, params.stencilData, 0))\n"
            << "    {\n"
            << "        atomicAdd(sb_out.stencilVerification, 1);\n"
            << "        result = vec4(0, 1, 0, 1);\n"
            << "    }\n"
            << "    imageStore(verify, ivec3(coords, 5 * layer + 4), result);\n"
            << "}\n";

        programCollection.glslSources.add("comp_singleStencil") << glu::ComputeSource(src.str());
    }
}

void initBasicPrograms(SourceCollections &programCollection, const TestParams params)
{
    // Vertex shader - position
    {
        std::ostringstream src;
        src << glu::getGLSLVersionDeclaration(glu::GLSL_VERSION_450) << "\n"
            << (params.useMultilayer ? "#extension GL_ARB_shader_viewport_layer_array : require\n" : "") << "\n"
            << "layout(location = 0) in  vec4 in_position;\n"
            << "\n"
            << "out gl_PerVertex {\n"
            << "    vec4 gl_Position;\n"
            << "};\n"
            << "\n"
            << "void main(void)\n"
            << "{\n"
            << "    gl_Position = in_position;\n"
            // With layered rendering the same geometry is drawn once per layer, each instance targeting one layer.
            << (params.useMultilayer ? "    gl_Layer = gl_InstanceIndex;\n" : "") << "}\n";

        if (params.useMultilayer)
        {
            programCollection.glslSources.add("vert")
                << glu::VertexSource(src.str())
                << ShaderBuildOptions(programCollection.usedVulkanVersion, SPIRV_VERSION_1_5, 0u);
        }
        else
        {
            programCollection.glslSources.add("vert") << glu::VertexSource(src.str());
        }
    }

    const bool usesSignedIntFormat = params.intColorFormat == VK_FORMAT_R16G16B16A16_SINT;
    const char *intTypePrefix      = usesSignedIntFormat ? "i" : "u";

    // The framebuffer contains four attachments with the same number of samples.
    // The fragment shader outputs a different color per sample (in a gradient) to verify that the multisampled image actually has that many samples:
    //
    // - For samples [4s, 4s+3), the shader outputs:
    //
    //     Vec4(0, v, v, v),
    //     Vec4(v, 0, v, v),
    //     Vec4(v, v, 0, v),
    //     Vec4(v, v, v, 0),
    //
    //   for float attachments where v = 1-s*0.2. For sample s, it outputs:
    //
    //     UVec4(v, v + 1, v + 2, v + 3),
    //
    //   for the int attachment where v = (s+1)*(s+1)*10.
    //
    // Additionally, the fragment shader outputs depth based on the sample index as well.  For sample s, it outputs 1 - (s^1)/16.
    // Note that ^1 ensures VK_RESOLVE_MODE_SAMPLE_ZERO_BIT and VK_RESOLVE_MODE_MAX_BIT produce different values.
    {
        const TestParams::PerPass &perPass = params.perPass[0];

        // The shader outputs up to 16 samples
        const uint32_t numSamples = static_cast<uint32_t>(perPass.numSamples);

        DE_ASSERT(numSamples <= 16);

        std::ostringstream src;
        src << glu::getGLSLVersionDeclaration(glu::GLSL_VERSION_450) << "\n"
            << "\n"
            << "layout(location = " << perPass.floatColor1Location << ") out vec4 o_color1;\n"
            << "layout(location = " << perPass.floatColor2Location << ") out vec4 o_color2;\n"
            << "layout(location = " << perPass.intColorLocation << ") out " << intTypePrefix << "vec4 o_color3;\n"
            << "\n"
            << "layout(push_constant) uniform PushConstants {\n"
            << "    uvec4 area;\n"
            << "} params;\n"
            << "\n"
            << "void main(void)\n"
            << "{\n"
            << "    vec2 uv = (gl_FragCoord.xy - vec2(params.area.xy)) / vec2(params.area.zw);\n";
        for (uint32_t sampleID = 0; sampleID < numSamples; ++sampleID)
        {
            const char *uvComponent = sampleID % 2 == 0 ? "uv.x" : "uv.y";

            const float floatValue  = 1 - static_cast<float>(sampleID / 4) * 0.2f;
            const uint32_t intValue = (sampleID + 1) * (sampleID + 1) * 10;
            const float depthValue  = 1 - static_cast<float>(sampleID ^ 1) / 16.0f;

            const Vec4 floatChannels(sampleID % 4 == 0 ? 0 : floatValue, sampleID % 4 == 1 ? 0 : floatValue,
                                     sampleID % 4 == 2 ? 0 : floatValue, sampleID % 4 == 3 ? 0 : floatValue);
            const UVec4 intChannels(intValue, intValue + 1, intValue + 2, intValue + 3);

            src << "    " << (sampleID == 0 ? "" : "else ") << "if (gl_SampleID == " << sampleID << ")\n"
                << "    {\n"
                << "        o_color1 = vec4(" << floatChannels.x() << ", " << floatChannels.y() << ", "
                << floatChannels.z() << ", " << floatChannels.w() << ") * " << uvComponent << ";\n"
                << "        o_color2 = vec4(" << floatChannels.x() << ", " << floatChannels.y() << ", "
                << floatChannels.z() << ", " << floatChannels.w() << ") * " << uvComponent << ";\n"
                << "        o_color3 = " << intTypePrefix << "vec4(vec4(" << intChannels.x() << ", " << intChannels.y()
                << ", " << intChannels.z() << ", " << intChannels.w() << ") * " << uvComponent << ");\n"
                << "        gl_FragDepth = " << depthValue << ";\n"
                << "    }\n";
        }
        src << "}\n";

        programCollection.glslSources.add("frag") << glu::FragmentSource(src.str());
    }

    // Compute shader - verify the results of rendering
    //
    // Take the formulas used for the fragment shader.  Note the following:
    //
    //    n-1
    //    sum(1 - s*0.2)
    //     0                 n - (n*(n-1))/2 * 0.2
    //  ----------------- = ----------------------- = 1 - (n-1)*0.1
    //          n                    n
    //
    // When rendering is done to every sample and the attachment is resolved, we expect:
    //
    // - For float attachments, average of:
    //   * Horizontal gradient:
    //
    //       Vec4(0, 1, 1, 1)            if 2 samples
    //       Vec4(0.5v, v, 0.5v, v)        o.w. where v = 1 - (n - 1)*0.1 where n = floor(sampleCount / 4).
    //
    //   * Vertical gradient:
    //
    //       Vec4(1, 0, 1, 1)            if 2 samples
    //       Vec4(v, 0.5v, v, 0.5v)        o.w. where v = 1 - (n - 1)*0.1 where n = floor(sampleCount / 4).
    //
    // - For the int attachments, any of UVec4(v, v + 1, v + 2, v + 3) where v = (s+1)*(s+1)*10
    // - For the depth attachment, either 1 or 1-1/16 based on whether MAX or SAMPLE_ZERO resolve modes are selected respectively.
    // - For the stencil attachment, expect the clear value + 1.
    {
        const TestParams::PerPass &perPass = params.perPass[0];

        // The shader outputs up to 16 samples
        const uint32_t numSamples = static_cast<uint32_t>(perPass.numSamples);

        const float floatValue = 1 - static_cast<float>((numSamples / 4) - 1) * 0.1f;

        const bool layered      = params.getLayerCount() > 1u;
        const char *texType     = layered ? "texture2DArray" : "texture2D";
        const char *fetchCoords = layered ? "ivec3(coords, layer)" : "ivec2(coords)";
        const char *layerDecl =
            layered ? "    int layer = int(gl_GlobalInvocationID.z);\n" : "    const int layer = 0;\n";

        const Vec4 floatExpectHorizontal =
            numSamples == 2 ? Vec4(0, 1, 1, 1) : Vec4(0.5f * floatValue, floatValue, 0.5f * floatValue, floatValue);
        const Vec4 floatExpectVertical =
            numSamples == 2 ? Vec4(1, 0, 1, 1) : Vec4(floatValue, 0.5f * floatValue, floatValue, 0.5f * floatValue);

        std::ostringstream src;
        src << glu::getGLSLVersionDeclaration(glu::GLSL_VERSION_450) << "\n"
            << "#extension GL_EXT_samplerless_texture_functions : require\n"
            << "\n"
            << "layout(push_constant) uniform PushConstants {\n"
            << "    uvec4 area;\n"
            << "    uint stencilExpect;\n"
            << "} params;\n"
            << "\n"
            << "layout(local_size_x = 8, local_size_y = 8) in;\n"
            << "layout(set = 0, binding = 0, std430) writeonly buffer Output {\n"
            << "    uint colorVerification[3];\n"
            << "    uint depthVerification;\n"
            << "    uint stencilVerification;\n"
            << "} sb_out;\n"
            << "layout(set = 0, binding = 1) uniform " << texType << " color1Image;\n"
            << "layout(set = 0, binding = 2) uniform " << texType << " color2Image;\n"
            << "layout(set = 0, binding = 3) uniform " << (usesSignedIntFormat ? "i" : "u") << texType
            << " color3Image;\n";
        if (isDepthFormat(params.depthStencilFormat))
            src << "layout(set = 0, binding = 4) uniform " << texType << " depthImage;\n";
        if (isStencilFormat(params.depthStencilFormat))
            src << "layout(set = 0, binding = 5) uniform u" << texType << " stencilImage;\n";
        src << "layout(set = 0, binding = 6, rgba8) uniform writeonly image2DArray verify;\n"
            << "\n"
            << "bool fmatches(float a, float b, float error)\n"
            << "{\n"
            << "    return abs(a - b) < error;\n"
            << "}\n"
            << "bool umatches(uint a, uint b, uint error)\n"
            << "{\n"
            << "    return abs(a - b) <= error;\n"
            << "}\n"
            << "bool v4matches(vec4 a, vec4 b, vec4 error)\n"
            << "{\n"
            << "    return all(lessThan(abs(a - b), error));\n"
            << "}\n"
            << "bool i4matchesEither(ivec4 a, ivec4 b, ivec4 c, int errorB, int errorC)\n"
            << "{\n"
            << "    return all(lessThanEqual(abs(a - b), ivec4(errorB))) || all(lessThanEqual(abs(a - c), "
               "ivec4(errorC)));\n"
            << "}\n"
            << "\n"
            << "void main (void)\n"
            << "{\n"
            << "    if (any(greaterThanEqual(gl_GlobalInvocationID.xy, params.area.zw)))\n"
            << "        return;\n"
            << "\n"
            << "    uvec2 coords = params.area.xy + gl_GlobalInvocationID.xy;\n"
            << "    vec2 uv = (vec2(gl_GlobalInvocationID.xy) + vec2(0.5)) / vec2(params.area.zw);\n"
            << layerDecl << "\n"
            << "    vec4 result1 = vec4(1, 0, 0, 1);\n"
            << "    vec4 color1 = texelFetch(color1Image, " << fetchCoords << ", 0);\n"
            << "    vec4 expected1H = vec4(" << floatExpectHorizontal.x() << ", " << floatExpectHorizontal.y() << ", "
            << floatExpectHorizontal.z() << ", " << floatExpectHorizontal.w() << ");\n"
            << "    vec4 expected1V = vec4(" << floatExpectVertical.x() << ", " << floatExpectVertical.y() << ", "
            << floatExpectVertical.z() << ", " << floatExpectVertical.w() << ");\n"
            << "    vec4 expected1 = (expected1H * uv.x + expected1V * uv.y) / 2.0;\n"
            // Allow room for precision errors.  Rendering happens at sample locations while verification uv is in the middle of pixel.
            << "    if (v4matches(color1, expected1, max(expected1H / float(params.area.z), expected1V / "
               "float(params.area.w)) + 2.0/255.0))\n"
            << "    {\n"
            << "        atomicAdd(sb_out.colorVerification[0], 1);\n"
            << "        result1 = vec4(0, 1, 0, 1);\n"
            << "    }\n"
            << "    imageStore(verify, ivec3(coords, 5 * layer + 0), result1);\n"
            << "\n"
            << "    vec4 result2 = vec4(1, 0, 0, 1);\n"
            << "    vec4 color2 = texelFetch(color2Image, " << fetchCoords
            << ", 0);\n"
            // Allow room for precision errors.  Rendering happens at sample locations while verification uv is in the middle of pixel.
            << "    if (v4matches(color2, expected1, max(expected1H / float(params.area.z), expected1V / "
               "float(params.area.w)) + 2.0/1024.0))\n"
            << "    {\n"
            << "        atomicAdd(sb_out.colorVerification[1], 1);\n"
            << "        result2 = vec4(0, 1, 0, 1);\n"
            << "    }\n"
            << "    imageStore(verify, ivec3(coords, 5 * layer + 1), result2);\n"
            << "\n"
            << "    vec4 result3 = vec4(1, 0, 0, 1);\n"
            << "    ivec4 color3 = ivec4(texelFetch(color3Image, " << fetchCoords << ", 0));\n"
            << "    if (";
        for (uint32_t sampleID = 0; sampleID < numSamples; ++sampleID)
        {
            const uint32_t intValue = (sampleID + 1) * (sampleID + 1) * 10;
            const UVec4 intExpect(intValue, intValue + 1, intValue + 2, intValue + 3);

            src << (sampleID == 0 ? "" : "        || ") << "i4matchesEither(color3, ivec4(vec4(" << intExpect.x()
                << ", " << intExpect.y() << ", " << intExpect.z() << ", " << intExpect.w() << ") * uv.x), "
                << "ivec4(vec4(" << intExpect.x() << ", " << intExpect.y() << ", " << intExpect.z() << ", "
                << intExpect.w()
                << ") * uv.y), "
                // Allow room for precision errors.  Rendering happens at sample locations while verification uv is in the middle of pixel.
                << intValue << " / int(params.area.z) + 1, " << intValue << " / int(params.area.w) + 1)"
                << (sampleID == numSamples - 1 ? ")" : "") << "\n";
        }
        src << "    {\n"
            << "        atomicAdd(sb_out.colorVerification[2], 1);\n"
            << "        result3 = vec4(0, 1, 0, 1);\n"
            << "    }\n"
            << "    imageStore(verify, ivec3(coords, 5 * layer + 2), result3);\n"
            << "\n";
        if (isDepthFormat(params.depthStencilFormat))
        {
            const float expect =
                perPass.depthStencilResolveMode == VK_RESOLVE_MODE_SAMPLE_ZERO_BIT ? 1 - 1 / 16.0f : 1.0f;

            src << "    vec4 resultDepth = vec4(1, 0, 0, 1);\n"
                << "    float depth  = texelFetch(depthImage, " << fetchCoords << ", 0).r;\n"
                << "    if (fmatches(depth, " << expect << ", 0.01))\n"
                << "    {\n"
                << "        atomicAdd(sb_out.depthVerification, 1);\n"
                << "        resultDepth = vec4(0, 1, 0, 1);\n"
                << "    }\n"
                << "    imageStore(verify, ivec3(coords, 5 * layer + 3), resultDepth);\n";
        }
        if (isStencilFormat(params.depthStencilFormat))
        {
            src << "    vec4 resultStencil = vec4(1, 0, 0, 1);\n"
                << "    uint stencil = texelFetch(stencilImage, " << fetchCoords << ", 0).r;\n"
                << "    if (umatches(stencil, params.stencilExpect, 0))\n"
                << "    {\n"
                << "        atomicAdd(sb_out.stencilVerification, 1);\n"
                << "        resultStencil = vec4(0, 1, 0, 1);\n"
                << "    }\n"
                << "    imageStore(verify, ivec3(coords, 5 * layer + 4), resultStencil);\n";
        }
        src << "}\n";

        programCollection.glslSources.add("comp") << glu::ComputeSource(src.str());
    }

    // Always generate constant-color checks as they are used by vkCmdClearAttachments tests
    initConstantColorVerifyPrograms(programCollection, params);
}

void dispatchVerifyBasic(Context &context, const TestParams &params, WorkingData &wd, TestObjects &testObjects)
{
    const DeviceInterface &vk = context.getDeviceInterface();

    postDrawBarrier(context, testObjects);

    const VkPushConstantRange &verifyPushConstantRange = {
        VK_SHADER_STAGE_COMPUTE_BIT,                             // VkShaderStageFlags    stageFlags;
        0,                                                       // uint32_t              offset;
        static_cast<uint32_t>(sizeof(UVec4) + sizeof(uint32_t)), // uint32_t              size;
    };

    Move<VkPipelineLayout> verifyPipelineLayout;
    setupVerifyDescriptorSetAndPipeline(context, params, wd, testObjects, &verifyPushConstantRange,
                                        verifyPipelineLayout);

    const uint32_t stencilExpect = params.clearValues[3].depthStencil.stencil + 1;

    vk.cmdPushConstants(*testObjects.cmdBuffer, *verifyPipelineLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(UVec4),
                        &wd.renderArea);
    vk.cmdPushConstants(*testObjects.cmdBuffer, *verifyPipelineLayout, VK_SHADER_STAGE_COMPUTE_BIT, sizeof(UVec4),
                        sizeof(uint32_t), &stencilExpect);
    vk.cmdDispatch(*testObjects.cmdBuffer, (wd.renderArea.z() + 7) / 8, (wd.renderArea.w() + 7) / 8,
                   params.getLayerCount());

    postVerifyBarrier(context, testObjects, wd.verificationBuffer);
}

void drawBasic(Context &context, const TestParams &params, WorkingData &wd, TestObjects &testObjects)
{
    const InstanceInterface &vki          = context.getInstanceInterface();
    const DeviceInterface &vk             = context.getDeviceInterface();
    const VkPhysicalDevice physicalDevice = context.getPhysicalDevice();
    const VkDevice device                 = context.getDevice();
    VkPipelineRenderingCreateInfo pipelineRenderingCreateInfo;
    std::vector<VkFormat> colorAttachmentFormats = {VK_FORMAT_UNDEFINED, VK_FORMAT_UNDEFINED, VK_FORMAT_UNDEFINED,
                                                    VK_FORMAT_UNDEFINED};
    std::vector<VkRenderingAttachmentInfo> colorAttachmentInfos(4u);
    VkRenderingAttachmentInfo depthStencilAttachmentInfo;

    DE_ASSERT(params.perPass.size() == 1);

    if (params.clearBeforeRenderPass)
    {
        clearImagesBeforeDraw(context, params, wd, testObjects);
    }

    // This avoids write-after-write sync hazards with attachment layout transitions after the pre-clear.
    preRenderingImageLayoutTransition(context, params, wd, testObjects);

    if (params.dynamicRendering)
    {
        initResolveImageLayouts(context, params, wd, testObjects);
    }

    // Create a render pass and a framebuffer
    {
        std::vector<VkSubpassDescription2> subpasses;
        std::vector<VkImage> images;
        std::vector<VkImageView> attachments;
        std::vector<VkAttachmentDescription2> attachmentDescriptions;
        std::vector<VkAttachmentReference2> attachmentReferences;
        std::vector<VkAttachmentReference2> resolveAttachmentReferences;
        VkMultisampledRenderToSingleSampledInfoEXT msrtss;
        VkSubpassDescriptionDepthStencilResolve depthStencilResolve;
        int32_t attachmentNdxes[8] = {-1, -1, -1, -1, -1, -1, -1, -1};
        uint32_t attachmentUseMask = 0;

        initializeAttachments(params, wd, images, attachments, 0, attachmentNdxes);

        if (params.dynamicRendering)
        {
            initializeRenderingAttachmentInfos(params, wd, colorAttachmentInfos, depthStencilAttachmentInfo,
                                               colorAttachmentFormats, attachmentNdxes, attachmentUseMask, 0u,
                                               ResolveUse::Auto);

            pipelineRenderingCreateInfo = {
                VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO,     // VkStructureType    sType
                nullptr,                                              // const void*        pNext
                params.getViewMask(),                                 // uint32_t            viewMask
                static_cast<uint32_t>(colorAttachmentFormats.size()), // uint32_t            colorAttachmentCount
                colorAttachmentFormats.data(),                        // const VkFormat*    pColorAttachmentFormats
                VK_FORMAT_UNDEFINED,                                  // VkFormat            depthAttachmentFormat
                VK_FORMAT_UNDEFINED                                   // VkFormat            stencilAttachmentFormat
            };

            if (params.usesDepthStencilInPass(0))
            {
                if (isDepthFormat(params.depthStencilFormat))
                    pipelineRenderingCreateInfo.depthAttachmentFormat = params.depthStencilFormat;
                if (isStencilFormat(params.depthStencilFormat))
                    pipelineRenderingCreateInfo.stencilAttachmentFormat = params.depthStencilFormat;
            }
        }
        else
        {
            initializeAttachmentDescriptions(params, attachmentDescriptions, params.clearBeforeRenderPass,
                                             attachmentNdxes, attachmentUseMask, true);

            addSubpassDescription(params, 0, attachmentReferences, resolveAttachmentReferences, depthStencilResolve,
                                  nullptr, msrtss, subpasses, {}, attachmentNdxes);

            createRenderPassAndFramebuffer(context, wd, testObjects, params.pipelineConstructionType, images,
                                           attachments, attachmentDescriptions, subpasses, {},
                                           params.getFramebufferLayerCount());
        }
    }

    {
        const VkPushConstantRange &pushConstantRange = {
            VK_SHADER_STAGE_FRAGMENT_BIT,         // VkShaderStageFlags    stageFlags;
            0,                                    // uint32_t              offset;
            static_cast<uint32_t>(sizeof(UVec4)), // uint32_t              size;
        };

        const ShaderWrapper vertexModule(ShaderWrapper(vk, device, context.getBinaryCollection().get("vert"), 0u));
        const ShaderWrapper fragmentModule(ShaderWrapper(vk, device, context.getBinaryCollection().get("frag"), 0u));
        const PipelineLayoutWrapper pipelineLayout(params.pipelineConstructionType, vk, device, 0, nullptr, 1,
                                                   &pushConstantRange);

        testObjects.graphicsPipelines.push_back(pipeline::makeGraphicsPipeline(
            vki, vk, physicalDevice, device, context.getDeviceExtensions(), params.pipelineConstructionType,
            pipelineLayout, params.dynamicRendering ? VK_NULL_HANDLE : *testObjects.renderPassFramebuffers.back(),
            params.dynamicRendering ? &pipelineRenderingCreateInfo : nullptr, nullptr, vertexModule, fragmentModule,
            Blend::No, DepthTest::AlwaysAndWrite, StencilTest::IncrementAndClamp, kAllStencilBits, 0, 0,
            params.perPass[0].intColorLocation, wd.renderArea, wd.renderArea, params.perPass[0].numSamples,
            params.useGarbageAttachment));

        if (params.dynamicRendering)
        {
            startRendering(context, params, wd, testObjects, static_cast<uint32_t>(colorAttachmentFormats.size()),
                           colorAttachmentInfos, depthStencilAttachmentInfo, depthStencilAttachmentInfo, 0u);
        }
        else
        {
            startRenderPass(context, wd, testObjects, DE_LENGTH_OF_ARRAY(params.clearValues), params.clearValues);
        }

        const VkDeviceSize vertexBufferOffset = 0;
        vk.cmdBindVertexBuffers(*testObjects.cmdBuffer, 0u, 1u, &wd.vertexBuffer.get(), &vertexBufferOffset);

        vk.cmdPushConstants(*testObjects.cmdBuffer, *pipelineLayout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(UVec4),
                            &wd.renderArea);
        (*testObjects.graphicsPipelines.back()).bind(*testObjects.cmdBuffer);
        vk.cmdDraw(*testObjects.cmdBuffer, 3, params.getDrawInstanceCount(), 0u, 0u);

        if (params.dynamicRendering)
        {
            vk.cmdEndRendering(*testObjects.cmdBuffer);
        }
        else
        {
            testObjects.renderPassFramebuffers.back().end(vk, *testObjects.cmdBuffer);
        }
    }

    if (params.dynamicRendering)
    {
        postRenderingImageLayoutTransition(context, params, wd, testObjects);
        postRenderingResolveImageLayoutTransition(context, params, wd, testObjects);
    }

    // Verify results
    dispatchVerifyBasic(context, params, wd, testObjects);
}

bool verifyCubemapSupport(Context &context, const TestParams &params, std::string &msg)
{
    if (!checkCubeImageRequirements(context, params.floatColor1Format, colorImageUsageFlags,
                                    params.numFloatColor1Samples, msg))
        return false;

    if (!checkCubeImageRequirements(context, params.floatColor2Format, colorImageUsageFlags,
                                    params.numFloatColor2Samples, msg))
        return false;

    if (!checkCubeImageRequirements(context, params.intColorFormat, colorImageUsageFlags, params.numIntColorSamples,
                                    msg))
        return false;

    if (!checkCubeImageRequirements(context, params.depthStencilFormat, depthStencilImageUsageFlags,
                                    params.numDepthStencilSamples, msg))
        return false;

    return true;
}

//! Verify multisampled rendering is done with the exact number of samples.
tcu::TestStatus testBasic(Context &context, const TestParams params)
{
    WorkingData wd;
    TestObjects testObjects(context);

    // Verify that cubemaps have the same support as 2d images
    if (params.useCubemapImages)
    {
        std::string msg;
        if (!verifyCubemapSupport(context, params, msg))
        {
            return tcu::TestStatus::fail(msg);
        }
    }

    testStart(context, params, wd, testObjects);

    drawBasic(context, params, wd, testObjects);

    testEnd(context, params, wd, testObjects);
    return verify(context, params, wd);
}

void generateBasicTest(de::Random &rng, TestParams &params, const VkSampleCountFlagBits sampleCount,
                       const VkResolveModeFlagBits resolveMode, const bool renderToWholeFramebuffer)
{
    params.perPass.resize(1);

    TestParams::PerPass &perPass = params.perPass[0];

    // Set the sample count for attachments.
    if (params.isMultisampledRenderToSingleSampled)
    {
        params.numFloatColor1Samples  = VK_SAMPLE_COUNT_1_BIT;
        params.numFloatColor2Samples  = VK_SAMPLE_COUNT_1_BIT;
        params.numIntColorSamples     = VK_SAMPLE_COUNT_1_BIT;
        params.numDepthStencilSamples = VK_SAMPLE_COUNT_1_BIT;

        perPass.resolveFloatColor1  = false;
        perPass.resolveFloatColor2  = false;
        perPass.resolveIntColor     = false;
        perPass.resolveDepthStencil = false;
    }
    else
    {
        params.numFloatColor1Samples  = sampleCount;
        params.numFloatColor2Samples  = sampleCount;
        params.numIntColorSamples     = sampleCount;
        params.numDepthStencilSamples = sampleCount;

        perPass.resolveFloatColor1  = true;
        perPass.resolveFloatColor2  = true;
        perPass.resolveIntColor     = true;
        perPass.resolveDepthStencil = true;
    }
    perPass.depthStencilResolveMode = resolveMode;

    perPass.numSamples = sampleCount;

    // Set locations for the color attachments.
    perPass.floatColor1Location = 0;
    perPass.floatColor2Location = 1;
    perPass.intColorLocation    = 2;

    // Depth/stencil is always used
    perPass.hasDepthStencil = true;

    // Always clear before render pass so outside render area can be verified.
    params.clearBeforeRenderPass    = true;
    params.renderToWholeFramebuffer = renderToWholeFramebuffer;
    params.testBlendsColors         = false;

    // Set random clear values.
    generateRandomClearValues(rng, params, params.clearValues, false);

    params.rngSeed = rng.getUint32();
}

void dispatchVerifyClearAttachments(Context &context, const TestParams &params, WorkingData &wd,
                                    TestObjects &testObjects, const UVec4 regions[RegionCount],
                                    const VkClearValue clearValues[RegionCount - 1][4])
{
    const DeviceInterface &vk = context.getDeviceInterface();

    postDrawBarrier(context, testObjects);

    const VkPushConstantRange &verifyPushConstantRange = {
        VK_SHADER_STAGE_COMPUTE_BIT,                             // VkShaderStageFlags    stageFlags;
        0,                                                       // uint32_t              offset;
        static_cast<uint32_t>(sizeof(UVec4) + sizeof(uint32_t)), // uint32_t              size;
    };

    Move<VkPipelineLayout> verifyPipelineLayout;
    setupVerifyDescriptorSetAndPipeline(context, params, wd, testObjects, &verifyPushConstantRange,
                                        verifyPipelineLayout);

    const uint32_t stencilExpect[2] = {
        // For region 0, there's a single draw that increments the cleared stencil
        params.clearValues[3].depthStencil.stencil + 1,
        // For region 1, there's a vkCmdClearAttachments followed by a draw that increments that stencil value
        clearValues[0][3].depthStencil.stencil + 1,
    };

    // Verify regions 0 and 1 have gradient colors.
    for (uint32_t regionNdx = 0; regionNdx < 2; ++regionNdx)
    {
        vk.cmdPushConstants(*testObjects.cmdBuffer, *verifyPipelineLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0,
                            sizeof(UVec4), &regions[regionNdx]);
        vk.cmdPushConstants(*testObjects.cmdBuffer, *verifyPipelineLayout, VK_SHADER_STAGE_COMPUTE_BIT, sizeof(UVec4),
                            sizeof(uint32_t), &stencilExpect[regionNdx]);
        vk.cmdDispatch(*testObjects.cmdBuffer, (regions[regionNdx].z() + 7) / 8, (regions[regionNdx].w() + 7) / 8, 1);

        postVerifyBarrier(context, testObjects, wd.verificationBuffer);
    }

    // Verify the rest of the regions have clear values.  Note that clearValues[0] is unused as it's overriden with a draw call to region 1.
    for (uint32_t regionNdx = 2; regionNdx < RegionCount; ++regionNdx)
    {
        const VkClearValue *regionClearValues = clearValues[regionNdx - 1];
        const UVec4 &region                   = regions[regionNdx];

        {
            const VerifySingleFloatPushConstants verifyColor1 = {
                region,
                Vec4(regionClearValues[0].color.float32[0], regionClearValues[0].color.float32[1],
                     regionClearValues[0].color.float32[2], regionClearValues[0].color.float32[3]),
                0,
            };
            dispatchVerifyConstantColor(context, testObjects, wd.getResolvedFloatColorImage1View(params),
                                        VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, wd.verify.view, wd.verificationBuffer,
                                        static_cast<uint32_t>(sizeof(verifyColor1)), &verifyColor1, "comp_singleFloat");
        }

        {
            const VerifySingleFloatPushConstants verifyColor2 = {
                region,
                Vec4(regionClearValues[1].color.float32[0], regionClearValues[1].color.float32[1],
                     regionClearValues[1].color.float32[2], regionClearValues[1].color.float32[3]),
                1,
            };
            dispatchVerifyConstantColor(context, testObjects, wd.getResolvedFloatColorImage2View(params),
                                        VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, wd.verify.view, wd.verificationBuffer,
                                        static_cast<uint32_t>(sizeof(verifyColor2)), &verifyColor2, "comp_singleFloat");
        }

        {
            const VerifySingleIntPushConstants verifyColor3 = {
                region,
                IVec4(regionClearValues[2].color.int32[0], regionClearValues[2].color.int32[1],
                      regionClearValues[2].color.int32[2], regionClearValues[2].color.int32[3]),
                2,
            };
            dispatchVerifyConstantColor(context, testObjects, wd.getResolvedIntColorImageView(params),
                                        VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, wd.verify.view, wd.verificationBuffer,
                                        static_cast<uint32_t>(sizeof(verifyColor3)), &verifyColor3, "comp_singleInt");
        }

        if (isDepthFormat(params.depthStencilFormat))
        {
            const VerifySingleDepthPushConstants verifyDepth = {
                region,
                regionClearValues[3].depthStencil.depth,
            };
            dispatchVerifyConstantColor(context, testObjects, wd.getResolvedDepthOnlyImageView(params),
                                        VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL, wd.verify.view,
                                        wd.verificationBuffer, static_cast<uint32_t>(sizeof(verifyDepth)), &verifyDepth,
                                        "comp_singleDepth");
        }

        if (isStencilFormat(params.depthStencilFormat))
        {
            const VerifySingleStencilPushConstants verifyStencil = {
                region,
                regionClearValues[3].depthStencil.stencil,
            };
            dispatchVerifyConstantColor(context, testObjects, wd.getResolvedStencilOnlyImageView(params),
                                        VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL, wd.verify.view,
                                        wd.verificationBuffer, static_cast<uint32_t>(sizeof(verifyStencil)),
                                        &verifyStencil, "comp_singleStencil");
        }
    }
}

void drawClearAttachments(Context &context, const TestParams &params, WorkingData &wd, TestObjects &testObjects)
{
    const InstanceInterface &vki          = context.getInstanceInterface();
    const DeviceInterface &vk             = context.getDeviceInterface();
    const VkPhysicalDevice physicalDevice = context.getPhysicalDevice();
    const VkDevice device                 = context.getDevice();
    VkPipelineRenderingCreateInfo pipelineRenderingCreateInfo;
    std::vector<VkFormat> colorAttachmentFormats = {VK_FORMAT_UNDEFINED, VK_FORMAT_UNDEFINED, VK_FORMAT_UNDEFINED,
                                                    VK_FORMAT_UNDEFINED};
    std::vector<VkRenderingAttachmentInfo> colorAttachmentInfos(4u);
    VkRenderingAttachmentInfo depthStencilAttachmentInfo;

    DE_ASSERT(params.perPass.size() == 1);

    if (params.clearBeforeRenderPass)
    {
        clearImagesBeforeDraw(context, params, wd, testObjects);
    }

    // Avoid write-after-write hazard with layout transitions by pre-transitioning attachments.
    preRenderingImageLayoutTransition(context, params, wd, testObjects);

    if (params.dynamicRendering)
    {
        initResolveImageLayouts(context, params, wd, testObjects);
    }

    // Create a render pass and a framebuffer
    {
        std::vector<VkSubpassDescription2> subpasses;
        std::vector<VkImage> images;
        std::vector<VkImageView> attachments;
        std::vector<VkAttachmentDescription2> attachmentDescriptions;
        std::vector<VkAttachmentReference2> attachmentReferences;
        std::vector<VkAttachmentReference2> resolveAttachmentReferences;
        VkMultisampledRenderToSingleSampledInfoEXT msrtss;
        VkSubpassDescriptionDepthStencilResolve depthStencilResolve;
        int32_t attachmentNdxes[8] = {-1, -1, -1, -1, -1, -1, -1, -1};
        uint32_t attachmentUseMask = 0;

        initializeAttachments(params, wd, images, attachments, 0, attachmentNdxes);

        if (params.dynamicRendering)
        {
            initializeRenderingAttachmentInfos(params, wd, colorAttachmentInfos, depthStencilAttachmentInfo,
                                               colorAttachmentFormats, attachmentNdxes, attachmentUseMask, 0u,
                                               ResolveUse::Auto);

            pipelineRenderingCreateInfo = {
                VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO,     // VkStructureType    sType
                nullptr,                                              // const void*        pNext
                0u,                                                   // uint32_t            viewMask
                static_cast<uint32_t>(colorAttachmentFormats.size()), // uint32_t            colorAttachmentCount
                colorAttachmentFormats.data(),                        // const VkFormat*    pColorAttachmentFormats
                VK_FORMAT_UNDEFINED,                                  // VkFormat            depthAttachmentFormat
                VK_FORMAT_UNDEFINED                                   // VkFormat            stencilAttachmentFormat
            };

            if (params.usesDepthStencilInPass(0))
            {
                if (isDepthFormat(params.depthStencilFormat))
                    pipelineRenderingCreateInfo.depthAttachmentFormat = params.depthStencilFormat;
                if (isStencilFormat(params.depthStencilFormat))
                    pipelineRenderingCreateInfo.stencilAttachmentFormat = params.depthStencilFormat;
            }
        }
        else
        {
            initializeAttachmentDescriptions(params, attachmentDescriptions, params.clearBeforeRenderPass,
                                             attachmentNdxes, attachmentUseMask, true);

            addSubpassDescription(params, 0, attachmentReferences, resolveAttachmentReferences, depthStencilResolve,
                                  nullptr, msrtss, subpasses, {}, attachmentNdxes);

            createRenderPassAndFramebuffer(context, wd, testObjects, params.pipelineConstructionType, images,
                                           attachments, attachmentDescriptions, subpasses, {});
        }
    }

    UVec4 regions[RegionCount];
    getDrawRegions(wd, regions);

    VkClearValue clearValues[RegionCount - 1][4];
    de::Random rng(params.rngSeed);
    for (uint32_t regionNdx = 0; regionNdx < RegionCount - 1; ++regionNdx)
        generateRandomClearValues(rng, params, clearValues[regionNdx], false);

    {
        const VkPushConstantRange &pushConstantRange = {
            VK_SHADER_STAGE_FRAGMENT_BIT,         // VkShaderStageFlags    stageFlags;
            0,                                    // uint32_t              offset;
            static_cast<uint32_t>(sizeof(UVec4)), // uint32_t              size;
        };

        const ShaderWrapper vertexModule(ShaderWrapper(vk, device, context.getBinaryCollection().get("vert"), 0u));
        const ShaderWrapper fragmentModule(ShaderWrapper(vk, device, context.getBinaryCollection().get("frag"), 0u));
        const PipelineLayoutWrapper pipelineLayout(params.pipelineConstructionType, vk, device, 0, nullptr, 1,
                                                   &pushConstantRange);

        if (params.dynamicRendering)
        {
            startRendering(context, params, wd, testObjects, static_cast<uint32_t>(colorAttachmentFormats.size()),
                           colorAttachmentInfos, depthStencilAttachmentInfo, depthStencilAttachmentInfo, 0u);
        }
        else
        {
            startRenderPass(context, wd, testObjects, DE_LENGTH_OF_ARRAY(params.clearValues), params.clearValues);
        }

        // Draw to region[0]
        testObjects.graphicsPipelines.push_back(pipeline::makeGraphicsPipeline(
            vki, vk, physicalDevice, device, context.getDeviceExtensions(), params.pipelineConstructionType,
            pipelineLayout, params.dynamicRendering ? VK_NULL_HANDLE : *testObjects.renderPassFramebuffers.back(),
            params.dynamicRendering ? &pipelineRenderingCreateInfo : nullptr, nullptr, vertexModule, fragmentModule,
            Blend::No, DepthTest::AlwaysAndWrite, StencilTest::IncrementAndClamp, kAllStencilBits, 0, 0,
            params.perPass[0].intColorLocation, regions[0], regions[0], params.perPass[0].numSamples,
            params.useGarbageAttachment));

        const VkDeviceSize vertexBufferOffset = 0;
        vk.cmdBindVertexBuffers(*testObjects.cmdBuffer, 0u, 1u, &wd.vertexBuffer.get(), &vertexBufferOffset);

        vk.cmdPushConstants(*testObjects.cmdBuffer, *pipelineLayout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(UVec4),
                            &regions[0]);
        (*testObjects.graphicsPipelines.back()).bind(*testObjects.cmdBuffer);
        vk.cmdDraw(*testObjects.cmdBuffer, 3, 1u, 0u, 0u);

        // Clear all regions except region 0
        {
            for (uint32_t regionNdx = 0; regionNdx < RegionCount - 1; ++regionNdx)
            {
                const VkClearAttachment attachments[4] = {
                    {
                        VK_IMAGE_ASPECT_COLOR_BIT,
                        static_cast<uint32_t>(params.perPass[0].floatColor1Location),
                        clearValues[regionNdx][0],
                    },
                    {
                        VK_IMAGE_ASPECT_COLOR_BIT,
                        static_cast<uint32_t>(params.perPass[0].floatColor2Location),
                        clearValues[regionNdx][1],
                    },
                    {
                        VK_IMAGE_ASPECT_COLOR_BIT,
                        static_cast<uint32_t>(params.perPass[0].intColorLocation),
                        clearValues[regionNdx][2],
                    },
                    {
                        getDepthStencilAspectFlags(params.depthStencilFormat),
                        0,
                        clearValues[regionNdx][3],
                    },
                };
                const UVec4 &region            = regions[regionNdx + 1];
                const VkClearRect clearRegions = {
                    {{static_cast<int32_t>(region.x()), static_cast<int32_t>(region.y())}, {region.z(), region.w()}},
                    0,
                    1};

                vk.cmdClearAttachments(*testObjects.cmdBuffer, 4, attachments, 1, &clearRegions);
            }
        }

        // Draw to region[1], overriding the clear value
        testObjects.graphicsPipelines.push_back(makeGraphicsPipeline(
            vki, vk, physicalDevice, device, context.getDeviceExtensions(), params.pipelineConstructionType,
            pipelineLayout, params.dynamicRendering ? VK_NULL_HANDLE : *testObjects.renderPassFramebuffers.back(),
            params.dynamicRendering ? &pipelineRenderingCreateInfo : nullptr, nullptr, vertexModule, fragmentModule,
            Blend::No, DepthTest::AlwaysAndWrite, StencilTest::IncrementAndClamp, kAllStencilBits, 0, 0,
            params.perPass[0].intColorLocation, regions[1], regions[1], params.perPass[0].numSamples,
            params.useGarbageAttachment));

        vk.cmdPushConstants(*testObjects.cmdBuffer, *pipelineLayout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(UVec4),
                            &regions[1]);
        (*testObjects.graphicsPipelines.back()).bind(*testObjects.cmdBuffer);
        vk.cmdDraw(*testObjects.cmdBuffer, 3, 1u, 0u, 0u);

        if (params.dynamicRendering)
        {
            vk.cmdEndRendering(*testObjects.cmdBuffer);
        }
        else
        {
            testObjects.renderPassFramebuffers.back().end(vk, *testObjects.cmdBuffer);
        }
    }

    if (params.dynamicRendering)
    {
        postRenderingImageLayoutTransition(context, params, wd, testObjects);
        postRenderingResolveImageLayoutTransition(context, params, wd, testObjects);
    }

    // Verify results
    dispatchVerifyClearAttachments(context, params, wd, testObjects, regions, clearValues);
}

//! Verify vkCmdClearAttachments works.
tcu::TestStatus testClearAttachments(Context &context, const TestParams params)
{
    WorkingData wd;
    TestObjects testObjects(context);
    testStart(context, params, wd, testObjects);

    drawClearAttachments(context, params, wd, testObjects);

    testEnd(context, params, wd, testObjects);
    return verify(context, params, wd);
}

void drawOnePass(Context &context, const TestParams &params, WorkingData &wd, TestObjects &testObjects,
                 const ShaderWrapper &vertexModule, const PipelineLayoutWrapper &pipelineLayout, const uint32_t passNdx,
                 const uint32_t subpassNdx, UVec4 regions[RegionCount],
                 VkPipelineRenderingCreateInfo *pipelineRenderingCreateInfo)
{
    const InstanceInterface &vki          = context.getInstanceInterface();
    const DeviceInterface &vk             = context.getDeviceInterface();
    const VkPhysicalDevice physicalDevice = context.getPhysicalDevice();
    const VkDevice device                 = context.getDevice();

    const VkDeviceSize vertexBufferOffset = 0;
    vk.cmdBindVertexBuffers(*testObjects.cmdBuffer, 0u, 1u, &wd.vertexBuffer.get(), &vertexBufferOffset);

    const TestParams::PerPass &perPass = params.perPass[passNdx];

    // Each subpass performs 4 sets of one or two draw calls.  Two if there is depth/stencil and one if not.
    // When depth/stencil is present, the first draw call writes to depth, while the second draw call does a depth test.
    // The four sets are draw calls with scissors dividing the render area in four:
    //
    // +--------+---------------+
    // |        |               |
    // |   1    |       2       |
    // |        |               |
    // +--------+---------------+
    // |        |               |
    // |        |               |
    // |   3    |       4       |
    // |        |               |
    // |        |               |
    // +--------+---------------+
    //

    std::ostringstream fragName;
    fragName << "frag_" << passNdx;
    const ShaderWrapper fragmentModule(
        ShaderWrapper(vk, device, context.getBinaryCollection().get(fragName.str().c_str()), 0u));

    for (uint32_t regionNdx = 0; regionNdx < RegionCount; ++regionNdx)
    {
        testObjects.graphicsPipelines.push_back(pipeline::makeGraphicsPipeline(
            vki, vk, physicalDevice, device, context.getDeviceExtensions(), params.pipelineConstructionType,
            pipelineLayout, params.dynamicRendering ? VK_NULL_HANDLE : *testObjects.renderPassFramebuffers.back(),
            params.dynamicRendering ? pipelineRenderingCreateInfo : nullptr, nullptr, vertexModule, fragmentModule,
            Blend::Yes, DepthTest::AlwaysAndWrite, StencilTest::IncrementAndClamp, kAllStencilBits, 1 << passNdx,
            subpassNdx, perPass.intColorLocation, regions[regionNdx], regions[regionNdx], perPass.numSamples,
            params.useGarbageAttachment));

        vk.cmdPushConstants(*testObjects.cmdBuffer, *pipelineLayout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(UVec4),
                            &regions[regionNdx]);
        vk.cmdPushConstants(*testObjects.cmdBuffer, *pipelineLayout, VK_SHADER_STAGE_FRAGMENT_BIT, sizeof(UVec4),
                            sizeof(perPass.drawConstantsWithDepthWrite[regionNdx]),
                            &perPass.drawConstantsWithDepthWrite[regionNdx]);
        (*testObjects.graphicsPipelines.back()).bind(*testObjects.cmdBuffer);
        vk.cmdDraw(*testObjects.cmdBuffer, 3, 1u, 0u, 0u);

        if (perPass.hasDepthStencil)
        {
            testObjects.graphicsPipelines.push_back(pipeline::makeGraphicsPipeline(
                vki, vk, physicalDevice, device, context.getDeviceExtensions(), params.pipelineConstructionType,
                pipelineLayout, params.dynamicRendering ? VK_NULL_HANDLE : *testObjects.renderPassFramebuffers.back(),
                params.dynamicRendering ? pipelineRenderingCreateInfo : nullptr, nullptr, vertexModule, fragmentModule,
                Blend::Yes, DepthTest::Greater, StencilTest::IncrementAndClamp, kAllStencilBits, 1 << passNdx,
                subpassNdx, perPass.intColorLocation, regions[regionNdx], regions[regionNdx], perPass.numSamples,
                params.useGarbageAttachment));

            vk.cmdPushConstants(*testObjects.cmdBuffer, *pipelineLayout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(UVec4),
                                &regions[regionNdx]);
            vk.cmdPushConstants(*testObjects.cmdBuffer, *pipelineLayout, VK_SHADER_STAGE_FRAGMENT_BIT, sizeof(UVec4),
                                sizeof(perPass.drawConstantsWithDepthTest[regionNdx]),
                                &perPass.drawConstantsWithDepthTest[regionNdx]);
            (*testObjects.graphicsPipelines.back()).bind(*testObjects.cmdBuffer);
            vk.cmdDraw(*testObjects.cmdBuffer, 3, 1u, 0u, 0u);
        }
    }
}

void dispatchVerifyMultiPassRendering(Context &context, const TestParams &params, WorkingData &wd,
                                      TestObjects &testObjects, UVec4 regions[RegionCount])
{
    const DeviceInterface &vk = context.getDeviceInterface();

    postDrawBarrier(context, testObjects);

    const VkPushConstantRange &verifyPushConstantRange = {
        VK_SHADER_STAGE_COMPUTE_BIT,                                        // VkShaderStageFlags    stageFlags;
        0,                                                                  // uint32_t              offset;
        static_cast<uint32_t>(sizeof(UVec4) + sizeof(VerifyPushConstants)), // uint32_t              size;
    };

    Move<VkPipelineLayout> verifyPipelineLayout;
    setupVerifyDescriptorSetAndPipeline(context, params, wd, testObjects, &verifyPushConstantRange,
                                        verifyPipelineLayout);

    for (uint32_t regionNdx = 0; regionNdx < RegionCount; ++regionNdx)
    {
        if (regionNdx != 0)
        {
            const VkMemoryBarrier preVerifyBarrier = {
                VK_STRUCTURE_TYPE_MEMORY_BARRIER,                       // VkStructureType    sType;
                nullptr,                                                // const void*        pNext;
                VK_ACCESS_SHADER_WRITE_BIT,                             // VkAccessFlags      srcAccessMask;
                VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT, // VkAccessFlags      dstAccessMask;
            };

            vk.cmdPipelineBarrier(*testObjects.cmdBuffer, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                                  VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, (VkDependencyFlags)0, 1u, &preVerifyBarrier, 0u,
                                  nullptr, 0u, nullptr);
        }

        vk.cmdPushConstants(*testObjects.cmdBuffer, *verifyPipelineLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0,
                            sizeof(UVec4), &regions[regionNdx]);
        vk.cmdPushConstants(*testObjects.cmdBuffer, *verifyPipelineLayout, VK_SHADER_STAGE_COMPUTE_BIT, sizeof(UVec4),
                            sizeof(params.verifyConstants[regionNdx]), &params.verifyConstants[regionNdx]);
        vk.cmdDispatch(*testObjects.cmdBuffer, (regions[regionNdx].z() + 7) / 8, (regions[regionNdx].w() + 7) / 8, 1);
    }

    postVerifyBarrier(context, testObjects, wd.verificationBuffer);
}

// Finds the attachment reference with the given attachment index. Returns nullptr if not found.
const VkAttachmentReference2 *findAttachment(const VkAttachmentReference2 *array, uint32_t count, uint32_t attIndex)
{
    if (!array || count == 0u)
        return nullptr;

    const auto arrayEnd = array + count;
    const auto match    = [attIndex](const VkAttachmentReference2 &ref) { return (ref.attachment == attIndex); };
    const auto pos      = std::find_if(array, arrayEnd, match);
    return (pos == arrayEnd ? nullptr : pos);
}

void drawSingleRenderPass(Context &context, const TestParams &params, WorkingData &wd, TestObjects &testObjects)
{
    const DeviceInterface &vk   = context.getDeviceInterface();
    const VkDevice device       = context.getDevice();
    const uint32_t numSubpasses = static_cast<uint32_t>(params.perPass.size());

    if (params.clearBeforeRenderPass)
    {
        clearImagesBeforeDraw(context, params, wd, testObjects);
    }

    // Create a render pass and a framebuffer
    {
        std::vector<VkSubpassDescription2> subpasses;
        std::vector<VkImage> images;
        std::vector<VkImageView> attachments;
        std::vector<VkAttachmentDescription2> attachmentDescriptions;
        std::vector<std::vector<VkAttachmentReference2>> attachmentReferences(numSubpasses);
        std::vector<std::vector<VkAttachmentReference2>> resolveAttachmentReferences(numSubpasses);
        std::vector<std::vector<uint32_t>> preserveAttachments(numSubpasses);
        std::vector<VkSubpassDependency2> subpassDependencies;
        std::vector<VkMultisampledRenderToSingleSampledInfoEXT> msrtss(numSubpasses);
        std::vector<VkSubpassDescriptionDepthStencilResolve> depthStencilResolve(numSubpasses);
        int32_t attachmentNdxes[8] = {-1, -1, -1, -1, -1, -1, -1, -1};
        uint32_t attachmentUseMask = 0;

        initializeAttachments(params, wd, images, attachments, params.perPass.size(), attachmentNdxes);
        initializeAttachmentDescriptions(params, attachmentDescriptions, params.clearBeforeRenderPass, attachmentNdxes,
                                         attachmentUseMask);

        for (uint32_t passNdx = 0; passNdx < numSubpasses; ++passNdx)
        {
            addSubpassDescription(params, passNdx, attachmentReferences[passNdx], resolveAttachmentReferences[passNdx],
                                  depthStencilResolve[passNdx], &preserveAttachments[passNdx], msrtss[passNdx],
                                  subpasses, {}, attachmentNdxes);

            if (passNdx > 0)
                addSubpassDependency(passNdx, subpassDependencies);
        }

        if (params.clearBeforeRenderPass)
        {
            // We need to avoid a write-after-write hazard coming from image layout changes. We'll transition all
            // cleared images to the layout used in the first subpass that uses the image.
            std::vector<VkImageMemoryBarrier> layoutBarriers;
            layoutBarriers.reserve(images.size());

            for (uint32_t attIdx = 0u; attIdx < de::sizeU32(attachmentDescriptions); ++attIdx)
            {
                auto &attDesc                = attachmentDescriptions.at(attIdx);
                const auto oldLayout         = attDesc.initialLayout;
                VkImageLayout firstUseLayout = VK_IMAGE_LAYOUT_UNDEFINED;
                auto imgSRR                  = makeDefaultImageSubresourceRange();

                // Not cleared before, no sync needed.
                if (oldLayout == VK_IMAGE_LAYOUT_UNDEFINED)
                    continue;

                // Find the first subpass that uses the attachment and save the first use layout.
                for (uint32_t subpassIdx = 0u; subpassIdx < de::sizeU32(subpasses); ++subpassIdx)
                {
                    const auto &subpass = subpasses.at(subpassIdx);

                    if (subpass.pDepthStencilAttachment && subpass.pDepthStencilAttachment->attachment == attIdx)
                    {
                        firstUseLayout    = subpass.pDepthStencilAttachment->layout;
                        imgSRR.aspectMask = getDepthStencilAspectFlags(attDesc.format);
                        break;
                    }

                    const auto colorPos =
                        findAttachment(subpass.pColorAttachments, subpass.colorAttachmentCount, attIdx);
                    if (colorPos)
                    {
                        firstUseLayout = colorPos->layout;
                        break;
                    }

                    const auto resolvePos =
                        findAttachment(subpass.pResolveAttachments, subpass.colorAttachmentCount, attIdx);
                    if (resolvePos)
                    {
                        firstUseLayout = resolvePos->layout;
                        break;
                    }
                }

                if (firstUseLayout != VK_IMAGE_LAYOUT_UNDEFINED)
                {
                    const auto dstAccess =
                        (VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
                         VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT);
                    layoutBarriers.push_back(makeImageMemoryBarrier(VK_ACCESS_TRANSFER_WRITE_BIT, dstAccess, oldLayout,
                                                                    firstUseLayout, images.at(attIdx), imgSRR));

                    // Change initial layout in the render pass.
                    attDesc.initialLayout = firstUseLayout;
                }
            }

            if (!layoutBarriers.empty())
            {
                const auto ctx = context.getContextCommonData();
                const auto dstStages =
                    (VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT |
                     VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT);
                cmdPipelineImageMemoryBarrier(ctx.vkd, *testObjects.cmdBuffer, VK_PIPELINE_STAGE_TRANSFER_BIT,
                                              dstStages, layoutBarriers.data(), layoutBarriers.size());
            }
        }

        createRenderPassAndFramebuffer(context, wd, testObjects, params.pipelineConstructionType, images, attachments,
                                       attachmentDescriptions, subpasses, subpassDependencies);
    }

    const VkPushConstantRange &pushConstantRange = {
        VK_SHADER_STAGE_FRAGMENT_BIT,                                     // VkShaderStageFlags    stageFlags;
        0,                                                                // uint32_t              offset;
        static_cast<uint32_t>(sizeof(UVec4) + sizeof(DrawPushConstants)), // uint32_t              size;
    };

    const ShaderWrapper vertexModule(ShaderWrapper(vk, device, context.getBinaryCollection().get("vert"), 0u));
    const PipelineLayoutWrapper pipelineLayout(params.pipelineConstructionType, vk, device, 0, nullptr, 1,
                                               &pushConstantRange);

    UVec4 regions[RegionCount];
    getDrawRegions(wd, regions);

    startRenderPass(context, wd, testObjects, DE_LENGTH_OF_ARRAY(params.clearValues), params.clearValues);

    for (uint32_t passNdx = 0; passNdx < numSubpasses; ++passNdx)
    {
        if (passNdx != 0)
            testObjects.renderPassFramebuffers.back().nextSubpass(vk, *testObjects.cmdBuffer,
                                                                  VK_SUBPASS_CONTENTS_INLINE);

        drawOnePass(context, params, wd, testObjects, vertexModule, pipelineLayout, passNdx, passNdx, regions, nullptr);
    }

    testObjects.renderPassFramebuffers.back().end(vk, *testObjects.cmdBuffer);

    // Verify results
    dispatchVerifyMultiPassRendering(context, params, wd, testObjects, regions);
}

//! Verify multisampled rendering in subpasses
tcu::TestStatus testSingleRenderPass(Context &context, const TestParams params)
{
    WorkingData wd;
    TestObjects testObjects(context);
    testStart(context, params, wd, testObjects);

    drawSingleRenderPass(context, params, wd, testObjects);

    testEnd(context, params, wd, testObjects);
    return verify(context, params, wd);
}

void drawMultiRenderPass(Context &context, const TestParams &params, WorkingData &wd, TestObjects &testObjects)
{
    const DeviceInterface &vk      = context.getDeviceInterface();
    const VkDevice device          = context.getDevice();
    const uint32_t numRenderPasses = static_cast<uint32_t>(params.perPass.size());

    if (params.clearBeforeRenderPass)
    {
        clearImagesBeforeDraw(context, params, wd, testObjects);
    }

    // Avoid write-after-write hazards in layout transitions by pre-transitioning attachments.
    preRenderingImageLayoutTransition(context, params, wd, testObjects);

    if (params.dynamicRendering)
    {
        initResolveImageLayouts(context, params, wd, testObjects);
    }

    const VkPushConstantRange &pushConstantRange = {
        VK_SHADER_STAGE_FRAGMENT_BIT,                                     // VkShaderStageFlags    stageFlags;
        0,                                                                // uint32_t              offset;
        static_cast<uint32_t>(sizeof(UVec4) + sizeof(DrawPushConstants)), // uint32_t              size;
    };

    const ShaderWrapper vertexModule(ShaderWrapper(vk, device, context.getBinaryCollection().get("vert"), 0u));
    const PipelineLayoutWrapper pipelineLayout(params.pipelineConstructionType, vk, device, 0, nullptr, 1,
                                               &pushConstantRange);

    UVec4 regions[RegionCount];
    getDrawRegions(wd, regions);

    uint32_t attachmentUseMask = 0;

    for (uint32_t renderPassNdx = 0; renderPassNdx < numRenderPasses; ++renderPassNdx)
    {
        // Create a render pass and a framebuffer
        std::vector<VkSubpassDescription2> subpasses;
        std::vector<VkImage> images;
        std::vector<VkImageView> attachments;
        std::vector<VkAttachmentDescription2> attachmentDescriptions;
        std::vector<VkAttachmentReference2> attachmentReferences;
        std::vector<VkAttachmentReference2> resolveAttachmentReferences;
        VkMultisampledRenderToSingleSampledInfoEXT msrtss;
        VkSubpassDescriptionDepthStencilResolve depthStencilResolve;
        int32_t attachmentNdxes[8] = {-1, -1, -1, -1, -1, -1, -1, -1};
        VkPipelineRenderingCreateInfo pipelineRenderingCreateInfo;
        std::vector<VkFormat> colorAttachmentFormats = {VK_FORMAT_UNDEFINED, VK_FORMAT_UNDEFINED, VK_FORMAT_UNDEFINED,
                                                        VK_FORMAT_UNDEFINED};
        std::vector<VkRenderingAttachmentInfo> colorAttachmentInfos(4u);
        VkRenderingAttachmentInfo depthStencilAttachmentInfo;

        std::vector<VkClearValue> clearValues;
        std::vector<VkSubpassDependency2> subpassDependencies;

        initializeAttachments(params, wd, images, attachments, renderPassNdx, attachmentNdxes);
        if (params.dynamicRendering)
        {
            initializeRenderingAttachmentInfos(params, wd, colorAttachmentInfos, depthStencilAttachmentInfo,
                                               colorAttachmentFormats, attachmentNdxes, attachmentUseMask,
                                               renderPassNdx, ResolveUse::Auto);

            pipelineRenderingCreateInfo = {
                VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO,     // VkStructureType    sType
                nullptr,                                              // const void*        pNext
                0u,                                                   // uint32_t            viewMask
                static_cast<uint32_t>(colorAttachmentFormats.size()), // uint32_t            colorAttachmentCount
                colorAttachmentFormats.data(),                        // const VkFormat*    pColorAttachmentFormats
                VK_FORMAT_UNDEFINED,                                  // VkFormat            depthAttachmentFormat
                VK_FORMAT_UNDEFINED                                   // VkFormat            stencilAttachmentFormat
            };

            if (params.usesDepthStencilInPass(renderPassNdx))
            {
                if (isDepthFormat(params.depthStencilFormat))
                    pipelineRenderingCreateInfo.depthAttachmentFormat = params.depthStencilFormat;
                if (isStencilFormat(params.depthStencilFormat))
                    pipelineRenderingCreateInfo.stencilAttachmentFormat = params.depthStencilFormat;
            }
        }
        else
        {
            initializeAttachmentDescriptions(params, attachmentDescriptions, params.clearBeforeRenderPass,
                                             attachmentNdxes, attachmentUseMask, true);

            addSubpassDescription(params, renderPassNdx, attachmentReferences, resolveAttachmentReferences,
                                  depthStencilResolve, nullptr, msrtss, subpasses, {}, attachmentNdxes);

            createRenderPassAndFramebuffer(context, wd, testObjects, params.pipelineConstructionType, images,
                                           attachments, attachmentDescriptions, subpasses, subpassDependencies);

            // Init clear values
            if (attachmentNdxes[0] >= 0)
                clearValues.push_back(params.clearValues[0]);
            if (attachmentNdxes[1] >= 0)
                clearValues.push_back(params.clearValues[1]);
            if (attachmentNdxes[2] >= 0)
                clearValues.push_back(params.clearValues[2]);
            if (attachmentNdxes[3] >= 0)
                clearValues.push_back(params.clearValues[3]);
        }

        if (renderPassNdx > 0)
        {
            const VkMemoryBarrier interRenderPassBarrier = {
                VK_STRUCTURE_TYPE_MEMORY_BARRIER, // VkStructureType    sType;
                nullptr,                          // const void*        pNext;
                VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
                    VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT, // VkAccessFlags      srcAccessMask;
                VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
                    VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT |
                    VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT, // VkAccessFlags      dstAccessMask;
            };

            vk.cmdPipelineBarrier(
                *testObjects.cmdBuffer,
                VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
                    VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
                VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT |
                    VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
                0u, 1u, &interRenderPassBarrier, 0u, nullptr, 0u, nullptr);
        }

        if (params.dynamicRendering)
        {
            startRendering(context, params, wd, testObjects, static_cast<uint32_t>(colorAttachmentFormats.size()),
                           colorAttachmentInfos, depthStencilAttachmentInfo, depthStencilAttachmentInfo, renderPassNdx);
        }
        else
        {
            startRenderPass(context, wd, testObjects, static_cast<uint32_t>(clearValues.size()),
                            dataOrNullPtr(clearValues));
        }

        drawOnePass(context, params, wd, testObjects, vertexModule, pipelineLayout, renderPassNdx, 0, regions,
                    &pipelineRenderingCreateInfo);

        if (params.dynamicRendering)
        {
            vk.cmdEndRendering(*testObjects.cmdBuffer);
        }
        else
        {
            testObjects.renderPassFramebuffers.back().end(vk, *testObjects.cmdBuffer);
        }
    }

    if (params.dynamicRendering)
    {
        postRenderingImageLayoutTransition(context, params, wd, testObjects);
        postRenderingResolveImageLayoutTransition(context, params, wd, testObjects);
    }
    else
    {
        postRenderingImageLayoutTransition(context, params, wd, testObjects, false);
    }

    // Verify results
    dispatchVerifyMultiPassRendering(context, params, wd, testObjects, regions);
}

//! Verify multisampled rendering in multiple render passes
tcu::TestStatus testMultiRenderPass(Context &context, const TestParams params)
{
    WorkingData wd;
    TestObjects testObjects(context);
    testStart(context, params, wd, testObjects);

    drawMultiRenderPass(context, params, wd, testObjects);

    testEnd(context, params, wd, testObjects);
    return verify(context, params, wd);
}

void generateMultiPassTest(de::Random &rng, TestParams &params)
{
    const VkSampleCountFlagBits sampleRange[] = {
        // 4x multisampling is always supported.  A higher chance is given to that to avoid too many tests being skipped.
        VK_SAMPLE_COUNT_2_BIT, VK_SAMPLE_COUNT_4_BIT, VK_SAMPLE_COUNT_4_BIT,
        VK_SAMPLE_COUNT_4_BIT, VK_SAMPLE_COUNT_8_BIT, VK_SAMPLE_COUNT_16_BIT,
    };

    const VkResolveModeFlagBits depthStencilResolveModeRange[] = {
        // SAMPLE_ZERO is always supported, while MAX may not be.  A higher chance is given to SAMPLE_ZERO to avoid too many tests being skipped.
        VK_RESOLVE_MODE_SAMPLE_ZERO_BIT,
        VK_RESOLVE_MODE_SAMPLE_ZERO_BIT,
        VK_RESOLVE_MODE_SAMPLE_ZERO_BIT,
        VK_RESOLVE_MODE_MAX_BIT,
    };

    // Generate a random number of passes (either subpass or render pass)
    const uint32_t passCount = rng.getInt(1, 4);

    params.perPass.resize(passCount);

    std::vector<uint32_t> passAttachments;

    uint32_t usedAttachmentMask = 0;
    if (params.isMultisampledRenderToSingleSampled)
    {
        // Decide which attachments will be used in which pass.  This is a bit mask.
        for (uint32_t passNdx = 0; passNdx < passCount; ++passNdx)
        {
            passAttachments.push_back(rng.getInt(1, 15));
            usedAttachmentMask |= passAttachments.back();
        }
    }
    else
    {
        passAttachments.push_back(15); // Make sure all attachments have the same sample count
        for (uint32_t passNdx = 1; passNdx < passCount; ++passNdx)
            passAttachments.push_back(rng.getInt(1, 15));
    }

    // Decide which attachments will be single-sampled.  This is a bit mask.
    // Include any attachment that is not used in any subpass just to make all attachments valid.
    const uint32_t singleSampledAttachmentsMask =
        params.isMultisampledRenderToSingleSampled ? rng.getInt(1, 15) | (~usedAttachmentMask & 0xF) : 0;

    DBG("Generating test for %u passes\n", passCount);

    // Set the sample count for attachments.  Multisampled attachments that are used in the same pass will get the same number of samples.
    if ((singleSampledAttachmentsMask & 1) != 0)
        params.numFloatColor1Samples = VK_SAMPLE_COUNT_1_BIT;
    if ((singleSampledAttachmentsMask & 2) != 0)
        params.numFloatColor2Samples = VK_SAMPLE_COUNT_1_BIT;
    if ((singleSampledAttachmentsMask & 4) != 0)
        params.numIntColorSamples = VK_SAMPLE_COUNT_1_BIT;
    if ((singleSampledAttachmentsMask & 8) != 0)
        params.numDepthStencilSamples = VK_SAMPLE_COUNT_1_BIT;

    for (uint32_t passNdx = 0; passNdx < passCount; ++passNdx)
    {
        TestParams::PerPass &perPass = params.perPass[passNdx];

        const uint32_t multisampledAttachments        = passAttachments[passNdx] & ~singleSampledAttachmentsMask;
        const VkSampleCountFlagBits randomSampleCount = sampleRange[rng.getInt(0, DE_LENGTH_OF_ARRAY(sampleRange) - 1)];
        DBG("  + random samples: %d, multisampled attachments: %#x\n", randomSampleCount, multisampledAttachments);

        if (multisampledAttachments == 0)
        {
            // If all attachments are single-sampled, choose a random number of samples for the render pass.
            perPass.numSamples = randomSampleCount;
        }
        else
        {
            // Otherwise see if any of the attachments has already been decided what number of samples it has.
            VkSampleCountFlagBits sampleCount =
                (multisampledAttachments & 1) != 0 && params.numFloatColor1Samples != 0 ?
                    params.numFloatColor1Samples :
                (multisampledAttachments & 2) != 0 && params.numFloatColor2Samples != 0 ?
                    params.numFloatColor2Samples :
                (multisampledAttachments & 4) != 0 && params.numIntColorSamples != 0 ?
                    params.numIntColorSamples :
                (multisampledAttachments & 8) != 0 && params.numDepthStencilSamples != 0 ?
                    params.numDepthStencilSamples
                    // If none of the attachments already have a defined sample, generate a random sample count to use for all of them.
                    :
                    randomSampleCount;
            DBG("   + sample count from attachments or random: %d (already: %d %d %d %d)\n", sampleCount,
                params.numFloatColor1Samples, params.numFloatColor2Samples, params.numIntColorSamples,
                params.numDepthStencilSamples);

            perPass.numSamples = sampleCount;

            // Make all multisampled attachments used in the pass have the same number of samples.  Additionally, make all the multisampled attachments
            // used in conjunction with the these ones in future passes also have the same number of samples.
            for (uint32_t followingPassNdx = passNdx; followingPassNdx < passCount; ++followingPassNdx)
            {
                const uint32_t followingMultisampledAttachments =
                    passAttachments[followingPassNdx] & ~singleSampledAttachmentsMask;

                if ((followingMultisampledAttachments & 1) != 0)
                    params.numFloatColor1Samples = sampleCount;
                if ((followingMultisampledAttachments & 2) != 0)
                    params.numFloatColor2Samples = sampleCount;
                if ((followingMultisampledAttachments & 4) != 0)
                    params.numIntColorSamples = sampleCount;
                if ((followingMultisampledAttachments & 8) != 0)
                    params.numDepthStencilSamples = sampleCount;
            }
        }

        // Generate random locations for the color attachments.
        int32_t locations[] = {0, 1, 2, 3};
        for (int i = 0; i < 3; ++i)
        {
            int j = rng.getInt(i, 3);
            std::swap(locations[i], locations[j]);
        }
        size_t nextLocation         = 0;
        perPass.floatColor1Location = (passAttachments[passNdx] & 1) != 0 ? locations[nextLocation++] : -1;
        perPass.floatColor2Location = (passAttachments[passNdx] & 2) != 0 ? locations[nextLocation++] : -1;
        perPass.intColorLocation    = (passAttachments[passNdx] & 4) != 0 ? locations[nextLocation++] : -1;

        // Specify if depth/stencil is used
        perPass.hasDepthStencil = (passAttachments[passNdx] & 8) != 0;

        perPass.resolveFloatColor1      = false;
        perPass.resolveFloatColor2      = false;
        perPass.resolveIntColor         = false;
        perPass.resolveDepthStencil     = false;
        perPass.depthStencilResolveMode = VK_RESOLVE_MODE_NONE;

        DBG(" - %u samples, locations: %d %d %d has D/S? %d\n", perPass.numSamples, perPass.floatColor1Location,
            perPass.floatColor2Location, perPass.intColorLocation, perPass.hasDepthStencil);
    }

    DBG(" Sample counts: %u %u %u %u\n", params.numFloatColor1Samples, params.numFloatColor2Samples,
        params.numIntColorSamples, params.numDepthStencilSamples);

    // Assert that generated passes are valid
    for (uint32_t passNdx = 0; passNdx < passCount; ++passNdx)
    {
        const VkSampleCountFlagBits sampleCounts[4] = {params.numFloatColor1Samples, params.numFloatColor2Samples,
                                                       params.numIntColorSamples, params.numDepthStencilSamples};
        VkSampleCountFlagBits subpassSampleCount    = VK_SAMPLE_COUNT_1_BIT;

        for (uint32_t attachmentNdx = 0; attachmentNdx < 4; ++attachmentNdx)
        {
            if ((passAttachments[passNdx] & (1 << attachmentNdx)) == 0)
                continue;

            const VkSampleCountFlagBits attachmentSampleCount = sampleCounts[attachmentNdx] == VK_SAMPLE_COUNT_1_BIT ?
                                                                    params.perPass[passNdx].numSamples :
                                                                    sampleCounts[attachmentNdx];

            if (subpassSampleCount == VK_SAMPLE_COUNT_1_BIT)
                subpassSampleCount = attachmentSampleCount;

            DE_ASSERT(subpassSampleCount == attachmentSampleCount);
        }
    }

    // Determine when multisampled attachments should resolve.
    uint32_t resolvedAttachmentsMask = singleSampledAttachmentsMask;
    for (uint32_t passNdx = passCount; passNdx > 0; --passNdx)
    {
        TestParams::PerPass &perPass         = params.perPass[passNdx - 1];
        const uint32_t unresolvedAttachments = passAttachments[passNdx - 1] & ~resolvedAttachmentsMask;

        // Make every multisampled attachment resolve in the last pass it's used.
        if ((unresolvedAttachments & 1) != 0)
            perPass.resolveFloatColor1 = true;
        if ((unresolvedAttachments & 2) != 0)
            perPass.resolveFloatColor2 = true;
        if ((unresolvedAttachments & 4) != 0)
            perPass.resolveIntColor = true;
        if ((unresolvedAttachments & 8) != 0)
            perPass.resolveDepthStencil = true;

        if (perPass.resolveDepthStencil || params.numDepthStencilSamples == VK_SAMPLE_COUNT_1_BIT)
            perPass.depthStencilResolveMode =
                depthStencilResolveModeRange[rng.getInt(0, DE_LENGTH_OF_ARRAY(depthStencilResolveModeRange) - 1)];

        resolvedAttachmentsMask |= unresolvedAttachments;

        DBG(" - Resolved 0x%x in pass %u\n", unresolvedAttachments, passNdx - 1);
    }

    // Decide whether clear should be done as part of the render pass.  Tests loadOp=CLEAR vs loadOp=LOAD.
    params.clearBeforeRenderPass = rng.getBool();
    // Decide whether should render to the whole framebuffer or a subarea.
    params.renderToWholeFramebuffer = rng.getBool();
    // These tests blend color so they can verify the results all at once at the end.
    params.testBlendsColors = true;

    // Set random clear values.  Use small values as draw calls do additive blending.
    generateRandomClearValues(rng, params, params.clearValues, true);

    // Decide DrawPushConstants
    for (uint32_t passNdx = 0; passNdx < passCount; ++passNdx)
    {
        TestParams::PerPass &perPass = params.perPass[passNdx];

        for (uint32_t regionNdx = 0; regionNdx < RegionCount; ++regionNdx)
        {
            perPass.drawConstantsWithDepthWrite[regionNdx] = DrawPushConstants{
                {Vec4(rng.getFloat(0.05f, 0.1f), 0, rng.getFloat(0.05f, 0.1f), 0),
                 Vec4(0, rng.getFloat(0.05f, 0.1f), 0, rng.getFloat(0.05f, 0.1f))},
                {Vec4(rng.getFloat(0.05f, 0.1f), rng.getFloat(0.05f, 0.1f), 0, 0),
                 Vec4(0, 0, rng.getFloat(0.05f, 0.1f), rng.getFloat(0.05f, 0.1f))},
                {IVec4(0, 0, 0, 0), IVec4(0, 0, 0, 0)},
                // Use quantized values to avoid values that are too close and may cause precision issues
                Vec2(0.1f * static_cast<float>(rng.getInt(2, 9)), 0.1f * static_cast<float>(rng.getInt(2, 9))),
            };

            perPass.drawConstantsWithDepthTest[regionNdx] = DrawPushConstants{
                {Vec4(rng.getFloat(0.05f, 0.1f), 0, rng.getFloat(0.05f, 0.1f), 0),
                 Vec4(0, rng.getFloat(0.05f, 0.1f), 0, rng.getFloat(0.05f, 0.1f))},
                {Vec4(rng.getFloat(0.05f, 0.1f), rng.getFloat(0.05f, 0.1f), 0, 0),
                 Vec4(0, 0, rng.getFloat(0.05f, 0.1f), rng.getFloat(0.05f, 0.1f))},
                {IVec4(0, 0, 0, 0), IVec4(0, 0, 0, 0)},
                Vec2(0.1f * static_cast<float>(rng.getInt(2, 9)) + 0.05f,
                     0.1f * static_cast<float>(rng.getInt(2, 8)) + 0.05f),
            };

            // Integer resolve may choose any sample, so we modify only one channel per pass (hence the maximum of 4 passes).  This way, the verification
            // shader can accept two values per channel.
            perPass.drawConstantsWithDepthWrite[regionNdx].color3Data[0][passNdx] = rng.getInt(1000, 5000);
            perPass.drawConstantsWithDepthWrite[regionNdx].color3Data[1][passNdx] = rng.getInt(1000, 5000);
            perPass.drawConstantsWithDepthTest[regionNdx].color3Data[0][passNdx]  = rng.getInt(1000, 5000);
            perPass.drawConstantsWithDepthTest[regionNdx].color3Data[1][passNdx]  = rng.getInt(1000, 5000);
        }
    }

    // Calculate VerifyPushConstants.  Walk through the passes and emulate what the draw calls would produce.
    // Note: Color clear value is not applied and is added by the verification shader.  This is because the verification shader interpolates colors with black,
    // so the baseline (clear value) is added afterwards.
    Vec2 depthResult[RegionCount];
    UVec2 stencilResult[RegionCount];
    for (uint32_t regionNdx = 0; regionNdx < RegionCount; ++regionNdx)
    {
        depthResult[regionNdx] =
            Vec2(params.clearValues[3].depthStencil.depth, params.clearValues[3].depthStencil.depth);
        stencilResult[regionNdx] =
            UVec2(params.clearValues[3].depthStencil.stencil, params.clearValues[3].depthStencil.stencil);
    }

    for (uint32_t passNdx = 0; passNdx < passCount; ++passNdx)
    {
        TestParams::PerPass &perPass = params.perPass[passNdx];

        for (uint32_t regionNdx = 0; regionNdx < RegionCount; ++regionNdx)
        {
            // Apply the draw call output to enabled attachments.  Note that the tests always do additive blending, and when depth test succeeds, stencil is incremented.

            // First draw call overwrites depth and always succeeds.
            // Second draw call overwrites only the samples that pass the depth test (which is GREATER).
            const bool evenSamplesPassDepthTest =
                perPass.hasDepthStencil && (!isDepthFormat(params.depthStencilFormat) ||
                                            perPass.drawConstantsWithDepthTest[regionNdx].depthData[0] >
                                                perPass.drawConstantsWithDepthWrite[regionNdx].depthData[0]);
            const bool oddSamplesPassDepthTest =
                perPass.hasDepthStencil && (!isDepthFormat(params.depthStencilFormat) ||
                                            perPass.drawConstantsWithDepthTest[regionNdx].depthData[1] >
                                                perPass.drawConstantsWithDepthWrite[regionNdx].depthData[1]);

            if (perPass.floatColor1Location >= 0)
            {
                params.verifyConstants[regionNdx].color1Data[0] +=
                    perPass.drawConstantsWithDepthWrite[regionNdx].color1Data[0];
                params.verifyConstants[regionNdx].color1Data[1] +=
                    perPass.drawConstantsWithDepthWrite[regionNdx].color1Data[1];
                if (evenSamplesPassDepthTest)
                    params.verifyConstants[regionNdx].color1Data[0] +=
                        perPass.drawConstantsWithDepthTest[regionNdx].color1Data[0];
                if (oddSamplesPassDepthTest)
                    params.verifyConstants[regionNdx].color1Data[1] +=
                        perPass.drawConstantsWithDepthTest[regionNdx].color1Data[1];
            }
            if (perPass.floatColor2Location >= 0)
            {
                params.verifyConstants[regionNdx].color2Data[0] +=
                    perPass.drawConstantsWithDepthWrite[regionNdx].color2Data[0];
                params.verifyConstants[regionNdx].color2Data[1] +=
                    perPass.drawConstantsWithDepthWrite[regionNdx].color2Data[1];
                if (evenSamplesPassDepthTest)
                    params.verifyConstants[regionNdx].color2Data[0] +=
                        perPass.drawConstantsWithDepthTest[regionNdx].color2Data[0];
                if (oddSamplesPassDepthTest)
                    params.verifyConstants[regionNdx].color2Data[1] +=
                        perPass.drawConstantsWithDepthTest[regionNdx].color2Data[1];
            }
            if (perPass.intColorLocation >= 0)
            {
                // Note that integer formats don't blend, so always take the last value that's written.  Each pass writes to only one channel, and color mask is used
                // to emulate the effect of blending.
                if (evenSamplesPassDepthTest)
                    params.verifyConstants[regionNdx].color3Data[0] +=
                        perPass.drawConstantsWithDepthTest[regionNdx].color3Data[0];
                else
                    params.verifyConstants[regionNdx].color3Data[0] +=
                        perPass.drawConstantsWithDepthWrite[regionNdx].color3Data[0];

                if (oddSamplesPassDepthTest)
                    params.verifyConstants[regionNdx].color3Data[1] +=
                        perPass.drawConstantsWithDepthTest[regionNdx].color3Data[1];
                else
                    params.verifyConstants[regionNdx].color3Data[1] +=
                        perPass.drawConstantsWithDepthWrite[regionNdx].color3Data[1];
            }
            if (perPass.hasDepthStencil)
            {
                depthResult[regionNdx] = perPass.drawConstantsWithDepthWrite[regionNdx].depthData;
                stencilResult[regionNdx] += UVec2(1);

                if (evenSamplesPassDepthTest)
                    ++stencilResult[regionNdx][0];
                if (oddSamplesPassDepthTest)
                    ++stencilResult[regionNdx][1];
            }

            // There is no need to resolve color attachments between passes.  For float formats, the additive nature of blend and resolve means we can continue adding to
            // the two color vectors and get the same result in the end, no matter when and how often resolve happens.  For the integer formats this is not true (because resolve
            // does not average), so the test makes sure every channel is written to in only one pass, which again means there's no need to perform a resolve in between passes.
            // Depth/stencil needs to resolve though, either if multisampled and requested or if it's single sampled.
            if (perPass.resolveDepthStencil || params.numDepthStencilSamples == VK_SAMPLE_COUNT_1_BIT)
            {
                DE_ASSERT(perPass.depthStencilResolveMode == VK_RESOLVE_MODE_SAMPLE_ZERO_BIT ||
                          perPass.depthStencilResolveMode == VK_RESOLVE_MODE_MAX_BIT);
                if (perPass.depthStencilResolveMode == VK_RESOLVE_MODE_SAMPLE_ZERO_BIT)
                {
                    params.verifyConstants[regionNdx].depthData   = depthResult[regionNdx][0];
                    params.verifyConstants[regionNdx].stencilData = stencilResult[regionNdx][0];
                }
                else
                {
                    params.verifyConstants[regionNdx].depthData =
                        std::max(depthResult[regionNdx][0], depthResult[regionNdx][1]);
                    params.verifyConstants[regionNdx].stencilData =
                        std::max(stencilResult[regionNdx][0], stencilResult[regionNdx][1]);
                }

                // If depth/stencil is single-sampled, prepare the data for the next pass.  If multisampled, it will no longer be used after the resolve.
                depthResult[regionNdx][0] = depthResult[regionNdx][1] = params.verifyConstants[regionNdx].depthData;
                stencilResult[regionNdx][0]                           = stencilResult[regionNdx][1] =
                    params.verifyConstants[regionNdx].stencilData;
            }
        }
    }

    params.rngSeed = rng.getUint32();

    // Note: formats are decided outside this function
}

void initMultipassPrograms(SourceCollections &programCollection, const TestParams params)
{
    // Vertex shader - position
    {
        std::ostringstream src;
        src << glu::getGLSLVersionDeclaration(glu::GLSL_VERSION_450) << "\n"
            << "\n"
            << "layout(location = 0) in  vec4 in_position;\n"
            << "\n"
            << "out gl_PerVertex {\n"
            << "    vec4 gl_Position;\n"
            << "};\n"
            << "\n"
            << "void main(void)\n"
            << "{\n"
            << "    gl_Position = in_position;\n"
            << "}\n";

        programCollection.glslSources.add("vert") << glu::VertexSource(src.str());
    }

    const bool usesSignedIntFormat = params.intColorFormat == VK_FORMAT_R16G16B16A16_SINT;
    const char *intTypePrefix      = usesSignedIntFormat ? "i" : "u";

    // Fragment shader - output color based on sample index and push constants
    size_t count = params.perPass.size();
    if (!params.renderToAttachment)
        ++count;
    for (size_t passNdx = 0; passNdx < count; ++passNdx)
    {
        const TestParams::PerPass &perPass = params.perPass[passNdx % params.perPass.size()];

        // The framebuffer contains four attachments with a mixture of samples.  A subpass can only contain a mixture of 1x and Nx samples with the pipelines configured at Nx multisampled rendering.
        // The fragment shader is adjusted based on which of these attachments are used in the subpass.  The output of the fragment shader is determined by push constants
        // as such (2 colors specified per output in uniform data):
        //
        // - For even samples, output color is interpolation of color 0 and transparent black from left to right
        // - For odd samples, output color is interpolation of color 1 and transparent black from top to bottom
        //
        // Additionally, the fragment shader outputs depth based on the sample index as well.
        //
        std::ostringstream src;
        src << glu::getGLSLVersionDeclaration(glu::GLSL_VERSION_450) << "\n"
            << "\n";

        if (perPass.floatColor1Location >= 0)
            src << "layout(location = " << perPass.floatColor1Location << ") out vec4 o_color1;\n";
        else if (passNdx == params.perPass.size())
            src << "layout(location = 0) out vec4 o_color1;\n";
        if (perPass.floatColor2Location >= 0)
            src << "layout(location = " << perPass.floatColor2Location << ") out vec4 o_color2;\n";
        if (perPass.intColorLocation >= 0)
            src << "layout(location = " << perPass.intColorLocation << ") out " << intTypePrefix << "vec4 o_color3;\n";

        src << "\n"
            << "layout(push_constant) uniform PushConstants {\n"
            << "    uvec4 area;\n"
            << "    vec4 color1Data[2];\n"
            << "    vec4 color2Data[2];\n"
            << "    ivec4 color3Data[2];\n"
            << "    vec2 depthData;\n"
            << "} params;\n"
            << "\n"
            << "void main(void)\n"
            << "{\n"
            << "    vec2 uv = (gl_FragCoord.xy - vec2(params.area.xy)) / vec2(params.area.zw);\n"
            << "    if (gl_SampleID % 2 == 0)\n"
            << "    {\n";

        if (perPass.floatColor1Location >= 0 || passNdx == params.perPass.size())
            src << "        o_color1 = params.color1Data[0] * uv.x;\n";
        if (perPass.floatColor2Location >= 0)
            src << "        o_color2 = params.color2Data[0] * uv.x;\n";
        if (perPass.intColorLocation >= 0)
            src << "        o_color3 = " << intTypePrefix << "vec4(vec4(params.color3Data[0]) * uv.x);\n";
        if (perPass.hasDepthStencil)
            src << "        gl_FragDepth = params.depthData.x;\n";

        src << "    }\n"
            << "    else\n"
            << "    {\n";

        if (perPass.floatColor1Location >= 0 || passNdx == params.perPass.size())
            src << "        o_color1 = params.color1Data[1] * uv.y;\n";
        if (perPass.floatColor2Location >= 0)
            src << "        o_color2 = params.color2Data[1] * uv.y;\n";
        if (perPass.intColorLocation >= 0)
            src << "        o_color3 = " << intTypePrefix << "vec4(vec4(params.color3Data[1]) * uv.y);\n";
        if (perPass.hasDepthStencil)
            src << "        gl_FragDepth = params.depthData.y;\n";

        src << "    }\n"
            << "}\n";

        std::ostringstream name;
        name << "frag_" << passNdx;

        programCollection.glslSources.add(name.str()) << glu::FragmentSource(src.str());
    }

    // Compute shader - verify the results of rendering
    {
        // The images are cleared and rendered to, possibly multiple times with blend, by blending between one color and black horizontally and another color and black vertically for every other sample.
        // Once resolved, the resulting image is verified by interpolating one color and black horizontally, another color and black vertically, averaging them and adding in the clear color.  For integer
        // formats, instead of averaging the two interpolated colors, either of the colors is accepted as integer resolves selects any sample.  A comparison threshold is used to avoid precision issues.
        // Each pixel that passes the test atomically increments an integer in the output buffer.  The test passes if the final number in the output buffer is the same as the number of pixels in the area being verified.

        std::ostringstream src;
        src << glu::getGLSLVersionDeclaration(glu::GLSL_VERSION_450) << "\n"
            << "#extension GL_EXT_samplerless_texture_functions : require\n"
            << "\n"
            << "layout(push_constant) uniform PushConstants {\n"
            << "    uvec4 area;\n"
            << "    vec4 color1Data[2];\n"
            << "    vec4 color2Data[2];\n"
            << "    ivec4 color3Data[2];\n"
            << "    float depthData;\n"
            << "    uint stencilData;\n"
            << "} params;\n"
            << "\n"
            << "layout(local_size_x = 8, local_size_y = 8) in;\n"
            << "layout(set = 0, binding = 0, std430) writeonly buffer Output {\n"
            << "    uint colorVerification[3];\n"
            << "    uint depthVerification;\n"
            << "    uint stencilVerification;\n"
            << "} sb_out;\n"
            << "layout(set = 0, binding = 1) uniform texture2D color1Image;\n"
            << "layout(set = 0, binding = 2) uniform texture2D color2Image;\n"
            << "layout(set = 0, binding = 3) uniform " << (usesSignedIntFormat ? "i" : "u")
            << "texture2D color3Image;\n";
        if (isDepthFormat(params.depthStencilFormat))
            src << "layout(set = 0, binding = 4) uniform texture2D depthImage;\n";
        if (isStencilFormat(params.depthStencilFormat))
            src << "layout(set = 0, binding = 5) uniform utexture2D stencilImage;\n";
        src << "layout(set = 0, binding = 6, rgba8) uniform writeonly image2DArray verify;\n"
            << "\n"
            << "bool fmatches(float a, float b, float error)\n"
            << "{\n"
            << "    return abs(a - b) < error;\n"
            << "}\n"
            << "bool umatches(uint a, uint b, uint error)\n"
            << "{\n"
            << "    return abs(a - b) <= error;\n"
            << "}\n"
            << "bool v4matches(vec4 a, vec4 b, vec4 error)\n"
            << "{\n"
            << "    return all(lessThan(abs(a - b), error));\n"
            << "}\n"
            << "bool i4matchesEither(ivec4 a, ivec4 b, ivec4 c, ivec4 errorB, ivec4 errorC)\n"
            << "{\n"
            << "    const bvec4 bMatches = lessThanEqual(abs(a - b), errorB);\n"
            << "    const bvec4 cMatches = lessThanEqual(abs(a - c), errorC);\n"
            << "    return all(bvec4(bMatches.x || cMatches.x, bMatches.y || cMatches.y, bMatches.z || cMatches.z, "
               "bMatches.w || cMatches.w));\n"
            << "}\n"
            << "\n"
            << "void main (void)\n"
            << "{\n"
            << "    if (any(greaterThanEqual(gl_GlobalInvocationID.xy, params.area.zw)))\n"
            << "        return;\n"
            << "\n"
            << "    uvec2 coords = params.area.xy + gl_GlobalInvocationID.xy;\n"
            << "    vec2 uv = (vec2(gl_GlobalInvocationID.xy) + vec2(0.5)) / vec2(params.area.zw);\n"
            << "\n"
            << "    vec4 result1 = vec4(1, 0, 0, 1);\n"
            << "    vec4 color1 = texelFetch(color1Image, ivec2(coords), 0);\n"
            << "    vec4 expected1 = (params.color1Data[0] * uv.x + params.color1Data[1] * uv.y) / 2.0";
        if (params.testBlendsColors)
            src << " + vec4(" << params.clearValues[0].color.float32[0] << ", "
                << params.clearValues[0].color.float32[1] << ", " << params.clearValues[0].color.float32[2] << ", "
                << params.clearValues[0].color.float32[3] << ")";
        src << ";\n"
            // Allow room for precision errors.  Rendering happens at sample locations while verification uv is in the middle of pixel.
            << "    if (v4matches(color1, expected1, max(params.color1Data[0] / float(params.area.z), "
               "params.color1Data[1] / float(params.area.w)) + 2.0/255.0))\n"
            << "    {\n"
            << "        atomicAdd(sb_out.colorVerification[0], 1);\n"
            << "        result1 = vec4(0, 1, 0, 1);\n"
            << "    }\n"
            << "    imageStore(verify, ivec3(coords, 0), result1);\n"
            << "\n"
            << "    vec4 result2 = vec4(1, 0, 0, 1);\n"
            << "    vec4 color2 = texelFetch(color2Image, ivec2(coords), 0);\n"
            << "    vec4 expected2 = (params.color2Data[0] * uv.x + params.color2Data[1] * uv.y) / 2.0";
        if (params.testBlendsColors)
            src << " + vec4(" << params.clearValues[1].color.float32[0] << ", "
                << params.clearValues[1].color.float32[1] << ", " << params.clearValues[1].color.float32[2] << ", "
                << params.clearValues[1].color.float32[3] << ")";
        src << ";\n"
            // Allow room for precision errors.  Rendering happens at sample locations while verification uv is in the middle of pixel.
            << "    if (v4matches(color2, expected2, max(params.color2Data[0] / float(params.area.z), "
               "params.color2Data[1] / float(params.area.w)) + 2.0/1024.0))\n"
            << "    {\n"
            << "        atomicAdd(sb_out.colorVerification[1], 1);\n"
            << "        result2 = vec4(0, 1, 0, 1);\n"
            << "    }\n"
            << "    imageStore(verify, ivec3(coords, 1), result2);\n"
            << "\n"
            << "    vec4 result3 = vec4(1, 0, 0, 1);\n"
            << "    ivec4 color3 = ivec4(texelFetch(color3Image, ivec2(coords), 0));\n";
        // Note that integer formats don't blend, so clear values are discarded, except for channels that are never written to.  Each pass
        // outputs only to one channel.
        if (params.testBlendsColors)
            src << "    ivec4 clearValue3 = ivec4("
                << (params.perPass[0].intColorLocation < 0 ? params.clearValues[2].color.int32[0] : 0) << ", "
                << (params.perPass.size() < 2 || params.perPass[1].intColorLocation < 0 ?
                        params.clearValues[2].color.int32[1] :
                        0)
                << ", "
                << (params.perPass.size() < 3 || params.perPass[2].intColorLocation < 0 ?
                        params.clearValues[2].color.int32[2] :
                        0)
                << ", "
                << (params.perPass.size() < 4 || params.perPass[3].intColorLocation < 0 ?
                        params.clearValues[2].color.int32[3] :
                        0)
                << ")"
                << ";\n";
        else
            src << "    ivec4 clearValue3 = ivec4(0);\n";
        src << "    ivec4 expected3_0 = ivec4(params.color3Data[0] * uv.x) + clearValue3;\n"
            << "    ivec4 expected3_1 = ivec4(params.color3Data[1] * uv.y) + clearValue3;\n"
            // Allow room for precision errors.  Rendering happens at sample locations while verification uv is in the middle of pixel.
            << "    if (i4matchesEither(color3, expected3_0, expected3_1, params.color3Data[0] / int(params.area.z), "
               "params.color3Data[1] / int(params.area.w)))\n"
            << "    {\n"
            << "        atomicAdd(sb_out.colorVerification[2], 1);\n"
            << "        result3 = vec4(0, 1, 0, 1);\n"
            << "    }\n"
            << "    imageStore(verify, ivec3(coords, 2), result3);\n"
            << "\n";
        if (isDepthFormat(params.depthStencilFormat))
            src << "    vec4 resultDepth = vec4(1, 0, 0, 1);\n"
                << "    float depth  = texelFetch(depthImage, ivec2(coords), 0).r;\n"
                << "    if (fmatches(depth, params.depthData, 0.01))\n"
                << "    {\n"
                << "        atomicAdd(sb_out.depthVerification, 1);\n"
                << "        resultDepth = vec4(0, 1, 0, 1);\n"
                << "    }\n"
                << "    imageStore(verify, ivec3(coords, 3), resultDepth);\n";
        if (isStencilFormat(params.depthStencilFormat))
            src << "    vec4 resultStencil = vec4(1, 0, 0, 1);\n"
                << "    uint stencil = texelFetch(stencilImage, ivec2(coords), 0).r;\n"
                << "    if (umatches(stencil, params.stencilData, 0))\n"
                << "    {\n"
                << "        atomicAdd(sb_out.stencilVerification, 1);\n"
                << "        resultStencil = vec4(0, 1, 0, 1);\n"
                << "    }\n"
                << "    imageStore(verify, ivec3(coords, 4), resultStencil);\n";
        src << "}\n";

        programCollection.glslSources.add("comp") << glu::ComputeSource(src.str());
    }

    const bool verifyOutsideRenderArea = params.clearBeforeRenderPass && !params.renderToWholeFramebuffer;
    if (verifyOutsideRenderArea)
        initConstantColorVerifyPrograms(programCollection, params);
}

void copyToInputAttachment(Context &context, const TestParams &params, WorkingData &wd, TestObjects &testObjects,
                           const PipelineLayoutWrapper &pipelineLayout, const ShaderWrapper &vertexModule,
                           const UVec4 *regions)
{
    const InstanceInterface &vki          = context.getInstanceInterface();
    const DeviceInterface &vk             = context.getDeviceInterface();
    const VkPhysicalDevice physicalDevice = context.getPhysicalDevice();
    const VkDevice device                 = context.getDevice();

    const ShaderWrapper fragmentModule2(ShaderWrapper(vk, device, context.getBinaryCollection().get("frag_2"), 0u));

    const VkRect2D renderArea = {{static_cast<int32_t>(wd.renderArea.x()), static_cast<int32_t>(wd.renderArea.y())},
                                 {wd.renderArea.z(), wd.renderArea.w()}};

    vk::VkAttachmentDescription2 attachmentDescription{
        VK_STRUCTURE_TYPE_ATTACHMENT_DESCRIPTION_2, // VkStructureType sType;
        nullptr,                                    // const void* pNext;
        (VkAttachmentDescriptionFlags)0u,           // VkAttachmentDescriptionFlags flags;
        params.floatColor1Format,                   // VkFormat format;
        params.numFloatColor1Samples,               // VkSampleCountFlagBits samples;
        VK_ATTACHMENT_LOAD_OP_CLEAR,                // VkAttachmentLoadOp loadOp;
        VK_ATTACHMENT_STORE_OP_STORE,               // VkAttachmentStoreOp storeOp;
        VK_ATTACHMENT_LOAD_OP_DONT_CARE,            // VkAttachmentLoadOp stencilLoadOp;
        VK_ATTACHMENT_STORE_OP_DONT_CARE,           // VkAttachmentStoreOp stencilStoreOp;
        VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,   // VkImageLayout initialLayout;
        VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,   // VkImageLayout finalLayout;
    };

    vk::VkAttachmentReference2 attachmentReference{
        VK_STRUCTURE_TYPE_ATTACHMENT_REFERENCE_2, // VkStructureType sType;
        nullptr,                                  // const void* pNext;
        0u,                                       // uint32_t attachment;
        VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, // VkImageLayout layout;
        VK_IMAGE_ASPECT_COLOR_BIT,                // VkImageAspectFlags aspectMask;
    };

    VkMultisampledRenderToSingleSampledInfoEXT msrtss = {
        VK_STRUCTURE_TYPE_MULTISAMPLED_RENDER_TO_SINGLE_SAMPLED_INFO_EXT, // VkStructureType            sType
        nullptr,                                                          // const void*                pNext
        VK_TRUE,                      // VkBool32                    multisampledRenderToSingleSampledEnable
        params.perPass[0].numSamples, // VkSampleCountFlagBits    rasterizationSamples
    };

    vk::VkSubpassDescription2 subpass = {
        VK_STRUCTURE_TYPE_SUBPASS_DESCRIPTION_2, // VkStructureType                 sType;
        &msrtss,                                 // const void*                     pNext;
        (VkSubpassDescriptionFlags)0,            // VkSubpassDescriptionFlags       flags;
        VK_PIPELINE_BIND_POINT_GRAPHICS,         // VkPipelineBindPoint             pipelineBindPoint;
        0u,                                      // uint32_t                        viewMask;
        0u,                                      // uint32_t                        inputAttachmentCount;
        nullptr,                                 // const VkAttachmentReference2*   pInputAttachments;
        1u,                                      // uint32_t                        colorAttachmentCount;
        &attachmentReference,                    // const VkAttachmentReference2*   pColorAttachments;
        0u,                                      // const VkAttachmentReference2*   pResolveAttachments;
        nullptr,                                 // const VkAttachmentReference2*   pDepthStencilAttachment;
        0u,                                      // uint32_t                        preserveAttachmentCount;
        nullptr,                                 // const uint32_t*                 pPreserveAttachments;
    };

    const VkRenderPassCreateInfo2 renderPassInfo = {
        VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO_2, // VkStructureType sType;
        nullptr,                                     // const void* pNext;
        (VkRenderPassCreateFlags)0,                  // VkRenderPassCreateFlags flags;
        1u,                                          // uint32_t attachmentCount;
        &attachmentDescription,                      // const VkAttachmentDescription2* pAttachments;
        1u,                                          // uint32_t subpassCount;
        &subpass,                                    // const VkSubpassDescription2* pSubpasses;
        0u,                                          // uint32_t dependencyCount;
        nullptr,                                     // const VkSubpassDependency2* pDependencies;
        0u,                                          // uint32_t                         correlatedViewMaskCount;
        nullptr,                                     // const uint32_t*                  pCorrelatedViewMasks;
    };

    testObjects.dataRenderPassFramebuffer =
        RenderPassWrapper(params.pipelineConstructionType, vk, device, &renderPassInfo);
    testObjects.dataRenderPassFramebuffer.createFramebuffer(vk, device, *wd.dataColor1.image, *wd.dataColor1.view,
                                                            wd.framebufferSize.x(), wd.framebufferSize.y());

    testObjects.dataRenderPassFramebuffer.begin(vk, *testObjects.cmdBuffer, renderArea, 1u, params.clearValues);

    // start render pass and end after
    const VkDeviceSize vertexBufferOffset = 0;
    vk.cmdBindVertexBuffers(*testObjects.cmdBuffer, 0u, 1u, &wd.vertexBuffer.get(), &vertexBufferOffset);

    // First draw call outputs to color attachment 1 and depth/stencil.  It doesn't blend with clear for simplicity of the verification code.
    for (uint32_t regionNdx = 0; regionNdx < RegionCount; ++regionNdx)
    {
        testObjects.graphicsPipelines.push_back(pipeline::makeGraphicsPipeline(
            vki, vk, physicalDevice, device, context.getDeviceExtensions(), params.pipelineConstructionType,
            pipelineLayout, *testObjects.dataRenderPassFramebuffer, nullptr, nullptr, vertexModule, fragmentModule2,
            Blend::No, DepthTest::AlwaysAndWrite, StencilTest::IncrementAndClamp, kAllStencilBits, 0, 0, 0,
            regions[regionNdx], regions[regionNdx], params.perPass[0].numSamples, params.useGarbageAttachment, true));

        vk.cmdPushConstants(*testObjects.cmdBuffer, *pipelineLayout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(UVec4),
                            &regions[regionNdx]);
        vk.cmdPushConstants(*testObjects.cmdBuffer, *pipelineLayout, VK_SHADER_STAGE_FRAGMENT_BIT, sizeof(UVec4),
                            sizeof(params.perPass[0].drawConstantsWithDepthWrite[regionNdx]),
                            &params.perPass[0].drawConstantsWithDepthWrite[regionNdx]);
        (*testObjects.graphicsPipelines.back()).bind(*testObjects.cmdBuffer);
        vk.cmdDraw(*testObjects.cmdBuffer, 3, 1u, 0u, 0u);
    }

    testObjects.dataRenderPassFramebuffer.end(vk, *testObjects.cmdBuffer);

    vk::VkBufferImageCopy copy = {
        0u,                                      // VkDeviceSize                         bufferOffset;
        0u,                                      // uint32_t                                     bufferRowLength;
        0u,                                      // uint32_t                                     bufferImageHeight;
        {VK_IMAGE_ASPECT_COLOR_BIT, 0u, 0u, 1u}, // VkImageSubresourceLayers     imageSubresource;
        {0u, 0u, 0u},                            // VkOffset3D                           imageOffset;
        {wd.framebufferSize.x(), wd.framebufferSize.y(), 1u} // VkExtent3D                           imageExtent;
    };

    vk::VkImageMemoryBarrier dataBarrier = {
        VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,     // VkStructureType sType;
        nullptr,                                    // const void* pNext;
        VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,       // VkAccessFlags srcAccessMask;
        VK_ACCESS_TRANSFER_READ_BIT,                // VkAccessFlags dstAccessMask;
        VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,   // VkImageLayout oldLayout;
        VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,       // VkImageLayout newLayout;
        0u,                                         // uint32_t srcQueueFamilyIndex;
        0u,                                         // uint32_t dstQueueFamilyIndex;
        *wd.dataColor1.image,                       // VkImage image;
        {VK_IMAGE_ASPECT_COLOR_BIT, 0u, 1u, 0u, 1u} // VkImageSubresourceRange subresourceRange;
    };
    vk::VkImageMemoryBarrier preBarrier = {
        VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,     // VkStructureType sType;
        nullptr,                                    // const void* pNext;
        VK_ACCESS_NONE,                             // VkAccessFlags srcAccessMask;
        VK_ACCESS_TRANSFER_WRITE_BIT,               // VkAccessFlags dstAccessMask;
        VK_IMAGE_LAYOUT_UNDEFINED,                  // VkImageLayout oldLayout;
        VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,       // VkImageLayout newLayout;
        0u,                                         // uint32_t srcQueueFamilyIndex;
        0u,                                         // uint32_t dstQueueFamilyIndex;
        *wd.floatColor1.image,                      // VkImage image;
        {VK_IMAGE_ASPECT_COLOR_BIT, 0u, 1u, 0u, 1u} // VkImageSubresourceRange subresourceRange;
    };
    vk::VkImageMemoryBarrier postBarrier = {
        VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,     // VkStructureType sType;
        nullptr,                                    // const void* pNext;
        VK_ACCESS_TRANSFER_WRITE_BIT,               // VkAccessFlags srcAccessMask;
        VK_ACCESS_SHADER_READ_BIT,                  // VkAccessFlags dstAccessMask;
        VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,       // VkImageLayout oldLayout;
        VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,   // VkImageLayout newLayout;
        0u,                                         // uint32_t srcQueueFamilyIndex;
        0u,                                         // uint32_t dstQueueFamilyIndex;
        *wd.floatColor1.image,                      // VkImage image;
        {VK_IMAGE_ASPECT_COLOR_BIT, 0u, 1u, 0u, 1u} // VkImageSubresourceRange subresourceRange;
    };
    VkDeviceSize bufferSize = static_cast<VkDeviceSize>(wd.framebufferSize.x() * wd.framebufferSize.y() * 4u);
    vk::VkBufferMemoryBarrier bufferBarrier = {
        VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER, // VkStructureType sType;
        nullptr,                                 // const void* pNext;
        VK_ACCESS_TRANSFER_WRITE_BIT,            // VkAccessFlags srcAccessMask;
        VK_ACCESS_TRANSFER_READ_BIT,             // VkAccessFlags dstAccessMask;
        0u,                                      // uint32_t srcQueueFamilyIndex;
        0u,                                      // uint32_t dstQueueFamilyIndex;
        *wd.dataBuffer,                          // VkBuffer buffer;
        0u,                                      // VkDeviceSize offset;
        bufferSize                               // VkDeviceSize size;
    };
    vk.cmdPipelineBarrier(*testObjects.cmdBuffer, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                          VK_PIPELINE_STAGE_TRANSFER_BIT, 0u, 0u, nullptr, 0u, nullptr, 1u, &dataBarrier);
    vk.cmdPipelineBarrier(*testObjects.cmdBuffer, VK_PIPELINE_STAGE_NONE, VK_PIPELINE_STAGE_TRANSFER_BIT, 0u, 0u,
                          nullptr, 0u, nullptr, 1u, &preBarrier);
    vk.cmdCopyImageToBuffer(*testObjects.cmdBuffer, *wd.dataColor1.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                            *wd.dataBuffer, 1u, &copy);
    vk.cmdPipelineBarrier(*testObjects.cmdBuffer, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0u,
                          0u, nullptr, 1u, &bufferBarrier, 0u, nullptr);
    vk.cmdCopyBufferToImage(*testObjects.cmdBuffer, *wd.dataBuffer, *wd.floatColor1.image,
                            VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1u, &copy);
    vk.cmdPipelineBarrier(*testObjects.cmdBuffer, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                          0u, 0u, nullptr, 0u, nullptr, 1u, &postBarrier);
}

void drawInputAttachments(Context &context, const TestParams &params, WorkingData &wd, TestObjects &testObjects)
{
    const InstanceInterface &vki          = context.getInstanceInterface();
    const DeviceInterface &vk             = context.getDeviceInterface();
    const VkPhysicalDevice physicalDevice = context.getPhysicalDevice();
    const VkDevice device                 = context.getDevice();
    const uint32_t numSubpasses           = static_cast<uint32_t>(params.perPass.size());

    if (params.clearBeforeRenderPass)
    {
        clearImagesBeforeDraw(context, params, wd, testObjects);
    }

    // This avoids write-after-write sync hazards with attachment layout transitions after the pre-clear.
    preRenderingImageLayoutTransition(context, params, wd, testObjects, true);

    // Create a render pass and a framebuffer
    {
        std::vector<VkSubpassDescription2> subpasses;
        std::vector<VkImage> images;
        std::vector<VkImageView> attachments;
        std::vector<VkAttachmentDescription2> attachmentDescriptions;
        std::vector<std::vector<VkAttachmentReference2>> attachmentReferences(numSubpasses);
        std::vector<std::vector<VkAttachmentReference2>> resolveAttachmentReferences(numSubpasses);
        std::vector<std::vector<uint32_t>> preserveAttachments(numSubpasses);
        std::vector<VkAttachmentReference2> inputAttachmentReferences;
        std::vector<VkSubpassDependency2> subpassDependencies;
        std::vector<VkMultisampledRenderToSingleSampledInfoEXT> msrtss(numSubpasses);
        std::vector<VkSubpassDescriptionDepthStencilResolve> depthStencilResolve(numSubpasses);
        int32_t attachmentNdxes[8] = {-1, -1, -1, -1, -1, -1, -1, -1};
        uint32_t attachmentUseMask = 0;

        initializeAttachments(params, wd, images, attachments, params.perPass.size(), attachmentNdxes);
        initializeAttachmentDescriptions(params, attachmentDescriptions, params.clearBeforeRenderPass, attachmentNdxes,
                                         attachmentUseMask, true);

        DE_ASSERT(numSubpasses == 2);
        inputAttachmentReferences.resize(2,
                                         VkAttachmentReference2{
                                             VK_STRUCTURE_TYPE_ATTACHMENT_REFERENCE_2, // VkStructureType       sType;
                                             nullptr,                                  // const void*           pNext;
                                             VK_ATTACHMENT_UNUSED,      // uint32_t              attachment;
                                             VK_IMAGE_LAYOUT_UNDEFINED, // VkImageLayout         layout;
                                             0,                         // VkImageAspectFlags    aspectMask;
                                         });
        // Color attachment 1 and depth/stencil attachment are used as input attachments in subpass 1.
        initializeAttachmentReference(inputAttachmentReferences[0], attachmentNdxes[0], VK_FORMAT_UNDEFINED, true);
        initializeAttachmentReference(inputAttachmentReferences[1], attachmentNdxes[3], params.depthStencilFormat,
                                      true);

        for (uint32_t passNdx = 0; passNdx < numSubpasses; ++passNdx)
        {
            const std::vector<VkAttachmentReference2> noInputAttachments;

            addSubpassDescription(params, passNdx, attachmentReferences[passNdx], resolveAttachmentReferences[passNdx],
                                  depthStencilResolve[passNdx], &preserveAttachments[passNdx], msrtss[passNdx],
                                  subpasses, passNdx == 0 ? noInputAttachments : inputAttachmentReferences,
                                  attachmentNdxes);
        }

        subpassDependencies.push_back(VkSubpassDependency2{
            VK_STRUCTURE_TYPE_SUBPASS_DEPENDENCY_2, // VkStructureType         sType;
            nullptr,                                // const void*             pNext;
            0,                                      // uint32_t                srcSubpass;
            1,                                      // uint32_t                dstSubpass;

            VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
                VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT, // VkPipelineStageFlags    srcStageMask;

            (VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT |
             VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT), // VkPipelineStageFlags    dstStageMask;

            VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
                VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT, // VkAccessFlags           srcAccessMask;

            (VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT |
             VK_ACCESS_INPUT_ATTACHMENT_READ_BIT), // VkAccessFlags           dstAccessMask;

            VK_DEPENDENCY_BY_REGION_BIT, // VkDependencyFlags       dependencyFlags;
            0,                           // int32_t                 viewOffset;
        });

        createRenderPassAndFramebuffer(context, wd, testObjects, params.pipelineConstructionType, images, attachments,
                                       attachmentDescriptions, subpasses, subpassDependencies);
    }

    const VkPushConstantRange &pushConstantRange = {
        VK_SHADER_STAGE_FRAGMENT_BIT,                                     // VkShaderStageFlags    stageFlags;
        0,                                                                // uint32_t              offset;
        static_cast<uint32_t>(sizeof(UVec4) + sizeof(DrawPushConstants)), // uint32_t              size;
    };

    const ShaderWrapper vertexModule(ShaderWrapper(vk, device, context.getBinaryCollection().get("vert"), 0u));
    const ShaderWrapper fragmentModule0(ShaderWrapper(vk, device, context.getBinaryCollection().get("frag_0"), 0u));
    const ShaderWrapper fragmentModule1(ShaderWrapper(vk, device, context.getBinaryCollection().get("frag_1"), 0u));
    const PipelineLayoutWrapper pipelineLayout(params.pipelineConstructionType, vk, device, 0, nullptr, 1,
                                               &pushConstantRange);

    // Descriptor set and layout for the draw call that uses input attachments
    const Unique<VkDescriptorSetLayout> descriptorSetLayout(
        DescriptorSetLayoutBuilder()
            .addSingleBinding(VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT, VK_SHADER_STAGE_FRAGMENT_BIT)
            .addSingleBinding(VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT, VK_SHADER_STAGE_FRAGMENT_BIT)
            .addSingleBinding(VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT, VK_SHADER_STAGE_FRAGMENT_BIT)
            .build(vk, device));

    testObjects.descriptorPools.emplace_back(
        DescriptorPoolBuilder()
            .addType(VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT, 1u)
            .addType(VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT, 1u)
            .addType(VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT, 1u)
            .build(vk, device, VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT, 1u));

    testObjects.descriptorSets.emplace_back(
        makeDescriptorSet(vk, device, *testObjects.descriptorPools.back(), *descriptorSetLayout));

    const VkDescriptorImageInfo color1Info =
        makeDescriptorImageInfo(VK_NULL_HANDLE, *wd.floatColor1.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    const VkDescriptorImageInfo depthInfo = makeDescriptorImageInfo(
        VK_NULL_HANDLE, isDepthFormat(params.depthStencilFormat) ? *wd.depthOnlyImageView : *wd.stencilOnlyImageView,
        VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    const VkDescriptorImageInfo stencilInfo = makeDescriptorImageInfo(
        VK_NULL_HANDLE, isStencilFormat(params.depthStencilFormat) ? *wd.stencilOnlyImageView : *wd.depthOnlyImageView,
        VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);

    DescriptorSetUpdateBuilder builder;

    builder.writeSingle(*testObjects.descriptorSets.back(), DescriptorSetUpdateBuilder::Location::binding(0u),
                        VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT, &color1Info);
    builder.writeSingle(*testObjects.descriptorSets.back(), DescriptorSetUpdateBuilder::Location::binding(1u),
                        VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT, &depthInfo);
    builder.writeSingle(*testObjects.descriptorSets.back(), DescriptorSetUpdateBuilder::Location::binding(2u),
                        VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT, &stencilInfo);

    builder.update(vk, device);

    const VkPushConstantRange &inputPushConstantRange = {
        VK_SHADER_STAGE_FRAGMENT_BIT,         // VkShaderStageFlags    stageFlags;
        0,                                    // uint32_t              offset;
        static_cast<uint32_t>(sizeof(UVec4)), // uint32_t              size;
    };

    const ShaderWrapper fragmentModuleIn(ShaderWrapper(vk, device, context.getBinaryCollection().get("frag_in"), 0u));
    const PipelineLayoutWrapper inputPipelineLayout(params.pipelineConstructionType, vk, device, 1,
                                                    &*descriptorSetLayout, 1, &inputPushConstantRange);

    UVec4 regions[RegionCount];
    getDrawRegions(wd, regions);

    if (!params.renderToAttachment)
    {
        copyToInputAttachment(context, params, wd, testObjects, pipelineLayout, vertexModule, regions);
    }

    startRenderPass(context, wd, testObjects, DE_LENGTH_OF_ARRAY(params.clearValues), params.clearValues);

    {
        DE_ASSERT(numSubpasses == 2);

        const VkDeviceSize vertexBufferOffset = 0;
        vk.cmdBindVertexBuffers(*testObjects.cmdBuffer, 0u, 1u, &wd.vertexBuffer.get(), &vertexBufferOffset);

        // First draw call outputs to color attachment 1 and depth/stencil.  It doesn't blend with clear for simplicity of the verification code.
        for (uint32_t regionNdx = 0; regionNdx < RegionCount; ++regionNdx)
        {
            testObjects.graphicsPipelines.push_back(pipeline::makeGraphicsPipeline(
                vki, vk, physicalDevice, device, context.getDeviceExtensions(), params.pipelineConstructionType,
                pipelineLayout, *testObjects.renderPassFramebuffers.back(), nullptr, nullptr, vertexModule,
                fragmentModule0, Blend::No, DepthTest::AlwaysAndWrite, StencilTest::IncrementAndClamp, kAllStencilBits,
                0, 0, params.perPass[0].intColorLocation, regions[regionNdx], regions[regionNdx],
                params.perPass[0].numSamples, params.useGarbageAttachment));

            vk.cmdPushConstants(*testObjects.cmdBuffer, *pipelineLayout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(UVec4),
                                &regions[regionNdx]);
            vk.cmdPushConstants(*testObjects.cmdBuffer, *pipelineLayout, VK_SHADER_STAGE_FRAGMENT_BIT, sizeof(UVec4),
                                sizeof(params.perPass[0].drawConstantsWithDepthWrite[regionNdx]),
                                &params.perPass[0].drawConstantsWithDepthWrite[regionNdx]);
            (*testObjects.graphicsPipelines.back()).bind(*testObjects.cmdBuffer);
            vk.cmdDraw(*testObjects.cmdBuffer, 3, 1u, 0u, 0u);
        }

        // Next subpass initializes color attachments 2 and 3 from color attachment 1 and depth/stencil, then issues a draw call that modifies those attachments.
        testObjects.renderPassFramebuffers.back().nextSubpass(vk, *testObjects.cmdBuffer, VK_SUBPASS_CONTENTS_INLINE);

        for (uint32_t regionNdx = 0; regionNdx < RegionCount; ++regionNdx)
        {
            testObjects.graphicsPipelines.push_back(pipeline::makeGraphicsPipeline(
                vki, vk, physicalDevice, device, context.getDeviceExtensions(), params.pipelineConstructionType,
                inputPipelineLayout, *testObjects.renderPassFramebuffers.back(), nullptr, nullptr, vertexModule,
                fragmentModuleIn, Blend::No, DepthTest::No, StencilTest::IncrementAndClamp, kAllStencilBits, 0, 1,
                params.perPass[1].intColorLocation, regions[regionNdx], regions[regionNdx],
                params.perPass[1].numSamples, params.useGarbageAttachment));

            vk.cmdPushConstants(*testObjects.cmdBuffer, *inputPipelineLayout, VK_SHADER_STAGE_FRAGMENT_BIT, 0,
                                sizeof(UVec4), &regions[regionNdx]);
            (*testObjects.graphicsPipelines.back()).bind(*testObjects.cmdBuffer);
            vk.cmdBindDescriptorSets(*testObjects.cmdBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, *inputPipelineLayout, 0u,
                                     1u, &testObjects.descriptorSets.back().get(), 0u, nullptr);
            vk.cmdDraw(*testObjects.cmdBuffer, 3, 1u, 0u, 0u);
        }

        for (uint32_t regionNdx = 0; regionNdx < RegionCount; ++regionNdx)
        {
            testObjects.graphicsPipelines.push_back(pipeline::makeGraphicsPipeline(
                vki, vk, physicalDevice, device, context.getDeviceExtensions(), params.pipelineConstructionType,
                pipelineLayout, *testObjects.renderPassFramebuffers.back(), nullptr, nullptr, vertexModule,
                fragmentModule1, Blend::Yes, DepthTest::No, StencilTest::IncrementAndClamp, kAllStencilBits, 0xC, 1,
                params.perPass[1].intColorLocation, regions[regionNdx], regions[regionNdx],
                params.perPass[1].numSamples, params.useGarbageAttachment));

            vk.cmdPushConstants(*testObjects.cmdBuffer, *pipelineLayout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(UVec4),
                                &regions[regionNdx]);
            vk.cmdPushConstants(*testObjects.cmdBuffer, *pipelineLayout, VK_SHADER_STAGE_FRAGMENT_BIT, sizeof(UVec4),
                                sizeof(params.perPass[1].drawConstantsWithDepthWrite[regionNdx]),
                                &params.perPass[1].drawConstantsWithDepthWrite[regionNdx]);
            (*testObjects.graphicsPipelines.back()).bind(*testObjects.cmdBuffer);
            vk.cmdDraw(*testObjects.cmdBuffer, 3, 1u, 0u, 0u);
        }
    }

    testObjects.renderPassFramebuffers.back().end(vk, *testObjects.cmdBuffer);

    // Verify results
    dispatchVerifyMultiPassRendering(context, params, wd, testObjects, regions);
}

//! Verify input attachments and multisampled rendering interact correctly.
tcu::TestStatus testInputAttachments(Context &context, const TestParams params)
{
    WorkingData wd;
    TestObjects testObjects(context);
    testStart(context, params, wd, testObjects);

    drawInputAttachments(context, params, wd, testObjects);

    testEnd(context, params, wd, testObjects);

    return verify(context, params, wd);
}

void generateInputAttachmentsTest(de::Random &rng, TestParams &params, const VkSampleCountFlagBits sampleCount,
                                  const VkResolveModeFlagBits resolveMode, const bool renderToWholeFramebuffer,
                                  const bool renderToAttachment)
{
    params.perPass.resize(2);

    // Set the sample count for attachments.
    if (params.isMultisampledRenderToSingleSampled)
    {
        params.numFloatColor1Samples  = VK_SAMPLE_COUNT_1_BIT;
        params.numFloatColor2Samples  = VK_SAMPLE_COUNT_1_BIT;
        params.numIntColorSamples     = VK_SAMPLE_COUNT_1_BIT;
        params.numDepthStencilSamples = VK_SAMPLE_COUNT_1_BIT;

        params.perPass[0].resolveFloatColor1  = false;
        params.perPass[0].resolveDepthStencil = false;

        params.perPass[1].resolveFloatColor2 = false;
        params.perPass[1].resolveIntColor    = false;
    }
    else
    {
        params.numFloatColor1Samples  = sampleCount;
        params.numFloatColor2Samples  = sampleCount;
        params.numIntColorSamples     = sampleCount;
        params.numDepthStencilSamples = sampleCount;

        params.perPass[0].resolveFloatColor1  = true;
        params.perPass[0].resolveDepthStencil = true;

        params.perPass[1].resolveFloatColor2 = true;
        params.perPass[1].resolveIntColor    = true;
    }

    // Subpass 0 renders to color1 and depth/stencil only.  They are resolved at the end of the pass.
    params.perPass[0].resolveFloatColor2      = false;
    params.perPass[0].resolveIntColor         = false;
    params.perPass[0].depthStencilResolveMode = resolveMode;

    params.perPass[0].numSamples = sampleCount;

    params.perPass[0].floatColor1Location = renderToAttachment ? 0 : -1;
    params.perPass[0].floatColor2Location = -1;
    params.perPass[0].intColorLocation    = -1;
    params.perPass[0].hasDepthStencil     = true;

    // Subpass 1 uses color1 and depth/stencil as input attachments and outputs to color2 and color3.
    params.perPass[1].resolveFloatColor1  = false;
    params.perPass[1].resolveDepthStencil = false;

    params.perPass[1].numSamples = params.isMultisampledRenderToSingleSampled ? VK_SAMPLE_COUNT_1_BIT : sampleCount;

    params.perPass[1].floatColor1Location = -1;
    params.perPass[1].floatColor2Location = 3;
    params.perPass[1].intColorLocation    = 2;
    params.perPass[1].hasDepthStencil     = false;

    // Always clear before render pass so outside render area can be verified.
    params.clearBeforeRenderPass    = true;
    params.renderToWholeFramebuffer = renderToWholeFramebuffer;
    params.testBlendsColors         = false;

    // Set random clear values.
    generateRandomClearValues(rng, params, params.clearValues, true);

    // Decide DrawPushConstants
    for (uint32_t regionNdx = 0; regionNdx < RegionCount; ++regionNdx)
    {
        // Subpass 0 writes to color 1, depth and stencil.
        params.perPass[0].drawConstantsWithDepthWrite[regionNdx] = DrawPushConstants{
            {Vec4(rng.getFloat(0.2f, 0.4f), 0, rng.getFloat(0.2f, 0.4f), 0),
             Vec4(0, rng.getFloat(0.2f, 0.4f), 0, rng.getFloat(0.2f, 0.4f))},
            {Vec4(0, 0, 0, 0), Vec4(0, 0, 0, 0)},
            {IVec4(0, 0, 0, 0), IVec4(0, 0, 0, 0)},
            // Use quantized values to avoid values that are too close and may cause precision issues
            Vec2(0.025f * static_cast<float>(rng.getInt(2, 38)), 0.025f * static_cast<float>(rng.getInt(2, 38))),
        };

        // Subpass 1 writes to color 2 and color 3.
        params.perPass[1].drawConstantsWithDepthWrite[regionNdx] = DrawPushConstants{
            {Vec4(0, 0, 0, 0), Vec4(0, 0, 0, 0)},
            {Vec4(rng.getFloat(0.2f, 0.4f), rng.getFloat(0.2f, 0.4f), 0, 0),
             Vec4(0, 0, rng.getFloat(0.2f, 0.4f), rng.getFloat(0.2f, 0.4f))},
            {IVec4(0, 0, 0, 0), IVec4(0, 0, 0, 0)},
            // Use quantized values to avoid values that are too close and may cause precision issues
            Vec2(0, 0),
        };

        // Integer resolve may choose any sample, so we modify only one channel.  This way, the verification
        // shader can accept two values per channel.
        params.perPass[0].drawConstantsWithDepthWrite[regionNdx].color3Data[0][0] = rng.getInt(1000, 5000);
        params.perPass[0].drawConstantsWithDepthWrite[regionNdx].color3Data[1][1] = rng.getInt(1000, 5000);
        params.perPass[1].drawConstantsWithDepthWrite[regionNdx].color3Data[0][2] = rng.getInt(1000, 5000);
        params.perPass[1].drawConstantsWithDepthWrite[regionNdx].color3Data[1][3] = rng.getInt(1000, 5000);
    }

    // Calculate VerifyPushConstants.  Walk through the passes and emulate what the draw calls would produce.
    for (uint32_t regionNdx = 0; regionNdx < RegionCount; ++regionNdx)
    {
        // First, subpass[0]'s data is written to every sample of color1 and depth/stencil.
        params.verifyConstants[regionNdx].color1Data[0] =
            params.perPass[0].drawConstantsWithDepthWrite[regionNdx].color1Data[0];
        params.verifyConstants[regionNdx].color1Data[1] =
            params.perPass[0].drawConstantsWithDepthWrite[regionNdx].color1Data[1];

        // Then depth/stencil is resolved
        DE_ASSERT(resolveMode == VK_RESOLVE_MODE_SAMPLE_ZERO_BIT || resolveMode == VK_RESOLVE_MODE_MAX_BIT);
        if (resolveMode == VK_RESOLVE_MODE_SAMPLE_ZERO_BIT)
        {
            params.verifyConstants[regionNdx].depthData =
                params.perPass[0].drawConstantsWithDepthWrite[regionNdx].depthData[0];
        }
        else
        {
            params.verifyConstants[regionNdx].depthData =
                std::max(params.perPass[0].drawConstantsWithDepthWrite[regionNdx].depthData[0],
                         params.perPass[0].drawConstantsWithDepthWrite[regionNdx].depthData[1]);
        }
        params.verifyConstants[regionNdx].stencilData = params.clearValues[3].depthStencil.stencil + 1;

        // Then subpass 1 initializes color2 and color3 based on the previous subpass' color1 and depth/stencil values.
        params.verifyConstants[regionNdx].color2Data[0] = params.verifyConstants[regionNdx].color1Data[0];
        params.verifyConstants[regionNdx].color2Data[1] = params.verifyConstants[regionNdx].color1Data[1];

        if (isDepthFormat(params.depthStencilFormat))
        {
            if (params.isMultisampledRenderToSingleSampled)
            {
                params.verifyConstants[regionNdx].color3Data[0][0] =
                    int32_t(10000 * params.verifyConstants[regionNdx].depthData);
                params.verifyConstants[regionNdx].color3Data[1][0] =
                    int32_t(10000 * params.verifyConstants[regionNdx].depthData);
            }
            else
            {
                params.verifyConstants[regionNdx].color3Data[0][0] =
                    int32_t(10000 * params.perPass[0].drawConstantsWithDepthWrite[regionNdx].depthData[0]);
                params.verifyConstants[regionNdx].color3Data[1][0] =
                    int32_t(10000 * params.perPass[0].drawConstantsWithDepthWrite[regionNdx].depthData[1]);
            }
        }

        if (isStencilFormat(params.depthStencilFormat))
        {
            params.verifyConstants[regionNdx].color3Data[0][1] = 100 * params.verifyConstants[regionNdx].stencilData;
            params.verifyConstants[regionNdx].color3Data[1][1] = 100 * params.verifyConstants[regionNdx].stencilData;
        }

        // Finally, a draw call in subpass 1 blends on top of those values.
        if (params.isMultisampledRenderToSingleSampled)
        {
            // If subpass 1 is single-sampled, there's only one sample to write to which is interpolated along X.  Additionally, there's no resolve.
            // The verification code expects the following:
            //
            //     color@uv = (color_even_samples*u + color_odd_samples*v) / 2
            //
            // In this case, we want color@uv to be color_even_samples*u.  We can have the verification shader arrive at this value
            // by providing color_even_samples twice what it should be and zero for color_odd_samples:
            //
            //     color@uv = (color_even_samples*2*u + 0*v) / 2 = color_even_samples*u
            params.verifyConstants[regionNdx].color2Data[0] +=
                params.perPass[1].drawConstantsWithDepthWrite[regionNdx].color2Data[0] * Vec4(2, 2, 2, 2);
        }
        else
        {
            params.verifyConstants[regionNdx].color2Data[0] +=
                params.perPass[1].drawConstantsWithDepthWrite[regionNdx].color2Data[0];
            params.verifyConstants[regionNdx].color2Data[1] +=
                params.perPass[1].drawConstantsWithDepthWrite[regionNdx].color2Data[1];
        }

        params.verifyConstants[regionNdx].color3Data[0] +=
            params.perPass[1].drawConstantsWithDepthWrite[regionNdx].color3Data[0];
        params.verifyConstants[regionNdx].color3Data[1] +=
            params.perPass[1].drawConstantsWithDepthWrite[regionNdx].color3Data[1];
    }

    params.rngSeed = rng.getUint32();
}

void initInputAttachmentsPrograms(SourceCollections &programCollection, const TestParams params)
{
    // This test reuses the same programs as the multipass tests for rendering and verification.
    initMultipassPrograms(programCollection, params);

    const bool usesSignedIntFormat = params.intColorFormat == VK_FORMAT_R16G16B16A16_SINT;
    const char *intTypePrefix      = usesSignedIntFormat ? "i" : "u";
    const char *subpassInputSuffix = params.perPass[1].numSamples == VK_SAMPLE_COUNT_1_BIT ? "" : "MS";
    const char *subpassLoadParam   = params.perPass[1].numSamples == VK_SAMPLE_COUNT_1_BIT ? "" : ", gl_SampleID";

    // Fragment shader - initialize color attachments 2 and 3 with data from color attachments 1 and depth/stencil
    {
        const TestParams::PerPass &perPass = params.perPass[1];

        // Data from color attachment 1 is replicated in color attachment 2.  Data from the depth/stencil attachment is replicated in the red and green
        // channels of color attachment 3.  Depth is multiplied by 10000 and interpolated along x and stencil by 100 and interpolated along y.  This makes
        // the result look like the other draw calls that produce a gradient and simplifies the verification code.
        std::ostringstream src;
        src << glu::getGLSLVersionDeclaration(glu::GLSL_VERSION_450) << "\n"
            << "\n"
            << "layout(location = " << perPass.floatColor2Location << ") out vec4 o_color2;\n"
            << "layout(location = " << perPass.intColorLocation << ") out " << intTypePrefix << "vec4 o_color3;\n"
            << "layout(input_attachment_index = 0, set = 0, binding = 0) uniform subpassInput" << subpassInputSuffix
            << " i_color1;\n";
        if (isDepthFormat(params.depthStencilFormat))
            src << "layout(input_attachment_index = 1, set = 0, binding = 1) uniform subpassInput" << subpassInputSuffix
                << " i_depth;\n";
        if (isStencilFormat(params.depthStencilFormat))
            src << "layout(input_attachment_index = 1, set = 0, binding = 2) uniform usubpassInput"
                << subpassInputSuffix << " i_stencil;\n";
        src << "\n"
            << "layout(push_constant) uniform PushConstants {\n"
            << "    uvec4 area;\n"
            << "} params;\n"
            << "\n"
            << "void main(void)\n"
            << "{\n"
            << "    vec2 uv = (gl_FragCoord.xy - vec2(params.area.xy)) / vec2(params.area.zw);\n"
            << "    o_color2 = subpassLoad(i_color1" << subpassLoadParam << ");\n"
            << "    if (gl_SampleID % 2 != 0)\n"
            << "        uv.xy = uv.yx;\n"
            << "    uvec4 color3Value = uvec4(0);\n";
        if (isDepthFormat(params.depthStencilFormat))
            src << "    color3Value.x = uint(subpassLoad(i_depth" << subpassLoadParam << ").x * 10000 * uv.x);\n";
        if (isStencilFormat(params.depthStencilFormat))
            src << "    color3Value.y = uint(subpassLoad(i_stencil" << subpassLoadParam << ").x * 100 * uv.y);\n";
        src << "    o_color3 = " << intTypePrefix << "vec4(color3Value);\n"
            << "}\n";

        programCollection.glslSources.add("frag_in") << glu::FragmentSource(src.str());
    }
}

//! Verify that subpass resolve perf query works.
tcu::TestStatus testPerfQuery(Context &context, VkFormat format)
{
    const InstanceInterface &vki                  = context.getInstanceInterface();
    const VkPhysicalDevice physicalDevice         = context.getPhysicalDevice();
    VkFormatProperties2 formatProperties          = {};
    VkSubpassResolvePerformanceQueryEXT perfQuery = {};

    perfQuery.sType   = VK_STRUCTURE_TYPE_SUBPASS_RESOLVE_PERFORMANCE_QUERY_EXT;
    perfQuery.optimal = 0xDEADBEEF;

    formatProperties.sType = VK_STRUCTURE_TYPE_FORMAT_PROPERTIES_2;
    formatProperties.pNext = &perfQuery;

    vki.getPhysicalDeviceFormatProperties2(physicalDevice, format, &formatProperties);

    // There is actually nothing to verify other than that the above query was successful.
    // Regardless of optimal resolve or not, the operations must succeed.  We'll just make sure
    // the driver did produce a valid response.
    if (perfQuery.optimal != VK_FALSE && perfQuery.optimal != VK_TRUE)
    {
        std::string errorMsg = "VkSubpassResolvePerformanceQueryEXT::optimal is not populated after query";
        return tcu::TestStatus::fail(errorMsg);
    }

    return tcu::TestStatus::pass("Pass");
}

void initResolveAsInputPrograms(SourceCollections &programCollection, const TestParams params)
{
    // Vertex shader - position
    {
        std::ostringstream src;
        src << glu::getGLSLVersionDeclaration(glu::GLSL_VERSION_450) << "\n"
            << "\n"
            << "layout(location = 0) in  vec4 in_position;\n"
            << "\n"
            << "out gl_PerVertex {\n"
            << "    vec4 gl_Position;\n"
            << "};\n"
            << "\n"
            << "void main(void)\n"
            << "{\n"
            << "    gl_Position = in_position;\n"
            << "}\n";

        programCollection.glslSources.add("vert") << glu::VertexSource(src.str());
    }

    const bool usesSignedIntFormat = params.intColorFormat == VK_FORMAT_R16G16B16A16_SINT;
    const char *intTypePrefix      = usesSignedIntFormat ? "i" : "u";
    const char *intType            = usesSignedIntFormat ? "int" : "uint";

    const bool readDepthAspect   = isDepthFormat(params.depthStencilFormat) && params.useDepthStencilInputAttachments;
    const bool readStencilAspect = isStencilFormat(params.depthStencilFormat) && params.useDepthStencilInputAttachments;

    // Unresolve shader.  Loads from input attachments (single sampled) and populates the multisampled color attachments.
    {
        const TestParams::PerPass &perPass = params.perPass[0];

        std::ostringstream src;
        src << glu::getGLSLVersionDeclaration(glu::GLSL_VERSION_450) << "\n";
        if (readStencilAspect && params.useShaderStencilExport)
            src << "#extension GL_ARB_shader_stencil_export : require\n";
        src << "\n"
            << "layout(location = " << perPass.floatColor1Location << ") out vec4 o_color1;\n"
            << "layout(location = " << perPass.floatColor2Location << ") out vec4 o_color2;\n"
            << "layout(location = " << perPass.intColorLocation << ") out " << intTypePrefix
            << "vec4 o_color3;\n"
            // Note: input_attachment_index doesn't matter since there is no mapping to color
            // attachments; these are all read-only input attachments.  They are given something
            // that doesn't really match the color attachments.
            << "layout(input_attachment_index = 2, set = 0, binding = 0) uniform subpassInput i_color1;\n"
            << "layout(input_attachment_index = 0, set = 0, binding = 1) uniform subpassInput i_color2;\n"
            << "layout(input_attachment_index = 1, set = 0, binding = 2) uniform " << intTypePrefix
            << "subpassInput i_color3;\n";
        if (readDepthAspect)
            src << "layout(input_attachment_index = 3, set = 0, binding = 3) uniform subpassInput i_depth;\n";
        if (readStencilAspect && params.useShaderStencilExport)
            src << "layout(input_attachment_index = 3, set = 0, binding = 4) uniform usubpassInput i_stencil;\n";
        src << "\n"
            << "void main(void)\n"
            << "{\n"
            << "    o_color1 = subpassLoad(i_color1);\n"
            << "    o_color2 = subpassLoad(i_color2);\n"
            << "    o_color3 = subpassLoad(i_color3);\n";
        if (readDepthAspect)
            src << "    gl_FragDepth = subpassLoad(i_depth).x;\n";
        if (readStencilAspect && params.useShaderStencilExport)
            src << "    gl_FragStencilRefARB = int(subpassLoad(i_stencil).x);\n";
        src << "}\n";

        programCollection.glslSources.add("unresolve") << glu::FragmentSource(src.str());
    }

    if (readStencilAspect && !params.useShaderStencilExport)
    {
        // When unresolving stencil without VK_EXT_shader_stencil_export, the test would draw 8
        // times, setting the stencil write mask to a bit.  The shader has a binary choice to either
        // write 1 or not to stencil via `discard;`.  This requires that stencil is cleared to 0
        // beforehand.
        std::ostringstream src;
        src << glu::getGLSLVersionDeclaration(glu::GLSL_VERSION_450) << "\n"
            << "\n"
            << "layout(input_attachment_index = 0, set = 0, binding = 4) uniform usubpassInput i_stencil;\n"
            << "layout(push_constant) uniform PushConstants {\n"
            << "    uint bit;\n"
            << "} params;\n"
            << "void main(void)\n"
            << "{\n"
            << "    uint stencilValue = subpassLoad(i_stencil).x;\n"
            << "    if ((stencilValue >> params.bit & 1u) == 0)\n"
            << "    {\n"
            << "        discard;\n"
            << "    }\n"
            << "}\n";

        programCollection.glslSources.add("unresolve_stencil_no_export") << glu::FragmentSource(src.str());
    }

    {
        // When unresolve happens, it writes the clear color (as found in the resolve attachments)
        // to the MSAA attachments.  The shader uses input attachments to read this color and modify
        // it differently per sample.  A non-linear modification is done so that it can be proved
        // that rendering did happen per sample.
        //
        // For color 1, the output per sample is:
        //
        //     pow(color, gl_SampleID + 1)
        //
        // For color 2, the output per sample is:
        //
        //     pow(color, gl_SampleID + 1) * pow(depth, gl_SampleID + 1)
        //
        // For color 3, the output per sample is:
        //
        //     color * (gl_SampleID + 1) * (gl_SampleID + 2) + stencil * (gl_SampleID + 3)
        //
        // Note that for color 3, SAMPLE_ZERO is used to resolve, so only color*2+stencil*3 remains.
        const TestParams::PerPass &perPass = params.perPass[0];

        std::ostringstream src;
        src << glu::getGLSLVersionDeclaration(glu::GLSL_VERSION_450) << "\n";
        src << "\n"
            << "layout(location = " << perPass.floatColor1Location << ") out vec4 o_color1;\n"
            << "layout(location = " << perPass.floatColor2Location << ") out vec4 o_color2;\n"
            << "layout(location = " << perPass.intColorLocation << ") out " << intTypePrefix << "vec4 o_color3;\n"
            << "layout(input_attachment_index = 0, set = 0, binding = 0) uniform subpassInputMS i_color1;\n"
            << "layout(input_attachment_index = 1, set = 0, binding = 1) uniform subpassInputMS i_color2;\n"
            << "layout(input_attachment_index = 2, set = 0, binding = 2) uniform " << intTypePrefix
            << "subpassInputMS i_color3;\n";
        if (readDepthAspect)
            src << "layout(input_attachment_index = 3, set = 0, binding = 3) uniform subpassInputMS i_depth;\n";
        if (readStencilAspect)
            src << "layout(input_attachment_index = 3, set = 0, binding = 4) uniform usubpassInputMS i_stencil;\n";
        src << "\n"
            << "void main(void)\n"
            << "{\n"
            << "    int id = gl_SampleID;\n"
            << "    " << intType << " idMatchingColor3 = " << intType << "(id);\n"
            << "    vec4 c1 = subpassLoad(i_color1, id);\n"
            << "    vec4 c2 = subpassLoad(i_color2, id);\n"
            << "    " << intTypePrefix << "vec4 c3 = subpassLoad(i_color3, id);\n"
            << "    o_color1 = pow(c1, vec4(id + 1));\n"
            << "    o_color2 = pow(c2, vec4(id + 1));\n"
            << "    o_color3 = c3 * (idMatchingColor3 + 1) * (idMatchingColor3 + 2);\n";
        if (readDepthAspect)
        {
            src << "    float d = subpassLoad(i_depth, id).x;\n"
                << "    o_color2 += pow(d, float(id + 1));\n";
        }
        if (readStencilAspect)
        {
            src << "    " << intType << " s = " << intType << "(subpassLoad(i_stencil, id).x);\n"
                << "    o_color3 += s * (idMatchingColor3 + 3);\n";
        }
        src << "}\n";

        programCollection.glslSources.add("frag") << glu::FragmentSource(src.str());
    }

    // Compute shader - verify the results of rendering
    //
    // When rendering is done to every sample and the attachment is resolved, we expect:
    //
    // - For color 1: (v1+v1^2+..+v1^n) / n
    // - For color 2: (v2+v2^2+..+v2^n) / n + (d+d^2+..+d^n) / n
    // - For color 3: v3*2 + s*3
    // - For depth: 0.7, which is the value dictated by vertex data
    // - For stencil: s + 1
    //
    // where:
    //
    // - n is the number of samples
    // - v1 is clear color 1
    // - v2 is clear color 2
    // - v3 is clear color 3
    // - d is clear depth value
    // - s is clear stencil value
    {
        const TestParams::PerPass &perPass = params.perPass[0];

        // The shader outputs up to 16 samples
        const uint32_t numSamples = static_cast<uint32_t>(perPass.numSamples);

        auto sumPowers = [numSamples](float f)
        {
            // Note that while f+f^2+..+f^n equals (1-f^(n+1)) / (1-f), the sum is done via a loop
            // because f is a small number smaller than 1 and calculating f^(n+1) may lose too much
            // precision.
            float result       = 0;
            float runningPower = f;
            for (uint32_t i = 0; i < numSamples; ++i)
            {
                result += runningPower;
                runningPower *= f;
            }
            return result;
        };

        const float expectColor1[4] = {
            sumPowers(params.clearValues[0].color.float32[0]) / (float)numSamples,
            sumPowers(params.clearValues[0].color.float32[1]) / (float)numSamples,
            sumPowers(params.clearValues[0].color.float32[2]) / (float)numSamples,
            sumPowers(params.clearValues[0].color.float32[3]) / (float)numSamples,
        };

        const float depthContributionToColor2 =
            readDepthAspect ? sumPowers(params.clearValues[3].depthStencil.depth) / (float)numSamples : 0.0f;
        const float expectColor2[4] = {
            sumPowers(params.clearValues[1].color.float32[0]) / (float)numSamples + depthContributionToColor2,
            sumPowers(params.clearValues[1].color.float32[1]) / (float)numSamples + depthContributionToColor2,
            sumPowers(params.clearValues[1].color.float32[2]) / (float)numSamples + depthContributionToColor2,
            sumPowers(params.clearValues[1].color.float32[3]) / (float)numSamples + depthContributionToColor2,
        };

        const int32_t stencilContributionToColor3 =
            readStencilAspect ? params.clearValues[3].depthStencil.stencil * 3 : 0;
        const int32_t expectColor3[4] = {
            params.clearValues[2].color.int32[0] * 2 + stencilContributionToColor3,
            params.clearValues[2].color.int32[1] * 2 + stencilContributionToColor3,
            params.clearValues[2].color.int32[2] * 2 + stencilContributionToColor3,
            params.clearValues[2].color.int32[3] * 2 + stencilContributionToColor3,
        };

        std::ostringstream src;
        src << glu::getGLSLVersionDeclaration(glu::GLSL_VERSION_450) << "\n"
            << "#extension GL_EXT_samplerless_texture_functions : require\n"
            << "\n"
            << "layout(push_constant) uniform PushConstants {\n"
            << "    uvec4 area;\n"
            << "} params;\n"
            << "\n"
            << "layout(local_size_x = 8, local_size_y = 8) in;\n"
            << "layout(set = 0, binding = 0, std430) writeonly buffer Output {\n"
            << "    uint colorVerification[3];\n"
            << "    uint depthVerification;\n"
            << "    uint stencilVerification;\n"
            << "} sb_out;\n"
            << "layout(set = 0, binding = 1) uniform texture2D color1Image;\n"
            << "layout(set = 0, binding = 2) uniform texture2D color2Image;\n"
            << "layout(set = 0, binding = 3) uniform " << (usesSignedIntFormat ? "i" : "u")
            << "texture2D color3Image;\n";
        if (isDepthFormat(params.depthStencilFormat))
            src << "layout(set = 0, binding = 4) uniform texture2D depthImage;\n";
        if (isStencilFormat(params.depthStencilFormat))
            src << "layout(set = 0, binding = 5) uniform utexture2D stencilImage;\n";
        src << "layout(set = 0, binding = 6, rgba8) uniform writeonly image2DArray verify;\n"
            << "\n"
            << "bool fmatches(float a, float b, float error)\n"
            << "{\n"
            << "    return abs(a - b) < error;\n"
            << "}\n"
            << "bool umatches(uint a, uint b)\n"
            << "{\n"
            << "    return a == b;\n"
            << "}\n"
            << "bool v4matches(vec4 a, vec4 b, float error)\n"
            << "{\n"
            << "    return all(lessThan(abs(a - b), vec4(error)));\n"
            << "}\n"
            << "bool i4matches(ivec4 a, ivec4 b)\n"
            << "{\n"
            << "    return all(equal(a, b));\n"
            << "}\n"
            << "\n"
            << "void main (void)\n"
            << "{\n"
            << "    if (any(greaterThanEqual(gl_GlobalInvocationID.xy, params.area.zw)))\n"
            << "        return;\n"
            << "\n"
            << "    uvec2 coords = params.area.xy + gl_GlobalInvocationID.xy;\n"
            << "    vec2 uv = (vec2(gl_GlobalInvocationID.xy) + vec2(0.5)) / vec2(params.area.zw);\n"
            << "\n"
            << "    vec4 result1 = vec4(1, 0, 0, 1);\n"
            << "    vec4 color1 = texelFetch(color1Image, ivec2(coords), 0);\n"
            << "    if (v4matches(color1, vec4(" << expectColor1[0] << ", " << expectColor1[1] << ", "
            << expectColor1[2] << ", " << expectColor1[3] << "), 0.01))\n"
            << "    {\n"
            << "        atomicAdd(sb_out.colorVerification[0], 1);\n"
            << "        result1 = vec4(0, 1, 0, 1);\n"
            << "    }\n"
            << "    imageStore(verify, ivec3(coords, 0), result1);\n"
            << "\n"
            << "    vec4 result2 = vec4(1, 0, 0, 1);\n"
            << "    vec4 color2 = texelFetch(color2Image, ivec2(coords), 0);\n"
            << "    if (v4matches(color2, vec4(" << expectColor2[0] << ", " << expectColor2[1] << ", "
            << expectColor2[2] << ", " << expectColor2[3] << "), 0.01))\n"
            << "    {\n"
            << "        atomicAdd(sb_out.colorVerification[1], 1);\n"
            << "        result2 = vec4(0, 1, 0, 1);\n"
            << "    }\n"
            << "    imageStore(verify, ivec3(coords, 1), result2);\n"
            << "\n"
            << "    vec4 result3 = vec4(1, 0, 0, 1);\n"
            << "    ivec4 color3 = ivec4(texelFetch(color3Image, ivec2(coords), 0));\n"
            << "    if (i4matches(color3, ivec4(" << expectColor3[0] << ", " << expectColor3[1] << ", "
            << expectColor3[2] << ", " << expectColor3[3] << ")))\n"
            << "    {\n"
            << "        atomicAdd(sb_out.colorVerification[2], 1);\n"
            << "        result3 = vec4(0, 1, 0, 1);\n"
            << "    }\n"
            << "    imageStore(verify, ivec3(coords, 2), result3);\n"
            << "\n";
        if (isDepthFormat(params.depthStencilFormat))
        {
            const float expect = 0.7f;

            src << "    vec4 resultDepth = vec4(1, 0, 0, 1);\n"
                << "    float depth  = texelFetch(depthImage, ivec2(coords), 0).r;\n"
                << "    if (fmatches(depth, " << expect << ", 0.01))\n"
                << "    {\n"
                << "        atomicAdd(sb_out.depthVerification, 1);\n"
                << "        resultDepth = vec4(0, 1, 0, 1);\n"
                << "    }\n"
                << "    imageStore(verify, ivec3(coords, 3), resultDepth);\n";
        }
        if (isStencilFormat(params.depthStencilFormat))
        {
            const uint32_t expect = params.clearValues[3].depthStencil.stencil + 1;

            src << "    vec4 resultStencil = vec4(1, 0, 0, 1);\n"
                << "    uint stencil = texelFetch(stencilImage, ivec2(coords), 0).r;\n"
                << "    if (umatches(stencil, " << expect << "u))\n"
                << "    {\n"
                << "        atomicAdd(sb_out.stencilVerification, 1);\n"
                << "        resultStencil = vec4(0, 1, 0, 1);\n"
                << "    }\n"
                << "    imageStore(verify, ivec3(coords, 4), resultStencil);\n";
        }
        src << "}\n";

        programCollection.glslSources.add("comp") << glu::ComputeSource(src.str());
    }

    // Always generate constant-color checks as they are used by vkCmdClearAttachments tests
    initConstantColorVerifyPrograms(programCollection, params);
}

void pushFragmentConstants(const DeviceInterface &vk, const TestParams &params, TestObjects &testObjects,
                           const PipelineLayoutWrapper &pipelineLayout, const UVec4 &pushConstants)
{
    if (params.useDescriptorHeap)
    {
        VkPushDataInfoEXT pushDataInfo = initVulkanStructure();
        pushDataInfo.offset            = 0;
        pushDataInfo.data.address      = &pushConstants;
        pushDataInfo.data.size         = sizeof(pushConstants);

        vk.cmdPushDataEXT(*testObjects.cmdBuffer, &pushDataInfo);
    }
    else
    {
        vk.cmdPushConstants(*testObjects.cmdBuffer, *pipelineLayout, VK_SHADER_STAGE_FRAGMENT_BIT, 0,
                            sizeof(pushConstants), &pushConstants);
    }
}

void drawUnresolve(Context &context, const TestParams &params, WorkingData &wd, TestObjects &testObjects,
                   const ShaderWrapper &vertexModule, VkDescriptorSetLayout descriptorSetLayout,
                   const PipelineLayoutWrapper &pipelineLayout,
                   VkPipelineRenderingCreateInfo *pipelineRenderingCreateInfo,
                   VkRenderingInputAttachmentIndexInfo *renderingInputCreateInfo)
{
    const InstanceInterface &vki          = context.getInstanceInterface();
    const DeviceInterface &vk             = context.getDeviceInterface();
    const VkPhysicalDevice physicalDevice = context.getPhysicalDevice();
    const VkDevice device                 = context.getDevice();

    const VkDeviceSize vertexBufferOffset = 0;
    vk.cmdBindVertexBuffers(*testObjects.cmdBuffer, 0u, 1u, &wd.vertexBuffer.get(), &vertexBufferOffset);

    // The first draw unresolves color and depth attachments.  If useShaderStencilExport, it also
    // unresolves stencil and we're done.  If !useShaderStencilExport, 8 draw calls are issued which
    // unresolve stencil bit by bit.
    const ShaderWrapper fragmentModule(ShaderWrapper(vk, device, context.getBinaryCollection().get("unresolve"), 0u));

    const VkShaderDescriptorSetAndBindingMappingInfoEXT *descriptorHeapMappings =
        params.useDescriptorHeap ? &testObjects.descriptorHeap.unresolveMappingInfo : nullptr;

    testObjects.graphicsPipelines.push_back(pipeline::makeGraphicsPipeline(
        vki, vk, physicalDevice, device, context.getDeviceExtensions(), params.pipelineConstructionType, pipelineLayout,
        VK_NULL_HANDLE, pipelineRenderingCreateInfo, renderingInputCreateInfo, vertexModule, fragmentModule, Blend::No,
        DepthTest::AlwaysAndWrite, params.useShaderStencilExport ? StencilTest::Replace : StencilTest::No,
        kAllStencilBits, 0, 0, params.perPass[0].intColorLocation, wd.renderArea, wd.renderArea,
        params.perPass[0].numSamples, params.useGarbageAttachment, false, descriptorHeapMappings));

    if (!params.useDescriptorHeap)
    {
        const VkDescriptorImageInfo color1Info =
            makeDescriptorImageInfo(VK_NULL_HANDLE, *wd.floatResolve1.view, wd.resolveColorLayout);
        const VkDescriptorImageInfo color2Info =
            makeDescriptorImageInfo(VK_NULL_HANDLE, *wd.floatResolve2.view, wd.resolveColorLayout);
        const VkDescriptorImageInfo color3Info =
            makeDescriptorImageInfo(VK_NULL_HANDLE, *wd.intResolve.view, wd.resolveColorLayout);
        const VkDescriptorImageInfo depthInfo = makeDescriptorImageInfo(
            VK_NULL_HANDLE,
            isDepthFormat(params.depthStencilFormat) ? *wd.depthOnlyResolveImageView : *wd.stencilOnlyResolveImageView,
            wd.resolveDepthStencilLayout);
        const VkDescriptorImageInfo stencilInfo =
            makeDescriptorImageInfo(VK_NULL_HANDLE,
                                    isStencilFormat(params.depthStencilFormat) ? *wd.stencilOnlyResolveImageView :
                                                                                 *wd.depthOnlyResolveImageView,
                                    wd.resolveDepthStencilLayout);

        testObjects.descriptorSets.emplace_back(
            makeDescriptorSet(vk, device, *testObjects.descriptorPools.back(), descriptorSetLayout));

        DescriptorSetUpdateBuilder builder;

        builder.writeSingle(*testObjects.descriptorSets.back(), DescriptorSetUpdateBuilder::Location::binding(0u),
                            VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT, &color1Info);
        builder.writeSingle(*testObjects.descriptorSets.back(), DescriptorSetUpdateBuilder::Location::binding(1u),
                            VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT, &color2Info);
        builder.writeSingle(*testObjects.descriptorSets.back(), DescriptorSetUpdateBuilder::Location::binding(2u),
                            VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT, &color3Info);
        builder.writeSingle(*testObjects.descriptorSets.back(), DescriptorSetUpdateBuilder::Location::binding(3u),
                            VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT, &depthInfo);
        builder.writeSingle(*testObjects.descriptorSets.back(), DescriptorSetUpdateBuilder::Location::binding(4u),
                            VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT, &stencilInfo);

        builder.update(vk, device);
    }

    UVec4 pushConstants(0, 0, 0, 0);
    pushFragmentConstants(vk, params, testObjects, pipelineLayout, pushConstants);
    (*testObjects.graphicsPipelines.back()).bind(*testObjects.cmdBuffer);
    if (!params.useDescriptorHeap)
        vk.cmdBindDescriptorSets(*testObjects.cmdBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, *pipelineLayout, 0u, 1u,
                                 &testObjects.descriptorSets.back().get(), 0u, nullptr);
    vk.cmdDraw(*testObjects.cmdBuffer, 3, 1u, 0u, 0u);

    if (isStencilFormat(params.depthStencilFormat) && !params.useShaderStencilExport &&
        params.useDepthStencilInputAttachments)
    {
        const ShaderWrapper fragmentModuleStencil(
            ShaderWrapper(vk, device, context.getBinaryCollection().get("unresolve_stencil_no_export"), 0u));

        // Set each bit with a draw call; the draw call can only discard or not, so its stencil output is binary.
        for (uint32_t bit = 0; bit < 8; ++bit)
        {
            testObjects.graphicsPipelines.push_back(pipeline::makeGraphicsPipeline(
                vki, vk, physicalDevice, device, context.getDeviceExtensions(), params.pipelineConstructionType,
                pipelineLayout, VK_NULL_HANDLE, pipelineRenderingCreateInfo, renderingInputCreateInfo, vertexModule,
                fragmentModuleStencil, Blend::No, DepthTest::No, StencilTest::Replace, 1u << bit, 0, 0,
                params.perPass[0].intColorLocation, wd.renderArea, wd.renderArea, params.perPass[0].numSamples,
                params.useGarbageAttachment, false, descriptorHeapMappings));

            pushConstants[0] = bit;
            pushFragmentConstants(vk, params, testObjects, pipelineLayout, pushConstants);
            (*testObjects.graphicsPipelines.back()).bind(*testObjects.cmdBuffer);
            vk.cmdDraw(*testObjects.cmdBuffer, 3, 1u, 0u, 0u);
        }
    }
}

void drawBlendIntoUnresolvedValues(Context &context, const TestParams &params, WorkingData &wd,
                                   TestObjects &testObjects, const ShaderWrapper &vertexModule,
                                   VkDescriptorSetLayout descriptorSetLayout,
                                   const PipelineLayoutWrapper &pipelineLayout,
                                   VkPipelineRenderingCreateInfo *pipelineRenderingCreateInfo,
                                   VkRenderingInputAttachmentIndexInfo *renderingInputCreateInfo)
{
    const InstanceInterface &vki          = context.getInstanceInterface();
    const DeviceInterface &vk             = context.getDeviceInterface();
    const VkPhysicalDevice physicalDevice = context.getPhysicalDevice();
    const VkDevice device                 = context.getDevice();

    // Issue a draw call that mixes the unresolved values with a per-sample value.  The verification
    // pass can then simultaneously ensure that unresolve was done correctly to every sample and
    // that rendering was indeed done multisampled.
    const ShaderWrapper fragmentModule(ShaderWrapper(vk, device, context.getBinaryCollection().get("frag"), 0u));

    const VkShaderDescriptorSetAndBindingMappingInfoEXT *descriptorHeapMappings =
        params.useDescriptorHeap ? &testObjects.descriptorHeap.drawMappingInfo : nullptr;

    testObjects.graphicsPipelines.push_back(pipeline::makeGraphicsPipeline(
        vki, vk, physicalDevice, device, context.getDeviceExtensions(), params.pipelineConstructionType, pipelineLayout,
        VK_NULL_HANDLE, pipelineRenderingCreateInfo, renderingInputCreateInfo, vertexModule, fragmentModule, Blend::No,
        DepthTest::AlwaysAndWrite, StencilTest::IncrementAndClamp, kAllStencilBits, 0, 0,
        params.perPass[0].intColorLocation, wd.renderArea, wd.renderArea, params.perPass[0].numSamples,
        params.useGarbageAttachment, false, descriptorHeapMappings));

    if (!params.useDescriptorHeap)
    {
        const VkDescriptorImageInfo color1Info =
            makeDescriptorImageInfo(VK_NULL_HANDLE, *wd.floatColor1.view, wd.colorLayout);
        const VkDescriptorImageInfo color2Info =
            makeDescriptorImageInfo(VK_NULL_HANDLE, *wd.floatColor2.view, wd.colorLayout);
        const VkDescriptorImageInfo color3Info =
            makeDescriptorImageInfo(VK_NULL_HANDLE, *wd.intColor.view, wd.colorLayout);
        const VkDescriptorImageInfo depthInfo = makeDescriptorImageInfo(
            VK_NULL_HANDLE,
            isDepthFormat(params.depthStencilFormat) ? *wd.depthOnlyImageView : *wd.stencilOnlyImageView,
            wd.depthStencilLayout);
        const VkDescriptorImageInfo stencilInfo = makeDescriptorImageInfo(
            VK_NULL_HANDLE,
            isStencilFormat(params.depthStencilFormat) ? *wd.stencilOnlyImageView : *wd.depthOnlyImageView,
            wd.depthStencilLayout);

        testObjects.descriptorSets.emplace_back(
            makeDescriptorSet(vk, device, *testObjects.descriptorPools.back(), descriptorSetLayout));

        DescriptorSetUpdateBuilder builder;

        builder.writeSingle(*testObjects.descriptorSets.back(), DescriptorSetUpdateBuilder::Location::binding(0u),
                            VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT, &color1Info);
        builder.writeSingle(*testObjects.descriptorSets.back(), DescriptorSetUpdateBuilder::Location::binding(1u),
                            VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT, &color2Info);
        builder.writeSingle(*testObjects.descriptorSets.back(), DescriptorSetUpdateBuilder::Location::binding(2u),
                            VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT, &color3Info);
        builder.writeSingle(*testObjects.descriptorSets.back(), DescriptorSetUpdateBuilder::Location::binding(3u),
                            VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT, &depthInfo);
        builder.writeSingle(*testObjects.descriptorSets.back(), DescriptorSetUpdateBuilder::Location::binding(4u),
                            VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT, &stencilInfo);

        builder.update(vk, device);
    }

    (*testObjects.graphicsPipelines.back()).bind(*testObjects.cmdBuffer);
    if (!params.useDescriptorHeap)
        vk.cmdBindDescriptorSets(*testObjects.cmdBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, *pipelineLayout, 0u, 1u,
                                 &testObjects.descriptorSets.back().get(), 0u, nullptr);
    vk.cmdDraw(*testObjects.cmdBuffer, 3, 1u, 0u, 0u);
}

void dispatchVerifyResolveAsInput(Context &context, const TestParams &params, WorkingData &wd, TestObjects &testObjects)
{
    const DeviceInterface &vk = context.getDeviceInterface();
    const VkDevice device     = context.getDevice();

    postDrawBarrier(context, testObjects);

    const VkPushConstantRange &verifyPushConstantRange = {
        VK_SHADER_STAGE_COMPUTE_BIT,          // VkShaderStageFlags    stageFlags;
        0,                                    // uint32_t              offset;
        static_cast<uint32_t>(sizeof(UVec4)), // uint32_t              size;
    };

    Move<VkPipelineLayout> verifyPipelineLayout;
    setupVerifyDescriptorSetAndPipeline(context, params, wd, testObjects, &verifyPushConstantRange,
                                        verifyPipelineLayout);

    vk.cmdPushConstants(*testObjects.cmdBuffer, *verifyPipelineLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(UVec4),
                        &wd.renderArea);
    vk.cmdDispatch(*testObjects.cmdBuffer, (wd.renderArea.z() + 7) / 8, (wd.renderArea.w() + 7) / 8, 1);

    postVerifyBarrier(context, testObjects, wd.verificationBuffer);

    invalidateAlloc(vk, device, *wd.verificationBufferAlloc);
}

VkImageViewCreateInfo makeInputAttachmentViewCreateInfo(const VkImage image, const VkFormat format,
                                                        const VkImageAspectFlags aspect)
{
    VkImageViewCreateInfo createInfo = initVulkanStructure();
    createInfo.image                 = image;
    createInfo.viewType              = VK_IMAGE_VIEW_TYPE_2D;
    createInfo.format                = format;
    createInfo.components            = makeComponentMappingRGBA();
    createInfo.subresourceRange      = makeImageSubresourceRange(aspect, 0u, 1u, 0u, 1u);
    return createInfo;
}

VkDeviceSize alignUp(VkDeviceSize value, VkDeviceSize alignment)
{
    DE_ASSERT(deIsPowerOfTwo64(alignment));
    return (value + alignment - 1) & ~(alignment - 1);
}

void createDescriptorHeap(Context &context, const TestParams &params, WorkingData &wd, TestObjects &testObjects)
{
    const DeviceInterface &vk = context.getDeviceInterface();
    const VkDevice device     = context.getDevice();
    const auto &heapProps     = context.getDescriptorHeapPropertiesEXT();
    HeapObjects &heap         = testObjects.descriptorHeap;

    const bool hasDepth                    = isDepthFormat(params.depthStencilFormat);
    const bool hasStencil                  = isStencilFormat(params.depthStencilFormat);
    const VkImageAspectFlags depthAspect   = hasDepth ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_STENCIL_BIT;
    const VkImageAspectFlags stencilAspect = hasStencil ? VK_IMAGE_ASPECT_STENCIL_BIT : VK_IMAGE_ASPECT_DEPTH_BIT;

    const std::vector<std::vector<VkImageViewCreateInfo>> viewCreateInfos = {
        {
            makeInputAttachmentViewCreateInfo(*wd.floatResolve1.image, params.floatColor1Format,
                                              VK_IMAGE_ASPECT_COLOR_BIT),
            makeInputAttachmentViewCreateInfo(*wd.floatResolve2.image, params.floatColor2Format,
                                              VK_IMAGE_ASPECT_COLOR_BIT),
            makeInputAttachmentViewCreateInfo(*wd.intResolve.image, params.intColorFormat, VK_IMAGE_ASPECT_COLOR_BIT),
            makeInputAttachmentViewCreateInfo(*wd.depthStencilResolve.image, params.depthStencilFormat, depthAspect),
            makeInputAttachmentViewCreateInfo(*wd.depthStencilResolve.image, params.depthStencilFormat, stencilAspect),
        },
        {
            makeInputAttachmentViewCreateInfo(*wd.floatColor1.image, params.floatColor1Format,
                                              VK_IMAGE_ASPECT_COLOR_BIT),
            makeInputAttachmentViewCreateInfo(*wd.floatColor2.image, params.floatColor2Format,
                                              VK_IMAGE_ASPECT_COLOR_BIT),
            makeInputAttachmentViewCreateInfo(*wd.intColor.image, params.intColorFormat, VK_IMAGE_ASPECT_COLOR_BIT),
            makeInputAttachmentViewCreateInfo(*wd.depthStencil.image, params.depthStencilFormat, depthAspect),
            makeInputAttachmentViewCreateInfo(*wd.depthStencil.image, params.depthStencilFormat, stencilAspect),
        },
    };

    const std::vector<VkImageLayout> colorLayouts        = {wd.resolveColorLayout, wd.colorLayout};
    const std::vector<VkImageLayout> depthStencilLayouts = {wd.resolveDepthStencilLayout, wd.depthStencilLayout};

    const uint32_t groupCount      = static_cast<uint32_t>(viewCreateInfos.size());
    const uint32_t bindingCount    = static_cast<uint32_t>(viewCreateInfos[0].size());
    const uint32_t descriptorCount = groupCount * bindingCount;

    const VkDeviceSize descriptorStride = alignUp(heapProps.imageDescriptorSize, heapProps.imageDescriptorAlignment);
    const VkDeviceSize userSize         = alignUp(descriptorCount * descriptorStride, heapProps.resourceHeapAlignment);
    const VkDeviceSize heapSize         = userSize + heapProps.minResourceHeapReservedRange;

    const VkBufferUsageFlags2KHR heapUsage =
        VK_BUFFER_USAGE_2_DESCRIPTOR_HEAP_BIT_EXT | VK_BUFFER_USAGE_2_SHADER_DEVICE_ADDRESS_BIT_KHR;

    VkBufferUsageFlags2CreateInfoKHR heapUsageFlags2 = initVulkanStructure();
    heapUsageFlags2.usage                            = heapUsage;

    VkBufferCreateInfo heapBufferInfo = initVulkanStructure(&heapUsageFlags2);
    heapBufferInfo.size               = heapSize;

    heap.buffer = createBuffer(vk, device, &heapBufferInfo);
    heap.alloc =
        context.getDefaultAllocator().allocate(getBufferMemoryRequirements(vk, device, *heap.buffer),
                                               MemoryRequirement::HostVisible | MemoryRequirement::DeviceAddress);
    VK_CHECK(vk.bindBufferMemory(device, *heap.buffer, heap.alloc->getMemory(), heap.alloc->getOffset()));

    VkBufferDeviceAddressInfo heapAddressInfo = initVulkanStructure();
    heapAddressInfo.buffer                    = *heap.buffer;

    heap.bindInfo                     = initVulkanStructure();
    heap.bindInfo.heapRange.address   = vk.getBufferDeviceAddress(device, &heapAddressInfo);
    heap.bindInfo.heapRange.size      = heapSize;
    heap.bindInfo.reservedRangeOffset = userSize;
    heap.bindInfo.reservedRangeSize   = heapProps.minResourceHeapReservedRange;

    uint8_t *heapHostPtr = static_cast<uint8_t *>(heap.alloc->getHostPtr());

    for (uint32_t group = 0; group < groupCount; ++group)
    {
        for (uint32_t binding = 0; binding < bindingCount; ++binding)
        {
            const uint32_t descriptorNdx = group * bindingCount + binding;
            const bool isDepthStencil    = binding >= 3;

            VkImageDescriptorInfoEXT imageInfo = initVulkanStructure();
            imageInfo.pView                    = &viewCreateInfos[group][binding];
            imageInfo.layout                   = isDepthStencil ? depthStencilLayouts[group] : colorLayouts[group];

            VkResourceDescriptorInfoEXT descriptorInfo = initVulkanStructure();
            descriptorInfo.type                        = VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT;
            descriptorInfo.data.pImage                 = &imageInfo;

            VkHostAddressRangeEXT descriptorRange{};
            descriptorRange.address = heapHostPtr + descriptorNdx * descriptorStride;
            descriptorRange.size    = static_cast<size_t>(descriptorStride);

            VK_CHECK(vk.writeResourceDescriptorsEXT(device, 1u, &descriptorInfo, &descriptorRange));
        }
    }

    flushAlloc(vk, device, *heap.alloc);

    for (uint32_t group = 0; group < groupCount; ++group)
    {
        std::vector<VkDescriptorSetAndBindingMappingEXT> &mappings =
            group == 0 ? heap.unresolveMappings : heap.drawMappings;
        mappings.resize(bindingCount);

        for (uint32_t binding = 0; binding < bindingCount; ++binding)
        {
            VkDescriptorSetAndBindingMappingEXT &mapping = mappings[binding];

            mapping               = initVulkanStructure();
            mapping.descriptorSet = 0;
            mapping.firstBinding  = binding;
            mapping.bindingCount  = 1;
            mapping.resourceMask  = VK_SPIRV_RESOURCE_TYPE_ALL_EXT;
            mapping.source        = VK_DESCRIPTOR_MAPPING_SOURCE_HEAP_WITH_CONSTANT_OFFSET_EXT;
            mapping.sourceData.constantOffset.heapOffset =
                static_cast<uint32_t>((group * bindingCount + binding) * descriptorStride);
        }
    }

    heap.unresolveMappingInfo              = initVulkanStructure();
    heap.unresolveMappingInfo.mappingCount = static_cast<uint32_t>(heap.unresolveMappings.size());
    heap.unresolveMappingInfo.pMappings    = heap.unresolveMappings.data();

    heap.drawMappingInfo              = initVulkanStructure();
    heap.drawMappingInfo.mappingCount = static_cast<uint32_t>(heap.drawMappings.size());
    heap.drawMappingInfo.pMappings    = heap.drawMappings.data();
}

void unresolveDrawAndResolve(Context &context, const TestParams &params, WorkingData &wd, TestObjects &testObjects)
{
    const DeviceInterface &vk = context.getDeviceInterface();
    const VkDevice device     = context.getDevice();

    clearImagesBeforeDraw(context, params, wd, testObjects);

    // Avoid write-after-write hazards in layout transitions by pre-transitioning attachments.
    preRenderingImageLayoutTransition(context, params, wd, testObjects);
    initResolveImageLayouts(context, params, wd, testObjects);

    const ShaderWrapper vertexModule(ShaderWrapper(vk, device, context.getBinaryCollection().get("vert"), 0u));

    // The first draw call unresolves color and depth values.  If VK_EXT_shader_stencil_export is
    // supported, it will also unresolve stencil.
    Move<VkDescriptorSetLayout> descriptorSetLayout;
    PipelineLayoutWrapper pipelineLayout;

    if (params.useDescriptorHeap)
    {
        createDescriptorHeap(context, params, wd, testObjects);
    }
    else
    {
        descriptorSetLayout = DescriptorSetLayoutBuilder()
                                  .addSingleBinding(VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT, VK_SHADER_STAGE_FRAGMENT_BIT)
                                  .addSingleBinding(VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT, VK_SHADER_STAGE_FRAGMENT_BIT)
                                  .addSingleBinding(VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT, VK_SHADER_STAGE_FRAGMENT_BIT)
                                  .addSingleBinding(VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT, VK_SHADER_STAGE_FRAGMENT_BIT)
                                  .addSingleBinding(VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT, VK_SHADER_STAGE_FRAGMENT_BIT)
                                  .build(vk, device);

        testObjects.descriptorPools.emplace_back(
            DescriptorPoolBuilder()
                .addType(VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT, 2u)
                .addType(VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT, 2u)
                .addType(VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT, 2u)
                .addType(VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT, 2u)
                .addType(VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT, 2u)
                .build(vk, device, VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT, 2u));

        const VkPushConstantRange &pushConstantRange = {
            VK_SHADER_STAGE_FRAGMENT_BIT,         // VkShaderStageFlags    stageFlags;
            0,                                    // uint32_t              offset;
            static_cast<uint32_t>(sizeof(UVec4)), // uint32_t              size;
        };

        pipelineLayout = PipelineLayoutWrapper(params.pipelineConstructionType, vk, device, 1, &*descriptorSetLayout, 1,
                                               &pushConstantRange);
    }

    std::vector<VkImage> images;
    std::vector<VkImageView> attachments;
    int32_t attachmentNdxes[8] = {-1, -1, -1, -1, -1, -1, -1, -1};
    uint32_t attachmentUseMask = 0;

    VkPipelineRenderingCreateInfo pipelineRenderingCreateInfo;
    std::vector<VkFormat> colorAttachmentFormats = {VK_FORMAT_UNDEFINED, VK_FORMAT_UNDEFINED, VK_FORMAT_UNDEFINED,
                                                    VK_FORMAT_UNDEFINED};
    std::vector<VkRenderingAttachmentInfo> colorAttachmentInfos(4u);
    VkRenderingAttachmentInfo depthAttachmentInfo;
    VkRenderingAttachmentInfo stencilAttachmentInfo;

    initializeAttachments(params, wd, images, attachments, 0, attachmentNdxes);
    initializeRenderingAttachmentInfos(params, wd, colorAttachmentInfos, depthAttachmentInfo, colorAttachmentFormats,
                                       attachmentNdxes, attachmentUseMask, 0, ResolveUse::AsInput);

    // The stencil attachment info is the same as depth's, except if !useShaderStencilExport,
    // stencil must be cleared to 0.
    stencilAttachmentInfo = depthAttachmentInfo;
    if (!params.useShaderStencilExport)
    {
        stencilAttachmentInfo.loadOp                          = VK_ATTACHMENT_LOAD_OP_CLEAR;
        stencilAttachmentInfo.clearValue.depthStencil.stencil = 0;
    }

    pipelineRenderingCreateInfo = {
        VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO,     // VkStructureType    sType
        nullptr,                                              // const void*        pNext
        0u,                                                   // uint32_t            viewMask
        static_cast<uint32_t>(colorAttachmentFormats.size()), // uint32_t            colorAttachmentCount
        colorAttachmentFormats.data(),                        // const VkFormat*    pColorAttachmentFormats
        VK_FORMAT_UNDEFINED,                                  // VkFormat            depthAttachmentFormat
        VK_FORMAT_UNDEFINED                                   // VkFormat            stencilAttachmentFormat
    };

    if (isDepthFormat(params.depthStencilFormat))
        pipelineRenderingCreateInfo.depthAttachmentFormat = params.depthStencilFormat;
    if (isStencilFormat(params.depthStencilFormat))
        pipelineRenderingCreateInfo.stencilAttachmentFormat = params.depthStencilFormat;

    if (params.useDescriptorHeap)
        vk.cmdBindResourceHeapEXT(*testObjects.cmdBuffer, &testObjects.descriptorHeap.bindInfo);

    startRendering(context, params, wd, testObjects, static_cast<uint32_t>(colorAttachmentFormats.size()),
                   colorAttachmentInfos, depthAttachmentInfo, stencilAttachmentInfo, 0);

    // Add the input attachment mapping to pipeline create info, and set the same mapping in the
    // render pass.
    constexpr uint32_t kUnresolveColorInputIndices[4]                     = {VK_ATTACHMENT_UNUSED, VK_ATTACHMENT_UNUSED,
                                                                             VK_ATTACHMENT_UNUSED, VK_ATTACHMENT_UNUSED};
    constexpr uint32_t kUnresolveDepthStencilInputIndex                   = VK_ATTACHMENT_UNUSED;
    VkRenderingInputAttachmentIndexInfo unresolveRenderingInputCreateInfo = {
        VK_STRUCTURE_TYPE_RENDERING_INPUT_ATTACHMENT_INDEX_INFO,
        nullptr,
        4,
        kUnresolveColorInputIndices,
        &kUnresolveDepthStencilInputIndex, // pDepthInputAttachmentIndex
        &kUnresolveDepthStencilInputIndex, // pStencilInputAttachmentIndex
    };

    vk.cmdSetRenderingInputAttachmentIndices(*testObjects.cmdBuffer, &unresolveRenderingInputCreateInfo);

    drawUnresolve(context, params, wd, testObjects, vertexModule, *descriptorSetLayout, pipelineLayout,
                  &pipelineRenderingCreateInfo, &unresolveRenderingInputCreateInfo);

    // End render pass.  Because the previous draw used the resolve attachments as read-only inputs,
    // it couldn't use them as actual resolve attachments.  A new render pass must start to draw and
    // resolve.
    vk.cmdEndRendering(*testObjects.cmdBuffer);

    // Issue a barrier.  Two bits of synchronization is needed:
    //
    // - The MSAA attachments were written to, but are now going to be used as input attachments.
    // - The resolve attachments were read from, but are now going to be written to.  Note that
    //   depth/stencil resolve happen in the COLOR_ATTACHMENT_OUTPUT stage.
    //
    // For the first barrier, we need an attachment output / write -> fragment shader / input
    // barrier.  The second barrier needs a fragment shader / input -> color output / write barrier.
    const VkMemoryBarrier attachmentsBarrier = {
        VK_STRUCTURE_TYPE_MEMORY_BARRIER, // VkStructureType    sType;
        nullptr,                          // const void*        pNext;
        VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
            VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT, // VkAccessFlags      srcAccessMask;
        VK_ACCESS_INPUT_ATTACHMENT_READ_BIT,              // VkAccessFlags      dstAccessMask;
    };

    vk.cmdPipelineBarrier(*testObjects.cmdBuffer,
                          VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT |
                              VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
                          VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_DEPENDENCY_BY_REGION_BIT, 1u, &attachmentsBarrier,
                          0u, nullptr, 0u, nullptr);

    const VkMemoryBarrier resolveBarrier = {
        VK_STRUCTURE_TYPE_MEMORY_BARRIER,     // VkStructureType    sType;
        nullptr,                              // const void*        pNext;
        VK_ACCESS_INPUT_ATTACHMENT_READ_BIT,  // VkAccessFlags      srcAccessMask;
        VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, // VkAccessFlags      dstAccessMask;
    };

    vk.cmdPipelineBarrier(*testObjects.cmdBuffer, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                          VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_DEPENDENCY_BY_REGION_BIT, 1u,
                          &resolveBarrier, 0u, nullptr, 0u, nullptr);

    // Start a new render pass
    images.clear();
    attachments.clear();
    std::fill(colorAttachmentFormats.begin(), colorAttachmentFormats.end(), VK_FORMAT_UNDEFINED);
    initializeAttachments(params, wd, images, attachments, 0, attachmentNdxes);
    initializeRenderingAttachmentInfos(params, wd, colorAttachmentInfos, depthAttachmentInfo, colorAttachmentFormats,
                                       attachmentNdxes, attachmentUseMask, 0, ResolveUse::Auto);

    // The MSAA data does not need to be retained at the end, since it's resolved.
    for (auto &info : colorAttachmentInfos)
    {
        info.storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    }
    depthAttachmentInfo.storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    stencilAttachmentInfo       = depthAttachmentInfo;
    startRendering(context, params, wd, testObjects, static_cast<uint32_t>(colorAttachmentFormats.size()),
                   colorAttachmentInfos, depthAttachmentInfo, stencilAttachmentInfo, 0);

    // Add the input attachment mapping to pipeline create info, and set the same mapping in the
    // render pass.
    constexpr uint32_t kColorInputIndices[4]                     = {0, 1, 2, VK_ATTACHMENT_UNUSED};
    constexpr uint32_t kDepthStencilInputIndex                   = 3;
    VkRenderingInputAttachmentIndexInfo renderingInputCreateInfo = {
        VK_STRUCTURE_TYPE_RENDERING_INPUT_ATTACHMENT_INDEX_INFO,
        nullptr,
        4,
        kColorInputIndices,
        &kDepthStencilInputIndex, // pDepthInputAttachmentIndex
        &kDepthStencilInputIndex, // pStencilInputAttachmentIndex
    };

    vk.cmdSetRenderingInputAttachmentIndices(*testObjects.cmdBuffer, &renderingInputCreateInfo);

    drawBlendIntoUnresolvedValues(context, params, wd, testObjects, vertexModule, *descriptorSetLayout, pipelineLayout,
                                  &pipelineRenderingCreateInfo, &renderingInputCreateInfo);

    vk.cmdEndRendering(*testObjects.cmdBuffer);

    postRenderingImageLayoutTransition(context, params, wd, testObjects);
    postRenderingResolveImageLayoutTransition(context, params, wd, testObjects);

    // Verify results
    dispatchVerifyResolveAsInput(context, params, wd, testObjects);
}

//! Verify resolve attachment can be used as input attachment correctly.
tcu::TestStatus testResolveAsInput(Context &context, const TestParams params)
{
    WorkingData wd;
    TestObjects testObjects(context);
    testStart(context, params, wd, testObjects);

    // In this test, the resolve attachment is used as input.  The GENERAL layout is used for them.
    // The color and depth/stencil attachments are also used as input.  The RENDERING_LOCAL_READ
    // layout is used for them.
    wd.colorLayout = wd.depthStencilLayout = VK_IMAGE_LAYOUT_RENDERING_LOCAL_READ;
    wd.resolveColorLayout = wd.resolveDepthStencilLayout = VK_IMAGE_LAYOUT_GENERAL;

    unresolveDrawAndResolve(context, params, wd, testObjects);

    testEnd(context, params, wd, testObjects);

    return verify(context, params, wd);
}

class SuspendResumeTestInstance : public vkt::TestInstance
{
public:
    SuspendResumeTestInstance(Context &context, const PipelineConstructionType pipelineConstructionType)
        : vkt::TestInstance(context)
        , m_pipelineConstructionType(pipelineConstructionType)
    {
    }

    tcu::TestStatus iterate() override;

private:
    struct PushConstants
    {
        Vec4 color;
        uint32_t sampleMask;
    };

    const PipelineConstructionType m_pipelineConstructionType;
};

tcu::TestStatus SuspendResumeTestInstance::iterate()
{
    const InstanceInterface &vki          = m_context.getInstanceInterface();
    const DeviceInterface &vk             = m_context.getDeviceInterface();
    const VkPhysicalDevice physicalDevice = m_context.getPhysicalDevice();
    const VkDevice device                 = m_context.getDevice();
    const VkQueue queue                   = m_context.getUniversalQueue();
    const uint32_t queueFamilyIndex       = m_context.getUniversalQueueFamilyIndex();
    Allocator &allocator                  = m_context.getDefaultAllocator();
    tcu::TestLog &log                     = m_context.getTestContext().getLog();

    const VkFormat format = VK_FORMAT_R8G8B8A8_UNORM;
    const tcu::IVec3 extent(32, 32, 1);
    const VkExtent3D extentVk              = makeExtent3D(extent);
    const tcu::TextureFormat tcuFormat     = mapVkFormat(format);
    const VkImageSubresourceRange colorSRR = makeImageSubresourceRange(VK_IMAGE_ASPECT_COLOR_BIT, 0u, 1u, 0u, 1u);

    VkImageCreateInfo imageCreateInfo = initVulkanStructure();
    imageCreateInfo.flags             = VK_IMAGE_CREATE_MULTISAMPLED_RENDER_TO_SINGLE_SAMPLED_BIT_EXT;
    imageCreateInfo.imageType         = VK_IMAGE_TYPE_2D;
    imageCreateInfo.format            = format;
    imageCreateInfo.extent            = extentVk;
    imageCreateInfo.mipLevels         = 1u;
    imageCreateInfo.arrayLayers       = 1u;
    imageCreateInfo.samples           = VK_SAMPLE_COUNT_1_BIT;
    imageCreateInfo.tiling            = VK_IMAGE_TILING_OPTIMAL;
    imageCreateInfo.usage             = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;

    ImageWithMemory image(vk, device, allocator, imageCreateInfo, MemoryRequirement::Any);
    const auto imageView = makeImageView(vk, device, *image, VK_IMAGE_VIEW_TYPE_2D, format, colorSRR);

    const VkDeviceSize outputBufferSize = extentVk.width * extentVk.height * tcu::getPixelSize(tcuFormat);
    BufferWithMemory outputBuffer(vk, device, allocator,
                                  makeBufferCreateInfo(outputBufferSize, VK_BUFFER_USAGE_TRANSFER_DST_BIT),
                                  MemoryRequirement::HostVisible);

    const VkPushConstantRange pushConstantRange = {VK_SHADER_STAGE_FRAGMENT_BIT, 0u, sizeof(PushConstants)};
    const PipelineLayoutWrapper pipelineLayout(m_pipelineConstructionType, vk, device, VK_NULL_HANDLE,
                                               &pushConstantRange);
    const ShaderWrapper vertShader(vk, device, m_context.getBinaryCollection().get("vert"));
    const ShaderWrapper fragShader(vk, device, m_context.getBinaryCollection().get("frag"));

    const VkPipelineVertexInputStateCreateInfo vertexInputState = initVulkanStructure();

    const std::vector<VkViewport> viewports{makeViewport(extent)};
    const std::vector<VkRect2D> scissors{makeRect2D(extent)};

    VkPipelineMultisampleStateCreateInfo multisampleState = initVulkanStructure();
    multisampleState.rasterizationSamples                 = VK_SAMPLE_COUNT_4_BIT;

    VkPipelineRenderingCreateInfo renderingCreateInfo = initVulkanStructure();
    renderingCreateInfo.colorAttachmentCount          = 1u;
    renderingCreateInfo.pColorAttachmentFormats       = &format;

    GraphicsPipelineWrapper graphicsPipeline(vki, vk, physicalDevice, device, m_context.getDeviceExtensions(),
                                             m_pipelineConstructionType);
    graphicsPipeline.setDefaultTopology(VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP)
        .setDefaultRasterizationState()
        .setDefaultDepthStencilState()
        .setDefaultColorBlendState()
        .setupVertexInputState(&vertexInputState)
        .setupPreRasterizationShaderState(viewports, scissors, pipelineLayout, VK_NULL_HANDLE, 0u, vertShader, nullptr,
                                          ShaderWrapper(), ShaderWrapper(), ShaderWrapper(), nullptr, nullptr,
                                          &renderingCreateInfo)
        .setupFragmentShaderState(pipelineLayout, VK_NULL_HANDLE, 0u, fragShader, nullptr, &multisampleState)
        .setupFragmentOutputState(VK_NULL_HANDLE, 0u, nullptr, &multisampleState)
        .setMonolithicPipelineLayout(pipelineLayout)
        .buildPipeline();

    VkMultisampledRenderToSingleSampledInfoEXT multisampledRenderToSingleSampledInfo = initVulkanStructure();
    multisampledRenderToSingleSampledInfo.multisampledRenderToSingleSampledEnable    = VK_TRUE;
    multisampledRenderToSingleSampledInfo.rasterizationSamples                       = VK_SAMPLE_COUNT_4_BIT;

    VkRenderingAttachmentInfo colorAttachment = initVulkanStructure();
    colorAttachment.imageView                 = *imageView;
    colorAttachment.imageLayout               = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    colorAttachment.resolveMode               = VK_RESOLVE_MODE_AVERAGE_BIT;
    colorAttachment.loadOp                    = VK_ATTACHMENT_LOAD_OP_CLEAR;
    colorAttachment.storeOp                   = VK_ATTACHMENT_STORE_OP_STORE;
    colorAttachment.clearValue                = makeClearValueColorF32(0.0f, 0.0f, 0.0f, 0.0f);

    VkRenderingInfo renderingInfo      = initVulkanStructure(&multisampledRenderToSingleSampledInfo);
    renderingInfo.flags                = VK_RENDERING_SUSPENDING_BIT;
    renderingInfo.renderArea           = makeRect2D(extent);
    renderingInfo.layerCount           = 1u;
    renderingInfo.colorAttachmentCount = 1u;
    renderingInfo.pColorAttachments    = &colorAttachment;

    const PushConstants suspendingPushConstants = {Vec4(1.0f, 0.0f, 0.0f, 1.0f), 0x3u};
    const PushConstants resumingPushConstants   = {Vec4(0.0f, 0.0f, 1.0f, 1.0f), 0xCu};

    const VkImageMemoryBarrier imageBarrier =
        makeImageMemoryBarrier(0u, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
                               VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, *image, colorSRR);

    const auto cmdPool             = makeCommandPool(vk, device, queueFamilyIndex);
    const auto suspendingCmdBuffer = allocateCommandBuffer(vk, device, *cmdPool, VK_COMMAND_BUFFER_LEVEL_PRIMARY);
    const auto resumingCmdBuffer   = allocateCommandBuffer(vk, device, *cmdPool, VK_COMMAND_BUFFER_LEVEL_PRIMARY);

    beginCommandBuffer(vk, *suspendingCmdBuffer);
    cmdPipelineImageMemoryBarrier(vk, *suspendingCmdBuffer, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                                  VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, &imageBarrier);
    vk.cmdBeginRendering(*suspendingCmdBuffer, &renderingInfo);
    graphicsPipeline.bind(*suspendingCmdBuffer);
    vk.cmdPushConstants(*suspendingCmdBuffer, *pipelineLayout, VK_SHADER_STAGE_FRAGMENT_BIT, 0u, sizeof(PushConstants),
                        &suspendingPushConstants);
    vk.cmdDraw(*suspendingCmdBuffer, 4u, 1u, 0u, 0u);
    vk.cmdEndRendering(*suspendingCmdBuffer);
    endCommandBuffer(vk, *suspendingCmdBuffer);

    renderingInfo.flags = VK_RENDERING_RESUMING_BIT;

    beginCommandBuffer(vk, *resumingCmdBuffer);
    vk.cmdBeginRendering(*resumingCmdBuffer, &renderingInfo);
    graphicsPipeline.bind(*resumingCmdBuffer);
    vk.cmdPushConstants(*resumingCmdBuffer, *pipelineLayout, VK_SHADER_STAGE_FRAGMENT_BIT, 0u, sizeof(PushConstants),
                        &resumingPushConstants);
    vk.cmdDraw(*resumingCmdBuffer, 4u, 1u, 4u, 0u);
    vk.cmdEndRendering(*resumingCmdBuffer);
    copyImageToBuffer(vk, *resumingCmdBuffer, *image, *outputBuffer, extent.swizzle(0, 1));
    endCommandBuffer(vk, *resumingCmdBuffer);

    const VkCommandBuffer cmdBuffers[] = {*suspendingCmdBuffer, *resumingCmdBuffer};

    VkSubmitInfo submitInfo       = initVulkanStructure();
    submitInfo.commandBufferCount = 2u;
    submitInfo.pCommandBuffers    = cmdBuffers;

    const auto fence = createFence(vk, device);
    VK_CHECK(vk.queueSubmit(queue, 1u, &submitInfo, *fence));
    waitForFence(vk, device, *fence);

    invalidateAlloc(vk, device, outputBuffer.getAllocation());
    const tcu::ConstPixelBufferAccess result(tcuFormat, extent, outputBuffer.getAllocation().getHostPtr());

    tcu::TextureLevel referenceLevel(tcuFormat, extent.x(), extent.y(), extent.z());
    const tcu::PixelBufferAccess reference = referenceLevel.getAccess();
    tcu::clear(tcu::getSubregion(reference, 0, 0, extent.x(), extent.y() / 2), Vec4(0.5f, 0.0f, 0.5f, 1.0f));
    tcu::clear(tcu::getSubregion(reference, 0, extent.y() / 2, extent.x(), extent.y() / 2),
               Vec4(0.5f, 0.0f, 0.0f, 0.5f));

    const Vec4 threshold(0.02f);
    if (!tcu::floatThresholdCompare(log, "Result", "", reference, result, threshold, tcu::COMPARE_LOG_ON_ERROR))
        return tcu::TestStatus::fail("Fail");

    return tcu::TestStatus::pass("Pass");
}

class SuspendResumeTestCase : public vkt::TestCase
{
public:
    SuspendResumeTestCase(tcu::TestContext &testCtx, const std::string &name,
                          const PipelineConstructionType pipelineConstructionType)
        : vkt::TestCase(testCtx, name)
        , m_pipelineConstructionType(pipelineConstructionType)
    {
    }

    void checkSupport(Context &context) const override;
    void initPrograms(SourceCollections &programCollection) const override;
    TestInstance *createInstance(Context &context) const override
    {
        return new SuspendResumeTestInstance(context, m_pipelineConstructionType);
    }

private:
    const PipelineConstructionType m_pipelineConstructionType;
};

void SuspendResumeTestCase::checkSupport(Context &context) const
{
    checkPipelineConstructionRequirements(context.getInstanceInterface(), context.getPhysicalDevice(),
                                          m_pipelineConstructionType);
    context.requireDeviceFunctionality("VK_KHR_dynamic_rendering");
    context.requireDeviceFunctionality("VK_EXT_multisampled_render_to_single_sampled");
    context.requireDeviceCoreFeature(DEVICE_CORE_FEATURE_SAMPLE_RATE_SHADING);

    if (!context.getMultisampledRenderToSingleSampledFeaturesEXT().multisampledRenderToSingleSampled)
        TCU_THROW(NotSupportedError, "multisampledRenderToSingleSampled not supported");

    VkImageFormatProperties imageProperties;
    checkImageRequirements(context, VK_FORMAT_R8G8B8A8_UNORM, VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT,
                           VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT, VK_SAMPLE_COUNT_1_BIT,
                           1u, imageProperties);
    if ((imageProperties.sampleCounts & VK_SAMPLE_COUNT_4_BIT) == 0u)
        TCU_THROW(NotSupportedError, "Format does not support required sample count");
}

void SuspendResumeTestCase::initPrograms(SourceCollections &programCollection) const
{
    std::string vertexShader = R"(#version 450
void main() {
    vec2 pos = vec2(float(gl_VertexIndex & 1), float((gl_VertexIndex >> 1) & 1));
    if (gl_VertexIndex >= 4)
        pos.y *= 0.5f;
    gl_Position = vec4(pos * 2.0f - 1.0f, 0.0f, 1.0f);
}
)";

    std::string fragmentShader = R"(#version 450
layout(location = 0) out vec4 outColor;
layout(push_constant) uniform PushConstants {
    vec4 color;
    uint sampleMask;
} pc;
void main() {
    if ((pc.sampleMask & (1u << gl_SampleID)) == 0u)
        discard;
    outColor = pc.color;
}
)";

    programCollection.glslSources.add("vert") << glu::VertexSource(vertexShader);
    programCollection.glslSources.add("frag") << glu::FragmentSource(fragmentShader);
}

class DepthDontCareResolveNoneTestInstance : public vkt::TestInstance
{
public:
    DepthDontCareResolveNoneTestInstance(Context &context, const PipelineConstructionType pipelineConstructionType)
        : vkt::TestInstance(context)
        , m_pipelineConstructionType(pipelineConstructionType)
    {
    }

    tcu::TestStatus iterate() override;

private:
    struct PushConstants
    {
        Vec4 color;
        Vec2 scale;
        float depth;
    };

    const PipelineConstructionType m_pipelineConstructionType;
};

tcu::TestStatus DepthDontCareResolveNoneTestInstance::iterate()
{
    const InstanceInterface &vki          = m_context.getInstanceInterface();
    const DeviceInterface &vk             = m_context.getDeviceInterface();
    const VkPhysicalDevice physicalDevice = m_context.getPhysicalDevice();
    const VkDevice device                 = m_context.getDevice();
    const VkQueue queue                   = m_context.getUniversalQueue();
    const uint32_t queueFamilyIndex       = m_context.getUniversalQueueFamilyIndex();
    Allocator &allocator                  = m_context.getDefaultAllocator();
    tcu::TestLog &log                     = m_context.getTestContext().getLog();

    const VkFormat colorFormat = VK_FORMAT_R8G8B8A8_UNORM;
    const VkFormat depthFormat = VK_FORMAT_D16_UNORM;
    const tcu::IVec3 extent(32, 32, 1);
    const VkExtent3D extentVk              = makeExtent3D(extent);
    const tcu::TextureFormat tcuFormat     = mapVkFormat(colorFormat);
    const VkImageSubresourceRange colorSRR = makeImageSubresourceRange(VK_IMAGE_ASPECT_COLOR_BIT, 0u, 1u, 0u, 1u);
    const VkImageSubresourceRange depthSRR = makeImageSubresourceRange(VK_IMAGE_ASPECT_DEPTH_BIT, 0u, 1u, 0u, 1u);

    VkImageCreateInfo colorImageCreateInfo = initVulkanStructure();
    colorImageCreateInfo.flags             = VK_IMAGE_CREATE_MULTISAMPLED_RENDER_TO_SINGLE_SAMPLED_BIT_EXT;
    colorImageCreateInfo.imageType         = VK_IMAGE_TYPE_2D;
    colorImageCreateInfo.format            = colorFormat;
    colorImageCreateInfo.extent            = extentVk;
    colorImageCreateInfo.mipLevels         = 1u;
    colorImageCreateInfo.arrayLayers       = 1u;
    colorImageCreateInfo.samples           = VK_SAMPLE_COUNT_1_BIT;
    colorImageCreateInfo.tiling            = VK_IMAGE_TILING_OPTIMAL;
    colorImageCreateInfo.usage             = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;

    VkImageCreateInfo depthImageCreateInfo = colorImageCreateInfo;
    depthImageCreateInfo.format            = depthFormat;
    depthImageCreateInfo.usage             = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;

    ImageWithMemory colorImage(vk, device, allocator, colorImageCreateInfo, MemoryRequirement::Any);
    ImageWithMemory depthImage(vk, device, allocator, depthImageCreateInfo, MemoryRequirement::Any);
    const auto colorImageView = makeImageView(vk, device, *colorImage, VK_IMAGE_VIEW_TYPE_2D, colorFormat, colorSRR);
    const auto depthImageView = makeImageView(vk, device, *depthImage, VK_IMAGE_VIEW_TYPE_2D, depthFormat, depthSRR);

    const VkDeviceSize outputBufferSize = extentVk.width * extentVk.height * tcu::getPixelSize(tcuFormat);
    BufferWithMemory outputBuffer(vk, device, allocator,
                                  makeBufferCreateInfo(outputBufferSize, VK_BUFFER_USAGE_TRANSFER_DST_BIT),
                                  MemoryRequirement::HostVisible);

    const VkShaderStageFlags pushConstantStages = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
    const VkPushConstantRange pushConstantRange = {pushConstantStages, 0u, sizeof(PushConstants)};
    const PipelineLayoutWrapper pipelineLayout(m_pipelineConstructionType, vk, device, VK_NULL_HANDLE,
                                               &pushConstantRange);
    const ShaderWrapper vertShader(vk, device, m_context.getBinaryCollection().get("vert"));
    const ShaderWrapper fragShader(vk, device, m_context.getBinaryCollection().get("frag"));

    const VkPipelineVertexInputStateCreateInfo vertexInputState = initVulkanStructure();

    const std::vector<VkViewport> viewports{makeViewport(extent)};
    const std::vector<VkRect2D> scissors{makeRect2D(extent)};

    VkPipelineDepthStencilStateCreateInfo depthStencilState = initVulkanStructure();
    depthStencilState.depthTestEnable                       = VK_TRUE;
    depthStencilState.depthWriteEnable                      = VK_TRUE;
    depthStencilState.depthCompareOp                        = VK_COMPARE_OP_GREATER;

    VkPipelineMultisampleStateCreateInfo multisampleState = initVulkanStructure();
    multisampleState.rasterizationSamples                 = VK_SAMPLE_COUNT_4_BIT;

    VkPipelineRenderingCreateInfo renderingCreateInfo = initVulkanStructure();
    renderingCreateInfo.colorAttachmentCount          = 1u;
    renderingCreateInfo.pColorAttachmentFormats       = &colorFormat;
    renderingCreateInfo.depthAttachmentFormat         = depthFormat;

    GraphicsPipelineWrapper graphicsPipeline(vki, vk, physicalDevice, device, m_context.getDeviceExtensions(),
                                             m_pipelineConstructionType);
    graphicsPipeline.setDefaultTopology(VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP)
        .setDefaultRasterizationState()
        .setDefaultColorBlendState()
        .setupVertexInputState(&vertexInputState)
        .setupPreRasterizationShaderState(viewports, scissors, pipelineLayout, VK_NULL_HANDLE, 0u, vertShader, nullptr,
                                          ShaderWrapper(), ShaderWrapper(), ShaderWrapper(), nullptr, nullptr,
                                          &renderingCreateInfo)
        .setupFragmentShaderState(pipelineLayout, VK_NULL_HANDLE, 0u, fragShader, &depthStencilState, &multisampleState)
        .setupFragmentOutputState(VK_NULL_HANDLE, 0u, nullptr, &multisampleState)
        .setMonolithicPipelineLayout(pipelineLayout)
        .buildPipeline();

    VkMultisampledRenderToSingleSampledInfoEXT multisampledRenderToSingleSampledInfo = initVulkanStructure();
    multisampledRenderToSingleSampledInfo.multisampledRenderToSingleSampledEnable    = VK_TRUE;
    multisampledRenderToSingleSampledInfo.rasterizationSamples                       = VK_SAMPLE_COUNT_4_BIT;

    VkRenderingAttachmentInfo colorAttachment = initVulkanStructure();
    colorAttachment.imageView                 = *colorImageView;
    colorAttachment.imageLayout               = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    colorAttachment.resolveMode               = VK_RESOLVE_MODE_AVERAGE_BIT;
    colorAttachment.loadOp                    = VK_ATTACHMENT_LOAD_OP_CLEAR;
    colorAttachment.storeOp                   = VK_ATTACHMENT_STORE_OP_STORE;
    colorAttachment.clearValue                = makeClearValueColorF32(0.0f, 0.0f, 0.0f, 0.0f);

    VkRenderingAttachmentInfo depthAttachment = initVulkanStructure();
    depthAttachment.imageView                 = *depthImageView;
    depthAttachment.imageLayout               = VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL;
    depthAttachment.resolveMode               = VK_RESOLVE_MODE_NONE;
    depthAttachment.loadOp                    = VK_ATTACHMENT_LOAD_OP_CLEAR;
    depthAttachment.storeOp                   = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    depthAttachment.clearValue                = makeClearValueDepthStencil(0.5f, 0u);

    VkRenderingInfo renderingInfo      = initVulkanStructure(&multisampledRenderToSingleSampledInfo);
    renderingInfo.renderArea           = makeRect2D(extent);
    renderingInfo.layerCount           = 1u;
    renderingInfo.colorAttachmentCount = 1u;
    renderingInfo.pColorAttachments    = &colorAttachment;
    renderingInfo.pDepthAttachment     = &depthAttachment;

    const PushConstants leftHalf   = {Vec4(1.0f, 0.0f, 0.0f, 1.0f), Vec2(0.5f, 1.0f), 0.75f};
    const PushConstants fullScreen = {Vec4(0.0f, 1.0f, 0.0f, 1.0f), Vec2(1.0f, 1.0f), 0.6f};
    const PushConstants topHalf    = {Vec4(0.0f, 0.0f, 1.0f, 1.0f), Vec2(1.0f, 0.5f), 0.6f};

    const VkPipelineStageFlags attachmentStages = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
                                                  VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT |
                                                  VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;

    const VkImageMemoryBarrier imageBarriers[] = {
        makeImageMemoryBarrier(0u, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
                               VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, *colorImage, colorSRR),
        makeImageMemoryBarrier(
            0u, VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
            VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL, *depthImage, depthSRR),
    };
    const VkMemoryBarrier memoryBarrier = makeMemoryBarrier(
        VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
        VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
            VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT);

    const auto cmdPool   = makeCommandPool(vk, device, queueFamilyIndex);
    const auto cmdBuffer = allocateCommandBuffer(vk, device, *cmdPool, VK_COMMAND_BUFFER_LEVEL_PRIMARY);

    beginCommandBuffer(vk, *cmdBuffer);
    cmdPipelineImageMemoryBarrier(vk, *cmdBuffer, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, attachmentStages, imageBarriers,
                                  2u);
    vk.cmdBeginRendering(*cmdBuffer, &renderingInfo);
    graphicsPipeline.bind(*cmdBuffer);
    vk.cmdPushConstants(*cmdBuffer, *pipelineLayout, pushConstantStages, 0u, sizeof(PushConstants), &leftHalf);
    vk.cmdDraw(*cmdBuffer, 4u, 1u, 0u, 0u);
    vk.cmdPushConstants(*cmdBuffer, *pipelineLayout, pushConstantStages, 0u, sizeof(PushConstants), &fullScreen);
    vk.cmdDraw(*cmdBuffer, 4u, 1u, 0u, 0u);
    vk.cmdEndRendering(*cmdBuffer);
    cmdPipelineMemoryBarrier(vk, *cmdBuffer, attachmentStages, attachmentStages, &memoryBarrier);

    colorAttachment.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;

    vk.cmdBeginRendering(*cmdBuffer, &renderingInfo);
    graphicsPipeline.bind(*cmdBuffer);
    vk.cmdPushConstants(*cmdBuffer, *pipelineLayout, pushConstantStages, 0u, sizeof(PushConstants), &topHalf);
    vk.cmdDraw(*cmdBuffer, 4u, 1u, 0u, 0u);
    vk.cmdEndRendering(*cmdBuffer);
    copyImageToBuffer(vk, *cmdBuffer, *colorImage, *outputBuffer, extent.swizzle(0, 1));
    endCommandBuffer(vk, *cmdBuffer);
    submitCommandsAndWait(vk, device, queue, *cmdBuffer);

    invalidateAlloc(vk, device, outputBuffer.getAllocation());
    const tcu::ConstPixelBufferAccess result(tcuFormat, extent, outputBuffer.getAllocation().getHostPtr());

    tcu::TextureLevel referenceLevel(tcuFormat, extent.x(), extent.y(), extent.z());
    const tcu::PixelBufferAccess reference = referenceLevel.getAccess();
    tcu::clear(tcu::getSubregion(reference, 0, 0, extent.x(), extent.y() / 2), topHalf.color);
    tcu::clear(tcu::getSubregion(reference, 0, extent.y() / 2, extent.x() / 2, extent.y() / 2), leftHalf.color);
    tcu::clear(tcu::getSubregion(reference, extent.x() / 2, extent.y() / 2, extent.x() / 2, extent.y() / 2),
               fullScreen.color);

    const Vec4 threshold(0.0f);
    if (!tcu::floatThresholdCompare(log, "Result", "", reference, result, threshold, tcu::COMPARE_LOG_ON_ERROR))
        return tcu::TestStatus::fail("Fail");

    return tcu::TestStatus::pass("Pass");
}

class DepthDontCareResolveNoneTestCase : public vkt::TestCase
{
public:
    DepthDontCareResolveNoneTestCase(tcu::TestContext &testCtx, const std::string &name,
                                     const PipelineConstructionType pipelineConstructionType)
        : vkt::TestCase(testCtx, name)
        , m_pipelineConstructionType(pipelineConstructionType)
    {
    }

    void checkSupport(Context &context) const override;
    void initPrograms(SourceCollections &programCollection) const override;
    TestInstance *createInstance(Context &context) const override
    {
        return new DepthDontCareResolveNoneTestInstance(context, m_pipelineConstructionType);
    }

private:
    const PipelineConstructionType m_pipelineConstructionType;
};

void DepthDontCareResolveNoneTestCase::checkSupport(Context &context) const
{
    checkPipelineConstructionRequirements(context.getInstanceInterface(), context.getPhysicalDevice(),
                                          m_pipelineConstructionType);
    context.requireDeviceFunctionality("VK_KHR_dynamic_rendering");
    context.requireDeviceFunctionality("VK_KHR_separate_depth_stencil_layouts");
    context.requireDeviceFunctionality("VK_EXT_multisampled_render_to_single_sampled");

    if (!context.getMultisampledRenderToSingleSampledFeaturesEXT().multisampledRenderToSingleSampled)
        TCU_THROW(NotSupportedError, "multisampledRenderToSingleSampled not supported");

    VkImageFormatProperties imageProperties;
    checkImageRequirements(context, VK_FORMAT_R8G8B8A8_UNORM, VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT,
                           VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT, VK_SAMPLE_COUNT_1_BIT,
                           1u, imageProperties);
    if ((imageProperties.sampleCounts & VK_SAMPLE_COUNT_4_BIT) == 0u)
        TCU_THROW(NotSupportedError, "Format does not support required sample count");

    checkImageRequirements(context, VK_FORMAT_D16_UNORM, VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT,
                           VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT, VK_SAMPLE_COUNT_1_BIT, 1u, imageProperties);
    if ((imageProperties.sampleCounts & VK_SAMPLE_COUNT_4_BIT) == 0u)
        TCU_THROW(NotSupportedError, "Format does not support required sample count");
}

void DepthDontCareResolveNoneTestCase::initPrograms(SourceCollections &programCollection) const
{
    std::string vertexShader = R"(#version 450
layout(push_constant) uniform PushConstants {
    vec4 color;
    vec2 scale;
    float depth;
} pc;
void main() {
    vec2 pos = vec2(float(gl_VertexIndex & 1), float((gl_VertexIndex >> 1) & 1)) * pc.scale;
    gl_Position = vec4(pos * 2.0f - 1.0f, pc.depth, 1.0f);
}
)";

    std::string fragmentShader = R"(#version 450
layout(location = 0) out vec4 outColor;
layout(push_constant) uniform PushConstants {
    vec4 color;
    vec2 scale;
    float depth;
} pc;
void main() {
    outColor = pc.color;
}
)";

    programCollection.glslSources.add("vert") << glu::VertexSource(vertexShader);
    programCollection.glslSources.add("frag") << glu::FragmentSource(fragmentShader);
}

class UnusedDepthStencilResolveNoneTestInstance : public vkt::TestInstance
{
public:
    UnusedDepthStencilResolveNoneTestInstance(Context &context, const PipelineConstructionType pipelineConstructionType)
        : vkt::TestInstance(context)
        , m_pipelineConstructionType(pipelineConstructionType)
    {
    }

    tcu::TestStatus iterate() override;

private:
    const PipelineConstructionType m_pipelineConstructionType;
};

tcu::TestStatus UnusedDepthStencilResolveNoneTestInstance::iterate()
{
    const InstanceInterface &vki          = m_context.getInstanceInterface();
    const DeviceInterface &vk             = m_context.getDeviceInterface();
    const VkPhysicalDevice physicalDevice = m_context.getPhysicalDevice();
    const VkDevice device                 = m_context.getDevice();
    const VkQueue queue                   = m_context.getUniversalQueue();
    const uint32_t queueFamilyIndex       = m_context.getUniversalQueueFamilyIndex();
    Allocator &allocator                  = m_context.getDefaultAllocator();
    tcu::TestLog &log                     = m_context.getTestContext().getLog();

    const VkFormat format = VK_FORMAT_R8G8B8A8_UNORM;
    const tcu::IVec3 extent(32, 32, 1);
    const VkExtent3D extentVk              = makeExtent3D(extent);
    const tcu::TextureFormat tcuFormat     = mapVkFormat(format);
    const VkImageSubresourceRange colorSRR = makeImageSubresourceRange(VK_IMAGE_ASPECT_COLOR_BIT, 0u, 1u, 0u, 1u);
    const Vec4 clearColor(0.0f, 1.0f, 0.0f, 1.0f);

    VkImageCreateInfo imageCreateInfo = initVulkanStructure();
    imageCreateInfo.flags             = VK_IMAGE_CREATE_MULTISAMPLED_RENDER_TO_SINGLE_SAMPLED_BIT_EXT;
    imageCreateInfo.imageType         = VK_IMAGE_TYPE_2D;
    imageCreateInfo.format            = format;
    imageCreateInfo.extent            = extentVk;
    imageCreateInfo.mipLevels         = 1u;
    imageCreateInfo.arrayLayers       = 1u;
    imageCreateInfo.samples           = VK_SAMPLE_COUNT_1_BIT;
    imageCreateInfo.tiling            = VK_IMAGE_TILING_OPTIMAL;
    imageCreateInfo.usage             = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;

    ImageWithMemory image(vk, device, allocator, imageCreateInfo, MemoryRequirement::Any);
    const auto imageView = makeImageView(vk, device, *image, VK_IMAGE_VIEW_TYPE_2D, format, colorSRR);

    const VkDeviceSize outputBufferSize = extentVk.width * extentVk.height * tcu::getPixelSize(tcuFormat);
    BufferWithMemory outputBuffer(vk, device, allocator,
                                  makeBufferCreateInfo(outputBufferSize, VK_BUFFER_USAGE_TRANSFER_DST_BIT),
                                  MemoryRequirement::HostVisible);

    VkAttachmentDescription2 attachmentDescription = initVulkanStructure();
    attachmentDescription.format                   = format;
    attachmentDescription.samples                  = VK_SAMPLE_COUNT_1_BIT;
    attachmentDescription.loadOp                   = VK_ATTACHMENT_LOAD_OP_CLEAR;
    attachmentDescription.storeOp                  = VK_ATTACHMENT_STORE_OP_STORE;
    attachmentDescription.stencilLoadOp            = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    attachmentDescription.stencilStoreOp           = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    attachmentDescription.initialLayout            = VK_IMAGE_LAYOUT_UNDEFINED;
    attachmentDescription.finalLayout              = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;

    VkAttachmentReference2 colorAttachmentRef = initVulkanStructure();
    colorAttachmentRef.attachment             = 0u;
    colorAttachmentRef.layout                 = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    colorAttachmentRef.aspectMask             = VK_IMAGE_ASPECT_COLOR_BIT;

    VkAttachmentReference2 depthStencilAttachmentRef = initVulkanStructure();
    depthStencilAttachmentRef.attachment             = VK_ATTACHMENT_UNUSED;

    VkSubpassDescriptionDepthStencilResolve depthStencilResolve = initVulkanStructure();
    depthStencilResolve.depthResolveMode                        = VK_RESOLVE_MODE_NONE;
    depthStencilResolve.stencilResolveMode                      = VK_RESOLVE_MODE_NONE;

    VkMultisampledRenderToSingleSampledInfoEXT multisampledRenderToSingleSampledInfo =
        initVulkanStructure(&depthStencilResolve);
    multisampledRenderToSingleSampledInfo.multisampledRenderToSingleSampledEnable = VK_TRUE;
    multisampledRenderToSingleSampledInfo.rasterizationSamples                    = VK_SAMPLE_COUNT_4_BIT;

    VkSubpassDescription2 subpassDescription   = initVulkanStructure(&multisampledRenderToSingleSampledInfo);
    subpassDescription.pipelineBindPoint       = VK_PIPELINE_BIND_POINT_GRAPHICS;
    subpassDescription.colorAttachmentCount    = 1u;
    subpassDescription.pColorAttachments       = &colorAttachmentRef;
    subpassDescription.pDepthStencilAttachment = &depthStencilAttachmentRef;

    VkRenderPassCreateInfo2 renderPassCreateInfo = initVulkanStructure();
    renderPassCreateInfo.attachmentCount         = 1u;
    renderPassCreateInfo.pAttachments            = &attachmentDescription;
    renderPassCreateInfo.subpassCount            = 1u;
    renderPassCreateInfo.pSubpasses              = &subpassDescription;

    RenderPassWrapper renderPass(m_pipelineConstructionType, vk, device, &renderPassCreateInfo);
    renderPass.createFramebuffer(vk, device, *image, *imageView, extentVk.width, extentVk.height);

    const PipelineLayoutWrapper pipelineLayout(m_pipelineConstructionType, vk, device);
    const ShaderWrapper vertShader(vk, device, m_context.getBinaryCollection().get("vert"));
    const ShaderWrapper fragShader(vk, device, m_context.getBinaryCollection().get("frag"));

    const VkPipelineVertexInputStateCreateInfo vertexInputState = initVulkanStructure();

    const std::vector<VkViewport> viewports{makeViewport(extent)};
    const std::vector<VkRect2D> scissors{makeRect2D(extent)};

    VkPipelineMultisampleStateCreateInfo multisampleState = initVulkanStructure();
    multisampleState.rasterizationSamples                 = VK_SAMPLE_COUNT_4_BIT;

    GraphicsPipelineWrapper graphicsPipeline(vki, vk, physicalDevice, device, m_context.getDeviceExtensions(),
                                             m_pipelineConstructionType);
    graphicsPipeline.setDefaultTopology(VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP)
        .setDefaultRasterizationState()
        .setDefaultDepthStencilState()
        .setDefaultColorBlendState()
        .setupVertexInputState(&vertexInputState)
        .setupPreRasterizationShaderState(viewports, scissors, pipelineLayout, *renderPass, 0u, vertShader)
        .setupFragmentShaderState(pipelineLayout, *renderPass, 0u, fragShader, nullptr, &multisampleState)
        .setupFragmentOutputState(*renderPass, 0u, nullptr, &multisampleState)
        .setMonolithicPipelineLayout(pipelineLayout)
        .buildPipeline();

    const auto cmdPool   = makeCommandPool(vk, device, queueFamilyIndex);
    const auto cmdBuffer = allocateCommandBuffer(vk, device, *cmdPool, VK_COMMAND_BUFFER_LEVEL_PRIMARY);

    beginCommandBuffer(vk, *cmdBuffer);
    renderPass.begin(vk, *cmdBuffer, makeRect2D(extent), clearColor);
    graphicsPipeline.bind(*cmdBuffer);
    vk.cmdDraw(*cmdBuffer, 4u, 1u, 0u, 0u);
    renderPass.end(vk, *cmdBuffer);
    copyImageToBuffer(vk, *cmdBuffer, *image, *outputBuffer, extent.swizzle(0, 1));
    endCommandBuffer(vk, *cmdBuffer);
    submitCommandsAndWait(vk, device, queue, *cmdBuffer);

    invalidateAlloc(vk, device, outputBuffer.getAllocation());
    const tcu::ConstPixelBufferAccess result(tcuFormat, extent, outputBuffer.getAllocation().getHostPtr());

    tcu::TextureLevel referenceLevel(tcuFormat, extent.x(), extent.y(), extent.z());
    const tcu::PixelBufferAccess reference = referenceLevel.getAccess();
    tcu::clear(tcu::getSubregion(reference, 0, 0, extent.x() / 2, extent.y()), Vec4(0.5f, 0.0f, 0.5f, 1.0f));
    tcu::clear(tcu::getSubregion(reference, extent.x() / 2, 0, extent.x() / 2, extent.y()), clearColor);

    const Vec4 threshold(0.02f);
    if (!tcu::floatThresholdCompare(log, "Result", "", reference, result, threshold, tcu::COMPARE_LOG_ON_ERROR))
        return tcu::TestStatus::fail("Fail");

    return tcu::TestStatus::pass("Pass");
}

class UnusedDepthStencilResolveNoneTestCase : public vkt::TestCase
{
public:
    UnusedDepthStencilResolveNoneTestCase(tcu::TestContext &testCtx, const std::string &name,
                                          const PipelineConstructionType pipelineConstructionType)
        : vkt::TestCase(testCtx, name)
        , m_pipelineConstructionType(pipelineConstructionType)
    {
    }

    void checkSupport(Context &context) const override;
    void initPrograms(SourceCollections &programCollection) const override;
    TestInstance *createInstance(Context &context) const override
    {
        return new UnusedDepthStencilResolveNoneTestInstance(context, m_pipelineConstructionType);
    }

private:
    const PipelineConstructionType m_pipelineConstructionType;
};

void UnusedDepthStencilResolveNoneTestCase::checkSupport(Context &context) const
{
    checkPipelineConstructionRequirements(context.getInstanceInterface(), context.getPhysicalDevice(),
                                          m_pipelineConstructionType);
    context.requireDeviceFunctionality("VK_KHR_create_renderpass2");
    context.requireDeviceFunctionality("VK_KHR_depth_stencil_resolve");
    context.requireDeviceFunctionality("VK_EXT_multisampled_render_to_single_sampled");
    context.requireDeviceCoreFeature(DEVICE_CORE_FEATURE_SAMPLE_RATE_SHADING);

    if (!context.getMultisampledRenderToSingleSampledFeaturesEXT().multisampledRenderToSingleSampled)
        TCU_THROW(NotSupportedError, "multisampledRenderToSingleSampled not supported");

    VkImageFormatProperties imageProperties;
    checkImageRequirements(context, VK_FORMAT_R8G8B8A8_UNORM, VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT,
                           VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT, VK_SAMPLE_COUNT_1_BIT,
                           1u, imageProperties);
    if ((imageProperties.sampleCounts & VK_SAMPLE_COUNT_4_BIT) == 0u)
        TCU_THROW(NotSupportedError, "Format does not support required sample count");
}

void UnusedDepthStencilResolveNoneTestCase::initPrograms(SourceCollections &programCollection) const
{
    std::string vertexShader = R"(#version 450
void main() {
    vec2 pos = vec2(float(gl_VertexIndex & 1) * 0.5f, float((gl_VertexIndex >> 1) & 1));
    gl_Position = vec4(pos * 2.0f - 1.0f, 0.0f, 1.0f);
}
)";

    std::string fragmentShader = R"(#version 450
layout(location = 0) out vec4 outColor;
void main() {
    if (gl_SampleID < 2) {
        outColor = vec4(1.0f, 0.0f, 0.0f, 1.0f);
    } else {
        outColor = vec4(0.0f, 0.0f, 1.0f, 1.0f);
    }
}
)";

    programCollection.glslSources.add("vert") << glu::VertexSource(vertexShader);
    programCollection.glslSources.add("frag") << glu::FragmentSource(fragmentShader);
}

std::string getFormatShortString(const VkFormat format)
{
    std::string s(de::toLower(getFormatName(format)));
    return s.substr(10);
}

std::string getFormatCaseName(const VkFormat color1Format, const VkFormat color2Format, const VkFormat color3Format,
                              const VkFormat depthStencilFormat)
{
    std::ostringstream str;
    str << getFormatShortString(color1Format) << "_" << getFormatShortString(color2Format) << "_"
        << getFormatShortString(color3Format) << "_" << getFormatShortString(depthStencilFormat);
    return str.str();
}

std::string getSampleCountCaseName(const VkSampleCountFlagBits sampleCount)
{
    std::ostringstream str;
    str << sampleCount << "x";
    return str.str();
}

std::string getResolveModeCaseName(const VkResolveModeFlagBits resolveMode)
{
    std::ostringstream str;
    if (resolveMode == VK_RESOLVE_MODE_SAMPLE_ZERO_BIT)
        str << "ds_resolve_sample_zero";
    else if (resolveMode == VK_RESOLVE_MODE_MAX_BIT)
        str << "ds_resolve_max";
    else
        DE_ASSERT(false);
    return str.str();
}

void createMultisampledTestsInGroup(tcu::TestCaseGroup *rootGroup, const bool isMultisampledRenderToSingleSampled,
                                    PipelineConstructionType pipelineConstructionType, const bool dynamicRendering)
{
    // Color 1 is a float format
    const VkFormat color1FormatRange[] = {
        VK_FORMAT_R8G8B8A8_UNORM,
    };
    constexpr uint32_t color1FormatCount = DE_LENGTH_OF_ARRAY(color1FormatRange);

    // Color 2 is a float format
    const VkFormat color2FormatRange[] = {
        VK_FORMAT_R16G16B16A16_SFLOAT,
    };
    constexpr uint32_t color2FormatCount = DE_LENGTH_OF_ARRAY(color2FormatRange);

    // Color 3 is an integer format
    const VkFormat color3FormatRange[] = {
        VK_FORMAT_R32G32B32A32_UINT,
        VK_FORMAT_R16G16B16A16_SINT,
    };
    constexpr uint32_t color3FormatCount = DE_LENGTH_OF_ARRAY(color3FormatRange);

    // Test formats with only depth, only stencil or both
    const VkFormat depthStencilFormatRange[] = {
        VK_FORMAT_D16_UNORM,         //!< Must be supported
        VK_FORMAT_S8_UINT,           //!< May not be supported
        VK_FORMAT_D24_UNORM_S8_UINT, //!< Either this, or the next one must be supported
        VK_FORMAT_D32_SFLOAT_S8_UINT,
    };
    constexpr uint32_t depthStencilFormatCount = DE_LENGTH_OF_ARRAY(depthStencilFormatRange);

    const VkSampleCountFlagBits sampleRange[] = {
        VK_SAMPLE_COUNT_2_BIT,
        VK_SAMPLE_COUNT_4_BIT,
        VK_SAMPLE_COUNT_8_BIT,
        VK_SAMPLE_COUNT_16_BIT,
    };

    const VkResolveModeFlagBits depthStencilResolveModeRange[] = {
        VK_RESOLVE_MODE_SAMPLE_ZERO_BIT,
        VK_RESOLVE_MODE_MAX_BIT,
    };

    const bool boolRange[] = {false, true};

    const ImageMemoryType imageMemoryTypeRange[] = {IMAGE_MEMORY_DEFAULT, IMAGE_MEMORY_AHB_COLOR, IMAGE_MEMORY_AHB_DS};

    const bool isShaderObjectVariant = isConstructionTypeShaderObject(pipelineConstructionType);

    // Test 1: Simple tests that verify Nx multisampling actually uses N samples.
    {
        MovePtr<tcu::TestCaseGroup> group(new tcu::TestCaseGroup(rootGroup->getTestContext(), "basic"));

        de::Random rng(0xDEADBEEF);

        for (const VkFormat color1Format : color1FormatRange)
            for (const VkFormat color2Format : color2FormatRange)
                for (const VkFormat color3Format : color3FormatRange)
                    for (const VkFormat depthStencilFormat : depthStencilFormatRange)
                    {
                        MovePtr<tcu::TestCaseGroup> formatGroup(new tcu::TestCaseGroup(
                            rootGroup->getTestContext(),
                            getFormatCaseName(color1Format, color2Format, color3Format, depthStencilFormat).c_str()));

                        for (const VkSampleCountFlagBits sampleCount : sampleRange)
                        {
                            MovePtr<tcu::TestCaseGroup> sampleGroup(new tcu::TestCaseGroup(
                                rootGroup->getTestContext(), getSampleCountCaseName(sampleCount).c_str()));

                            for (const VkResolveModeFlagBits resolveMode : depthStencilResolveModeRange)
                            {
                                MovePtr<tcu::TestCaseGroup> resolveGroup(new tcu::TestCaseGroup(
                                    rootGroup->getTestContext(), getResolveModeCaseName(resolveMode).c_str()));

                                for (const bool renderToWholeFramebuffer : boolRange)
                                {
                                    const char *wholeFramebufferName =
                                        renderToWholeFramebuffer ? "whole_framebuffer" : "sub_framebuffer";
                                    MovePtr<tcu::TestCaseGroup> wholeFramebufferGroup(
                                        new tcu::TestCaseGroup(rootGroup->getTestContext(), wholeFramebufferName));
                                    for (const auto imageMemoryType : imageMemoryTypeRange)
                                    {
                                        if ((imageMemoryType == IMAGE_MEMORY_AHB_COLOR ||
                                             imageMemoryType == IMAGE_MEMORY_AHB_DS) &&
                                            !isMultisampledRenderToSingleSampled)
                                        {
                                            continue;
                                        }

                                        TestParams testParams{};

                                        testParams.pipelineConstructionType = pipelineConstructionType;
                                        testParams.isMultisampledRenderToSingleSampled =
                                            isMultisampledRenderToSingleSampled;
                                        testParams.floatColor1Format    = color1Format;
                                        testParams.floatColor2Format    = color2Format;
                                        testParams.intColorFormat       = color3Format;
                                        testParams.depthStencilFormat   = depthStencilFormat;
                                        testParams.dynamicRendering     = dynamicRendering;
                                        testParams.useGarbageAttachment = false;
                                        testParams.renderToAttachment   = true;
                                        testParams.useCubemapImages     = false;
                                        testParams.useMultiview         = false;
                                        testParams.useMultilayer        = false;
                                        testParams.imageMemoryType      = imageMemoryType;

                                        generateBasicTest(rng, testParams, sampleCount, resolveMode,
                                                          renderToWholeFramebuffer);

                                        const char *testName = imageMemoryType == IMAGE_MEMORY_DEFAULT   ? "default" :
                                                               imageMemoryType == IMAGE_MEMORY_AHB_COLOR ? "ahb_color" :
                                                                                                           "ahb_ds";

                                        addFunctionCaseWithPrograms(wholeFramebufferGroup.get(), testName,
                                                                    checkRequirements, initBasicPrograms, testBasic,
                                                                    testParams);

                                        if (imageMemoryType != IMAGE_MEMORY_DEFAULT ||
                                            !isMultisampledRenderToSingleSampled)
                                            continue;

                                        testParams.useCubemapImages = true;
                                        addFunctionCaseWithPrograms(wholeFramebufferGroup.get(), "default_cubemap",
                                                                    checkRequirements, initBasicPrograms, testBasic,
                                                                    testParams);

                                        testParams.useMultiview     = true;
                                        testParams.useCubemapImages = false;
                                        if (!isShaderObjectVariant)
                                        {
                                            addFunctionCaseWithPrograms(wholeFramebufferGroup.get(),
                                                                        "default_multiview", checkRequirements,
                                                                        initBasicPrograms, testBasic, testParams);
                                        }

                                        testParams.useCubemapImages = true;
                                        if (!isShaderObjectVariant)
                                        {
                                            addFunctionCaseWithPrograms(wholeFramebufferGroup.get(),
                                                                        "default_multiview_cubemap", checkRequirements,
                                                                        initBasicPrograms, testBasic, testParams);
                                        }

                                        testParams.useMultiview     = false;
                                        testParams.useMultilayer    = true;
                                        testParams.useCubemapImages = false;
                                        addFunctionCaseWithPrograms(wholeFramebufferGroup.get(), "default_multilayer",
                                                                    checkRequirements, initBasicPrograms, testBasic,
                                                                    testParams);

                                        testParams.useCubemapImages = true;
                                        addFunctionCaseWithPrograms(wholeFramebufferGroup.get(),
                                                                    "default_multilayer_cubemap", checkRequirements,
                                                                    initBasicPrograms, testBasic, testParams);
                                    }
                                    resolveGroup->addChild(wholeFramebufferGroup.release());
                                }
                                sampleGroup->addChild(resolveGroup.release());
                            }
                            formatGroup->addChild(sampleGroup.release());
                        }
                        group->addChild(formatGroup.release());
                    }

        rootGroup->addChild(group.release());
    }

    // Test 2: Test that vkCmdClearAttachments works.
    {
        MovePtr<tcu::TestCaseGroup> group(new tcu::TestCaseGroup(rootGroup->getTestContext(), "clear_attachments"));

        de::Random rng(0x0FEDCBA9);

        for (const VkFormat color1Format : color1FormatRange)
            for (const VkFormat color2Format : color2FormatRange)
                for (const VkFormat color3Format : color3FormatRange)
                    for (const VkFormat depthStencilFormat : depthStencilFormatRange)
                    {
                        MovePtr<tcu::TestCaseGroup> formatGroup(new tcu::TestCaseGroup(
                            rootGroup->getTestContext(),
                            getFormatCaseName(color1Format, color2Format, color3Format, depthStencilFormat).c_str()));

                        for (const VkSampleCountFlagBits sampleCount : sampleRange)
                        {
                            MovePtr<tcu::TestCaseGroup> sampleGroup(new tcu::TestCaseGroup(
                                rootGroup->getTestContext(), getSampleCountCaseName(sampleCount).c_str()));

                            for (const VkResolveModeFlagBits resolveMode : depthStencilResolveModeRange)
                            {
                                MovePtr<tcu::TestCaseGroup> resolveGroup(new tcu::TestCaseGroup(
                                    rootGroup->getTestContext(), getResolveModeCaseName(resolveMode).c_str()));

                                for (const bool renderToWholeFramebuffer : boolRange)
                                {
                                    TestParams testParams{};

                                    testParams.pipelineConstructionType = pipelineConstructionType;
                                    testParams.isMultisampledRenderToSingleSampled =
                                        isMultisampledRenderToSingleSampled;
                                    testParams.floatColor1Format    = color1Format;
                                    testParams.floatColor2Format    = color2Format;
                                    testParams.intColorFormat       = color3Format;
                                    testParams.depthStencilFormat   = depthStencilFormat;
                                    testParams.dynamicRendering     = dynamicRendering;
                                    testParams.useGarbageAttachment = false;
                                    testParams.renderToAttachment   = true;
                                    testParams.useCubemapImages     = false;
                                    testParams.useMultiview         = false;
                                    testParams.useMultilayer        = false;
                                    testParams.imageMemoryType      = IMAGE_MEMORY_DEFAULT;

                                    generateBasicTest(rng, testParams, sampleCount, resolveMode,
                                                      renderToWholeFramebuffer);

                                    addFunctionCaseWithPrograms(
                                        resolveGroup.get(),
                                        renderToWholeFramebuffer ? "whole_framebuffer" : "sub_framebuffer",
                                        checkRequirements, initBasicPrograms, testClearAttachments, testParams);
                                }
                                sampleGroup->addChild(resolveGroup.release());
                            }
                            formatGroup->addChild(sampleGroup.release());
                        }
                        group->addChild(formatGroup.release());
                    }

        rootGroup->addChild(group.release());
    }

    // Test 3: Tests with a single render pass, potentially with multiple subpasses.
    // Multiple subpasses can't be tested with dynamic rendering.
    if (!dynamicRendering)
    {
        // Single render pass with multiple subpasses
        MovePtr<tcu::TestCaseGroup> group(new tcu::TestCaseGroup(rootGroup->getTestContext(), "multi_subpass"));
        MovePtr<tcu::TestCaseGroup> formatGroup[color1FormatCount][color2FormatCount][color3FormatCount]
                                               [depthStencilFormatCount];

        for (uint32_t color1FormatNdx = 0; color1FormatNdx < color1FormatCount; ++color1FormatNdx)
            for (uint32_t color2FormatNdx = 0; color2FormatNdx < color2FormatCount; ++color2FormatNdx)
                for (uint32_t color3FormatNdx = 0; color3FormatNdx < color3FormatCount; ++color3FormatNdx)
                    for (uint32_t depthStencilFormatNdx = 0; depthStencilFormatNdx < depthStencilFormatCount;
                         ++depthStencilFormatNdx)
                    {
                        formatGroup[color1FormatNdx][color2FormatNdx][color3FormatNdx][depthStencilFormatNdx] =
                            MovePtr<tcu::TestCaseGroup>(new tcu::TestCaseGroup(
                                rootGroup->getTestContext(),
                                getFormatCaseName(
                                    color1FormatRange[color1FormatNdx], color2FormatRange[color2FormatNdx],
                                    color3FormatRange[color3FormatNdx], depthStencilFormatRange[depthStencilFormatNdx])
                                    .c_str()));
                    }

        de::Random rng(0x12345678);

        for (uint32_t iteration = 0; iteration < (isMultisampledRenderToSingleSampled ? 1000u : 250u); ++iteration)
        {
            TestParams testParams{};

            const uint32_t color1FormatNdx       = iteration % color1FormatCount;
            const uint32_t color2FormatNdx       = iteration % color2FormatCount;
            const uint32_t color3FormatNdx       = iteration % color3FormatCount;
            const uint32_t depthStencilFormatNdx = iteration % depthStencilFormatCount;

            testParams.pipelineConstructionType            = pipelineConstructionType;
            testParams.isMultisampledRenderToSingleSampled = isMultisampledRenderToSingleSampled;
            testParams.floatColor1Format                   = color1FormatRange[color1FormatNdx];
            testParams.floatColor2Format                   = color2FormatRange[color2FormatNdx];
            testParams.intColorFormat                      = color3FormatRange[color3FormatNdx];
            testParams.depthStencilFormat                  = depthStencilFormatRange[depthStencilFormatNdx];
            testParams.dynamicRendering                    = false;
            testParams.renderToAttachment                  = true;
            testParams.useCubemapImages                    = false;
            testParams.useMultiview                        = false;
            testParams.useMultilayer                       = false;
            testParams.imageMemoryType                     = IMAGE_MEMORY_DEFAULT;

            generateMultiPassTest(rng, testParams);

            std::ostringstream name;
            name << "random_" << iteration;

            addFunctionCaseWithPrograms(
                formatGroup[color1FormatNdx][color2FormatNdx][color3FormatNdx][depthStencilFormatNdx].get(),
                name.str().c_str(), checkRequirements, initMultipassPrograms, testSingleRenderPass, testParams);
        }

        for (uint32_t color1FormatNdx = 0; color1FormatNdx < color1FormatCount; ++color1FormatNdx)
            for (uint32_t color2FormatNdx = 0; color2FormatNdx < color2FormatCount; ++color2FormatNdx)
                for (uint32_t color3FormatNdx = 0; color3FormatNdx < color3FormatCount; ++color3FormatNdx)
                    for (uint32_t depthStencilFormatNdx = 0; depthStencilFormatNdx < depthStencilFormatCount;
                         ++depthStencilFormatNdx)
                    {
                        group->addChild(
                            formatGroup[color1FormatNdx][color2FormatNdx][color3FormatNdx][depthStencilFormatNdx]
                                .release());
                    }

        rootGroup->addChild(group.release());
    }

    // Test 4: Tests with a multiple render passes, a single subpass each.
    {
        MovePtr<tcu::TestCaseGroup> group(new tcu::TestCaseGroup(rootGroup->getTestContext(), "multi_renderpass"));
        MovePtr<tcu::TestCaseGroup> formatGroup[color1FormatCount][color2FormatCount][color3FormatCount]
                                               [depthStencilFormatCount];

        for (uint32_t color1FormatNdx = 0; color1FormatNdx < color1FormatCount; ++color1FormatNdx)
            for (uint32_t color2FormatNdx = 0; color2FormatNdx < color2FormatCount; ++color2FormatNdx)
                for (uint32_t color3FormatNdx = 0; color3FormatNdx < color3FormatCount; ++color3FormatNdx)
                    for (uint32_t depthStencilFormatNdx = 0; depthStencilFormatNdx < depthStencilFormatCount;
                         ++depthStencilFormatNdx)
                    {
                        formatGroup[color1FormatNdx][color2FormatNdx][color3FormatNdx][depthStencilFormatNdx] =
                            MovePtr<tcu::TestCaseGroup>(new tcu::TestCaseGroup(
                                rootGroup->getTestContext(),
                                getFormatCaseName(
                                    color1FormatRange[color1FormatNdx], color2FormatRange[color2FormatNdx],
                                    color3FormatRange[color3FormatNdx], depthStencilFormatRange[depthStencilFormatNdx])
                                    .c_str()));
                    }

        de::Random rng(0x87654321);

        for (uint32_t iteration = 0; iteration < (isMultisampledRenderToSingleSampled ? 1000u : 250u); ++iteration)
        {
            TestParams testParams{};

            const uint32_t color1FormatNdx       = iteration % color1FormatCount;
            const uint32_t color2FormatNdx       = iteration % color2FormatCount;
            const uint32_t color3FormatNdx       = iteration % color3FormatCount;
            const uint32_t depthStencilFormatNdx = iteration % depthStencilFormatCount;

            testParams.pipelineConstructionType            = pipelineConstructionType;
            testParams.isMultisampledRenderToSingleSampled = isMultisampledRenderToSingleSampled;
            testParams.floatColor1Format                   = color1FormatRange[color1FormatNdx];
            testParams.floatColor2Format                   = color2FormatRange[color2FormatNdx];
            testParams.intColorFormat                      = color3FormatRange[color3FormatNdx];
            testParams.depthStencilFormat                  = depthStencilFormatRange[depthStencilFormatNdx];
            testParams.dynamicRendering                    = dynamicRendering;
            testParams.renderToAttachment                  = true;
            testParams.useCubemapImages                    = false;
            testParams.useMultiview                        = false;
            testParams.useMultilayer                       = false;
            testParams.imageMemoryType                     = IMAGE_MEMORY_DEFAULT;

            generateMultiPassTest(rng, testParams);

            std::ostringstream name;
            name << "random_" << iteration;

            addFunctionCaseWithPrograms(
                formatGroup[color1FormatNdx][color2FormatNdx][color3FormatNdx][depthStencilFormatNdx].get(),
                name.str().c_str(), checkRequirements, initMultipassPrograms, testMultiRenderPass, testParams);
        }

        for (uint32_t color1FormatNdx = 0; color1FormatNdx < color1FormatCount; ++color1FormatNdx)
            for (uint32_t color2FormatNdx = 0; color2FormatNdx < color2FormatCount; ++color2FormatNdx)
                for (uint32_t color3FormatNdx = 0; color3FormatNdx < color3FormatCount; ++color3FormatNdx)
                    for (uint32_t depthStencilFormatNdx = 0; depthStencilFormatNdx < depthStencilFormatCount;
                         ++depthStencilFormatNdx)
                    {
                        group->addChild(
                            formatGroup[color1FormatNdx][color2FormatNdx][color3FormatNdx][depthStencilFormatNdx]
                                .release());
                    }

        rootGroup->addChild(group.release());
    }

    // Test 5: Tests multisampled rendering followed by use as input attachment.
    // These tests have two subpasses, so these can't be tested with dynamic rendering.
    if (!dynamicRendering && !vk::isConstructionTypeShaderObject(pipelineConstructionType))
    {
        // Tests that input attachment interaction with multisampled rendering works
        MovePtr<tcu::TestCaseGroup> group(new tcu::TestCaseGroup(rootGroup->getTestContext(), "input_attachments"));

        for (uint32_t i = 0; i < 2; ++i)
        {
            bool renderToAttachment = i == 0;
            if (!isMultisampledRenderToSingleSampled && !renderToAttachment)
                continue;
            std::string input_name = renderToAttachment ? "render_to" : "initialize";
            MovePtr<tcu::TestCaseGroup> inputGroup(
                new tcu::TestCaseGroup(rootGroup->getTestContext(), input_name.c_str()));

            de::Random rng(0x18273645);

            for (const VkFormat color1Format : color1FormatRange)
                for (const VkFormat color2Format : color2FormatRange)
                    for (const VkFormat color3Format : color3FormatRange)
                        for (const VkFormat depthStencilFormat : depthStencilFormatRange)
                        {
                            // Combination of framebuffer attachment formats
                            MovePtr<tcu::TestCaseGroup> formatGroup(new tcu::TestCaseGroup(
                                rootGroup->getTestContext(),
                                getFormatCaseName(color1Format, color2Format, color3Format, depthStencilFormat)
                                    .c_str()));

                            for (const VkSampleCountFlagBits sampleCount : sampleRange)
                            {
                                MovePtr<tcu::TestCaseGroup> sampleGroup(new tcu::TestCaseGroup(
                                    rootGroup->getTestContext(), getSampleCountCaseName(sampleCount).c_str()));

                                for (const VkResolveModeFlagBits resolveMode : depthStencilResolveModeRange)
                                {
                                    MovePtr<tcu::TestCaseGroup> resolveGroup(new tcu::TestCaseGroup(
                                        rootGroup->getTestContext(), getResolveModeCaseName(resolveMode).c_str()));

                                    for (const bool renderToWholeFramebuffer : boolRange)
                                    {
                                        TestParams testParams{};

                                        testParams.pipelineConstructionType = pipelineConstructionType;
                                        testParams.isMultisampledRenderToSingleSampled =
                                            isMultisampledRenderToSingleSampled;
                                        testParams.floatColor1Format    = color1Format;
                                        testParams.floatColor2Format    = color2Format;
                                        testParams.intColorFormat       = color3Format;
                                        testParams.depthStencilFormat   = depthStencilFormat;
                                        testParams.dynamicRendering     = false;
                                        testParams.useGarbageAttachment = false;
                                        testParams.renderToAttachment   = renderToAttachment;
                                        testParams.useCubemapImages     = false;
                                        testParams.useMultiview         = false;
                                        testParams.useMultilayer        = false;
                                        testParams.imageMemoryType      = IMAGE_MEMORY_DEFAULT;

                                        generateInputAttachmentsTest(rng, testParams, sampleCount, resolveMode,
                                                                     renderToWholeFramebuffer, renderToAttachment);

                                        addFunctionCaseWithPrograms(resolveGroup.get(),
                                                                    renderToWholeFramebuffer ? "whole_framebuffer" :
                                                                                               "sub_framebuffer",
                                                                    checkRequirements, initInputAttachmentsPrograms,
                                                                    testInputAttachments, testParams);
                                    }
                                    sampleGroup->addChild(resolveGroup.release());
                                }
                                formatGroup->addChild(sampleGroup.release());
                            }
                            inputGroup->addChild(formatGroup.release());
                        }
            group->addChild(inputGroup.release());
        }

        rootGroup->addChild(group.release());
    }

    // Test 6: Tests subpass resolve efficiency query.
    // Efficiency query tests don't need to be tested with different pipeline construction types and with dynamic rendering.
    if (isMultisampledRenderToSingleSampled && pipelineConstructionType == PIPELINE_CONSTRUCTION_TYPE_MONOLITHIC &&
        !dynamicRendering)
    {
        MovePtr<tcu::TestCaseGroup> group(
            new tcu::TestCaseGroup(rootGroup->getTestContext(), "subpass_resolve_efficiency_query"));

        for (const VkFormat format : color1FormatRange)
        {
            addFunctionCase(group.get(), getFormatShortString(format), checkHasMsrtss, testPerfQuery, format);
        }

        for (const VkFormat format : color2FormatRange)
        {
            addFunctionCase(group.get(), getFormatShortString(format), checkHasMsrtss, testPerfQuery, format);
        }

        for (const VkFormat format : color3FormatRange)
        {
            addFunctionCase(group.get(), getFormatShortString(format), checkHasMsrtss, testPerfQuery, format);
        }

        for (const VkFormat format : depthStencilFormatRange)
        {
            addFunctionCase(group.get(), getFormatShortString(format), checkHasMsrtss, testPerfQuery, format);
        }

        rootGroup->addChild(group.release());
    }

    // Test 7: Test that work with garbage color attachments
    if (dynamicRendering && pipelineConstructionType != vk::PIPELINE_CONSTRUCTION_TYPE_MONOLITHIC)
    {
        MovePtr<tcu::TestCaseGroup> group(
            new tcu::TestCaseGroup(rootGroup->getTestContext(), "garbage_color_attachment"));

        const VkSampleCountFlagBits sampleCounts[] = {
            VK_SAMPLE_COUNT_2_BIT,
            VK_SAMPLE_COUNT_4_BIT,
        };

        de::Random rng(0x12348765);

        for (const VkFormat color1Format : color1FormatRange)
            for (const VkFormat color2Format : color2FormatRange)
                for (const VkFormat color3Format : color3FormatRange)
                    for (const VkFormat depthStencilFormat : depthStencilFormatRange)
                        for (const VkSampleCountFlagBits sampleCount : sampleCounts)
                        {
                            TestParams testParams{};

                            testParams.pipelineConstructionType            = pipelineConstructionType;
                            testParams.isMultisampledRenderToSingleSampled = isMultisampledRenderToSingleSampled;
                            testParams.floatColor1Format                   = color1Format;
                            testParams.floatColor2Format                   = color2Format;
                            testParams.intColorFormat                      = color3Format;
                            testParams.depthStencilFormat                  = depthStencilFormat;
                            testParams.dynamicRendering                    = dynamicRendering;
                            testParams.useGarbageAttachment                = true;
                            testParams.renderToAttachment                  = true;
                            testParams.imageMemoryType                     = IMAGE_MEMORY_DEFAULT;

                            generateBasicTest(rng, testParams, sampleCount, VK_RESOLVE_MODE_SAMPLE_ZERO_BIT, true);

                            // Combination of framebuffer attachment formats
                            std::string testName =
                                getFormatCaseName(color1Format, color2Format, color3Format, depthStencilFormat) + "_" +
                                getSampleCountCaseName(sampleCount);

                            addFunctionCaseWithPrograms(group.get(), testName.c_str(), checkRequirements,
                                                        initBasicPrograms, testBasic, testParams);
                        }

        rootGroup->addChild(group.release());
    }

    // Test 8: Test that emulating the functionality of VK_EXT_multisampled_render_to_single_sampled
    // with VK_KHR_dynamic_rendering_local_read can be done in two passes.  Per
    // https://gitlab.khronos.org/vulkan/vulkan/-/issues/4687, it is impossible to do this in a
    // single pass because there is no way to map the input attachments to resolve attachments.
    if (dynamicRendering && !isMultisampledRenderToSingleSampled &&
        pipelineConstructionType != vk::PIPELINE_CONSTRUCTION_TYPE_MONOLITHIC)
    {
        MovePtr<tcu::TestCaseGroup> group(new tcu::TestCaseGroup(rootGroup->getTestContext(), "emulate_msrtss"));

        const VkSampleCountFlagBits sampleCounts[] = {
            VK_SAMPLE_COUNT_2_BIT,
            VK_SAMPLE_COUNT_4_BIT,
        };

        de::Random rng(0x12348765);

        for (const VkFormat color1Format : color1FormatRange)
            for (const VkFormat color2Format : color2FormatRange)
                for (const VkFormat color3Format : color3FormatRange)
                    for (const VkSampleCountFlagBits sampleCount : sampleCounts)
                    {
                        TestParams testParams{};

                        testParams.pipelineConstructionType            = pipelineConstructionType;
                        testParams.isMultisampledRenderToSingleSampled = false;
                        testParams.floatColor1Format                   = color1Format;
                        testParams.floatColor2Format                   = color2Format;
                        testParams.intColorFormat                      = color3Format;
                        testParams.dynamicRendering                    = true;
                        testParams.resolveUsedAsInput                  = true;
                        testParams.renderToAttachment                  = true;
                        testParams.useCubemapImages                    = false;
                        testParams.useMultiview                        = false;
                        testParams.useMultilayer                       = false;
                        testParams.imageMemoryType                     = IMAGE_MEMORY_DEFAULT;
                        testParams.useDepthStencilInputAttachments     = true;
                        // The resolve attachments must be cleared before the render pass; there is
                        // no LOAD_OP_CLEAR for resolve attachments with dynamic rendering.
                        testParams.clearBeforeRenderPass = true;

                        for (const VkFormat depthStencilFormat : depthStencilFormatRange)
                        {
                            testParams.depthStencilFormat = depthStencilFormat;

                            generateBasicTest(rng, testParams, sampleCount, VK_RESOLVE_MODE_SAMPLE_ZERO_BIT, true);

                            // Combination of framebuffer attachment formats
                            const std::string caseName =
                                getFormatCaseName(color1Format, color2Format, color3Format, depthStencilFormat) + "_" +
                                getSampleCountCaseName(sampleCount);
                            addFunctionCaseWithPrograms(group.get(), caseName.c_str(), checkRequirements,
                                                        initResolveAsInputPrograms, testResolveAsInput, testParams);

                            testParams.useDescriptorHeap = true;
                            addFunctionCaseWithPrograms(group.get(), (caseName + "_descriptor_heap").c_str(),
                                                        checkRequirements, initResolveAsInputPrograms,
                                                        testResolveAsInput, testParams);
                            testParams.useDescriptorHeap = false;

                            if (isStencilFormat(depthStencilFormat))
                            {
                                testParams.useShaderStencilExport = true;

                                addFunctionCaseWithPrograms(group.get(), (caseName + "_with_stencil_export").c_str(),
                                                            checkRequirements, initResolveAsInputPrograms,
                                                            testResolveAsInput, testParams);

                                testParams.useDescriptorHeap = true;
                                addFunctionCaseWithPrograms(
                                    group.get(), (caseName + "_with_stencil_export_descriptor_heap").c_str(),
                                    checkRequirements, initResolveAsInputPrograms, testResolveAsInput, testParams);
                                testParams.useDescriptorHeap = false;
                            }
                        }

                        // To account for `dynamicRenderingLocalReadDepthStencilAttachments`,
                        // a variant of the test excludes depth/stencil reads.
                        testParams.depthStencilFormat              = depthStencilFormatRange[0];
                        testParams.useDepthStencilInputAttachments = false;
                        testParams.useShaderStencilExport          = false;

                        const std::string caseName =
                            getFormatCaseName(color1Format, color2Format, color3Format, testParams.depthStencilFormat) +
                            "_" + getSampleCountCaseName(sampleCount);

                        addFunctionCaseWithPrograms(group.get(), (caseName + "_no_ds_read").c_str(), checkRequirements,
                                                    initResolveAsInputPrograms, testResolveAsInput, testParams);

                        testParams.useDescriptorHeap = true;
                        addFunctionCaseWithPrograms(group.get(), (caseName + "_no_ds_read_descriptor_heap").c_str(),
                                                    checkRequirements, initResolveAsInputPrograms, testResolveAsInput,
                                                    testParams);
                        testParams.useDescriptorHeap = false;
                    }

        rootGroup->addChild(group.release());
    }

    if (isMultisampledRenderToSingleSampled)
    {
        MovePtr<tcu::TestCaseGroup> group(new tcu::TestCaseGroup(rootGroup->getTestContext(), "misc"));

        if (dynamicRendering)
        {
            group->addChild(
                new SuspendResumeTestCase(rootGroup->getTestContext(), "suspend_resume", pipelineConstructionType));
            group->addChild(new DepthDontCareResolveNoneTestCase(
                rootGroup->getTestContext(), "depth_dont_care_resolve_none", pipelineConstructionType));
        }
        else
        {
            group->addChild(new UnusedDepthStencilResolveNoneTestCase(
                rootGroup->getTestContext(), "unused_depth_stencil_resolve_none", pipelineConstructionType));
        }

        rootGroup->addChild(group.release());
    }
}

void createMultisampledRenderToSingleSampledTestsInGroup(tcu::TestCaseGroup *rootGroup,
                                                         PipelineConstructionType pipelineConstructionType)
{
    const auto useESO = isConstructionTypeShaderObject(pipelineConstructionType);

    // Shader objects can only be used with dynamic rendering.
    if (!useESO)
        createMultisampledTestsInGroup(rootGroup, true, pipelineConstructionType, false);

    MovePtr<tcu::TestCaseGroup> dynamicRenderingGroup(
        new tcu::TestCaseGroup(rootGroup->getTestContext(), "dynamic_rendering"));
    createMultisampledTestsInGroup(dynamicRenderingGroup.get(), true, pipelineConstructionType, true);
    rootGroup->addChild(dynamicRenderingGroup.release());
}

void createMultisampledMiscTestsInGroup(tcu::TestCaseGroup *rootGroup,
                                        PipelineConstructionType pipelineConstructionType)
{
    const auto useESO = isConstructionTypeShaderObject(pipelineConstructionType);

    // Shader objects can only be used with dynamic rendering.
    if (!useESO)
        createMultisampledTestsInGroup(rootGroup, false, pipelineConstructionType, false);

    MovePtr<tcu::TestCaseGroup> dynamicRenderingGroup(
        new tcu::TestCaseGroup(rootGroup->getTestContext(), "dynamic_rendering"));
    createMultisampledTestsInGroup(dynamicRenderingGroup.get(), false, pipelineConstructionType, true);
    rootGroup->addChild(dynamicRenderingGroup.release());
}

} // namespace

tcu::TestCaseGroup *createMultisampledRenderToSingleSampledTests(tcu::TestContext &testCtx,
                                                                 vk::PipelineConstructionType pipelineConstructionType)
{
    // Test multisampled rendering to single-sampled framebuffer attachments
    return createTestGroup(testCtx, "multisampled_render_to_single_sampled",
                           createMultisampledRenderToSingleSampledTestsInGroup, pipelineConstructionType);
}

tcu::TestCaseGroup *createMultisampledMiscTests(tcu::TestContext &testCtx,
                                                vk::PipelineConstructionType pipelineConstructionType)
{
    return createTestGroup(testCtx, "misc", createMultisampledMiscTestsInGroup, pipelineConstructionType);
}

} // namespace pipeline
} // namespace vkt
