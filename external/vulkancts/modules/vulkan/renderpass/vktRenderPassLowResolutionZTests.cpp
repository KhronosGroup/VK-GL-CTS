/*-------------------------------------------------------------------------
 * Vulkan Conformance Tests
 * ------------------------
 *
 * Copyright (c) 2026 The Khronos Group Inc.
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
 * \brief Test coverage for depth optimizations like LRZ (Adreno GPUs) and
 * EZ (Broadcom GPUs). Tests are configured as a series of steps that are
 * executed by genetic code in LRZTestInstance.
 *//*--------------------------------------------------------------------*/

#include "vktRenderPassLowResolutionZTests.hpp"
#include "vkPipelineConstructionUtil.hpp"
#include "vktRenderPassTestsUtil.hpp"
#include "tcuTestHierarchyUtil.hpp"
#include "vktTestCase.hpp"

#include "vkBarrierUtil.hpp"
#include "vkBuilderUtil.hpp"
#include "vkImageUtil.hpp"
#include "vkCmdUtil.hpp"

#include "deSharedPtr.hpp"
#include "deRandom.hpp"

#include <type_traits>
#include <functional>
#include <variant>
#include <utility>
#include <string>
#include <array>
#include <cmath>
#include <deque>
#include <set>
#include <map>
#include <cstring>

using namespace vk;

namespace vkt::renderpass
{
namespace
{

// Define all fragment shader variants used in tests
enum class FS
{
    BASIC = 0,
    DEPTH_GREATER,
    DEPTH_LESS,
    DEPTH_UNCHANGED,
    DEPTH_GREATER_OVERRIDE,
    DEPTH_LESS_OVERRIDE,
    WRITE_DEPTH_OVERRIDE,
    EARLY_FRAG_TESTS,
    DISCARD,
    ATOMIC,
    IMAGE_STORE,
    SUBPASS_INPUT_COLOR_ATTACHMENT,
    SUBPASS_INPUT_DS_ATTACHMENT,
    SUBPASS_INPUT_DS_ATTACHMENT_DEPTH_OVERRIDE,
    TEXEL_FETCH_COLOR_ATTACHMENT,
    TEXEL_FETCH_DS_ATTACHMENT,
};

// Helper map to easily get shader name from FS enum
const std::map<FS, std::string> fragShaderToName{
    {FS::BASIC, "basic-frag"},
    {FS::DEPTH_GREATER, "depth-greater-frag"},
    {FS::DEPTH_LESS, "depth-less-frag"},
    {FS::DEPTH_UNCHANGED, "depth-unchanged-frag"},
    {FS::DEPTH_GREATER_OVERRIDE, "depth-greater-override-frag"},
    {FS::DEPTH_LESS_OVERRIDE, "depth-less-override-frag"},
    {FS::WRITE_DEPTH_OVERRIDE, "write-depth-override-frag"},
    {FS::EARLY_FRAG_TESTS, "early-frag-tests-frag"},
    {FS::DISCARD, "discard-frag"},
    {FS::ATOMIC, "atomic-frag"},
    {FS::IMAGE_STORE, "image-store-frag"},
    {FS::SUBPASS_INPUT_COLOR_ATTACHMENT, "subpass-input-color-attachment-frag"},
    {FS::SUBPASS_INPUT_DS_ATTACHMENT, "subpass-input-ds-attachment-frag"},
    {FS::SUBPASS_INPUT_DS_ATTACHMENT_DEPTH_OVERRIDE, "subpass-input-ds-attachment-depth-override-frag"},
    {FS::TEXEL_FETCH_COLOR_ATTACHMENT, "texel-fetch-color-attachment-frag"},
    {FS::TEXEL_FETCH_DS_ATTACHMENT, "texel-fetch-ds-attachment-frag"},
};

// Helper enums to make test steps more readable
enum class Enablement
{
    DISABLE = 0,
    ENABLE
};

using DepthTest   = Enablement;
using DepthWrite  = Enablement;
using StencilTest = Enablement;
using Blend       = Enablement;

enum class DrawMode
{
    FULL_QUAD = 0,
    EVEN_ROWS,
    ODD_ROWS
};

enum class ImageType
{
    COLOR = 0,
    DEPTH_STENCIL
};

enum PipelineCreationFlagsBit
{
    NO_PIPELINE_CREATION_FLAGS = 0,
    USE_ALPHA_TO_COVERAGE      = 1 << 0,
    USE_ATTACHMENT_ACCESS      = 1 << 1,
};

enum class TestStepType
{
    BEGIN_RENDER_PASS = 0,
    END_RENDER_PASS,
    NEXT_SUBPASS,
    SUSPEND_RESUME_RENDERING,
    BIND_PIPELINE,
    DRAW,
    CLEAR_ATTACHMENT,
    CLEAR_IMAGE,
    BLIT,
    BEGIN_SECONDARY,
    END_SECONDARY,
    COPY_BUFFER,
    COPY_IMAGE,
    SET_LAYOUT,
    SET_COLOR_ATTACHMENT_LOCATION, // this step is added automatically in preprocessSteps
    SET_INPUT_ATTACHMENTS,         // this step is added automatically in preprocessSteps
    MEMORY_BARRIER                 // this step is added automatically in preprocessSteps
};

// number of color images
static const uint32_t COLOR_IMAGE_COUNT = 2;

// number of d/s images used in tests
static const uint32_t DEPTH_IMAGE_COUNT = 3;

// number of depth image layers available in first d/s image
static const uint32_t DEPTH_LAYER_COUNT = 3;

// total number of image views used in tests
static const uint32_t IMAGE_VIEWS_COUNT = COLOR_IMAGE_COUNT + 2 * (DEPTH_IMAGE_COUNT + DEPTH_LAYER_COUNT) + 1;

// dimensions of the shared color and depth/stencil images
static const uint32_t IMAGE_SIZE = 1024;

// Define *Data structs to store data relevant for each type of test step

struct BindPipelineData
{
    FS frag;

    DepthTest depthTest;
    DepthWrite depthWrite;
    VkCompareOp depthCompareOp;

    StencilTest stencilTest;
    VkStencilOpState stencilState;

    Blend blend;
    VkColorComponentFlags colorWriteMask;

    uint32_t creationFlags;

    uint32_t colorAttachmentIndex;
    uint32_t inputColorAttachmentIndex;
    uint32_t inputDepthAttachmentIndex;
};

struct BeginRenderPassData
{
    VkAttachmentLoadOp loadOp;
    VkAttachmentStoreOp depthStoreOp;
    float depthClearValue;
    uint32_t stencilClearValue;
    uint32_t depthImageIndex; // if depthImageIndex is non 0 then depthImageLayer is set to 0
    uint32_t depthImageLayer; // specifies which layer of first image should be used for attachment
};

struct AttachmentData
{
    uint32_t colorImageIndex;
    uint32_t depthImageIndex;
};

struct DrawData
{
    // note draw data is also used for cmdPushConstants
    tcu::Vec4 color;
    float depth;
    float height;
    DrawMode mode;
};

struct ClearBlitCopyData
{
    float depth;
    uint32_t depthImageIndex;
    uint32_t depthImageLayer;
};

struct MemoryBarrierData
{
    TestStepType prevStep;
    TestStepType nextStep;
};

struct SetLayoutData
{
    ImageType imageType;
    VkImageLayout newLayout;
    uint32_t depthImageIndex;
};

// Test step represent part of operations done in a test; test consist of multiple steps
using TestStepVariant = std::variant<BeginRenderPassData, AttachmentData, BindPipelineData, DrawData, ClearBlitCopyData,
                                     MemoryBarrierData, SetLayoutData>;
struct TestStep
{
    TestStepType type;
    TestStepVariant data;

    TestStep(TestStepType type_, TestStepVariant data_ = {}) : type(type_), data(data_)
    {
    }
};

// Test parameters represent the configuration of a test
struct TestParams
{
    std::string name;
    std::vector<TestStep> stepVect;
};

// Helper functions to create test steps with less boilerplate
namespace StepHelpers
{
static TestStep bindPipeline(VkCompareOp depthCompareOp, FS frag = FS::BASIC, DepthTest depthTest = DepthTest::ENABLE,
                             DepthWrite depthWrite = DepthWrite::ENABLE, StencilTest stencilTest = StencilTest::DISABLE,
                             VkCompareOp stencilCompareOp = VK_COMPARE_OP_GREATER,
                             VkStencilOp stencilPassOp    = VK_STENCIL_OP_ZERO,
                             VkStencilOp stencilFailOp    = VK_STENCIL_OP_ZERO,
                             VkStencilOp depthFailOp = VK_STENCIL_OP_ZERO, uint32_t stencilCompareMask = 0xFF,
                             uint32_t stencilWriteMask = 0xFF, uint32_t stencilReference = 0,
                             Blend blend = Blend::DISABLE, VkColorComponentFlags colorWriteMask = 0xF,
                             uint32_t creationFlags = NO_PIPELINE_CREATION_FLAGS, uint32_t colorAttachmentIndex = 0,
                             uint32_t inputColorAttachmentIndex = VK_ATTACHMENT_UNUSED,
                             uint32_t inputDepthAttachmentIndex = VK_ATTACHMENT_UNUSED)
{
    return {TestStepType::BIND_PIPELINE,
            BindPipelineData{frag, depthTest, depthWrite, depthCompareOp, stencilTest,
                             VkStencilOpState{stencilFailOp, stencilPassOp, depthFailOp, stencilCompareOp,
                                              stencilCompareMask, stencilWriteMask, stencilReference},
                             blend, colorWriteMask, creationFlags, colorAttachmentIndex, inputColorAttachmentIndex,
                             inputDepthAttachmentIndex}};
}

static TestStep bindBlendPipeline(VkCompareOp depthCompareOp, DepthWrite depthWrite, Blend blend,
                                  VkColorComponentFlags colorWriteMask = 0xF,
                                  uint32_t creationFlags               = NO_PIPELINE_CREATION_FLAGS)
{
    return {TestStepType::BIND_PIPELINE,
            BindPipelineData{FS::BASIC, DepthTest::ENABLE, depthWrite, depthCompareOp, StencilTest::DISABLE,
                             VkStencilOpState{}, blend, colorWriteMask, creationFlags, 0, VK_ATTACHMENT_UNUSED,
                             VK_ATTACHMENT_UNUSED}};
}

static TestStep bindInputPipeline(VkCompareOp depthCompareOp, FS frag = FS::BASIC,
                                  DepthTest depthTest = DepthTest::ENABLE, DepthWrite depthWrite = DepthWrite::ENABLE,
                                  uint32_t colorAttachmentIndex      = 0,
                                  uint32_t inputColorAttachmentIndex = VK_ATTACHMENT_UNUSED,
                                  uint32_t inputDepthAttachmentIndex = VK_ATTACHMENT_UNUSED)
{
    return {TestStepType::BIND_PIPELINE,
            BindPipelineData{frag, depthTest, depthWrite, depthCompareOp, StencilTest::DISABLE, VkStencilOpState{},
                             Blend::DISABLE, 0xF, NO_PIPELINE_CREATION_FLAGS, colorAttachmentIndex,
                             inputColorAttachmentIndex, inputDepthAttachmentIndex}};
}

static TestStep beginRenderPass(VkAttachmentLoadOp loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR, float depthClearValue = 1.0f,
                                VkAttachmentStoreOp depthStoreOp = VK_ATTACHMENT_STORE_OP_STORE,
                                uint32_t stencilClearValue = 0, uint32_t depthImageIndex = 0,
                                uint32_t depthImageLayer = 0)
{
    DE_ASSERT(depthImageIndex < DEPTH_IMAGE_COUNT);
    DE_ASSERT(depthImageLayer < DEPTH_LAYER_COUNT);

    if (depthImageIndex)
        depthImageLayer = 0;

    return {TestStepType::BEGIN_RENDER_PASS, BeginRenderPassData{loadOp, depthStoreOp, depthClearValue,
                                                                 stencilClearValue, depthImageIndex, depthImageLayer}};
}

static TestStep nextSubpass()
{
    return {TestStepType::NEXT_SUBPASS};
}

static TestStep endRenderPass(void)
{
    return {TestStepType::END_RENDER_PASS};
}

static TestStep suspendResumeRendering(void)
{
    // note: this step applies only to dynamic rendering tests
    return {TestStepType::SUSPEND_RESUME_RENDERING};
}

static TestStep draw(tcu::Vec4 color, float depth, DrawMode mode = DrawMode::FULL_QUAD)
{
    return {TestStepType::DRAW, DrawData{color, depth, 1.0f, mode}};
}

static TestStep clearDepthAttachment(float depth)
{
    return {TestStepType::CLEAR_ATTACHMENT, ClearBlitCopyData{depth}};
}

static TestStep clearDepthImage(float depth)
{
    return {TestStepType::CLEAR_IMAGE, ClearBlitCopyData{depth}};
}

static TestStep blitDepth(float depth)
{
    return {TestStepType::BLIT, ClearBlitCopyData{depth}};
}

static TestStep copyBuffer(float depth)
{
    return {TestStepType::COPY_BUFFER, ClearBlitCopyData{depth}};
}

static TestStep copyImage(float depth)
{
    return {TestStepType::COPY_IMAGE, ClearBlitCopyData{depth}};
}

static TestStep beginSecondary(void)
{
    return {TestStepType::BEGIN_SECONDARY};
}

static TestStep endSecondary(void)
{
    return {TestStepType::END_SECONDARY};
}

static TestStep setLayout(ImageType imageType, VkImageLayout newLayout, uint32_t depthImageIndex = 0)
{
    return {TestStepType::SET_LAYOUT, SetLayoutData{imageType, newLayout, depthImageIndex}};
}

} // namespace StepHelpers

VkImageCreateInfo makeImageCreateInfo(VkFormat format, uint32_t size, VkImageUsageFlags usage, uint32_t arrayLayers = 1)
{
    VkImageCreateInfo imageCreateInfo = initVulkanStructure();
    imageCreateInfo.imageType         = VK_IMAGE_TYPE_2D;
    imageCreateInfo.format            = format;
    imageCreateInfo.extent            = {size, size, 1};
    imageCreateInfo.mipLevels         = 1;
    imageCreateInfo.arrayLayers       = arrayLayers;
    imageCreateInfo.samples           = VK_SAMPLE_COUNT_1_BIT;
    imageCreateInfo.usage             = usage;
    return imageCreateInfo;
}

// Tests operate on large images; to avoid recreating images for each instance, share them.
struct SharedData : public tcu::SharedResourceBase
{
    const VkFormat colorFormat       = VK_FORMAT_R8G8B8A8_UNORM;
    VkFormat depthStencilFormat      = VK_FORMAT_D24_UNORM_S8_UINT;
    const VkDeviceSize outBufferSize = 2 * sizeof(tcu::Vec4) + 2 * sizeof(uint32_t);

    std::shared_ptr<ImageWithMemory> colorImage[COLOR_IMAGE_COUNT];
    std::shared_ptr<ImageWithMemory> depthStencilBuffer[DEPTH_IMAGE_COUNT];
    std::shared_ptr<ImageWithMemory> copyImage;
    std::shared_ptr<ImageWithMemory> storeImage;

    std::shared_ptr<BufferWithMemory> copyBuffer;
    std::shared_ptr<BufferWithMemory> outBuffer;

    // we need to store all views under shared_ptr to make SharedData copyable
    std::shared_ptr<std::array<Move<VkImageView>, IMAGE_VIEWS_COUNT>> imageViewsArrayPtr;

    VkImageView colorViews[COLOR_IMAGE_COUNT];
    VkImageView depthStencilViews[DEPTH_IMAGE_COUNT][DEPTH_LAYER_COUNT];
    VkImageView depthViews[DEPTH_IMAGE_COUNT][DEPTH_LAYER_COUNT];
    VkImageView storeView;

    void setup(Context &context, uint32_t imageSize);
    void reset() override
    {
        for (uint32_t i = 0; i < COLOR_IMAGE_COUNT; ++i)
            colorImage[i].reset();
        copyImage.reset();
        storeImage.reset();
        copyBuffer.reset();
        outBuffer.reset();
        imageViewsArrayPtr.reset();
        for (uint32_t i = 0; i < DEPTH_IMAGE_COUNT; ++i)
            depthStencilBuffer[i].reset();
    }
};

void SharedData::setup(Context &context, uint32_t imageSize)
{
    // setup shared data only once
    if (colorImage[0])
        return;

    const auto &vki           = context.getInstanceInterface();
    const auto physicalDevice = context.getPhysicalDevice();
    const auto &vk            = context.getDeviceInterface();
    auto device               = context.getDevice();
    auto &allocator           = context.getDefaultAllocator();

    auto colorIsr = makeImageSubresourceRange(VK_IMAGE_ASPECT_COLOR_BIT, 0u, 1u, 0u, 1u);
    auto dsIsr    = makeImageSubresourceRange(VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT, 0u, 1u, 0u, 1u);
    auto depthIsr = makeImageSubresourceRange(VK_IMAGE_ASPECT_DEPTH_BIT, 0u, 1u, 0u, 1u);

    // define helper functions for cleaner code
    auto makeIWM = [&vk, device, &allocator](const VkImageCreateInfo &ici, MemoryRequirement memReq)
    { return std::make_shared<ImageWithMemory>(vk, device, allocator, ici, memReq); };
    auto makeIV = [&vk, device](VkImage image, VkFormat format, const VkImageSubresourceRange &subresourceRange)
    { return makeImageView(vk, device, image, VK_IMAGE_VIEW_TYPE_2D, format, subresourceRange); };
    auto makeBWM = [&vk, device, &allocator](const VkBufferCreateInfo &bci)
    { return std::make_shared<BufferWithMemory>(vk, device, allocator, bci, MemoryRequirement::HostVisible); };

    // check which of required DS formats is supported
    VkFormatProperties formatProperties;
    VkFormatFeatureFlags feature = VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT;
    vki.getPhysicalDeviceFormatProperties(physicalDevice, depthStencilFormat, &formatProperties);
    if ((formatProperties.optimalTilingFeatures & feature) != feature)
    {
        depthStencilFormat = VK_FORMAT_D32_SFLOAT_S8_UINT;
        vki.getPhysicalDeviceFormatProperties(physicalDevice, depthStencilFormat, &formatProperties);
    }

    VkImageUsageFlags imageUsage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | //
                                   VK_IMAGE_USAGE_INPUT_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;

    // if format supports transfer destination add it to usage as some tests need it
    feature = VK_FORMAT_FEATURE_TRANSFER_DST_BIT;
    if (formatProperties.optimalTilingFeatures & feature)
        imageUsage |= VK_IMAGE_USAGE_TRANSFER_DST_BIT;

#ifndef CTS_USES_VULKANSC
    const bool isFeedbackLoopLayoutSupported =
        context.isDeviceFunctionalitySupported("VK_EXT_attachment_feedback_loop_layout");

    if (isFeedbackLoopLayoutSupported)
        imageUsage |= VK_IMAGE_USAGE_ATTACHMENT_FEEDBACK_LOOP_BIT_EXT;
#endif

    // define images for depth/stencil attachment (first one hase <DEPTH_LAYER_COUNT> layers)
    auto dsCreateInfo = makeImageCreateInfo(depthStencilFormat, imageSize, imageUsage, DEPTH_LAYER_COUNT);
    for (uint32_t i = 0; i < DEPTH_IMAGE_COUNT; ++i)
    {
        depthStencilBuffer[i] = makeIWM(dsCreateInfo, MemoryRequirement::Any);

        // all images except the first one have one layer, to not increase complexity unnecessarily
        dsCreateInfo.arrayLayers = 1;
    }

    uint32_t imageViewIndex = 0;
    imageViewsArrayPtr      = std::make_shared<std::array<Move<VkImageView>, IMAGE_VIEWS_COUNT>>();

    // define image view for layer 0 of each of depth/stencil image
    for (uint32_t i = 0; i < DEPTH_IMAGE_COUNT; i++)
    {
        auto dsImage = **depthStencilBuffer[i];

        auto view                              = makeIV(dsImage, depthStencilFormat, dsIsr);
        imageViewsArrayPtr->at(imageViewIndex) = view;
        depthStencilViews[i][0]                = *imageViewsArrayPtr->at(imageViewIndex++);

        view                                   = makeIV(dsImage, depthStencilFormat, depthIsr);
        imageViewsArrayPtr->at(imageViewIndex) = view;
        depthViews[i][0]                       = *imageViewsArrayPtr->at(imageViewIndex++);
    }

    // define image view for each layer of first depth/stencil image (we omit first layer as we created view for it)
    VkImage dsImage = **depthStencilBuffer[0];
    for (uint32_t i = 1; i < DEPTH_LAYER_COUNT; i++)
    {
        dsIsr.baseArrayLayer    = i;
        depthIsr.baseArrayLayer = i;

        auto view                              = makeIV(dsImage, depthStencilFormat, dsIsr);
        imageViewsArrayPtr->at(imageViewIndex) = view;
        depthStencilViews[0][i]                = *imageViewsArrayPtr->at(imageViewIndex++);

        view                                   = makeIV(dsImage, depthStencilFormat, depthIsr);
        imageViewsArrayPtr->at(imageViewIndex) = view;
        depthViews[0][i]                       = *imageViewsArrayPtr->at(imageViewIndex++);
    }
    dsIsr.baseArrayLayer    = 0;
    depthIsr.baseArrayLayer = 0;

    // define image for color attachment
    imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_INPUT_ATTACHMENT_BIT |
                 VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
#ifndef CTS_USES_VULKANSC
    if (isFeedbackLoopLayoutSupported)
        imageUsage |= VK_IMAGE_USAGE_ATTACHMENT_FEEDBACK_LOOP_BIT_EXT;
#endif

    auto colorCreateInfo = makeImageCreateInfo(colorFormat, imageSize, imageUsage, 1);
    for (uint32_t i = 0; i < COLOR_IMAGE_COUNT; i++)
    {
        colorImage[i] = makeIWM(colorCreateInfo, MemoryRequirement::Any);

        auto view                              = makeIV(**colorImage[i], colorFormat, colorIsr);
        imageViewsArrayPtr->at(imageViewIndex) = view;
        colorViews[i]                          = *imageViewsArrayPtr->at(imageViewIndex++);
    }

    // define image for copy operations
    dsCreateInfo.usage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    copyImage          = makeIWM(dsCreateInfo, MemoryRequirement::Any);

    // define image for store operations
    imageUsage           = VK_IMAGE_USAGE_STORAGE_BIT;
    auto storeCreateInfo = makeImageCreateInfo(colorFormat, 4, imageUsage, 1);
    storeImage           = makeIWM(storeCreateInfo, MemoryRequirement::Any);

    auto view                              = makeIV(**storeImage, colorFormat, colorIsr);
    imageViewsArrayPtr->at(imageViewIndex) = view;
    storeView                              = *imageViewsArrayPtr->at(imageViewIndex++);

    // define buffer for copy operations
    auto bufferUsage                = VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
    const uint32_t copyBufferSize   = imageSize * imageSize * 5; // enough to store data for D32_SFLOAT_S8_UINT
    const auto copyBufferCreateInfo = makeBufferCreateInfo(copyBufferSize, bufferUsage);

    copyBuffer = makeBWM(copyBufferCreateInfo);

    // define buffer used for cases with atomic operations and for verification with compute shader
    bufferUsage |= VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
    const auto outBufferCreateInfo = makeBufferCreateInfo(outBufferSize, bufferUsage);
    outBuffer                      = makeBWM(outBufferCreateInfo);
}

class LRZTestInstance : public vkt::TestInstance
{
public:
    LRZTestInstance(Context &context, const TestParams &testParams, const SharedGroupParams groupParams,
                    SharedData &sharedData);
    virtual ~LRZTestInstance(void) = default;

    virtual tcu::TestStatus iterate(void) override;

protected:
    struct FramebufferState
    {
        tcu::Vec4 color[COLOR_IMAGE_COUNT];
        float depth[DEPTH_IMAGE_COUNT][DEPTH_LAYER_COUNT];
        uint32_t stencil;
    };

    struct SubpassInfo
    {
        FS frag;
        bool useAttachmentAccess;

        SubpassInfo(FS fs) : frag(fs), useAttachmentAccess(false)
        {
        }
    };

    struct RenderingResources
    {
        Move<VkRenderPass> renderPass;
        Move<VkFramebuffer> framebuffer;
        uint32_t colorAttachmentCount;
        std::vector<SubpassInfo> subpassInfoVect;

        RenderingResources(uint32_t cAttachmentCount, std::vector<SubpassInfo> &subpassIVect)
            : colorAttachmentCount(cAttachmentCount)
            , subpassInfoVect(std::move(subpassIVect))
        {
        }
        RenderingResources(RenderingResources &&rr)
        {
            renderPass           = rr.renderPass;
            framebuffer          = rr.framebuffer;
            colorAttachmentCount = rr.colorAttachmentCount;
            subpassInfoVect      = std::move(rr.subpassInfoVect);
        }
    };

    struct PipelineBindings
    {
        Move<VkDescriptorSetLayout> descriptorSetLayout;
        std::vector<Move<VkDescriptorSet>> descriptorSetVect;
        PipelineLayoutWrapper pipelineLayout;

        PipelineBindings(void)                                = default;
        PipelineBindings(const PipelineBindings &)            = delete;
        PipelineBindings &operator=(const PipelineBindings &) = delete;
    };

    struct RenderPassConstructionConfiguration
    {
        std::reference_wrapper<const BeginRenderPassData> renderPassDataRef;
        VkImageLayout colorLayout;
        VkImageLayout dsLayout;
        uint32_t renderPassIndex;
    };

    struct RenderPassExecutionConfiguration
    {
        std::reference_wrapper<const RenderingResources> renderingResourcesRef;
        std::reference_wrapper<const BeginRenderPassData> renderPassDataRef;
        VkRect2D renderArea;
        uint32_t flags;
        VkImageLayout colorLayout;
        VkImageLayout dsLayout;
    };

protected:
    void preprocessSteps();

    tcu::Vec4 calculateExpectedColor(uint32_t y) const;
    void simulateDraw(FramebufferState &fb, uint32_t depthImageIndex, uint32_t depthImageLayer,
                      const BindPipelineData &pipeline, const DrawData &dd) const;
    uint32_t applyStencilOp(VkStencilOp op, uint32_t cur, uint32_t ref, uint32_t writeMask) const;

    template <typename T>
    bool doesCompareOpPass(VkCompareOp op, T ref, T val) const;

    void prepareRenderingResources();
    void prepareSampler();
    void prepareGraphicsPipelines();
    void prepareDescriptors();
    void prepareInitialLayoutTransitions();

    std::tuple<VkPipelineStageFlags, VkAccessFlags, VkPipelineStageFlags, VkAccessFlags> getSubpassDependency(
        const std::vector<SubpassInfo> &subpassInfoVect, uint32_t nextSubpassIndex) const;

    template <uint32_t Version>
    Move<VkRenderPass> makeRenderPass(const RenderPassConstructionConfiguration &rpConfig) const;

    void beginRendering(const DeviceInterface &vk, const VkCommandBuffer cmdBuffer,
                        const RenderPassExecutionConfiguration &rpeConfig) const;
    void nextSubpass(const DeviceInterface &vk, const VkCommandBuffer cmdBuffer, //
                     uint32_t renderPassIndex, uint32_t nextSubpassIndex) const;
    void endRendering(const DeviceInterface &vk, const VkCommandBuffer cmdBuffer) const;

private:
    // define subresource ranges for color and depth/stencil attachments
    const VkImageAspectFlags DS_ASPECT      = VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT;
    const VkImageSubresourceRange COLOR_ISR = makeImageSubresourceRange(VK_IMAGE_ASPECT_COLOR_BIT, 0u, 1u, 0u, 1u);
    const VkImageSubresourceRange DS_ISR    = makeImageSubresourceRange(DS_ASPECT, 0u, 1u, 0u, 1u);

private:
    const TestParams &m_testParams;
    GroupParams m_groupParams;
    SharedData &m_sharedData;

    std::deque<TestStep> m_processedStepDeque;

    std::vector<float> m_blitDepthsVect;
    std::vector<int32_t> m_suspendResumeCountPerRenderingVect;

    std::vector<RenderingResources> m_renderingResourcesVect;
    std::vector<GraphicsPipelineWrapper> m_pipelineVect;

    Move<VkDescriptorPool> m_descriptorPool;
    Move<VkSampler> m_sampler;

    std::map<FS, PipelineBindings> m_graphicsBindingMap;
    PipelineBindings m_computeBinding;
    std::vector<std::shared_ptr<ImageWithMemory>> m_blitImagesVect;
    std::vector<VkImageMemoryBarrier> m_layoutTransitionBarriers;

    std::size_t m_numberOfRequiredSecondaryCommandBuffers = 0ULL;

    bool m_useDynamicRendering = false;
    bool m_useCustomSecondary  = false;
    bool m_useSampler          = false;
};

LRZTestInstance::LRZTestInstance(Context &context, const TestParams &testParams, const SharedGroupParams groupParams,
                                 SharedData &sharedData)
    : vkt::TestInstance(context)
    , m_testParams(testParams)
    , m_groupParams(*groupParams)
    , m_sharedData(sharedData)
    , m_useDynamicRendering(groupParams->renderingType == RENDERING_TYPE_DYNAMIC_RENDERING)
{
#ifndef CTS_USES_VULKANSC
    // to increase coverage and reduce redundancy use shader object extension only when it is supported;
    // we try to use SO in DR tests that operate on secondary command buffers
    if (m_context.getShaderObjectFeaturesEXT().shaderObject && m_groupParams.useSecondaryCmdBuffer)
    {
        bool usesImageLoad    = false;
        bool usesSubpassInput = false;

        // do additional checks if we can use shader object extension for this test
        for (const auto &testStep : m_testParams.stepVect)
        {
            if (testStep.type == TestStepType::BIND_PIPELINE)
            {
                const auto &bpd = std::get<BindPipelineData>(testStep.data);
                usesImageLoad |= (bpd.frag == FS::TEXEL_FETCH_COLOR_ATTACHMENT) || //
                                 (bpd.frag == FS::TEXEL_FETCH_DS_ATTACHMENT);

                usesSubpassInput |= (bpd.frag == FS::SUBPASS_INPUT_COLOR_ATTACHMENT) || //
                                    (bpd.frag == FS::SUBPASS_INPUT_DS_ATTACHMENT) ||    //
                                    (bpd.frag == FS::SUBPASS_INPUT_DS_ATTACHMENT_DEPTH_OVERRIDE);
            }
        }

        const auto aflDynamicStateFeatures = m_context.getAttachmentFeedbackLoopDynamicStateFeaturesEXT();
        const bool aflDynamicState         = aflDynamicStateFeatures.attachmentFeedbackLoopDynamicState;

        bool useShaderObject = true;

        // we cannot use shader object extension if test uses image load or subpass input and attachment feedback loop dynamic state is not supported
        if ((usesImageLoad || usesSubpassInput) && !aflDynamicState)
            useShaderObject = false;

        // override pipeline construction type to use shader object extension if possible
        if (useShaderObject)
            m_groupParams.pipelineConstructionType =
                (m_groupParams.secondaryCmdBufferCompletelyContainsDynamicRenderpass) ?
                    PIPELINE_CONSTRUCTION_TYPE_SHADER_OBJECT_UNLINKED_SPIRV :
                    PIPELINE_CONSTRUCTION_TYPE_SHADER_OBJECT_LINKED_BINARY;
    }
#endif // CTS_USES_VULKANSC
}

tcu::TestStatus LRZTestInstance::iterate(void)
{
    const auto &vk        = m_context.getDeviceInterface();
    auto device           = m_context.getDevice();
    auto &allocator       = m_context.getDefaultAllocator();
    auto queue            = m_context.getUniversalQueue();
    auto queueFamilyIndex = m_context.getUniversalQueueFamilyIndex();

    // some test configurations require altering sequence of steps
    // for exmple when rendering should be done in secondary command buffers
    preprocessSteps();

    if (m_useSampler)
        prepareSampler();

    prepareRenderingResources();
    prepareDescriptors();
    prepareGraphicsPipelines();

    // define image create info for blit images
    const VkImageUsageFlags blitImageUsage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    VkImageCreateInfo imageCreateInfo      = makeImageCreateInfo(m_sharedData.depthStencilFormat, 1, blitImageUsage);

    m_blitImagesVect.reserve(m_blitDepthsVect.size());
    for (std::size_t d = 0; d < m_blitDepthsVect.size(); ++d)
        m_blitImagesVect.push_back(
            std::make_shared<ImageWithMemory>(vk, device, allocator, imageCreateInfo, MemoryRequirement::Any));

    prepareInitialLayoutTransitions();

    // calculate expected result for even and odd rows
    BufferWithMemory &outBuffer = *m_sharedData.outBuffer;
    const auto outBufferAlloc   = outBuffer.getAllocation();
    tcu::Vec4 *outBufferData    = static_cast<tcu::Vec4 *>(outBufferAlloc.getHostPtr());
    outBufferData[0]            = calculateExpectedColor(0);
    outBufferData[1]            = calculateExpectedColor(1);

    // at the end of compute buffer we store a flag that indicates if test passed;
    // if compute shader writes 1 to this flag, it means that rendered image was incorrect
    static_cast<uint32_t *>(outBufferAlloc.getHostPtr())[8] = 0u;
    flushAlloc(vk, device, outBufferAlloc);

    // create compute pipeline that will be used to verify rendered image
    const auto &bc = m_context.getBinaryCollection();
    ShaderWrapper cs(vk, device, bc.get("comp"));
    const auto computePipelineLayout = makePipelineLayout(vk, device, *m_computeBinding.descriptorSetLayout);
    const auto computePipeline       = makeComputePipeline(vk, device, *computePipelineLayout, cs.getModule());

    auto cmdPool       = makeCommandPool(vk, device, queueFamilyIndex);
    auto primCmdBuffer = allocateCommandBuffer(vk, device, *cmdPool, VK_COMMAND_BUFFER_LEVEL_PRIMARY);
    std::vector<Move<VkCommandBuffer>> secCmdBufferVect;

    // cmdBuffer is the command buffer to which we currently record rendering commands
    auto cmdBuffer = *primCmdBuffer;

    uint32_t commonRenderingFlags                  = 0;
    VkCommandBufferBeginInfo commandBufBeginParams = initVulkanStructure();
    commandBufBeginParams.flags                    = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;

    VK_CHECK(vk.beginCommandBuffer(cmdBuffer, &commandBufBeginParams));

#ifndef CTS_USES_VULKANSC
    VkCommandBufferInheritanceRenderingInfoKHR inheritanceRenderingInfo = initVulkanStructure();
    VkCommandBufferInheritanceInfo bufferInheritanceInfo = initVulkanStructure(&inheritanceRenderingInfo);

    // if useSecondaryCmdBuffer flag is set then create secondary command buffer and setup InheritanceInfo
    if (m_groupParams.useSecondaryCmdBuffer)
    {
        inheritanceRenderingInfo.colorAttachmentCount    = 1u;
        inheritanceRenderingInfo.pColorAttachmentFormats = &m_sharedData.colorFormat;
        inheritanceRenderingInfo.depthAttachmentFormat   = m_sharedData.depthStencilFormat;
        inheritanceRenderingInfo.stencilAttachmentFormat = m_sharedData.depthStencilFormat;
        inheritanceRenderingInfo.rasterizationSamples    = VK_SAMPLE_COUNT_1_BIT;

        commandBufBeginParams.pInheritanceInfo = &bufferInheritanceInfo;
        if (m_groupParams.secondaryCmdBufferCompletelyContainsDynamicRenderpass)
        {
            inheritanceRenderingInfo.flags = VK_RENDERING_CONTENTS_SECONDARY_COMMAND_BUFFERS_BIT;
        }
        else
        {
            commandBufBeginParams.flags |= VK_COMMAND_BUFFER_USAGE_RENDER_PASS_CONTINUE_BIT;
            commonRenderingFlags = VK_RENDERING_CONTENTS_SECONDARY_COMMAND_BUFFERS_BIT;
            if (m_useCustomSecondary)
                commonRenderingFlags |= VK_RENDERING_CONTENTS_INLINE_BIT_KHR;
        }

        for (size_t i = 0; i < m_numberOfRequiredSecondaryCommandBuffers; ++i)
            secCmdBufferVect.push_back(allocateCommandBuffer(vk, device, *cmdPool, VK_COMMAND_BUFFER_LEVEL_SECONDARY));
    }
#endif // CTS_USES_VULKANSC

    // execute all image layout transitions
    vk.cmdPipelineBarrier(cmdBuffer, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0u, 0u,
                          nullptr, 0u, nullptr, static_cast<uint32_t>(m_layoutTransitionBarriers.size()),
                          m_layoutTransitionBarriers.data());

    // if needed setup all blit images with clear values
    for (size_t i = 0; i < m_blitImagesVect.size(); ++i)
    {
        const auto clearDepth = makeClearDepthStencilValue(m_blitDepthsVect[i], 0);
        vk.cmdClearDepthStencilImage(cmdBuffer, **m_blitImagesVect[i], VK_IMAGE_LAYOUT_GENERAL, &clearDepth, 1,
                                     &DS_ISR);
    }

    // wait for blits to be finished before starting render pass
    const auto postBlitMemoryBarrier =
        makeMemoryBarrier(VK_ACCESS_MEMORY_WRITE_BIT, VK_ACCESS_MEMORY_WRITE_BIT | VK_ACCESS_MEMORY_READ_BIT);
    vk.cmdPipelineBarrier(cmdBuffer, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0u,
                          !m_blitImagesVect.empty(), &postBlitMemoryBarrier, 0u, nullptr, 0u, nullptr);

    uint32_t renderPassIndex = 0;
    uint32_t subpassIndex    = 0;
    uint32_t pipelineIndex   = 0;
    uint32_t blitImageIndex  = 0;
    uint32_t secondaryIndex  = 0;
    const auto isl           = makeImageSubresourceLayers(DS_ISR.aspectMask, 0u, 0, 1);

    BeginRenderPassData emptyBrpd{};
    RenderPassExecutionConfiguration rpeConfig{std::cref(m_renderingResourcesVect[0]), std::cref(emptyBrpd)};
    rpeConfig.colorLayout = VK_IMAGE_LAYOUT_GENERAL;
    rpeConfig.renderArea  = makeRect2D(tcu::UVec2(IMAGE_SIZE));

    VkImageLayout dsImageLayout[DEPTH_IMAGE_COUNT];
    for (uint32_t i = 0; i < DEPTH_IMAGE_COUNT; ++i)
        dsImageLayout[i] = VK_IMAGE_LAYOUT_GENERAL;

    const BeginRenderPassData *currentRenderpassData = nullptr;
    const BindPipelineData *currentPipelineData      = nullptr;

    // execute all test steps in requested order
    for (const auto &testStep : m_processedStepDeque)
    {
        auto currStep = testStep.type;
        if (currStep == TestStepType::BEGIN_RENDER_PASS)
        {
            uint32_t renderingFlag = 0;
            subpassIndex           = 0;

#ifndef CTS_USES_VULKANSC
            if (m_suspendResumeCountPerRenderingVect[renderPassIndex] > 0)
                renderingFlag = VK_RENDERING_SUSPENDING_BIT;
#endif // CTS_USES_VULKANSC

            currentRenderpassData           = std::get_if<BeginRenderPassData>(&testStep.data);
            rpeConfig.renderingResourcesRef = std::cref(m_renderingResourcesVect[renderPassIndex]);
            rpeConfig.renderPassDataRef     = std::cref(*currentRenderpassData);
            rpeConfig.flags                 = commonRenderingFlags | renderingFlag;
            rpeConfig.dsLayout              = dsImageLayout[currentRenderpassData->depthImageIndex];

            beginRendering(vk, cmdBuffer, rpeConfig);
        }
        else if (currStep == TestStepType::NEXT_SUBPASS)
        {
            nextSubpass(vk, cmdBuffer, renderPassIndex, ++subpassIndex);
        }
        else if (currStep == TestStepType::END_RENDER_PASS)
        {
            endRendering(vk, cmdBuffer);
            currentRenderpassData = nullptr;
            ++renderPassIndex;
        }
        else if (currStep == TestStepType::SUSPEND_RESUME_RENDERING)
        {
#ifndef CTS_USES_VULKANSC
            DE_ASSERT(currentRenderpassData);

            rpeConfig.flags = VK_RENDERING_RESUMING_BIT;

            // if this render pass will be suspended once again then we need to also add suspending flag
            if (m_suspendResumeCountPerRenderingVect[renderPassIndex] > 1)
                rpeConfig.flags |= VK_RENDERING_SUSPENDING_BIT;
            --m_suspendResumeCountPerRenderingVect[renderPassIndex];

            endRendering(vk, cmdBuffer);
            beginRendering(vk, cmdBuffer, rpeConfig);
#endif // CTS_USES_VULKANSC
        }
        else if (currStep == TestStepType::SET_COLOR_ATTACHMENT_LOCATION)
        {
#ifndef CTS_USES_VULKANSC
            auto *ad = std::get_if<AttachmentData>(&testStep.data);

            std::array<uint32_t, COLOR_IMAGE_COUNT> colorAttachmentLocations;
            colorAttachmentLocations.fill(VK_ATTACHMENT_UNUSED);
            colorAttachmentLocations[ad->colorImageIndex] = 0;

            VkRenderingAttachmentLocationInfoKHR locationInfo = initVulkanStructure();
            locationInfo.colorAttachmentCount      = m_renderingResourcesVect[renderPassIndex].colorAttachmentCount;
            locationInfo.pColorAttachmentLocations = colorAttachmentLocations.data();

            vk.cmdSetRenderingAttachmentLocations(cmdBuffer, &locationInfo);
#endif
        }
        else if (currStep == TestStepType::SET_INPUT_ATTACHMENTS)
        {
#ifndef CTS_USES_VULKANSC
            auto *ad             = std::get_if<AttachmentData>(&testStep.data);
            auto inputColorIndex = ad->colorImageIndex;

            auto colorAttachmentCount = m_renderingResourcesVect[renderPassIndex].colorAttachmentCount;
            std::array<uint32_t, COLOR_IMAGE_COUNT> colorAttachmentInputIndices;
            colorAttachmentInputIndices.fill(VK_ATTACHMENT_UNUSED);
            if (inputColorIndex < COLOR_IMAGE_COUNT)
                colorAttachmentInputIndices[inputColorIndex] = 0;

            VkRenderingInputAttachmentIndexInfoKHR inputAttachmentIndexInfo = initVulkanStructure();
            inputAttachmentIndexInfo.colorAttachmentCount                   = colorAttachmentCount;
            inputAttachmentIndexInfo.pColorAttachmentInputIndices           = colorAttachmentInputIndices.data();
            inputAttachmentIndexInfo.pDepthInputAttachmentIndex             = &ad->depthImageIndex;

            vk.cmdSetRenderingInputAttachmentIndices(cmdBuffer, &inputAttachmentIndexInfo);
#endif
        }
        else if (currStep == TestStepType::BIND_PIPELINE)
        {
            currentPipelineData = std::get_if<BindPipelineData>(&testStep.data);
            m_pipelineVect[pipelineIndex++].bind(cmdBuffer);
        }
        else if (currStep == TestStepType::DRAW)
        {
            auto dd                  = std::get<DrawData>(testStep.data);
            dd.height                = static_cast<float>(IMAGE_SIZE);
            const auto frag          = currentPipelineData->frag;
            const auto &gpb          = m_graphicsBindingMap.at(frag);
            const auto vfShaderState = VK_SHADER_STAGE_FRAGMENT_BIT | VK_SHADER_STAGE_VERTEX_BIT;
            vk.cmdPushConstants(cmdBuffer, *gpb.pipelineLayout, vfShaderState, 0u, sizeof(DrawData), &dd);

            if (!gpb.descriptorSetVect.empty())
            {
                const auto bp                 = VK_PIPELINE_BIND_POINT_GRAPHICS;
                VkDescriptorSet descriptorSet = *gpb.descriptorSetVect[0];

                // if there are more than one descriptor sets, then we need to select the correct one
                if (gpb.descriptorSetVect.size() > 1)
                {
                    const auto icai = currentPipelineData->inputColorAttachmentIndex;
                    if ((frag == FS::SUBPASS_INPUT_COLOR_ATTACHMENT) && (icai < gpb.descriptorSetVect.size()))
                        descriptorSet = *gpb.descriptorSetVect[icai];
                }
                vk.cmdBindDescriptorSets(cmdBuffer, bp, *gpb.pipelineLayout, 0u, 1, &descriptorSet, 0u, nullptr);
            }

            uint32_t ininstanceCount = (dd.mode == DrawMode::FULL_QUAD) ? 1u : (IMAGE_SIZE / 2u);
            vk.cmdDraw(cmdBuffer, 4u, ininstanceCount, 0u, 0u);
        }
        else if (currStep == TestStepType::BEGIN_SECONDARY)
        {
            // begin recording secondary command buffer
            cmdBuffer = *secCmdBufferVect[secondaryIndex];
            VK_CHECK(vk.beginCommandBuffer(cmdBuffer, &commandBufBeginParams));
        }
        else if (currStep == TestStepType::END_SECONDARY)
        {
            // end recording secondary command buffer
            endCommandBuffer(vk, cmdBuffer);
            cmdBuffer = *primCmdBuffer;
            vk.cmdExecuteCommands(cmdBuffer, 1u, &*secCmdBufferVect[secondaryIndex++]);
        }
        else if (currStep == TestStepType::SET_LAYOUT)
        {
            auto sld                     = std::get<SetLayoutData>(testStep.data);
            bool isColorImage            = (sld.imageType == ImageType::COLOR);
            auto image                   = **m_sharedData.colorImage[0];
            const auto &subresourceRange = isColorImage ? COLOR_ISR : DS_ISR;
            VkImageLayout oldLayout      = rpeConfig.colorLayout;

            if (isColorImage)
                rpeConfig.colorLayout = sld.newLayout;
            else
            {
                image                              = **m_sharedData.depthStencilBuffer[sld.depthImageIndex];
                oldLayout                          = dsImageLayout[sld.depthImageIndex];
                dsImageLayout[sld.depthImageIndex] = sld.newLayout;
            }

            auto access  = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
            auto barrier = makeImageMemoryBarrier(access, access, oldLayout, sld.newLayout, image, subresourceRange);
            auto stage   = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
            vk.cmdPipelineBarrier(cmdBuffer, stage, stage, 0u, 0u, nullptr, 0u, nullptr, 1u, &barrier);
        }
        else if (currStep == TestStepType::MEMORY_BARRIER)
        {
            // barrier step should not be called inside render pass
            DE_ASSERT(!currentRenderpassData);

            // by default assume barrier betwean two render passes
            auto srcStage = VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT |
                            VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
            VkAccessFlags srcAccess = VK_ACCESS_MEMORY_WRITE_BIT;
            auto dstStage           = srcStage;
            auto dstAccess          = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;

            auto &bd = std::get<MemoryBarrierData>(testStep.data);
            if ((bd.prevStep == TestStepType::CLEAR_IMAGE) || (bd.prevStep == TestStepType::BLIT) ||
                (bd.prevStep == TestStepType::COPY_BUFFER) || (bd.prevStep == TestStepType::COPY_IMAGE))
            {
                srcStage  = VK_PIPELINE_STAGE_TRANSFER_BIT;
                srcAccess = VK_ACCESS_MEMORY_WRITE_BIT;
            }

            if ((bd.nextStep == TestStepType::CLEAR_IMAGE) || (bd.nextStep == TestStepType::BLIT) ||
                (bd.nextStep == TestStepType::COPY_BUFFER) || (bd.nextStep == TestStepType::COPY_IMAGE))
            {
                dstStage  = VK_PIPELINE_STAGE_TRANSFER_BIT;
                dstAccess = VK_ACCESS_MEMORY_WRITE_BIT;
            }

            const auto memoryBarrier = makeMemoryBarrier(srcAccess, dstAccess);
            vk.cmdPipelineBarrier(cmdBuffer, srcStage, dstStage, 0u, 1, &memoryBarrier, 0u, nullptr, 0u, nullptr);
        }
        else if (currStep == TestStepType::CLEAR_ATTACHMENT)
        {
            auto cd = std::get<ClearBlitCopyData>(testStep.data);
            const VkClearRect clearRect{rpeConfig.renderArea, 0u, 1u};
            const auto clearValue = makeClearValueDepthStencil(cd.depth, 0);
            const VkClearAttachment clearAttachment{DS_ISR.aspectMask, 0u, clearValue};
            vk.cmdClearAttachments(cmdBuffer, 1, &clearAttachment, 1, &clearRect);
        }
        else if (currStep == TestStepType::CLEAR_IMAGE)
        {
            DE_ASSERT(cmdBuffer == *primCmdBuffer);
            auto cd                  = std::get<ClearBlitCopyData>(testStep.data);
            const auto clearValue    = makeClearValueDepthStencil(cd.depth, 0);
            auto &depthStencilBuffer = *m_sharedData.depthStencilBuffer[cd.depthImageIndex];
            auto dsIsr               = DS_ISR;
            dsIsr.baseArrayLayer     = cd.depthImageLayer;
            vk.cmdClearDepthStencilImage(cmdBuffer, *depthStencilBuffer, dsImageLayout[cd.depthImageIndex],
                                         &clearValue.depthStencil, 1, &dsIsr);
        }
        else if (currStep == TestStepType::BLIT)
        {
            DE_ASSERT(cmdBuffer == *primCmdBuffer);
            auto cd                  = std::get<ClearBlitCopyData>(testStep.data);
            auto &depthStencilBuffer = *m_sharedData.depthStencilBuffer[cd.depthImageIndex];

            VkImageBlit blitRegion{isl, {{}, {1, 1, 1}}, isl, {{}, {(int32_t)IMAGE_SIZE, (int32_t)IMAGE_SIZE, 1}}};
            blitRegion.dstSubresource.baseArrayLayer = cd.depthImageLayer;

            vk.cmdBlitImage(cmdBuffer, **m_blitImagesVect[blitImageIndex++], VK_IMAGE_LAYOUT_GENERAL,
                            *depthStencilBuffer, dsImageLayout[cd.depthImageIndex], 1, &blitRegion, VK_FILTER_NEAREST);
        }
        else if (currStep == TestStepType::COPY_BUFFER)
        {
            auto cd                 = std::get<ClearBlitCopyData>(testStep.data);
            auto depthStencilBuffer = **m_sharedData.depthStencilBuffer[cd.depthImageIndex];
            auto copyImage          = **m_sharedData.copyImage;
            auto copyBuffer         = **m_sharedData.copyBuffer;

            // wait for previous operations on copyImage to be finished
            auto imageBarrier =
                makeImageMemoryBarrier(VK_ACCESS_MEMORY_READ_BIT, VK_ACCESS_MEMORY_WRITE_BIT, VK_IMAGE_LAYOUT_GENERAL,
                                       VK_IMAGE_LAYOUT_GENERAL, copyImage, DS_ISR);
            vk.cmdPipelineBarrier(cmdBuffer, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0u, 0u,
                                  nullptr, 0u, nullptr, 1u, &imageBarrier);

            // there is no easy way to clear buffer with specific depth values so we do that via image
            // and set it to specified depth value first and then copy whole image to buffer
            const auto clearValue = makeClearValueDepthStencil(cd.depth, 0);
            vk.cmdClearDepthStencilImage(cmdBuffer, copyImage, VK_IMAGE_LAYOUT_GENERAL, &clearValue.depthStencil, 1,
                                         &DS_ISR);

            // wait for clear
            imageBarrier.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT;
            imageBarrier.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT;
            vk.cmdPipelineBarrier(cmdBuffer, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0u, 0u,
                                  nullptr, 0u, nullptr, 1u, &imageBarrier);

            // copy image to buffer
            auto imageCopy                        = makeBufferImageCopy({IMAGE_SIZE, IMAGE_SIZE, 1}, isl);
            imageCopy.imageSubresource.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT;
            vk.cmdCopyImageToBuffer(cmdBuffer, copyImage, VK_IMAGE_LAYOUT_GENERAL, copyBuffer, 1, &imageCopy);

            // make sure that data is in copyBuffer and also that previous operations on depthStencilBuffer are finished
            auto bufferBarrier = makeMemoryBarrier(VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT,
                                                   VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT);
            vk.cmdPipelineBarrier(cmdBuffer, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0u, 1u,
                                  &bufferBarrier, 0u, nullptr, 0u, nullptr);

            // copy buffer back to depth image
            imageCopy.imageSubresource.baseArrayLayer = cd.depthImageLayer;
            vk.cmdCopyBufferToImage(cmdBuffer, copyBuffer, depthStencilBuffer, VK_IMAGE_LAYOUT_GENERAL, 1, &imageCopy);
        }
        else if (currStep == TestStepType::COPY_IMAGE)
        {
            auto cd                 = std::get<ClearBlitCopyData>(testStep.data);
            auto depthStencilBuffer = **m_sharedData.depthStencilBuffer[cd.depthImageIndex];
            auto copyImage          = **m_sharedData.copyImage;

            VkImageCopy imageCopy{isl, {}, isl, {}, {IMAGE_SIZE, IMAGE_SIZE, 1}};
            imageCopy.dstSubresource.baseArrayLayer = cd.depthImageLayer;

            // wait for previous operations on copyImage to be finished
            auto imageBarrier =
                makeImageMemoryBarrier(VK_ACCESS_MEMORY_READ_BIT, VK_ACCESS_MEMORY_WRITE_BIT, VK_IMAGE_LAYOUT_GENERAL,
                                       VK_IMAGE_LAYOUT_GENERAL, copyImage, DS_ISR);
            vk.cmdPipelineBarrier(cmdBuffer, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0u, 0U,
                                  nullptr, 0u, nullptr, 1u, &imageBarrier);

            // set copy image to specified depth value
            const auto clearValue = makeClearValueDepthStencil(cd.depth, 0);
            vk.cmdClearDepthStencilImage(cmdBuffer, copyImage, VK_IMAGE_LAYOUT_GENERAL, &clearValue.depthStencil, 1,
                                         &DS_ISR);

            // make sure that data is in copyImage and also that previous operations on depthStencilBuffer are finished
            auto bufferBarrier = makeMemoryBarrier(VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT,
                                                   VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT);
            vk.cmdPipelineBarrier(cmdBuffer, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0u, 1u,
                                  &bufferBarrier, 0u, nullptr, 0u, nullptr);

            // copy image to depth image
            vk.cmdCopyImage(cmdBuffer, **m_sharedData.copyImage, VK_IMAGE_LAYOUT_GENERAL, depthStencilBuffer,
                            VK_IMAGE_LAYOUT_GENERAL, 1, &imageCopy);
        }
        else
            DE_ASSERT(false); // missing implementation for other test step types
    }

    // wait for all rendering to be finished
    const auto postRenderMemoryBarrier = makeMemoryBarrier(VK_ACCESS_MEMORY_WRITE_BIT, VK_ACCESS_MEMORY_READ_BIT);
    vk.cmdPipelineBarrier(cmdBuffer, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                          VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1, &postRenderMemoryBarrier, 0, nullptr, 0, nullptr);

    // dispatch verification compute shader
    auto bp = VK_PIPELINE_BIND_POINT_COMPUTE;
    vk.cmdBindPipeline(cmdBuffer, bp, *computePipeline);
    vk.cmdBindDescriptorSets(cmdBuffer, bp, *computePipelineLayout, 0u, 1u, &*m_computeBinding.descriptorSetVect[0], 0u,
                             nullptr);
    vk.cmdDispatch(cmdBuffer, IMAGE_SIZE, IMAGE_SIZE, 1);

    // copy rendered image to host visible buffer so we can display it if the test fails
    tcu::IVec2 imageSize(IMAGE_SIZE, IMAGE_SIZE);
    copyImageToBuffer(vk, cmdBuffer, **m_sharedData.colorImage[0], **m_sharedData.copyBuffer, imageSize,
                      VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_IMAGE_LAYOUT_GENERAL);

    endCommandBuffer(vk, cmdBuffer);
    submitCommandsAndWait(vk, device, queue, *primCmdBuffer);

    // verify result
    const Allocation &bufferAllocation = outBuffer.getAllocation();
    invalidateAlloc(vk, device, bufferAllocation);

    // get ninth value from compute buffer, which indicate whether test failed (0 means pass, 1 means fail)
    uint32_t *inOutData = static_cast<uint32_t *>(bufferAllocation.getHostPtr());
    if (inOutData[8] == 0)
        return tcu::TestStatus::pass("Pass");

    // log image if test failed
    const Allocation &imageAllocation = m_sharedData.copyBuffer->getAllocation();
    invalidateAlloc(vk, device, imageAllocation);
    tcu::PixelBufferAccess resultAccess(mapVkFormat(m_sharedData.colorFormat), IMAGE_SIZE, IMAGE_SIZE, 1,
                                        imageAllocation.getHostPtr());
    m_context.getTestContext().getLog() << tcu::TestLog::Image("Result", "", resultAccess);

    return tcu::TestStatus::fail("Fail");
}

void LRZTestInstance::preprocessSteps()
{
    uint32_t pipelineCount            = 0;
    uint32_t renderPassCount          = 0;
    uint32_t customSuspendResumeCount = 0;

    bool renderingFullyInSecondaries     = false;
    bool renderingPartiallyInSecondaries = false;

    if (m_groupParams.useSecondaryCmdBuffer)
    {
        renderingFullyInSecondaries     = m_groupParams.secondaryCmdBufferCompletelyContainsDynamicRenderpass;
        renderingPartiallyInSecondaries = !renderingFullyInSecondaries;
    }

    // gather required information from test steps
    for (const auto &testStep : m_testParams.stepVect)
    {
        auto currStep = testStep.type;
        if (currStep == TestStepType::BLIT)
        {
            // memorize depth values used in blit steps - we need to create additional images for them
            m_blitDepthsVect.push_back(std::get<ClearBlitCopyData>(testStep.data).depth);
            continue;
        }
        if (currStep == TestStepType::BEGIN_RENDER_PASS)
        {
            ++renderPassCount;
            continue;
        }
        if (currStep == TestStepType::END_RENDER_PASS)
        {
            // memorize rendering flags for each render pass (needed for custom suspend/resume)
            m_suspendResumeCountPerRenderingVect.push_back(customSuspendResumeCount);
            customSuspendResumeCount = 0;
            continue;
        }
        if (currStep == TestStepType::SUSPEND_RESUME_RENDERING)
        {
            // memorize rendering suspending/resuming steps only when dynamic
            // rendering and it is not partially contained in secondaries
            customSuspendResumeCount += (m_useDynamicRendering && !renderingPartiallyInSecondaries);
            continue;
        }
        if (currStep == TestStepType::BEGIN_SECONDARY)
        {
            ++m_numberOfRequiredSecondaryCommandBuffers;
            m_useCustomSecondary            = true;
            renderingFullyInSecondaries     = false;
            renderingPartiallyInSecondaries = false;
            continue;
        }

        // we are now only interested in bind pipeline steps
        if (currStep != TestStepType::BIND_PIPELINE)
            continue;

        const auto frag = std::get<BindPipelineData>(testStep.data).frag;
        m_graphicsBindingMap.try_emplace(frag);
        if ((frag == FS::TEXEL_FETCH_COLOR_ATTACHMENT) || (frag == FS::TEXEL_FETCH_DS_ATTACHMENT))
            m_useSampler = true;

        ++pipelineCount;
    }

    uint32_t colorAttachmentIndex      = 0;
    uint32_t inputColorAttachmentIndex = VK_ATTACHMENT_UNUSED;
    uint32_t inputDepthAttachmentIndex = VK_ATTACHMENT_UNUSED;

    m_renderingResourcesVect.reserve(renderPassCount);
    m_pipelineVect.reserve(pipelineCount);

    // when rendering is fully or partially in secondary command buffers,
    // we need one secondary command buffer per renderpass
    if (renderingFullyInSecondaries || renderingPartiallyInSecondaries)
        m_numberOfRequiredSecondaryCommandBuffers = renderPassCount;

    // define variable that will store previous step
    auto prevStep = TestStepType::MEMORY_BARRIER;

    // insert/remove some test steps depending on test configuration
    for (const auto &testStep : m_testParams.stepVect)
    {
        auto currStep       = testStep.type;
        auto addToStepDeque = true;

        if (currStep == TestStepType::BEGIN_RENDER_PASS)
        {
            // insert additional barrier step if previus step was renderpass, clear, blit or copy
            if ((prevStep == TestStepType::END_RENDER_PASS) || (prevStep == TestStepType::BLIT) ||
                (prevStep == TestStepType::CLEAR_IMAGE) || (prevStep == TestStepType::COPY_BUFFER) ||
                (prevStep == TestStepType::COPY_IMAGE))
                m_processedStepDeque.emplace_back(TestStepType::MEMORY_BARRIER, MemoryBarrierData{prevStep, currStep});

            // before starting rendering prepend step in which we start recording to secondary
            if (renderingFullyInSecondaries)
                m_processedStepDeque.emplace_back(TestStepType::BEGIN_SECONDARY);

            m_processedStepDeque.push_back(testStep);

            // after rendering append step in which we start recording to secondary
            if (renderingPartiallyInSecondaries)
                m_processedStepDeque.emplace_back(TestStepType::BEGIN_SECONDARY);

            addToStepDeque = false;
        }
        else if (currStep == TestStepType::END_RENDER_PASS)
        {
            if (renderingPartiallyInSecondaries)
                m_processedStepDeque.emplace_back(TestStepType::END_SECONDARY);
            m_processedStepDeque.push_back(testStep);
            if (renderingFullyInSecondaries)
                m_processedStepDeque.emplace_back(TestStepType::END_SECONDARY);

            addToStepDeque = false;
        }
        else if (currStep == TestStepType::SUSPEND_RESUME_RENDERING)
        {
            // include this step only for dynamic rendering but not when rendering is partialy contained in secondaries
            addToStepDeque = (m_useDynamicRendering && !renderingPartiallyInSecondaries);
        }
        else if ((currStep == TestStepType::BIND_PIPELINE) && m_useDynamicRendering)
        {
            const auto *bpd     = std::get_if<BindPipelineData>(&testStep.data);
            uint32_t colorIndex = bpd->colorAttachmentIndex;
            uint32_t inputColor = bpd->inputColorAttachmentIndex;
            uint32_t inputDepth = bpd->inputDepthAttachmentIndex;

            const bool requireLocationMapping = (colorIndex != colorAttachmentIndex);
            const bool requireInputMapping    = (inputColor != inputColorAttachmentIndex) || //
                                             (inputDepth != inputDepthAttachmentIndex);

            if (requireLocationMapping || requireInputMapping)
            {
                colorAttachmentIndex      = colorIndex;
                inputColorAttachmentIndex = inputColor;
                inputDepthAttachmentIndex = inputDepth;

                // vkCmdSetRenderingInputAttachmentIndices and vkCmdSetRenderingAttachmentLocations
                // can be called only in comand buffer in which rendering was started
                if (renderingPartiallyInSecondaries)
                {
                    // if we just began secondary in previous step then we can just pop this step;
                    // if some steps were recorded in secondary then we need to end it and start new one
                    if (m_processedStepDeque.back().type == TestStepType::BEGIN_SECONDARY)
                        m_processedStepDeque.pop_back();
                    else
                    {
                        ++m_numberOfRequiredSecondaryCommandBuffers;
                        m_processedStepDeque.emplace_back(TestStepType::END_SECONDARY);
                    }
                }

                if (requireLocationMapping)
                    m_processedStepDeque.emplace_back(TestStepType::SET_COLOR_ATTACHMENT_LOCATION,
                                                      AttachmentData{colorIndex, VK_ATTACHMENT_UNUSED});
                if (requireInputMapping)
                    m_processedStepDeque.emplace_back(TestStepType::SET_INPUT_ATTACHMENTS,
                                                      AttachmentData{inputColor, inputDepth});

                if (renderingPartiallyInSecondaries)
                    m_processedStepDeque.emplace_back(TestStepType::BEGIN_SECONDARY);
            }
        }
        else if ((currStep == TestStepType::BLIT) || (testStep.type == TestStepType::CLEAR_IMAGE))
        {
            // insert additional barrier step if previus step was renderpass, clear or blit
            if ((prevStep == TestStepType::END_RENDER_PASS) || (prevStep == TestStepType::BLIT) ||
                (prevStep == TestStepType::CLEAR_IMAGE))
                m_processedStepDeque.emplace_back(TestStepType::MEMORY_BARRIER, MemoryBarrierData{prevStep, currStep});
        }
        else if (testStep.type == TestStepType::MEMORY_BARRIER)
            DE_ASSERT(true); // memory barrier steps should not be added manualy

        prevStep = testStep.type;
        if (addToStepDeque)
            m_processedStepDeque.push_back(testStep);
    }
}

tcu::Vec4 LRZTestInstance::calculateExpectedColor(uint32_t y) const
{
    FramebufferState fb{{{0, 0, 0, 0}, {0, 0, 0, 0}}, {}, 0};
    bool isRowOdd                         = (y % 2);
    uint32_t depthImageIndex              = 0;
    uint32_t depthImageLayer              = 0;
    const BindPipelineData *boundPipeline = nullptr;

    // note: we don't have to use processed steps here; we can rely on the original steps
    for (const auto &testStep : m_testParams.stepVect)
    {
        const auto tType = testStep.type;
        if (tType == TestStepType::BEGIN_RENDER_PASS)
        {
            const auto &brpd = std::get<BeginRenderPassData>(testStep.data);
            depthImageIndex  = brpd.depthImageIndex;
            depthImageLayer  = brpd.depthImageLayer;

            if (brpd.loadOp != VK_ATTACHMENT_LOAD_OP_CLEAR)
                continue;

            for (uint32_t i = 0; i < COLOR_IMAGE_COUNT; ++i)
                fb.color[i] = tcu::Vec4(0, 0, 0, 1);

            fb.stencil                                 = brpd.stencilClearValue;
            fb.depth[depthImageIndex][depthImageLayer] = brpd.depthClearValue;
        }
        else if (tType == TestStepType::BIND_PIPELINE)
        {
            boundPipeline = std::get_if<BindPipelineData>(&testStep.data);
        }
        else if (tType == TestStepType::DRAW)
        {
            DE_ASSERT(boundPipeline);

            // check if this draw doesn't affect the currently checked pixel
            auto &dd = std::get<DrawData>(testStep.data);
            if ((dd.mode == DrawMode::EVEN_ROWS && isRowOdd) || (dd.mode == DrawMode::ODD_ROWS && !isRowOdd))
                continue;

            // FS::DISCARD discards when alpha < 0.01 -> skip all writes
            if ((boundPipeline->frag == FS::DISCARD) && (dd.color[3] < 0.01f))
                continue;

            simulateDraw(fb, depthImageIndex, depthImageLayer, *boundPipeline, dd);
        }
        else if (tType == TestStepType::CLEAR_ATTACHMENT)
        {
            // clear layer that is used as depth/stencil buffer in current renderpass
            const auto &cbd                            = std::get<ClearBlitCopyData>(testStep.data);
            fb.depth[depthImageIndex][depthImageLayer] = cbd.depth;
        }
        else if ((tType == TestStepType::CLEAR_IMAGE) || (tType == TestStepType::BLIT) ||
                 (tType == TestStepType::COPY_BUFFER) || (tType == TestStepType::COPY_IMAGE))
        {
            const auto &cbd                                    = std::get<ClearBlitCopyData>(testStep.data);
            fb.depth[cbd.depthImageIndex][cbd.depthImageLayer] = cbd.depth;
        }
        else if ((tType == TestStepType::END_RENDER_PASS) || (tType == TestStepType::SUSPEND_RESUME_RENDERING) ||
                 (tType == TestStepType::NEXT_SUBPASS) || (tType == TestStepType::BEGIN_SECONDARY) ||
                 (tType == TestStepType::END_SECONDARY) || (tType == TestStepType::SET_LAYOUT))
            continue; // noop
        else
            DE_ASSERT(false); // missing implementation for other test step types
    }

    return fb.color[0];
}

void LRZTestInstance::simulateDraw(FramebufferState &fb, uint32_t depthImageIndex, uint32_t depthImageLayer,
                                   const BindPipelineData &pipeline, const DrawData &dd) const
{
    if (pipeline.creationFlags & PipelineCreationFlagsBit::USE_ALPHA_TO_COVERAGE)
    {
        float alpha = dd.color[3];
        if (alpha < 0.001f)
            return;

        // simulation of a2c works only for alpha 0 or 1
        DE_ASSERT(alpha > 0.999f);
    }

    bool stencilPass             = true;
    const bool stencilTestEnable = (pipeline.stencilTest == StencilTest::ENABLE);
    if (stencilTestEnable)
    {
        const auto &stencil = pipeline.stencilState;
        uint32_t stencilRef = stencil.reference & stencil.compareMask;
        uint32_t stencilVal = fb.stencil & stencil.compareMask;
        stencilPass         = doesCompareOpPass(stencil.compareOp, stencilRef, stencilVal);

        if (!stencilPass)
        {
            fb.stencil = applyStencilOp(stencil.failOp, fb.stencil, stencil.reference, stencil.writeMask);
            return;
        }
    }

    float drawDepth = dd.depth;
    float fbDepth   = fb.depth[depthImageIndex][depthImageLayer];
    if (std::set{FS::DEPTH_GREATER_OVERRIDE, FS::DEPTH_LESS_OVERRIDE, FS::WRITE_DEPTH_OVERRIDE}.count(pipeline.frag))
        drawDepth = 1.0f - dd.depth;

    bool depthPass = true;
    if (pipeline.depthTest == DepthTest::ENABLE)
    {
        depthPass = doesCompareOpPass(pipeline.depthCompareOp, drawDepth, fbDepth);
        if (!depthPass)
        {
            if (stencilTestEnable)
            {
                const auto &stencil = pipeline.stencilState;
                fb.stencil = applyStencilOp(stencil.depthFailOp, fb.stencil, stencil.reference, stencil.writeMask);
            }
            return;
        }
    }

    if (stencilTestEnable)
    {
        const auto &stencil = pipeline.stencilState;
        fb.stencil          = applyStencilOp(stencil.passOp, fb.stencil, stencil.reference, stencil.writeMask);
    }

    bool blendingEnabled                 = (pipeline.blend == Blend::ENABLE);
    VkColorComponentFlags colorWriteMask = pipeline.colorWriteMask;

    uint32_t colorImageIndex = pipeline.colorAttachmentIndex;
    tcu::Vec4 drawColor      = dd.color;
    float drawAlpha          = 1.0f;
    tcu::Vec4 fbColor        = fb.color[colorImageIndex];
    tcu::Vec4 resultColor    = fbColor;

    // some shaders perform programmatic blending
    if ((pipeline.frag == FS::SUBPASS_INPUT_COLOR_ATTACHMENT) || (pipeline.frag == FS::SUBPASS_INPUT_DS_ATTACHMENT) ||
        (pipeline.frag == FS::SUBPASS_INPUT_DS_ATTACHMENT_DEPTH_OVERRIDE) ||
        (pipeline.frag == FS::TEXEL_FETCH_COLOR_ATTACHMENT) || (pipeline.frag == FS::TEXEL_FETCH_DS_ATTACHMENT))
        blendingEnabled = true;

    // shaders that read ds attachment blend with the depth value they read
    if (pipeline.frag == FS::SUBPASS_INPUT_COLOR_ATTACHMENT)
    {
        if (pipeline.inputColorAttachmentIndex < COLOR_IMAGE_COUNT)
            fbColor = fb.color[pipeline.inputColorAttachmentIndex];
    }
    else if ((pipeline.frag == FS::SUBPASS_INPUT_DS_ATTACHMENT) ||
             (pipeline.frag == FS::SUBPASS_INPUT_DS_ATTACHMENT_DEPTH_OVERRIDE) ||
             (pipeline.frag == FS::TEXEL_FETCH_DS_ATTACHMENT))
        fbColor = tcu::Vec4(fbDepth);

    // memorize alpha and set drawColor[3] to 1 to simplify blending code
    if (blendingEnabled)
    {
        drawAlpha    = drawColor[3];
        drawColor[3] = 1.0f;
    }

    for (uint32_t channel = 0; channel < 4; channel++)
    {
        if ((colorWriteMask & (VK_COLOR_COMPONENT_R_BIT << channel)) == 0)
            continue;

        resultColor[channel] = drawColor[channel] * drawAlpha;

        // alpha blending: src*srcAlpha + dst*(1-srcAlpha)
        resultColor[channel] += blendingEnabled * fbColor[channel] * (1.0f - drawAlpha);
    }

    fb.color[colorImageIndex]                  = resultColor;
    fb.depth[depthImageIndex][depthImageLayer] = (pipeline.depthWrite == DepthWrite::ENABLE) ? drawDepth : fbDepth;
}

uint32_t LRZTestInstance::applyStencilOp(VkStencilOp op, uint32_t val, uint32_t ref, uint32_t writeMask) const
{
    uint32_t result = val;
    switch (op)
    {
    case VK_STENCIL_OP_ZERO:
        result = 0;
        break;
    case VK_STENCIL_OP_REPLACE:
        result = ref;
        break;
    case VK_STENCIL_OP_INCREMENT_AND_CLAMP:
        result = val < 0xFF ? val + 1 : 0xFF;
        break;
    case VK_STENCIL_OP_DECREMENT_AND_CLAMP:
        result = val > 0 ? val - 1 : 0;
        break;
    case VK_STENCIL_OP_INVERT:
        result = ~val & 0xFF;
        break;
    case VK_STENCIL_OP_INCREMENT_AND_WRAP:
        result = (val + 1) & 0xFF;
        break;
    case VK_STENCIL_OP_DECREMENT_AND_WRAP:
        result = (val - 1) & 0xFF;
        break;
    default:
        result = val;
        break;
    }
    return (val & ~writeMask) | (result & writeMask);
}

template <typename T>
bool LRZTestInstance::doesCompareOpPass(VkCompareOp op, T ref, T val) const
{
    if (op == VK_COMPARE_OP_LESS)
        return ref < val;
    if (op == VK_COMPARE_OP_EQUAL)
    {
        if constexpr (std::is_floating_point_v<T>)
            return fabs(ref - val) < 1e-6f;
        return ref == val;
    }
    if (op == VK_COMPARE_OP_LESS_OR_EQUAL)
        return ref <= val;
    if (op == VK_COMPARE_OP_GREATER)
        return ref > val;
    if (op == VK_COMPARE_OP_NOT_EQUAL)
    {
        if constexpr (std::is_floating_point_v<T>)
            return fabs(ref - val) >= 1e-6f;
        return ref != val;
    }
    if (op == VK_COMPARE_OP_GREATER_OR_EQUAL)
        return ref >= val;
    if (op == VK_COMPARE_OP_ALWAYS)
        return true;

    return false;
}

void LRZTestInstance::prepareRenderingResources()
{
    const auto &vk    = m_context.getDeviceInterface();
    const auto device = m_context.getDevice();

    auto makeRenderPassFunc = &LRZTestInstance::makeRenderPass<1u>;
    if (m_groupParams.renderingType == RENDERING_TYPE_RENDERPASS2)
        makeRenderPassFunc = &LRZTestInstance::makeRenderPass<2u>;

    uint32_t subpassIndex       = 0;
    uint32_t depthImageIndex    = 0;
    uint32_t depthImageLayer    = 0;
    uint32_t maxColorImageIndex = 0;

    BeginRenderPassData emptyBrpd{};
    std::vector<SubpassInfo> subpassVect;
    const VkImageLayout ilg = VK_IMAGE_LAYOUT_GENERAL;
    RenderPassConstructionConfiguration renderPassConfig{std::cref(emptyBrpd), ilg, ilg, 0};

    for (const auto &testStep : m_testParams.stepVect)
    {
        if (testStep.type == TestStepType::SET_LAYOUT)
        {
            auto sld = std::get<SetLayoutData>(testStep.data);
            if (sld.imageType == ImageType::COLOR)
                renderPassConfig.colorLayout = sld.newLayout;
            else
                renderPassConfig.dsLayout = sld.newLayout;
        }
        else if (testStep.type == TestStepType::BEGIN_RENDER_PASS)
        {
            const auto *brpd                   = std::get_if<BeginRenderPassData>(&testStep.data);
            renderPassConfig.renderPassDataRef = std::cref(*brpd);
            maxColorImageIndex                 = 0;
            subpassIndex                       = 0;
            depthImageIndex                    = brpd->depthImageIndex;
            depthImageLayer                    = brpd->depthImageLayer;
            subpassVect.clear();
        }
        else if (testStep.type == TestStepType::BIND_PIPELINE)
        {
            auto &bpd = std::get<BindPipelineData>(testStep.data);
            if (subpassVect.size() < subpassIndex + 1)
                subpassVect.emplace_back(bpd.frag);
            maxColorImageIndex                            = std::max(maxColorImageIndex, bpd.colorAttachmentIndex);
            subpassVect[subpassIndex].useAttachmentAccess = bool((bpd.creationFlags & USE_ATTACHMENT_ACCESS));
        }
        else if (testStep.type == TestStepType::NEXT_SUBPASS)
        {
            ++subpassIndex;
        }
        else if (testStep.type == TestStepType::END_RENDER_PASS)
        {
            m_renderingResourcesVect.emplace_back(maxColorImageIndex + 1, subpassVect);
            if (m_useDynamicRendering)
                continue;

            VkImageView depthStencilView = m_sharedData.depthStencilViews[depthImageIndex][depthImageLayer];
            VkImageView iamgeViews[2]{m_sharedData.colorViews[0], depthStencilView};

            auto &rr       = m_renderingResourcesVect.back();
            rr.renderPass  = std::invoke(makeRenderPassFunc, this, renderPassConfig);
            rr.framebuffer = makeFramebuffer(vk, device, *rr.renderPass, 2, iamgeViews, IMAGE_SIZE, IMAGE_SIZE);

            ++renderPassConfig.renderPassIndex;
        }
    }
}

void LRZTestInstance::prepareSampler()
{
    const auto &vk    = m_context.getDeviceInterface();
    const auto device = m_context.getDevice();

    VkSamplerCreateInfo samplerCreateInfo = initVulkanStructure();
    samplerCreateInfo.maxAnisotropy       = 1.0f;

    m_sampler = createSampler(vk, device, &samplerCreateInfo);
}

void LRZTestInstance::prepareGraphicsPipelines()
{
    const auto ctx = m_context.getContextCommonData();

    const std::vector scissors{makeRect2D(IMAGE_SIZE, IMAGE_SIZE)};
    const std::vector viewports{makeViewport(IMAGE_SIZE, IMAGE_SIZE)};

    // create all needed graphics pipeline layouts with push constant for draw data;
    // order of layouts should be the same as order returned by getArrayedObjectIndex for given FS
    const auto pct                = m_groupParams.pipelineConstructionType;
    const auto vfShaderState      = VK_SHADER_STAGE_FRAGMENT_BIT | VK_SHADER_STAGE_VERTEX_BIT;
    const VkPushConstantRange pcr = {vfShaderState, 0u, sizeof(DrawData)};

    for (auto it = m_graphicsBindingMap.begin(); it != m_graphicsBindingMap.end(); ++it)
    {
        auto &binding          = it->second;
        binding.pipelineLayout = PipelineLayoutWrapper(pct, ctx.vkd, ctx.device, *binding.descriptorSetLayout, &pcr);
    }

    // configure dynamic rendering info
    PipelineRenderingCreateInfoWrapper renderingCreateInfoWrapper;
    RenderingAttachmentLocationInfoWrapper locationInfoWrapper;
    RenderingInputAttachmentIndexInfoWrapper inputAttachmentIndexWrapper;

#ifndef CTS_USES_VULKANSC
    std::array<VkFormat, COLOR_IMAGE_COUNT> colorAttachmentFormats;
    colorAttachmentFormats.fill(m_sharedData.colorFormat);

    VkPipelineRenderingCreateInfo renderingCreateInfo = initVulkanStructure();
    renderingCreateInfo.colorAttachmentCount          = COLOR_IMAGE_COUNT;
    renderingCreateInfo.pColorAttachmentFormats       = colorAttachmentFormats.data();
    renderingCreateInfo.depthAttachmentFormat         = m_sharedData.depthStencilFormat;
    renderingCreateInfo.stencilAttachmentFormat       = m_sharedData.depthStencilFormat;

    std::array<uint32_t, COLOR_IMAGE_COUNT> colorAttachmentLocationsInfo;
    colorAttachmentLocationsInfo.fill(VK_ATTACHMENT_UNUSED);

    VkRenderingAttachmentLocationInfoKHR locationInfo = initVulkanStructure();
    locationInfo.colorAttachmentCount                 = COLOR_IMAGE_COUNT;
    locationInfo.pColorAttachmentLocations            = colorAttachmentLocationsInfo.data();

    std::array<uint32_t, COLOR_IMAGE_COUNT> colorAttachmentInputIndices;
    colorAttachmentInputIndices.fill(VK_ATTACHMENT_UNUSED);

    VkRenderingInputAttachmentIndexInfoKHR inputAttachmentIndexInfo = initVulkanStructure();
    inputAttachmentIndexInfo.colorAttachmentCount                   = COLOR_IMAGE_COUNT;
    inputAttachmentIndexInfo.pColorAttachmentInputIndices           = colorAttachmentInputIndices.data();

    if (m_groupParams.renderingType == RENDERING_TYPE_DYNAMIC_RENDERING)
        renderingCreateInfoWrapper.ptr = &renderingCreateInfo;
#endif // CTS_USES_VULKANSC

    const VkPipelineVertexInputStateCreateInfo vertexInputState = initVulkanStructure();

    // configure depth/stencil state
    VkPipelineDepthStencilStateCreateInfo depthStencilState = initVulkanStructure();
    depthStencilState.maxDepthBounds                        = 1.0f;

    // configure color blend state
    VkPipelineColorBlendAttachmentState colorBlendDefaultState{};
    colorBlendDefaultState.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
    colorBlendDefaultState.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    colorBlendDefaultState.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
    colorBlendDefaultState.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    std::array<VkPipelineColorBlendAttachmentState, COLOR_IMAGE_COUNT> colorBlendAttachmentStateArray;
    colorBlendAttachmentStateArray.fill(colorBlendDefaultState);

    VkPipelineColorBlendStateCreateInfo colorBlendState = initVulkanStructure();
    colorBlendState.attachmentCount                     = COLOR_IMAGE_COUNT;
    colorBlendState.pAttachments                        = colorBlendAttachmentStateArray.data();

    // configure multisample state
    VkPipelineMultisampleStateCreateInfo multisampleState = initVulkanStructure();
    multisampleState.rasterizationSamples                 = VK_SAMPLE_COUNT_1_BIT;
    multisampleState.minSampleShading                     = 1.0f;

    const std::nullptr_t np = nullptr;
    const auto &bc          = m_context.getBinaryCollection();

    uint32_t renderPassIndex = 0;
    uint32_t subpassIndex    = 0;

    std::reference_wrapper<const RenderingResources> renderPassResource = std::cref(m_renderingResourcesVect[0]);
    ShaderWrapper vs(ctx.vkd, ctx.device, bc.get("vert"));

    // construct all required pipelines
    for (const auto &testStep : m_processedStepDeque)
    {
        auto currStep = testStep.type;
        if (currStep == TestStepType::BEGIN_RENDER_PASS)
        {
            renderPassResource = std::cref(m_renderingResourcesVect[renderPassIndex]);
            subpassIndex       = 0;
            ++renderPassIndex;
        }
        else if (currStep == TestStepType::NEXT_SUBPASS)
        {
            ++subpassIndex;
        }
        else if (currStep == TestStepType::SET_COLOR_ATTACHMENT_LOCATION)
        {
#ifndef CTS_USES_VULKANSC
            const auto colorIndex = std::get<AttachmentData>(testStep.data).colorImageIndex;
            colorAttachmentLocationsInfo.fill(VK_ATTACHMENT_UNUSED);
            if (colorIndex < COLOR_IMAGE_COUNT)
                colorAttachmentLocationsInfo[colorIndex] = 0;

            locationInfo.colorAttachmentCount = renderPassResource.get().colorAttachmentCount;
            locationInfoWrapper.ptr           = &locationInfo;
#endif
        }
        else if (currStep == TestStepType::SET_INPUT_ATTACHMENTS)
        {
#ifndef CTS_USES_VULKANSC
            const auto &ad        = std::get<AttachmentData>(testStep.data);
            const auto inputColor = ad.colorImageIndex;

            colorAttachmentInputIndices.fill(VK_ATTACHMENT_UNUSED);
            if (inputColor < COLOR_IMAGE_COUNT)
                colorAttachmentInputIndices[inputColor] = 0;
            inputAttachmentIndexInfo.pDepthInputAttachmentIndex = &ad.depthImageIndex;

            inputAttachmentIndexInfo.colorAttachmentCount = renderPassResource.get().colorAttachmentCount;
            inputAttachmentIndexWrapper.ptr               = &inputAttachmentIndexInfo;
#endif
        }
        else if (currStep == TestStepType::BIND_PIPELINE)
        {
            const auto &bpdData = std::get<BindPipelineData>(testStep.data);

            ShaderWrapper fs(ctx.vkd, ctx.device, bc.get(fragShaderToName.at(bpdData.frag)));

            // set depth/stencil state
            depthStencilState.flags            = 0u;
            depthStencilState.depthTestEnable  = static_cast<VkBool32>(bpdData.depthTest);
            depthStencilState.depthWriteEnable = static_cast<VkBool32>(bpdData.depthWrite);
            depthStencilState.depthCompareOp   = bpdData.depthCompareOp;

            depthStencilState.stencilTestEnable = static_cast<VkBool32>(bpdData.stencilTest);
            depthStencilState.front             = bpdData.stencilState;
            depthStencilState.back              = bpdData.stencilState;

            // set color blend state
            const uint32_t colorAttachmentCount = renderPassResource.get().colorAttachmentCount;
            for (uint32_t i = 0; i < colorAttachmentCount; ++i)
            {
                colorBlendAttachmentStateArray[i].blendEnable    = static_cast<VkBool32>(bpdData.blend);
                colorBlendAttachmentStateArray[i].colorWriteMask = bpdData.colorWriteMask;
            }
            colorBlendState.attachmentCount = colorAttachmentCount;
            colorBlendState.flags           = 0u;

            // set multisample state
            multisampleState.alphaToCoverageEnable =
                static_cast<VkBool32>(bpdData.creationFlags & USE_ALPHA_TO_COVERAGE);

            VkPipelineCreateFlags flags = 0u;

#ifndef CTS_USES_VULKANSC
            renderingCreateInfo.colorAttachmentCount = colorAttachmentCount;

            if (bpdData.creationFlags & USE_ATTACHMENT_ACCESS)
            {
                if (bpdData.frag == FS::SUBPASS_INPUT_COLOR_ATTACHMENT)
                {
                    colorBlendState.flags =
                        VK_PIPELINE_COLOR_BLEND_STATE_CREATE_RASTERIZATION_ORDER_ATTACHMENT_ACCESS_BIT_EXT;
                }
                else if ((bpdData.frag == FS::SUBPASS_INPUT_DS_ATTACHMENT) ||
                         (bpdData.frag == FS::SUBPASS_INPUT_DS_ATTACHMENT_DEPTH_OVERRIDE))
                {
                    depthStencilState.flags =
                        VK_PIPELINE_DEPTH_STENCIL_STATE_CREATE_RASTERIZATION_ORDER_ATTACHMENT_DEPTH_ACCESS_BIT_EXT;
                }
            }

            if (bpdData.frag == FS::TEXEL_FETCH_COLOR_ATTACHMENT)
                flags |= VK_PIPELINE_CREATE_COLOR_ATTACHMENT_FEEDBACK_LOOP_BIT_EXT;
            if (bpdData.frag == FS::TEXEL_FETCH_DS_ATTACHMENT)
                flags |= VK_PIPELINE_CREATE_DEPTH_STENCIL_ATTACHMENT_FEEDBACK_LOOP_BIT_EXT;
#endif // CTS_USES_VULKANSC

            m_pipelineVect.emplace_back(ctx.vki, ctx.vkd, ctx.physicalDevice, ctx.device,
                                        m_context.getDeviceExtensions(), m_groupParams.pipelineConstructionType, flags);

            auto renderPass                    = *renderPassResource.get().renderPass;
            const auto &graphicsPipelineLayout = m_graphicsBindingMap[bpdData.frag].pipelineLayout;
            (m_pipelineVect.back())
                .setDefaultTopology(VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP)
                .setDefaultRasterizationState()
                .setupVertexInputState(&vertexInputState)
                .setupPreRasterizationShaderState2(viewports, scissors, graphicsPipelineLayout, renderPass,
                                                   subpassIndex, vs, np, {}, {}, {}, np, np, np, np, np,
                                                   renderingCreateInfoWrapper)
                .setupFragmentShaderState(graphicsPipelineLayout, renderPass, subpassIndex, fs, &depthStencilState,
                                          &multisampleState, np, VK_NULL_HANDLE, {}, inputAttachmentIndexWrapper)
                .setupFragmentOutputState(renderPass, subpassIndex, &colorBlendState, &multisampleState, VK_NULL_HANDLE,
                                          {}, locationInfoWrapper)
                .setMonolithicPipelineLayout(graphicsPipelineLayout)
                .buildPipeline();

            locationInfoWrapper.ptr         = nullptr;
            inputAttachmentIndexWrapper.ptr = nullptr;
        }
    }
}

void LRZTestInstance::prepareDescriptors()
{
    const auto &vk    = m_context.getDeviceInterface();
    const auto device = m_context.getDevice();

    // create descriptor pool
    m_descriptorPool = DescriptorPoolBuilder()
                           .addType(VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 2)
                           .addType(VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 2)
                           .addType(VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT, 2)
                           .addType(VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1)
                           .build(vk, device, 1u, 7);

    // helper lambda to create new descriptor set and add it to the vector of descriptor sets
    auto addNewDescriptorSet =
        [&](std::vector<Move<VkDescriptorSet>> &descriptorSetVect, VkDescriptorSetLayout descriptorSetLayout)
    {
        descriptorSetVect.push_back(makeDescriptorSet(vk, device, *m_descriptorPool, descriptorSetLayout));
        return *descriptorSetVect.back();
    };

    VkImageView colorViews[] = {m_sharedData.colorViews[0], m_sharedData.colorViews[1]};
    VkImageView storeView    = m_sharedData.storeView;
    VkImageView depthView    = m_sharedData.depthViews[0][0];

    auto dbDescInfo = makeDescriptorBufferInfo(m_sharedData.outBuffer->get(), 0, m_sharedData.outBufferSize);
    auto diDescInfo = makeDescriptorImageInfo(VK_NULL_HANDLE, VK_NULL_HANDLE, VK_IMAGE_LAYOUT_GENERAL);

    const VkImageLayout ilg      = VK_IMAGE_LAYOUT_GENERAL;
    VkImageLayout feedbackLayout = ilg;
#ifndef CTS_USES_VULKANSC
    feedbackLayout = VK_IMAGE_LAYOUT_ATTACHMENT_FEEDBACK_LOOP_OPTIMAL_EXT;
#endif

    struct BindingData
    {
        VkDescriptorType type;
        std::vector<VkImageView> imageViewVect;
        VkImageLayout imageLayout;
    };
    const std::map<FS, BindingData> bindingDataArray{
        {{FS::ATOMIC, //
          {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, {}, VK_IMAGE_LAYOUT_UNDEFINED}},
         {FS::IMAGE_STORE, //
          {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, {storeView}, ilg}},
         {FS::SUBPASS_INPUT_COLOR_ATTACHMENT, //
          {VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT, {colorViews[0], colorViews[1]}, ilg}},
         {FS::SUBPASS_INPUT_DS_ATTACHMENT, //
          {VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT, {depthView}, ilg}},
         {FS::SUBPASS_INPUT_DS_ATTACHMENT_DEPTH_OVERRIDE, //
          {VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT, {depthView}, ilg}},
         {FS::TEXEL_FETCH_COLOR_ATTACHMENT, //
          {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, {colorViews[0]}, feedbackLayout}},
         {FS::TEXEL_FETCH_DS_ATTACHMENT, //
          {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, {depthView}, feedbackLayout}}}};

    for (auto &[frag, pipelineBinding] : m_graphicsBindingMap)
    {
        // check if this fragment shader needs descriptor set
        if (!bindingDataArray.count(frag))
            continue;

        const auto &bindingData             = bindingDataArray.at(frag);
        auto &descriptorSetVect             = pipelineBinding.descriptorSetVect;
        pipelineBinding.descriptorSetLayout = DescriptorSetLayoutBuilder()
                                                  .addSingleBinding(bindingData.type, VK_SHADER_STAGE_FRAGMENT_BIT)
                                                  .build(vk, device);

        if (bindingData.type == VK_DESCRIPTOR_TYPE_STORAGE_BUFFER)
        {
            const auto descriptorSet = addNewDescriptorSet(descriptorSetVect, *pipelineBinding.descriptorSetLayout);
            DescriptorSetUpdateBuilder()
                .writeSingle(descriptorSet, DescriptorSetUpdateBuilder::Location::binding(0u), bindingData.type,
                             &dbDescInfo)
                .update(vk, device);
        }
        else
        {
            for (const auto view : bindingData.imageViewVect)
            {
                const auto descriptorSet = addNewDescriptorSet(descriptorSetVect, *pipelineBinding.descriptorSetLayout);
                bool useSampler          = (bindingData.type == VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER);
                diDescInfo.sampler       = useSampler ? *m_sampler : VK_NULL_HANDLE;
                diDescInfo.imageView     = view;
                diDescInfo.imageLayout   = bindingData.imageLayout;
                DescriptorSetUpdateBuilder()
                    .writeSingle(descriptorSet, DescriptorSetUpdateBuilder::Location::binding(0u), bindingData.type,
                                 &diDescInfo)
                    .update(vk, device);
            }
        }
    }

    // compute shader needs access to rendered image and buffer with expected results;
    // use last binding from m_pipelineBindingArray for compute shader descriptor set
    m_computeBinding.descriptorSetLayout =
        DescriptorSetLayoutBuilder()
            .addSingleBinding(VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, VK_SHADER_STAGE_COMPUTE_BIT)
            .addSingleBinding(VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, VK_SHADER_STAGE_COMPUTE_BIT)
            .build(vk, device);
    const auto descriptorSet =
        addNewDescriptorSet(m_computeBinding.descriptorSetVect, *m_computeBinding.descriptorSetLayout);

    // update descriptor set for compute shader
    diDescInfo.imageView   = colorViews[0];
    diDescInfo.imageLayout = VK_IMAGE_LAYOUT_GENERAL;
    DescriptorSetUpdateBuilder()
        .writeSingle(descriptorSet, DescriptorSetUpdateBuilder::Location::binding(0u), VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
                     &diDescInfo)
        .writeSingle(descriptorSet, DescriptorSetUpdateBuilder::Location::binding(1u),
                     VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, &dbDescInfo)
        .update(vk, device);
}

void LRZTestInstance::prepareInitialLayoutTransitions()
{
    m_layoutTransitionBarriers.reserve(3 + DEPTH_IMAGE_COUNT + m_blitImagesVect.size());

    // define required layout transition barriers
    auto initialImageBarrier = makeImageMemoryBarrier(0, VK_ACCESS_MEMORY_WRITE_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
                                                      VK_IMAGE_LAYOUT_GENERAL, VK_NULL_HANDLE, COLOR_ISR);
    for (uint32_t i = 0; i < COLOR_IMAGE_COUNT; ++i)
    {
        initialImageBarrier.image = **m_sharedData.colorImage[i];
        m_layoutTransitionBarriers.push_back(initialImageBarrier);
    }

    // transition store image
    initialImageBarrier.image = **m_sharedData.storeImage;
    m_layoutTransitionBarriers.push_back(initialImageBarrier);

    // transition depth images
    initialImageBarrier.subresourceRange            = DS_ISR;
    initialImageBarrier.subresourceRange.layerCount = DEPTH_LAYER_COUNT;
    for (uint32_t i = 0; i < DEPTH_IMAGE_COUNT; ++i)
    {
        initialImageBarrier.image = **m_sharedData.depthStencilBuffer[i];
        m_layoutTransitionBarriers.push_back(initialImageBarrier);

        // only first image has multiple layers
        initialImageBarrier.subresourceRange.layerCount = 1;
    }

    // transition copy image
    initialImageBarrier.image            = **m_sharedData.copyImage;
    initialImageBarrier.subresourceRange = DS_ISR;
    m_layoutTransitionBarriers.push_back(initialImageBarrier);

    // transition images used for blit steps
    for (const auto &bi : m_blitImagesVect)
    {
        initialImageBarrier.image = **bi;
        m_layoutTransitionBarriers.push_back(initialImageBarrier);
    }
}

std::tuple<VkPipelineStageFlags, VkAccessFlags, VkPipelineStageFlags, VkAccessFlags> LRZTestInstance::
    getSubpassDependency(const std::vector<SubpassInfo> &subpassInfoVect, uint32_t nextSubpassIndex) const
{
    VkPipelineStageFlags srcStageMask = VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT |
                                        VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT |
                                        VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    VkAccessFlags srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | //
                                  VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    VkPipelineStageFlags dstStageMask = srcStageMask;
    VkAccessFlags dstAccessMask       = srcAccessMask;

    const FS prevFrag = subpassInfoVect[nextSubpassIndex - 1].frag;
    const FS nextFrag = subpassInfoVect[nextSubpassIndex].frag;

    if (prevFrag == FS::BASIC)
    {
        if (nextFrag == FS::SUBPASS_INPUT_COLOR_ATTACHMENT)
        {
            dstAccessMask |= VK_ACCESS_INPUT_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_READ_BIT;
            dstStageMask |= VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
        }
        else if ((nextFrag == FS::SUBPASS_INPUT_DS_ATTACHMENT) ||
                 (nextFrag == FS::SUBPASS_INPUT_DS_ATTACHMENT_DEPTH_OVERRIDE))
        {
            dstAccessMask |= VK_ACCESS_INPUT_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT;
            dstStageMask |= VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
        }
        else if (nextFrag == FS::TEXEL_FETCH_COLOR_ATTACHMENT)
        {
            dstAccessMask |= VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_READ_BIT;
            dstStageMask |= VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
        }
        else if (nextFrag == FS::TEXEL_FETCH_DS_ATTACHMENT)
        {
            dstAccessMask |= VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT;
            dstStageMask |= VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
        }
    }
    else if (nextFrag == FS::BASIC)
    {
        if (prevFrag == FS::SUBPASS_INPUT_COLOR_ATTACHMENT)
        {
            srcAccessMask |= VK_ACCESS_INPUT_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_READ_BIT |
                             VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT;
            srcStageMask |= VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
        }
        else if ((prevFrag == FS::SUBPASS_INPUT_DS_ATTACHMENT) ||
                 (prevFrag == FS::SUBPASS_INPUT_DS_ATTACHMENT_DEPTH_OVERRIDE))
        {
            srcAccessMask |= VK_ACCESS_INPUT_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT;
            srcStageMask |= VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
        }
    }
    else if ((prevFrag == FS::SUBPASS_INPUT_COLOR_ATTACHMENT) && (nextFrag == FS::SUBPASS_INPUT_COLOR_ATTACHMENT))
    {
        srcAccessMask |= VK_ACCESS_INPUT_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_READ_BIT |
                         VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT;
        srcStageMask |= VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
        dstAccessMask = VK_ACCESS_INPUT_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_READ_BIT |
                        VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT;
        dstStageMask |= VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
    }

    return std::make_tuple(srcStageMask, srcAccessMask, dstStageMask, dstAccessMask);
}

template <uint32_t Version>
Move<VkRenderPass> LRZTestInstance::makeRenderPass(const RenderPassConstructionConfiguration &rpcConfig) const
{
#ifdef CTS_USES_VULKANSC
    const uint32_t VK_SUBPASS_DESCRIPTION_RASTERIZATION_ORDER_ATTACHMENT_COLOR_ACCESS_BIT_EXT = 0x00000010;
    const uint32_t VK_SUBPASS_DESCRIPTION_RASTERIZATION_ORDER_ATTACHMENT_DEPTH_ACCESS_BIT_EXT = 0x00000020;
#endif

    using AttachmentDescription = std::conditional_t<Version == 2, AttachmentDescription2, AttachmentDescription1>;
    using AttachmentReference   = std::conditional_t<Version == 2, AttachmentReference2, AttachmentReference1>;
    using SubpassDescription    = std::conditional_t<Version == 2, SubpassDescription2, SubpassDescription1>;
    using SubpassDependency     = std::conditional_t<Version == 2, SubpassDependency2, SubpassDependency1>;
    using RenderPassCreateInfo  = std::conditional_t<Version == 2, RenderPassCreateInfo2, RenderPassCreateInfo1>;

    const std::nullptr_t np = nullptr;
    const auto bpg          = VK_PIPELINE_BIND_POINT_GRAPHICS;

    const auto &renderingResource       = m_renderingResourcesVect[rpcConfig.renderPassIndex];
    const uint32_t colorAttachmentCount = renderingResource.colorAttachmentCount;
    const auto &subpassInfoVect         = renderingResource.subpassInfoVect;
    const auto subpassCount             = static_cast<uint32_t>(subpassInfoVect.size());

    std::vector<AttachmentDescription> attachments;
    attachments.reserve(colorAttachmentCount + 1);

    std::vector<AttachmentReference> colorRef(colorAttachmentCount,
                                              {np, 0, rpcConfig.colorLayout, VK_IMAGE_ASPECT_COLOR_BIT});

    // define color attachments
    const auto &renderPassData = rpcConfig.renderPassDataRef.get();
    for (uint32_t i = 0; i < colorAttachmentCount; ++i)
    {
        attachments.emplace_back(np, 0, m_sharedData.colorFormat, VK_SAMPLE_COUNT_1_BIT, renderPassData.loadOp,
                                 VK_ATTACHMENT_STORE_OP_STORE, VK_ATTACHMENT_LOAD_OP_DONT_CARE,
                                 VK_ATTACHMENT_STORE_OP_DONT_CARE, rpcConfig.colorLayout, rpcConfig.colorLayout);
        colorRef[i].attachment = i;
    }

    // define depth/stencil attachment
    attachments.emplace_back(np, 0, m_sharedData.depthStencilFormat, VK_SAMPLE_COUNT_1_BIT, renderPassData.loadOp,
                             renderPassData.depthStoreOp, renderPassData.loadOp, VK_ATTACHMENT_STORE_OP_STORE,
                             rpcConfig.dsLayout, rpcConfig.dsLayout);

    const uint32_t dsRefIndex = colorAttachmentCount;
    const AttachmentReference dsRef(np, dsRefIndex, rpcConfig.dsLayout,
                                    VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT);
    const AttachmentReference depthRef(np, dsRefIndex, rpcConfig.dsLayout, VK_IMAGE_ASPECT_DEPTH_BIT);

    std::vector subpasses(subpassCount,
                          SubpassDescription(np, 0, bpg, 0u, 0u, np, 1, &colorRef[0], np, &dsRef, 0u, np));

    std::vector dependencies(
        subpassCount, SubpassDependency{np, 0, 1, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                                        VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                                        VK_ACCESS_SHADER_READ_BIT, VK_DEPENDENCY_BY_REGION_BIT, 0u});

    // handle special cases for subpass input attachments and texel fetches
    uint32_t dependencyIndex = 0;
    for (uint32_t subpassIndex = 0; subpassIndex < subpassCount; ++subpassIndex)
    {
        auto &subpassInfo                 = subpassInfoVect[subpassIndex];
        auto &subpass                     = subpasses[subpassIndex];
        auto &dependency                  = dependencies[dependencyIndex];
        auto frag                         = subpassInfo.frag;
        uint32_t attachmentAccessFlag     = 0;
        VkDependencyFlags dependencyFlags = VK_DEPENDENCY_BY_REGION_BIT;
        bool dependencyRequired           = subpassIndex > 0;

        if (frag == FS::SUBPASS_INPUT_COLOR_ATTACHMENT)
        {
            subpass.inputAttachmentCount = 1;
            subpass.pInputAttachments    = &colorRef[0];
            attachmentAccessFlag         = VK_SUBPASS_DESCRIPTION_RASTERIZATION_ORDER_ATTACHMENT_COLOR_ACCESS_BIT_EXT;
            dependencyRequired           = true;
        }
        else if (frag == FS::SUBPASS_INPUT_DS_ATTACHMENT || frag == FS::SUBPASS_INPUT_DS_ATTACHMENT_DEPTH_OVERRIDE)
        {
            subpass.inputAttachmentCount = 1;
            subpass.pInputAttachments    = &depthRef;
            attachmentAccessFlag         = VK_SUBPASS_DESCRIPTION_RASTERIZATION_ORDER_ATTACHMENT_DEPTH_ACCESS_BIT_EXT;
            dependencyRequired           = true;
        }
        else if ((frag == FS::TEXEL_FETCH_COLOR_ATTACHMENT) || (frag == FS::TEXEL_FETCH_DS_ATTACHMENT))
        {
#ifndef CTS_USES_VULKANSC
            dependencyFlags |= VK_DEPENDENCY_FEEDBACK_LOOP_BIT_EXT;
#endif
            dependencyRequired = true;
        }

        if (dependencyRequired)
        {
            // when we use VK_EXT_rasterization_order_attachment_access, dependency is not set
            if (subpassInfo.useAttachmentAccess)
            {
                subpass.flags = attachmentAccessFlag;
                continue;
            }

            dependency.dependencyFlags = dependencyFlags;
            dependency.srcSubpass      = (subpassIndex ? subpassIndex - 1 : 0);
            dependency.dstSubpass      = subpassIndex;
            ++dependencyIndex;

            if (subpassCount > 1)
            {
                const auto [srcStage, srcAccess, dstStage, dstAccess] =
                    getSubpassDependency(subpassInfoVect, subpassIndex);

                dependency.srcStageMask  = srcStage;
                dependency.srcAccessMask = srcAccess;
                dependency.dstStageMask  = dstStage;
                dependency.dstAccessMask = dstAccess;
            }
        }
    }

    RenderPassCreateInfo rpci(np, 0u, static_cast<uint32_t>(attachments.size()), attachments.data(), subpassCount,
                              subpasses.data(), dependencyIndex, dependencies.data(), 0u, np);

    return rpci.createRenderPass(m_context.getDeviceInterface(), m_context.getDevice());
}

void LRZTestInstance::beginRendering(const DeviceInterface &vk, const VkCommandBuffer cmdBuffer,
                                     const RenderPassExecutionConfiguration &rpeConfig) const
{
    const auto &renderPassData = rpeConfig.renderPassDataRef.get();
    const VkClearValue clearValues[]{
        makeClearValueColor({0.0f, 0.0f, 0.0f, 1.0f}), // color attachment 0
        makeClearValueDepthStencil(renderPassData.depthClearValue,
                                   renderPassData.stencilClearValue), // D/S attachment 1
    };

    if (m_groupParams.renderingType == RENDERING_TYPE_DYNAMIC_RENDERING)
    {
#ifndef CTS_USES_VULKANSC
        auto depthImageIndex      = renderPassData.depthImageIndex;
        auto depthImageLayer      = renderPassData.depthImageLayer;
        auto colorAttachmentCount = rpeConfig.renderingResourcesRef.get().colorAttachmentCount;

        VkRenderingAttachmentInfoKHR depthAttachment = initVulkanStructure();
        depthAttachment.imageView                    = m_sharedData.depthStencilViews[depthImageIndex][depthImageLayer];
        depthAttachment.imageLayout                  = rpeConfig.dsLayout;
        depthAttachment.loadOp                       = renderPassData.loadOp;
        depthAttachment.storeOp                      = renderPassData.depthStoreOp;
        depthAttachment.clearValue                   = clearValues[1];

        VkRenderingAttachmentInfoKHR stencilAttachment = depthAttachment;
        stencilAttachment.storeOp                      = VK_ATTACHMENT_STORE_OP_STORE;

        // note: using same load op for color and D/S
        std::vector<VkRenderingAttachmentInfoKHR> colorAttachments(colorAttachmentCount, depthAttachment);
        for (uint32_t i = 0; i < colorAttachmentCount; ++i)
        {
            auto &colorAttachment       = colorAttachments[i];
            colorAttachment.imageView   = m_sharedData.colorViews[i];
            colorAttachment.imageLayout = rpeConfig.colorLayout;
            colorAttachment.storeOp     = VK_ATTACHMENT_STORE_OP_STORE;
            colorAttachment.clearValue  = clearValues[0];
        }

        VkRenderingInfoKHR renderingInfo   = initVulkanStructure();
        renderingInfo.flags                = rpeConfig.flags;
        renderingInfo.renderArea           = rpeConfig.renderArea;
        renderingInfo.layerCount           = 1u;
        renderingInfo.colorAttachmentCount = colorAttachmentCount;
        renderingInfo.pColorAttachments    = colorAttachments.data();
        renderingInfo.pDepthAttachment     = &depthAttachment;
        renderingInfo.pStencilAttachment   = &stencilAttachment;

        vk.cmdBeginRendering(cmdBuffer, &renderingInfo);
#endif // CTS_USES_VULKANSC
    }
    else
    {
        VkRenderPassBeginInfo rpbi = initVulkanStructure();
        rpbi.renderPass            = *rpeConfig.renderingResourcesRef.get().renderPass;
        rpbi.framebuffer           = *rpeConfig.renderingResourcesRef.get().framebuffer;
        rpbi.renderArea            = rpeConfig.renderArea;
        rpbi.clearValueCount       = 2u;
        rpbi.pClearValues          = clearValues;

        VkSubpassBeginInfo sbi = initVulkanStructure();

        if (m_groupParams.renderingType == RENDERING_TYPE_RENDERPASS_LEGACY)
            vk.cmdBeginRenderPass(cmdBuffer, &rpbi, sbi.contents);
        else
            vk.cmdBeginRenderPass2(cmdBuffer, &rpbi, &sbi);
    }
}

void LRZTestInstance::nextSubpass(const DeviceInterface &vk, const VkCommandBuffer cmdBuffer, uint32_t renderPassIndex,
                                  uint32_t nextSubpassIndex) const
{
    VkSubpassBeginInfo subpassBeginInfo   = initVulkanStructure();
    subpassBeginInfo.contents             = VK_SUBPASS_CONTENTS_INLINE;
    const VkSubpassEndInfo subpassEndInfo = initVulkanStructure();

    if (m_groupParams.renderingType == RENDERING_TYPE_RENDERPASS_LEGACY)
        vk.cmdNextSubpass(cmdBuffer, subpassBeginInfo.contents);
    else if (m_groupParams.renderingType == RENDERING_TYPE_RENDERPASS2)
        vk.cmdNextSubpass2(cmdBuffer, &subpassBeginInfo, &subpassEndInfo);
    else
    {
        VkDependencyFlags depFlags  = VK_DEPENDENCY_BY_REGION_BIT;
        const auto &subpassInfoVect = m_renderingResourcesVect[renderPassIndex].subpassInfoVect;
        const auto [srcStage, srcAccess, dstStage, dstAccess] = getSubpassDependency(subpassInfoVect, nextSubpassIndex);
        auto memoryBarrier                                    = makeMemoryBarrier(srcAccess, dstAccess);

#ifndef CTS_USES_VULKANSC
        auto frag = subpassInfoVect[nextSubpassIndex].frag;
        if ((frag == FS::TEXEL_FETCH_COLOR_ATTACHMENT) || (frag == FS::TEXEL_FETCH_DS_ATTACHMENT))
            depFlags |= VK_DEPENDENCY_FEEDBACK_LOOP_BIT_EXT;
#endif // CTS_USES_VULKANSC

        vk.cmdPipelineBarrier(cmdBuffer, srcStage, dstStage, depFlags, 1u, &memoryBarrier, 0, 0, 0, 0);
    }
}

void LRZTestInstance::endRendering(const DeviceInterface &vk, const VkCommandBuffer cmdBuffer) const
{
    if (m_groupParams.renderingType == RENDERING_TYPE_DYNAMIC_RENDERING)
    {
#ifndef CTS_USES_VULKANSC
        vk.cmdEndRendering(cmdBuffer);
#endif // CTS_USES_VULKANSC
    }
    else if (m_groupParams.renderingType == RENDERING_TYPE_RENDERPASS_LEGACY)
        vk.cmdEndRenderPass(cmdBuffer);
    else if (m_groupParams.renderingType == RENDERING_TYPE_RENDERPASS2)
    {
        VkSubpassEndInfo subpassEndInfo = initVulkanStructure();
        vk.cmdEndRenderPass2(cmdBuffer, &subpassEndInfo);
    }
}

class BaseTestCase : public vkt::TestCase
{
public:
    BaseTestCase(tcu::TestContext &testCtx, const std::string &name, const TestParams &testParams,
                 const SharedGroupParams groupParams)
        : vkt::TestCase(testCtx, name)
        , m_testParams(testParams)
        , m_groupParams(groupParams)
    {
    }
    virtual ~BaseTestCase(void) = default;

    virtual void checkSupport(Context &context) const override;
    virtual void initPrograms(SourceCollections &programCollection) const override;
    virtual TestInstance *createInstance(Context &context) const override;

private:
    TestParams m_testParams;
    const SharedGroupParams m_groupParams;
};

void BaseTestCase::checkSupport(Context &context) const
{
    if (m_groupParams->renderingType == RENDERING_TYPE_RENDERPASS2)
        context.requireDeviceFunctionality("VK_KHR_create_renderpass2");
    else if (m_groupParams->renderingType == RENDERING_TYPE_DYNAMIC_RENDERING)
        context.requireDeviceFunctionality("VK_KHR_dynamic_rendering");

    const auto &vki     = context.getInstanceInterface();
    auto physicalDevice = context.getPhysicalDevice();

    checkPipelineConstructionRequirements(vki, physicalDevice, m_groupParams->pipelineConstructionType);

    bool usesBlit                  = false;
    bool usesClear                 = false;
    bool usesSecondary             = false;
    bool usesColorTexelFetch       = false;
    bool usesDepthTexelFetch       = false;
    bool usesMultipleSubpasses     = false;
    bool usesSubpassInput          = false;
    bool usesColorAttachmentAccess = false;
    bool usesDepthAttachmentAccess = false;
    bool usesFragStoresOrAtomics   = false;

    for (const auto &testStep : m_testParams.stepVect)
    {
        usesBlit |= (testStep.type == TestStepType::BLIT);
        usesClear |= (testStep.type == TestStepType::CLEAR_IMAGE);
        usesSecondary |= (testStep.type == TestStepType::BEGIN_SECONDARY);
        usesMultipleSubpasses |= (testStep.type == TestStepType::NEXT_SUBPASS);

        if (testStep.type == TestStepType::BIND_PIPELINE)
        {
            const auto &bpd = std::get<BindPipelineData>(testStep.data);
            usesColorTexelFetch |= (bpd.frag == FS::TEXEL_FETCH_COLOR_ATTACHMENT);
            usesDepthTexelFetch |= (bpd.frag == FS::TEXEL_FETCH_DS_ATTACHMENT);
            usesFragStoresOrAtomics |= (bpd.frag == FS::ATOMIC) || (bpd.frag == FS::IMAGE_STORE);

            usesSubpassInput |= (bpd.frag == FS::SUBPASS_INPUT_COLOR_ATTACHMENT) || //
                                (bpd.frag == FS::SUBPASS_INPUT_DS_ATTACHMENT) ||    //
                                (bpd.frag == FS::SUBPASS_INPUT_DS_ATTACHMENT_DEPTH_OVERRIDE);

            if (bpd.creationFlags & USE_ATTACHMENT_ACCESS)
            {
                usesColorAttachmentAccess |= (bpd.frag == FS::SUBPASS_INPUT_COLOR_ATTACHMENT);
                usesDepthAttachmentAccess |= (bpd.frag == FS::SUBPASS_INPUT_DS_ATTACHMENT) || //
                                             (bpd.frag == FS::SUBPASS_INPUT_DS_ATTACHMENT_DEPTH_OVERRIDE);
            }
        }
    }

    if (usesSecondary)
        context.requireDeviceFunctionality("VK_KHR_maintenance7");

    if (usesFragStoresOrAtomics)
        context.requireDeviceCoreFeature(DEVICE_CORE_FEATURE_FRAGMENT_STORES_AND_ATOMICS);

    if (usesBlit || usesClear || usesDepthTexelFetch)
    {
        VkFormatFeatureFlags formatFeatures = VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT;
        formatFeatures |= (usesClear) ? VK_FORMAT_FEATURE_TRANSFER_DST_BIT : 0;
        formatFeatures |= (usesBlit) ? VK_FORMAT_FEATURE_BLIT_DST_BIT : 0;
        formatFeatures |= (usesDepthTexelFetch) ? VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT : 0;

        VkFormatProperties formatProperties;
        vki.getPhysicalDeviceFormatProperties(physicalDevice, VK_FORMAT_D24_UNORM_S8_UINT, &formatProperties);
        if ((formatProperties.optimalTilingFeatures & formatFeatures) != formatFeatures)
        {
            vki.getPhysicalDeviceFormatProperties(physicalDevice, VK_FORMAT_D32_SFLOAT_S8_UINT, &formatProperties);
            if ((formatProperties.optimalTilingFeatures & formatFeatures) != formatFeatures)
                TCU_THROW(NotSupportedError, "Required format features not supported");
        }
    }

    if ((m_groupParams->renderingType == RENDERING_TYPE_DYNAMIC_RENDERING) &&
        (usesMultipleSubpasses || usesSubpassInput))
        context.requireDeviceFunctionality("VK_KHR_dynamic_rendering_local_read");

    if (usesColorTexelFetch || usesDepthTexelFetch)
        context.requireDeviceFunctionality("VK_EXT_attachment_feedback_loop_layout");

#ifndef CTS_USES_VULKANSC
    if (usesColorAttachmentAccess || usesDepthAttachmentAccess)
    {
        context.requireDeviceFunctionality("VK_EXT_rasterization_order_attachment_access");
        auto &roaaFeatures = context.getRasterizationOrderAttachmentAccessFeaturesEXT();
        if (usesColorAttachmentAccess && !roaaFeatures.rasterizationOrderColorAttachmentAccess)
            TCU_THROW(NotSupportedError, "rasterizationOrderColorAttachmentAccess feature not supported");
        if (usesDepthAttachmentAccess && !roaaFeatures.rasterizationOrderDepthAttachmentAccess)
            TCU_THROW(NotSupportedError, "rasterizationOrderDepthAttachmentAccess feature not supported");
    }
#else
    DE_UNREF(usesColorAttachmentAccess);
    DE_UNREF(usesDepthAttachmentAccess);
#endif // CTS_USES_VULKANSC
}

void BaseTestCase::initPrograms(SourceCollections &programCollection) const
{
    auto &pc = programCollection.glslSources;

    std::string commonShaderPreamble = R"(#version 450
        layout(push_constant) uniform PushConstant {
            vec4 color;
            float depth;
            float height;
            int mode;
        } pc;)";

    pc.add("vert") << glu::VertexSource(commonShaderPreamble + R"(
        void main(void)
        {
            gl_Position.x = (gl_VertexIndex & 1) * 2.0 - 1.0;
            gl_Position.z = pc.depth;
            gl_Position.w = 1.0;

            if (pc.mode == 0) // full-screen quad
                gl_Position.y = (gl_VertexIndex & 2) - 1.0;
            else
            {
                // draw one 1-pixel-tall strip per instance;
                // even rows when mode is 1, odd rows when mode is 2

                int row       = gl_InstanceIndex * 2 + (pc.mode - 1);
                float pixelH  = 2.0 / pc.height;
                float top     = -1.0 + float(row) * pixelH;
                float bottom  = top + pixelH;
                gl_Position.y = ((gl_VertexIndex & 2) == 0) ? top : bottom;
            }
        })");

    // iterate over all needed fragment shaders and generate them
    std::set<FS> requiredFragShaders;
    for (const auto &testStep : m_testParams.stepVect)
    {
        if (testStep.type != TestStepType::BIND_PIPELINE)
            continue;

        const auto &pipeline = std::get<BindPipelineData>(testStep.data);
        requiredFragShaders.insert(pipeline.frag);
    }

    auto rfsEnd             = requiredFragShaders.end();
    auto commonFragPreamble = commonShaderPreamble + "\n\t\tlayout(location = 0) out vec4 fragColor;\n";
    auto commonFragMain     = R"(
        void main(void)
        {
            gl_FragDepth = pc.depth;
            fragColor = pc.color;
        })";

    if (requiredFragShaders.find(FS::BASIC) != rfsEnd)
    {
        pc.add("basic-frag") << glu::FragmentSource(commonFragPreamble + R"(
            void main(void)
            {
                fragColor = pc.color;
            })");
    }
    if (requiredFragShaders.find(FS::DEPTH_GREATER) != rfsEnd)
    {
        pc.add("depth-greater-frag") << glu::FragmentSource(
            commonFragPreamble + "layout(depth_greater) out float gl_FragDepth;\n" + commonFragMain);
    }
    if (requiredFragShaders.find(FS::DEPTH_LESS) != rfsEnd)
    {
        pc.add("depth-less-frag") << glu::FragmentSource(
            commonFragPreamble + "layout(depth_less) out float gl_FragDepth;\n" + commonFragMain);
    }
    if (requiredFragShaders.find(FS::DEPTH_UNCHANGED) != rfsEnd)
    {
        pc.add("depth-unchanged-frag") << glu::FragmentSource(
            commonFragPreamble + "layout(depth_unchanged) out float gl_FragDepth;\n" + commonFragMain);
    }
    if (requiredFragShaders.find(FS::DEPTH_GREATER_OVERRIDE) != rfsEnd)
    {
        pc.add("depth-greater-override-frag") << glu::FragmentSource(commonFragPreamble + R"(
            layout(depth_greater) out float gl_FragDepth;
            void main(void)
            {
                gl_FragDepth = 1.0 - pc.depth;
                fragColor = pc.color;
            })");
    }
    if (requiredFragShaders.find(FS::DEPTH_LESS_OVERRIDE) != rfsEnd)
    {
        pc.add("depth-less-override-frag") << glu::FragmentSource(commonFragPreamble + R"(
            layout(depth_less) out float gl_FragDepth;
            void main(void)
            {
                gl_FragDepth = 1.0 - pc.depth;
                fragColor = pc.color;
            })");
    }
    if (requiredFragShaders.find(FS::WRITE_DEPTH_OVERRIDE) != rfsEnd)
    {
        pc.add("write-depth-override-frag") << glu::FragmentSource(commonFragPreamble + R"(
            void main(void)
            {
                gl_FragDepth = 1.0 - pc.depth;
                fragColor = pc.color;
            })");
    }
    if (requiredFragShaders.find(FS::EARLY_FRAG_TESTS) != rfsEnd)
    {
        pc.add("early-frag-tests-frag") << glu::FragmentSource(commonFragPreamble + R"(
            layout(early_fragment_tests) in;
            void main(void)
            {
                fragColor = pc.color;
            })");
    }
    if (requiredFragShaders.find(FS::DISCARD) != rfsEnd)
    {
        pc.add("discard-frag") << glu::FragmentSource(commonFragPreamble + R"(
            void main(void)
            {
                if (pc.color.a < 0.01)
                    discard;
                fragColor = pc.color;
            })");
    }
    if (requiredFragShaders.find(FS::ATOMIC) != rfsEnd)
    {
        pc.add("atomic-frag") << glu::FragmentSource(commonFragPreamble + R"(
            layout(binding = 0) buffer Buf
            {
                vec4 expectedEven;  // in, used for verification
                vec4 expectedOdd;   // in, used for verification
                uint isDifferent;   // out, verification expects this to be at index 8
                uint atomicValue;   // out, used only by atomic-frag
            };
            void main(void)
            {
                atomicAdd(atomicValue, 1u);
                fragColor = pc.color;
            })");
    }
    if (requiredFragShaders.find(FS::IMAGE_STORE) != rfsEnd)
    {
        pc.add("image-store-frag") << glu::FragmentSource(commonFragPreamble + R"(
            layout (binding = 0, rgba8) uniform writeonly image2D outImage;
            void main(void)
            {
                imageStore(outImage, ivec2(mod(gl_FragCoord.xy, 4.0)), vec4(2.0));
                fragColor = pc.color;
            })");
    }
    if (requiredFragShaders.find(FS::SUBPASS_INPUT_COLOR_ATTACHMENT) != rfsEnd)
    {
        pc.add("subpass-input-color-attachment-frag") << glu::FragmentSource(commonFragPreamble + R"(
            layout (input_attachment_index = 0, binding = 0) uniform subpassInput inputColor;
            void main(void)
            {
                vec4 src = pc.color;
                vec4 dst = subpassLoad(inputColor);
                fragColor = vec4(mix(dst.rgb, src.rgb, src.a), mix(dst.a, 1.0, src.a));
            })");
    }
    if (requiredFragShaders.find(FS::SUBPASS_INPUT_DS_ATTACHMENT) != rfsEnd)
    {
        pc.add("subpass-input-ds-attachment-frag") << glu::FragmentSource(commonFragPreamble + R"(
            layout (input_attachment_index = 0, binding = 0) uniform subpassInput inputDepth;
            void main(void)
            {
                vec4 src = pc.color;
                vec4 dst = vec4(subpassLoad(inputDepth).x);
                fragColor = vec4(mix(dst.rgb, src.rgb, src.a), mix(dst.a, 1.0, src.a));
            })");
    }
    if (requiredFragShaders.find(FS::SUBPASS_INPUT_DS_ATTACHMENT_DEPTH_OVERRIDE) != rfsEnd)
    {
        pc.add("subpass-input-ds-attachment-depth-override-frag") << glu::FragmentSource(commonFragPreamble + R"(
            layout (input_attachment_index = 0, binding = 0) uniform subpassInput inputDepth;
            void main(void)
            {
                vec4 src = pc.color;
                vec4 dst = vec4(subpassLoad(inputDepth).x);
                gl_FragDepth = min(dst.x, 0.3);
                fragColor = vec4(mix(dst.rgb, src.rgb, src.a), mix(dst.a, 1.0, src.a));
            })");
    }
    if (requiredFragShaders.find(FS::TEXEL_FETCH_COLOR_ATTACHMENT) != rfsEnd)
    {
        pc.add("texel-fetch-color-attachment-frag") << glu::FragmentSource(commonFragPreamble + R"(
            layout(binding = 0) uniform sampler2D colorTex;
            void main(void)
            {
                ivec2 coord = ivec2(gl_FragCoord.xy);
                vec4 src = pc.color;
                vec4 dst = texelFetch(colorTex, coord, 0);
                fragColor = vec4(mix(dst.rgb, src.rgb, src.a), mix(dst.a, 1.0, src.a));
            })");
    }
    if (requiredFragShaders.find(FS::TEXEL_FETCH_DS_ATTACHMENT) != rfsEnd)
    {
        pc.add("texel-fetch-ds-attachment-frag") << glu::FragmentSource(commonFragPreamble + R"(
            layout(binding = 0) uniform sampler2D depthTex;
            void main(void)
            {
                ivec2 coord = ivec2(gl_FragCoord.xy);
                vec4 src = pc.color;
                vec4 dst = vec4(texelFetch(depthTex, coord, 0).x);
                fragColor = vec4(mix(dst.rgb, src.rgb, src.a), mix(dst.a, 1.0, src.a));
            })");
    }

    pc.add("comp") << glu::ComputeSource(R"(#version 450
        layout(binding = 0, rgba8) readonly uniform image2D frame;
        layout(binding = 1) buffer Buf
        {
            vec4 expectedEven;  // in
            vec4 expectedOdd;   // in
            uint isDifferent;   // out, verification expects this to be at index 8
            uint atomicValue;   // out, used only by atomic-frag
        };
        void main()
        {
            vec4 expectedColor = mix(expectedEven, expectedOdd, float(gl_GlobalInvocationID.y % 2));
            if (length(imageLoad(frame, ivec2(gl_GlobalInvocationID.xy)) - expectedColor) > 0.01)
                atomicExchange(isDifferent, 1);
        })");
}

TestInstance *BaseTestCase::createInstance(Context &context) const
{
    auto &sharedData = tcu::retrieveSharedResource<SharedData>(this);
    sharedData.setup(context, IMAGE_SIZE);
    return new LRZTestInstance(context, m_testParams, m_groupParams, sharedData);
}

class FuzzTestBuilder
{
public:
    FuzzTestBuilder(uint32_t seed);
    void build(std::vector<TestStep> &stepVect);

protected:
    uint32_t randPercentage();
    std::pair<uint32_t, uint32_t> randDepthImageAndLayer(bool useSeparateDSImages);
    float randDepth(bool biasTowardsBounds = false);

    BeginRenderPassData fuzzRenderPassData(uint32_t depthImageIndex, uint32_t depthImageLayer, bool wasCleared);
    BindPipelineData fuzzPipelineData();
    DrawData fuzzDraw(const BindPipelineData &pipelineData);

private:
    de::Random m_rng;

    // spec doesn't guarantee that 0.3f written via depth clear is exactly equal to 0.3f
    // written via draw call - to prevent errors like that we try to use different depth value
    // in each operation
    const uint32_t m_uniqueDepthValuesCount = 21;
    std::vector<float> m_depthValuesVect;
};

FuzzTestBuilder::FuzzTestBuilder(uint32_t seed) : m_rng(seed)
{
    m_depthValuesVect.reserve(m_uniqueDepthValuesCount);
}

void FuzzTestBuilder::build(std::vector<TestStep> &stepVect)
{
    // determine number of renderpasses; 45% of cases will have 2rp; 20% of cases will have 3 RP
    uint32_t r              = randPercentage();
    uint32_t renderPassCont = 1 + (r > 55) + (r > 80) + (r > 92) + (r > 95);

    // determine if test will operate on layers of same depth image or on separate ds images
    bool useSeparateDSImages = (randPercentage() < 50);

    // we need to make sure each depth image view is cleared befor beeing used for the first time
    bool wasDepthViewCleared[DEPTH_IMAGE_COUNT][DEPTH_LAYER_COUNT]{};

    // force regeneration of depth values to reduce the chance that it will happen mid-test
    m_depthValuesVect.clear();

    for (uint32_t rpIndex = 0; rpIndex < renderPassCont; ++rpIndex)
    {
        // get random depth view and check if it was cleared;
        auto [depthImageIndex, depthImageLayer] = randDepthImageAndLayer(useSeparateDSImages);
        bool &wasCleared                        = wasDepthViewCleared[depthImageIndex][depthImageLayer];

        stepVect.emplace_back(TestStepType::BEGIN_RENDER_PASS,
                              fuzzRenderPassData(depthImageIndex, depthImageLayer, wasCleared));

        // mark used depth image layer as cleared
        wasCleared = true;

        BindPipelineData pipelineData;
        bool requirePipelineBind = true;

        // determine number of draw steps, 1-6 but biased toward 2-3
        r                  = randPercentage();
        uint32_t drawCount = 1 + (r > 20) + (r > 55) + (r > 80) + (r > 95) + (r > 97);

        for (uint32_t drawIndex = 0; drawIndex < drawCount; ++drawIndex)
        {
            // bind pipeline when necesery or 30% for new pipeline bind
            if (requirePipelineBind || (randPercentage() < 30))
            {
                pipelineData        = fuzzPipelineData();
                requirePipelineBind = false;
                stepVect.emplace_back(TestStepType::BIND_PIPELINE, pipelineData);
            }

            // 10% for suspend/resume
            if (randPercentage() < 10)
            {
                requirePipelineBind = true;
                stepVect.emplace_back(TestStepType::SUSPEND_RESUME_RENDERING);
            }

            // 10% for depth attachment clear
            if (randPercentage() < 10)
                stepVect.emplace_back(TestStepType::CLEAR_ATTACHMENT, ClearBlitCopyData{randDepth(), 0, 0});

            stepVect.emplace_back(TestStepType::DRAW, fuzzDraw(pipelineData));
        }

        stepVect.emplace_back(TestStepType::END_RENDER_PASS);

        // 40% for depth image clear / blit / copy
        r = randPercentage();
        if (r < 40)
        {
            auto [depthImage, depthLayer]               = randDepthImageAndLayer(useSeparateDSImages);
            wasDepthViewCleared[depthImage][depthLayer] = true;

            TestStepType stepType = TestStepType::BLIT;
            if (r < 10)
                stepType = TestStepType::CLEAR_IMAGE;
            else if (r < 20)
                stepType = TestStepType::COPY_BUFFER;
            else if (r < 30)
                stepType = TestStepType::COPY_IMAGE;

            stepVect.emplace_back(stepType, ClearBlitCopyData{randDepth(), depthImage, depthLayer});
        }
    }
}

uint32_t FuzzTestBuilder::randPercentage()
{
    return m_rng.getUint32() % 100;
}

std::pair<uint32_t, uint32_t> FuzzTestBuilder::randDepthImageAndLayer(bool useSeparateDSImages)
{
    uint32_t r = randPercentage();
    uint32_t i = (r < 75) ? 0 : (r < 90) ? 1 : 2;

    return useSeparateDSImages ? std::pair{i, 0u} : std::pair{0u, i};
}

float FuzzTestBuilder::randDepth(bool biasTowardsBounds)
{
    if (biasTowardsBounds)
    {
        uint32_t r = randPercentage();
        if (r < 45)
            return 1.0f;
        if (r < 80)
            return 0.0f;
    }

    if (m_depthValuesVect.empty())
    {
        // generate unique depth values from <0.0, 1.0> range
        float step = 1.0f / float(m_uniqueDepthValuesCount - 1);
        for (uint32_t i = 0; i < m_uniqueDepthValuesCount; ++i)
            m_depthValuesVect.push_back(std::clamp(step * float(i), 0.0f, 1.0f));

        // shuffle values
        m_rng.shuffle(m_depthValuesVect.begin(), m_depthValuesVect.end());
    }

    // get value from the back
    float depthValue = m_depthValuesVect.back();
    m_depthValuesVect.pop_back();
    return depthValue;
}

BeginRenderPassData FuzzTestBuilder::fuzzRenderPassData(uint32_t depthImageIndex, uint32_t depthImageLayer,
                                                        bool wasCleared)
{
    VkAttachmentLoadOp depthLoadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    if (wasCleared)
        depthLoadOp = (randPercentage() < 70) ? VK_ATTACHMENT_LOAD_OP_LOAD : depthLoadOp;

    uint32_t stencilClearValue = (randPercentage() < 80) ? 0 : m_rng.getInt(0, 0xFF);

    return {depthLoadOp,    VK_ATTACHMENT_STORE_OP_STORE, randDepth(true), stencilClearValue, depthImageIndex,
            depthImageLayer};
}

BindPipelineData FuzzTestBuilder::fuzzPipelineData()
{
    const FS fuzzFsVect[]{FS::BASIC,   FS::DEPTH_GREATER,    FS::DEPTH_LESS, FS::DEPTH_UNCHANGED,
                          FS::DISCARD, FS::EARLY_FRAG_TESTS, FS::ATOMIC,     FS::IMAGE_STORE};

    BindPipelineData bpd{FS::BASIC};
    bpd.colorAttachmentIndex      = 0;
    bpd.inputColorAttachmentIndex = VK_ATTACHMENT_UNUSED;
    bpd.inputDepthAttachmentIndex = VK_ATTACHMENT_UNUSED;

    uint32_t r = randPercentage();
    if (r < 35)
    {
        bpd.frag = fuzzFsVect[m_rng.getInt(0, (int)std::size(fuzzFsVect) - 1)];

        // decrese chance for DISCARD and EARLY_FRAG_TESTS
        if ((bpd.frag == FS::DISCARD) || (bpd.frag == FS::EARLY_FRAG_TESTS))
            bpd.frag = (r < 5) ? FS::BASIC : bpd.frag;
    }

    // depth test 85%
    bpd.depthTest  = DepthTest(randPercentage() < 85);
    bpd.depthWrite = DepthWrite((bpd.depthTest == DepthTest::ENABLE) && (randPercentage() < 75));

    // pick compare operation, bias toward LESS / GREATER since those are the interesting LRZ ops
    r                  = randPercentage();
    bpd.depthCompareOp = VK_COMPARE_OP_LESS;
    if (r > 93)
        bpd.depthCompareOp = VK_COMPARE_OP_NEVER;
    else if (r > 87)
        bpd.depthCompareOp = VK_COMPARE_OP_ALWAYS;
    else if (r > 81)
        bpd.depthCompareOp = VK_COMPARE_OP_NOT_EQUAL;
    else if (r > 74)
        bpd.depthCompareOp = VK_COMPARE_OP_EQUAL;
    else if (r > 64)
        bpd.depthCompareOp = VK_COMPARE_OP_GREATER_OR_EQUAL;
    else if (r > 54)
        bpd.depthCompareOp = VK_COMPARE_OP_LESS_OR_EQUAL;
    else if (r > 27)
        bpd.depthCompareOp = VK_COMPARE_OP_GREATER;

    // stencil 5%
    bpd.stencilTest = StencilTest(randPercentage() < 5);
    if (bpd.stencilTest == StencilTest::ENABLE)
    {
        auto &stencil       = bpd.stencilState;
        stencil.compareOp   = (VkCompareOp)m_rng.getInt(0, VK_COMPARE_OP_LAST - 1);
        stencil.passOp      = (VkStencilOp)m_rng.getInt(0, VK_STENCIL_OP_LAST - 1);
        stencil.failOp      = (VkStencilOp)m_rng.getInt(0, VK_STENCIL_OP_LAST - 1);
        stencil.depthFailOp = (VkStencilOp)m_rng.getInt(0, VK_STENCIL_OP_LAST - 1);
        stencil.compareMask = (randPercentage() > 70) ? 0xFF : m_rng.getInt(0, 0xFF);
        stencil.writeMask   = (randPercentage() > 70) ? 0xFF : m_rng.getInt(0, 0xFF);
        stencil.reference   = m_rng.getInt(0, 0xFF);
    }

    // blend 15%
    bpd.blend = Blend(randPercentage() < 15);

    // partial color mask 3%
    bpd.colorWriteMask = 0xF;
    if (randPercentage() < 3)
    {
        auto &mask = bpd.colorWriteMask;
        mask       = 0;

        for (uint32_t component = 0; component < 4; component++)
            mask |= (randPercentage() < 50) * (VK_COLOR_COMPONENT_R_BIT << component);
        mask = (mask) ? mask : 0xF;
    }

    // alpha to coverage 5%
    bpd.creationFlags |= ((randPercentage() < 5) ? USE_ALPHA_TO_COVERAGE : 0);

    return bpd;
}

DrawData FuzzTestBuilder::fuzzDraw(const BindPipelineData &pipelineData)
{
    const float colorValue[]{0.0f, 0.25f, 0.5f, 0.75f, 1.0f};
    tcu::Vec4 color{1};

    for (uint32_t i = 0; i < 3; ++i)
        color[i] = colorValue[m_rng.getInt(0, std::size(colorValue) - 1)];

    if (pipelineData.creationFlags & USE_ALPHA_TO_COVERAGE)
        color[3] = 1.0f * (randPercentage() < 50);
    else if (pipelineData.frag != FS::DISCARD)
        color[3] = (randPercentage() < 20) ? 1.0f : colorValue[m_rng.getInt(0, 3)];

    return {color, randDepth(), 1.0f, DrawMode::FULL_QUAD};
}

class LRZTestGroup : public tcu::TestCaseGroup
{
public:
    LRZTestGroup(tcu::TestContext &testCtx, const char *name, const SharedGroupParams groupParams)
        : tcu::TestCaseGroup(testCtx, name)
        , m_groupParams(groupParams)
    {
    }

    void init(void) override;

protected:
    tcu::TestCaseGroup *createFuzzGroup(uint32_t count, uint32_t seed);

private:
    const SharedGroupParams m_groupParams;
};

tcu::TestCaseGroup *LRZTestGroup::createFuzzGroup(uint32_t count, uint32_t seed)
{
    FuzzTestBuilder testBuilder(seed + m_groupParams->renderingType + m_groupParams->useSecondaryCmdBuffer +
                                m_groupParams->secondaryCmdBufferCompletelyContainsDynamicRenderpass);

    de::MovePtr<tcu::TestCaseGroup> fuzzGroup(new tcu::TestCaseGroup(m_testCtx, "fuzz"));
    for (uint32_t caseIndex = 0; caseIndex < count; ++caseIndex)
    {
        TestParams testParams{std::to_string(caseIndex)};
        testBuilder.build(testParams.stepVect);

        fuzzGroup->addChild(new BaseTestCase(m_testCtx, testParams.name, testParams, m_groupParams));
    }

    return fuzzGroup.release();
}

void LRZTestGroup::init(void)
{
    using namespace StepHelpers;

    setSharedResource(std::make_unique<SharedData>());

    // Each test is constructed from a series of steps that are used to build test command buffer.
    // To simplify test configuration, some steps are removed/inserted in the preprocessSteps method.

    FS fsb = FS::BASIC;
    const std::vector<TestParams> directionChangeVect{
        // Direction change with depth write -> invalidates LRZ.
        // Uses checkerboard rows so both GREATER and LESS draws write
        // fragments into the same LRZ block. Draw 2 (full screen,
        // GREATER 0.3) gets rejected by corrupted LRZ values.
        {"greater_to_less_write",
         {beginRenderPass(VK_ATTACHMENT_LOAD_OP_CLEAR, 0.5f),
          bindPipeline(VK_COMPARE_OP_GREATER),           //
          draw({1, 0, 0, 1}, 0.8f, DrawMode::ODD_ROWS),  //
          bindPipeline(VK_COMPARE_OP_LESS),              //
          draw({0, 1, 0, 1}, 0.2f, DrawMode::EVEN_ROWS), //
          bindPipeline(VK_COMPARE_OP_GREATER),           //
          draw({0, 1, 1, 1}, 0.3f),                      //
          endRenderPass()}},

        // LESS -> GREATER direction change on checkerboard.
        // Clear=1.0. Draw 0 (even, LESS 0.2) lowers LRZ to 0.2.
        // Draw 1 (odd, GREATER 0.8) raises shared-block LRZ to 0.8.
        // Draw 2 (full, GREATER 0.7): on even rows real depth=0.2,
        // 0.7>0.2=true -> should draw, but LRZ=0.8 rejects (0.7 <= 0.8).
        {"less_to_greater_write",
         {beginRenderPass(),
          bindPipeline(VK_COMPARE_OP_LESS),              //
          draw({1, 0, 0, 1}, 0.2f, DrawMode::EVEN_ROWS), //
          bindPipeline(VK_COMPARE_OP_GREATER),           //
          draw({0, 1, 0, 1}, 0.8f, DrawMode::ODD_ROWS),  //
          bindPipeline(VK_COMPARE_OP_GREATER),           //
          draw({0, 1, 1, 1}, 0.7f),                      //
          endRenderPass()}},

        // Same as greater_to_less_write but with LESS_OR_EQUAL / GREATER_OR_EQUAL
        {"ge_to_le_write",
         {beginRenderPass(VK_ATTACHMENT_LOAD_OP_CLEAR, 0.5f),
          bindPipeline(VK_COMPARE_OP_GREATER_OR_EQUAL),  //
          draw({1, 0, 0, 1}, 0.8f, DrawMode::ODD_ROWS),  //
          bindPipeline(VK_COMPARE_OP_LESS_OR_EQUAL),     //
          draw({0, 1, 0, 1}, 0.2f, DrawMode::EVEN_ROWS), //
          bindPipeline(VK_COMPARE_OP_GREATER_OR_EQUAL),  //
          draw({0, 1, 1, 1}, 0.3f),                      //
          endRenderPass()}},

        // Double direction change -> GREATER -> LESS -> GREATER.
        // 4 draws with checkerboard. After two direction flips the LRZ
        // buffer is thoroughly corrupted.
        {"double_flip",
         {beginRenderPass(VK_ATTACHMENT_LOAD_OP_CLEAR, 0.5f),
          bindPipeline(VK_COMPARE_OP_GREATER),           //
          draw({1, 0, 0, 1}, 0.8f, DrawMode::ODD_ROWS),  //
          bindPipeline(VK_COMPARE_OP_LESS),              //
          draw({0, 1, 0, 1}, 0.2f, DrawMode::EVEN_ROWS), //
          bindPipeline(VK_COMPARE_OP_GREATER),           //
          draw({0, 0, 1, 1}, 0.6f, DrawMode::ODD_ROWS),  //
          bindPipeline(VK_COMPARE_OP_GREATER),           //
          draw({0, 1, 1, 1}, 0.3f),                      //
          endRenderPass()}},

        // Full-screen draws only.
        // LESS with blend, then LESS with write, then GREATER overwrites
        {"fuzz_less_blend_to_greater",
         {beginRenderPass(),
          bindBlendPipeline(VK_COMPARE_OP_LESS, DepthWrite::DISABLE, Blend::ENABLE,
                            VK_COLOR_COMPONENT_B_BIT), //
          draw({0, 0.5f, 0, 1}, 0.5f),                 //
          bindBlendPipeline(VK_COMPARE_OP_LESS, DepthWrite::ENABLE, Blend::ENABLE, 0),
          draw({0.25f, 0.5f, 1.0f, 0.75f}, 0.2f),  //
          bindPipeline(VK_COMPARE_OP_GREATER),     //
          draw({0.25f, 1.0f, 1.0f, 0.25f}, 0.75f), //
          endRenderPass()}},

        // LESS -> GREATER without depth write -> no invalidation
        {"less_to_greater_no_write",
         {beginRenderPass(),
          bindPipeline(VK_COMPARE_OP_LESS),                                                 //
          draw({1, 0, 0, 1}, 0.5f),                                                         //
          bindPipeline(VK_COMPARE_OP_GREATER, fsb, DepthTest::ENABLE, DepthWrite::DISABLE), //
          draw({0, 1, 0, 1}, 0.8f),
          suspendResumeRendering(),         //
          bindPipeline(VK_COMPARE_OP_LESS), //
          draw({0, 0, 1, 1}, 0.4f),         //
          endRenderPass()}},
    };

    const std::vector<TestParams> directionPreserveVect{

        // GREATER -> EQUAL -> GREATER preserves direction
        {"greater_equal_greater",
         {beginRenderPass(VK_ATTACHMENT_LOAD_OP_CLEAR, 0.0f),
          bindPipeline(VK_COMPARE_OP_GREATER), //
          draw({1, 0, 0, 1}, 0.5f),            //
          bindPipeline(VK_COMPARE_OP_EQUAL),   //
          draw({0, 1, 0, 1}, 0.5f),            //
          bindPipeline(VK_COMPARE_OP_GREATER), //
          draw({0, 0, 1, 1}, 0.8f),            //
          endRenderPass()}},

        // GREATER -> EQUAL -> LESS invalidates
        {"greater_equal_less",
         {beginRenderPass(VK_ATTACHMENT_LOAD_OP_CLEAR, 0.0f),
          bindPipeline(VK_COMPARE_OP_GREATER), //
          draw({1, 0, 0, 1}, 0.5f),            //
          bindPipeline(VK_COMPARE_OP_EQUAL),   //
          draw({0, 1, 0, 1}, 0.5f),            //
          bindPipeline(VK_COMPARE_OP_LESS),    //
          draw({0, 0, 1, 1}, 0.3f),            //
          endRenderPass()}},

        // LESS -> ALWAYS with depth write -> invalidates
        {"less_to_always_write",
         {beginRenderPass(),
          bindPipeline(VK_COMPARE_OP_LESS),   //
          draw({1, 0, 0, 1}, 0.5f),           //
          bindPipeline(VK_COMPARE_OP_ALWAYS), //
          draw({0, 1, 0, 1}, 0.8f),           //
          bindPipeline(VK_COMPARE_OP_LESS),   //
          draw({0, 0, 1, 1}, 0.7f),           //
          endRenderPass()}},

        // LESS -> ALWAYS without depth write -> no invalidation
        {"less_to_always_no_write",
         {beginRenderPass(),
          bindPipeline(VK_COMPARE_OP_LESS),                                                //
          draw({1, 0, 0, 1}, 0.5f),                                                        //
          bindPipeline(VK_COMPARE_OP_ALWAYS, fsb, DepthTest::ENABLE, DepthWrite::DISABLE), //
          draw({0, 1, 0, 1}, 0.8f),
          bindPipeline(VK_COMPARE_OP_LESS), //
          draw({0, 0, 1, 1}, 0.4f),         //
          endRenderPass()}},

        // LESS -> NOT_EQUAL with depth write -> invalidates
        {"less_to_not_equal_write",
         {beginRenderPass(),
          bindPipeline(VK_COMPARE_OP_LESS),      //
          draw({1, 0, 0, 1}, 0.5f),              //
          bindPipeline(VK_COMPARE_OP_NOT_EQUAL), //
          draw({0, 1, 0, 1}, 0.8f),              //
          bindPipeline(VK_COMPARE_OP_LESS),      //
          draw({0, 0, 1, 1}, 0.7f),              //
          endRenderPass()}},

        // LESS -> NEVER -> LESS re-enables LRZ
        {"less_never_less",
         {beginRenderPass(),
          bindPipeline(VK_COMPARE_OP_LESS),  //
          draw({1, 0, 0, 1}, 0.5f),          //
          bindPipeline(VK_COMPARE_OP_NEVER), //
          draw({0, 1, 0, 1}, 0.3f),          //
          bindPipeline(VK_COMPARE_OP_LESS),  //
          draw({0, 0, 1, 1}, 0.4f),          //
          endRenderPass()}},

        // No depth test enabled at all
        {"no_depth_test",
         {beginRenderPass(),                                                               //
          bindPipeline(VK_COMPARE_OP_NEVER, fsb, DepthTest::DISABLE, DepthWrite::DISABLE), //
          draw({1, 0, 0, 1}, 0.5f),                                                        //
          draw({0, 1, 0, 1}, 0.3f),                                                        //
          endRenderPass()}},
    };

    const std::vector<TestParams> blendVect{
        // The blending + depth write corruption scenario
        {"depth_corruption_scenario",
         {beginRenderPass(VK_ATTACHMENT_LOAD_OP_CLEAR, 0.0f),
          bindPipeline(VK_COMPARE_OP_GREATER),                                         //
          draw({1, 0, 0, 1}, 0.1f),                                                    //
          bindBlendPipeline(VK_COMPARE_OP_GREATER, DepthWrite::ENABLE, Blend::ENABLE), //
          draw({0, 1, 0, 0.5f}, 0.4f),                                                 //
          bindPipeline(VK_COMPARE_OP_GREATER),                                         //
          draw({0, 0, 1, 1}, 0.2f),                                                    //
          endRenderPass()}},

        // Partial color mask + depth write -> disables LRZ write
        {"partial_color_mask_depth_write",
         {beginRenderPass(),
          bindPipeline(VK_COMPARE_OP_LESS), //
          draw({1, 0, 0, 1}, 0.5f),         //
          bindBlendPipeline(VK_COMPARE_OP_LESS, DepthWrite::ENABLE, Blend::DISABLE,
                            VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT),
          draw({0, 1, 0, 1}, 0.3f), //
          endRenderPass()}},

        // Draw 1 writes color+depth, draw 2 writes depth only (all color writes disabled).
        // LRZ write must be disabled for the RP because draw 1's depth-only write could
        // corrupt the LRZ buffer. If LRZ write is not disabled, draw 2 writes LRZ=0.4 and
        // draw 1 at depth 0.1 is rejected by LRZ in the rendering pass.
        {"color_masked_after_color_depth",
         {beginRenderPass(VK_ATTACHMENT_LOAD_OP_CLEAR, 0.0f),
          bindPipeline(VK_COMPARE_OP_GREATER),                                             //
          draw({1, 0, 0, 1}, 0.1f),                                                        //
          bindBlendPipeline(VK_COMPARE_OP_GREATER, DepthWrite::ENABLE, Blend::DISABLE, 0), //
          draw({0, 1, 0, 1}, 0.4f),                                                        //
          bindPipeline(VK_COMPARE_OP_GREATER),                                             //
          draw({0, 0, 1, 1}, 0.2f),                                                        //
          endRenderPass()}},
    };

    const std::vector<TestParams> edgeVect{
        // vkCmdClearAttachments on depth mid-RP -> invalidates LRZ
        {"mid_rp_depth_clear",
         {beginRenderPass(),
          bindPipeline(VK_COMPARE_OP_LESS), //
          draw({1, 0, 0, 1}, 0.5f),         //
          clearDepthAttachment(0.8f),       //
          draw({0, 0, 1, 1}, 0.7f),         //
          endRenderPass()}},

        // Depth bounds test coexists with LRZ
        {"depth_bounds_test",
         {beginRenderPass(),
          bindPipeline(VK_COMPARE_OP_LESS), //
          draw({1, 0, 0, 1}, 0.5f),         //
          draw({0, 1, 0, 1}, 0.3f),         //
          endRenderPass()}},

        // No depth attachment - LRZ should be fully disabled
        {"no_depth_attachment",
         {beginRenderPass(),                                               //
          bindPipeline(VK_COMPARE_OP_LESS, FS::BASIC, DepthTest::DISABLE), //
          draw({1, 0, 0, 1}, 0.5f),                                        //
          draw({0, 1, 0, 1}, 0.3f),                                        //
          endRenderPass()}},

        // Alpha to coverage + depth write -> LRZ write disabled.
        {"alpha_to_coverage",
         {beginRenderPass(VK_ATTACHMENT_LOAD_OP_CLEAR, 0.0f),
          bindPipeline(VK_COMPARE_OP_GREATER), //
          draw({1, 0, 0, 1}, 0.1f),
          bindBlendPipeline(VK_COMPARE_OP_GREATER, DepthWrite::ENABLE, Blend::DISABLE, 15U, USE_ALPHA_TO_COVERAGE),
          draw({0, 1, 0, 0}, 0.4f),
          bindPipeline(VK_COMPARE_OP_GREATER), //
          draw({0, 0, 1, 1}, 0.2f),            //
          endRenderPass()}},
    };

    const std::vector<TestParams> stencilVect{
        // Stencil compare != ALWAYS disables LRZ write
        // Draw 1's stencil EQUAL ref = 1 fails(stencil buffer is 0), so the fragment is killed and
        // depth stays at 0.5. If LRZ write were not *disabled, LRZ would record 0.3,
        // and draw 2 at depth 0.4(which should pass against real depth 0.5) would be incorrectly rejected.
        {"compare_neq_always",
         {beginRenderPass(), //
          bindPipeline(VK_COMPARE_OP_LESS),
          // Draw 1: establish depth = 0.5, stencil stays 0 (clear value)
          draw({1, 0, 0, 1}, 0.5f),
          bindPipeline(VK_COMPARE_OP_LESS, fsb, DepthTest::ENABLE, DepthWrite::ENABLE, StencilTest::ENABLE,
                       VK_COMPARE_OP_EQUAL, VK_STENCIL_OP_KEEP, VK_STENCIL_OP_KEEP, VK_STENCIL_OP_KEEP, 0xFF, 0xFF,
                       0x1),
          // Draw 2: stencil EQUAL ref = 1 fails(buf = 0), fragment killed, depth stays 0.5. LRZ write must be disabled.
          draw({0, 1, 0, 1}, 0.3f), //
          bindPipeline(VK_COMPARE_OP_LESS),
          // Draw 3: depth 0.4 < 0.5 -> should pass. If LRZ was wrongly written to 0.3 above, LRZ rejects(0.4 >= 0.3).
          draw({0, 0, 1, 1}, 0.4f), //
          endRenderPass()}},

        // Stencil depthFailOp writes stencil on depth fail
        // Draw 2 fails depth(0.8 not< 0.5) but depthFailOp = REPLACE must still write stencil = 0x42.
        // If LRZ incorrectly rejects draw 2, the stencil write is skipped and draw 3(which requires
        // stencil == 0x42) will fail, producing wrong color.
        {"stencil_depth_fail_op_writes",
         {beginRenderPass(),
          bindPipeline(VK_COMPARE_OP_LESS), //
          draw({1, 0, 0, 1}, 0.5f),
          // depth fails(0.8 not< 0.5), depthFailOp writes stencil = 0x42. LRZ must be disabled so this draw executes.
          bindPipeline(VK_COMPARE_OP_LESS, fsb, DepthTest::ENABLE, DepthWrite::ENABLE, StencilTest::ENABLE,
                       VK_COMPARE_OP_ALWAYS, VK_STENCIL_OP_KEEP, VK_STENCIL_OP_KEEP, VK_STENCIL_OP_REPLACE, 0xFF, 0xFF,
                       0x42),
          draw({0, 1, 0, 1}, 0.8f),
          // Draw 3: stencil EQUAL ref = 0x42 gates a depth - passing draw.
          // If draw 1's stencil write was skipped, stencil is 0 -> fails.
          bindPipeline(VK_COMPARE_OP_LESS, fsb, DepthTest::ENABLE, DepthWrite::ENABLE, StencilTest::ENABLE,
                       VK_COMPARE_OP_EQUAL, VK_STENCIL_OP_KEEP, VK_STENCIL_OP_KEEP, VK_STENCIL_OP_KEEP, 0xFF, 0x0,
                       0x42),
          draw({0, 0, 1, 1}, 0.3f), //
          endRenderPass()}},

        // The blending + depth write corruption scenario
        {"always_both_faces",
         {beginRenderPass(),
          // Draw 1: establish depth=0.1
          bindPipeline(VK_COMPARE_OP_GREATER), //
          draw({1, 0, 0, 1}, 0.1f),
          // Draw 2: stencil ALWAYS passOp=REPLACE triggers stencil_written_based_on_depth_test.
          // LRZ write must be disabled.
          bindPipeline(VK_COMPARE_OP_GREATER, fsb, DepthTest::ENABLE, DepthWrite::ENABLE, StencilTest::ENABLE,
                       VK_COMPARE_OP_GREATER, VK_STENCIL_OP_REPLACE, VK_STENCIL_OP_KEEP, VK_STENCIL_OP_KEEP, 0xFF, 0xFF,
                       0x1),
          draw({0, 1, 0, 0.5f}, 0.4f),
          // Draw 3: fails depth (0.2 < 0.4)
          bindPipeline(VK_COMPARE_OP_GREATER), //
          draw({0, 0, 1, 1}, 0.2f),            //
          endRenderPass()}},
    };

    const std::vector<TestParams> fragmentShaderVect{

        // layout(depth_greater) + LESS compare
        {"depth_greater_with_less_compare",
         {beginRenderPass(),                                   //
          bindPipeline(VK_COMPARE_OP_LESS, FS::DEPTH_GREATER), //
          draw({1, 0, 0, 1}, 0.5f),                            //
          draw({0, 1, 0, 1}, 0.3f),                            //
          endRenderPass()}},

        // layout(depth_less) + LESS compare -> LRZ disabled for draw
        {"depth_less_with_less_compare",
         {beginRenderPass(),
          bindPipeline(VK_COMPARE_OP_LESS),                 //
          draw({1, 0, 0, 1}, 0.5f),                         //
          bindPipeline(VK_COMPARE_OP_LESS, FS::DEPTH_LESS), //
          draw({0, 1, 0, 1}, 0.3f),                         //
          endRenderPass()}},

        // layout(depth_unchanged) + any compare
        {"depth_unchanged",
         {beginRenderPass(),                                     //
          bindPipeline(VK_COMPARE_OP_LESS, FS::DEPTH_UNCHANGED), //
          draw({1, 0, 0, 1}, 0.5f),                              //
          draw({0, 1, 0, 1}, 0.3f),                              //
          endRenderPass()}},

        // layout(depth_greater) + GREATER compare -> incompatible.
        // FS with depth_greater hint writes 1.0 - pc.depth(increases depth).
        // Draw 2: vertex depth = 0.3, FS depth = 0.7. LRZ sees 0.3 > 0.5 = false -> rejects.
        // Real test: 0.7 > 0.5 = true -> should draw.
        {"depth_greater_with_greater_compare",
         {beginRenderPass(VK_ATTACHMENT_LOAD_OP_CLEAR, 0.0f),
          bindPipeline(VK_COMPARE_OP_GREATER),                             //
          draw({1, 0, 0, 1}, 0.5f),                                        //
          bindPipeline(VK_COMPARE_OP_GREATER, FS::DEPTH_GREATER_OVERRIDE), //
          draw({0, 1, 0, 1}, 0.3f),                                        //
          endRenderPass()}},

        // layout(depth_less) + LESS compare -> incompatible.
        // FS with depth_less hint writes 1.0 - pc.depth(decreases depth).
        // Draw 2: vertex depth = 0.7, FS depth = 0.3. LRZ sees 0.7 < 0.5 = false -> rejects.
        // Real test: 0.3 < 0.5 = true -> should draw.
        {"depth_less_override_with_less_compare",
         {beginRenderPass(),
          bindPipeline(VK_COMPARE_OP_LESS),                          //
          draw({1, 0, 0, 1}, 0.5f),                                  //
          bindPipeline(VK_COMPARE_OP_LESS, FS::DEPTH_LESS_OVERRIDE), //
          draw({0, 1, 0, 1}, 0.7f),                                  //
          endRenderPass()}},

        // FS writes gl_FragDepth with no layout hint -> LRZ must be disabled.
        // Draw 2 uses WRITE_DEPTH_OVERRIDE which writes gl_FragDepth = 1.0 - 0.8 = 0.2.
        // Vertex depth 0.8 would fail * LRZ(0.8 > 0.5), but post - FS depth 0.2 passes LESS(0.2 < 0.5).
        // If LRZ isn't disabled, the fragment is incorrectly rejected.
        {"frag_depth_no_hint",
         {beginRenderPass(),
          bindPipeline(VK_COMPARE_OP_LESS),                           //
          draw({1, 0, 0, 1}, 0.5f),                                   //
          bindPipeline(VK_COMPARE_OP_LESS, FS::WRITE_DEPTH_OVERRIDE), //
          draw({0, 1, 0, 1}, 0.8f),                                   //
          endRenderPass()}},

        // layout(early_fragment_tests) -> normal LRZ.
        {"early_frag_tests",
         {beginRenderPass(),                                      //
          bindPipeline(VK_COMPARE_OP_LESS, FS::EARLY_FRAG_TESTS), //
          draw({1, 0, 0, 1}, 0.5f),                               //
          draw({0, 1, 0, 1}, 0.3f),                               //
          endRenderPass()}},

        // FS with discard + depth write -> LRZ write disabled.
        // Draw 2 discards(alpha = 0) so depth stays at 0.1. If LRZ write were not disabled,
        // LRZ would record 0.4(written before late - Z evaluates discard).
        // Draw 3 at 0.2 GREATER would then be incorrectly rejected by LRZ(0.2 not> 0.4).
        {"discard_with_depth_write",
         {beginRenderPass(VK_ATTACHMENT_LOAD_OP_CLEAR, 0.0f),
          bindPipeline(VK_COMPARE_OP_GREATER),              //
          draw({1, 0, 0, 1}, 0.1f),                         //
          bindPipeline(VK_COMPARE_OP_GREATER, FS::DISCARD), //
          draw({0, 1, 0, 0}, 0.4f),                         //
          bindPipeline(VK_COMPARE_OP_GREATER),              //
          draw({0, 0, 1, 1}, 0.2f),                         //
          endRenderPass()}},

        {"atomics",
         {beginRenderPass(VK_ATTACHMENT_LOAD_OP_CLEAR, 0.0f),
          bindPipeline(VK_COMPARE_OP_GREATER),             //
          draw({1, 0, 0, 1}, 0.1f),                        //
          bindPipeline(VK_COMPARE_OP_GREATER, FS::ATOMIC), //
          draw({0, 1, 0, 0}, 0.4f),                        //
          bindPipeline(VK_COMPARE_OP_GREATER),             //
          draw({0, 0, 1, 1}, 0.2f),                        //
          endRenderPass()}},

        {"image_store",
         {beginRenderPass(VK_ATTACHMENT_LOAD_OP_CLEAR, 0.0f),
          bindPipeline(VK_COMPARE_OP_GREATER),                  //
          draw({1, 0, 0, 1}, 0.1f),                             //
          bindPipeline(VK_COMPARE_OP_GREATER, FS::IMAGE_STORE), //
          draw({0, 1, 0, 0}, 0.4f),                             //
          bindPipeline(VK_COMPARE_OP_GREATER),                  //
          draw({0, 0, 1, 1}, 0.2f),                             //
          endRenderPass()}},
    };

    const std::vector<TestParams> feedbackLoopVect{

        {"subpass_input_color_with_blending",
         {beginRenderPass(),
          bindPipeline(VK_COMPARE_OP_LESS), //
          draw({1, 0, 0, 1}, 0.5f),         //
          nextSubpass(),                    //
          bindInputPipeline(VK_COMPARE_OP_LESS, FS::SUBPASS_INPUT_COLOR_ATTACHMENT, DepthTest::ENABLE,
                            DepthWrite::ENABLE, 0, 0),
          draw({0, 1, 0, 0.5f}, 0.3f), //
          endRenderPass()}},

        {"subpass_input_ds_with_blending",
         {beginRenderPass(),
          bindPipeline(VK_COMPARE_OP_LESS), //
          draw({1, 0, 0, 1}, 0.5f),         //
          nextSubpass(),                    //
          bindInputPipeline(VK_COMPARE_OP_LESS, FS::SUBPASS_INPUT_DS_ATTACHMENT_DEPTH_OVERRIDE, DepthTest::ENABLE,
                            DepthWrite::ENABLE, 0, VK_ATTACHMENT_UNUSED, 0),
          draw({0, 1, 0, 0.5f}, 0.3f),      //
          nextSubpass(),                    //
          bindPipeline(VK_COMPARE_OP_LESS), //
          draw({0, 0, 1, 1}, 0.4f),         //
          endRenderPass()}},

        {"single_pass_input_color_with_blending",
         {beginRenderPass(),                           //
          bindPipeline(VK_COMPARE_OP_LESS, FS::BASIC), //
          draw({0, 1, 0, 1}, 0.5f),                    //
          endRenderPass(),                             //
          beginRenderPass(VK_ATTACHMENT_LOAD_OP_LOAD), //
          bindInputPipeline(VK_COMPARE_OP_LESS, FS::SUBPASS_INPUT_COLOR_ATTACHMENT, DepthTest::ENABLE,
                            DepthWrite::ENABLE, 0, 0),
          draw({1, 0, 0, 0.5f}, 0.3f), //
          endRenderPass()}},

        {"single_pass_input_ds_with_blending",
         {beginRenderPass(),                           //
          bindPipeline(VK_COMPARE_OP_LESS, FS::BASIC), //
          draw({0, 1, 0, 1}, 0.5f),                    //
          endRenderPass(),                             //
          beginRenderPass(VK_ATTACHMENT_LOAD_OP_LOAD), //
          bindInputPipeline(VK_COMPARE_OP_LESS, FS::SUBPASS_INPUT_DS_ATTACHMENT_DEPTH_OVERRIDE, DepthTest::ENABLE,
                            DepthWrite::ENABLE, 0, VK_ATTACHMENT_UNUSED, 0),
          draw({1, 0, 0, 0.5f}, 0.3f),                 //
          endRenderPass(),                             //
          beginRenderPass(VK_ATTACHMENT_LOAD_OP_LOAD), //
          bindPipeline(VK_COMPARE_OP_LESS, FS::BASIC), //
          draw({0, 0, 1, 1}, 0.4f),                    //
          endRenderPass()}},

#ifndef CTS_USES_VULKANSC
        {"texel_fetch_color_with_blending",
         {setLayout(ImageType::COLOR, VK_IMAGE_LAYOUT_ATTACHMENT_FEEDBACK_LOOP_OPTIMAL_EXT),
          beginRenderPass(),                                                  //
          bindPipeline(VK_COMPARE_OP_LESS),                                   //
          draw({1, 0, 0, 1}, 0.5f),                                           //
          nextSubpass(),                                                      //
          bindPipeline(VK_COMPARE_OP_LESS, FS::TEXEL_FETCH_COLOR_ATTACHMENT), //
          draw({0, 1, 0, 0.5f}, 0.3f),                                        //
          endRenderPass(),                                                    //
          setLayout(ImageType::COLOR, VK_IMAGE_LAYOUT_GENERAL)}},

        {"texel_fetch_ds_with_blending",
         {setLayout(ImageType::DEPTH_STENCIL, VK_IMAGE_LAYOUT_ATTACHMENT_FEEDBACK_LOOP_OPTIMAL_EXT),
          beginRenderPass(),                //
          bindPipeline(VK_COMPARE_OP_LESS), //
          draw({1, 0, 0, 1}, 0.5f),         //
          nextSubpass(),                    //
          bindPipeline(VK_COMPARE_OP_LESS, FS::TEXEL_FETCH_DS_ATTACHMENT, DepthTest::ENABLE, DepthWrite::DISABLE),
          draw({0, 1, 0, 0.5f}, 0.3f), //
          endRenderPass(),             //
          setLayout(ImageType::DEPTH_STENCIL, VK_IMAGE_LAYOUT_GENERAL)}},
#endif
    };

    const std::vector<TestParams> suspendResumeVect{

        // S/R with LESS draws across boundary
        {"less_across_boundary",
         {beginRenderPass(),
          bindPipeline(VK_COMPARE_OP_LESS), //
          draw({1, 0, 0, 1}, 0.5f),         //
          suspendResumeRendering(),         //
          bindPipeline(VK_COMPARE_OP_LESS), //
          draw({0, 1, 0, 1}, 0.3f),         //
          bindPipeline(VK_COMPARE_OP_LESS), //
          draw({0, 0, 1, 1}, 0.2f),         //
          bindPipeline(VK_COMPARE_OP_LESS), //
          draw({1, 1, 0, 1}, 0.1f),         //
          endRenderPass()}},

        // Direction change invalidates -> propagates across S/R
        {"invalidation_propagates",
         {beginRenderPass(),
          bindPipeline(VK_COMPARE_OP_LESS), //
          draw({1, 0, 0, 1}, 0.5f),         //
          suspendResumeRendering(),
          // Direction change invalidates LRZ
          bindPipeline(VK_COMPARE_OP_GREATER), //
          draw({0, 1, 0, 1}, 0.8f),
          // After resume: LRZ should still be invalidated
          bindPipeline(VK_COMPARE_OP_LESS), //
          draw({0, 0, 1, 1}, 0.4f),         //
          bindPipeline(VK_COMPARE_OP_LESS), //
          draw({1, 1, 0, 1}, 0.3f),         //
          endRenderPass()}},

        // Stencil disables LRZ write -> propagates across S/R
        {"write_disable_propagates",
         {beginRenderPass(),
          suspendResumeRendering(), //
          bindPipeline(VK_COMPARE_OP_LESS, FS::BASIC, DepthTest::ENABLE, DepthWrite::ENABLE, StencilTest::ENABLE,
                       VK_COMPARE_OP_EQUAL, VK_STENCIL_OP_KEEP, VK_STENCIL_OP_KEEP, VK_STENCIL_OP_KEEP),
          draw({1, 0, 0, 1}, 0.5f),
          // after resume: LRZ write should still be disabled
          bindPipeline(VK_COMPARE_OP_LESS), //
          draw({0, 1, 0, 1}, 0.3f),         //
          bindPipeline(VK_COMPARE_OP_LESS), //
          draw({0, 0, 1, 1}, 0.2f),         //
          endRenderPass()}},

        {"write_disable_before_boundary",
         {beginRenderPass(VK_ATTACHMENT_LOAD_OP_CLEAR, 0.0f),
          bindPipeline(VK_COMPARE_OP_GREATER),                                         //
          draw({1, 0, 0, 1}, 0.1f),                                                    //
          bindBlendPipeline(VK_COMPARE_OP_GREATER, DepthWrite::ENABLE, Blend::ENABLE), //
          draw({0, 1, 0, 0.5f}, 0.4f, DrawMode::EVEN_ROWS),                            //
          suspendResumeRendering(),                                                    //
          bindPipeline(VK_COMPARE_OP_GREATER),                                         //
          draw({0, 0, 1, 1}, 0.2f),                                                    //
          endRenderPass()}},

        // Once disabled, LRZ writes must remain disabled.
        {"write_disable_across_two_boundaries",
         {beginRenderPass(VK_ATTACHMENT_LOAD_OP_CLEAR, 0.0f),
          bindPipeline(VK_COMPARE_OP_GREATER),                                         //
          draw({1, 0, 0, 1}, 0.1f),                                                    //
          bindBlendPipeline(VK_COMPARE_OP_GREATER, DepthWrite::ENABLE, Blend::ENABLE), //
          draw({0, 1, 0, 0.5f}, 0.4f, DrawMode::EVEN_ROWS),                            //
          suspendResumeRendering(),                                                    //
          bindPipeline(VK_COMPARE_OP_GREATER),                                         //
          draw({1, 1, 0, 1}, 0.3f, DrawMode::ODD_ROWS),                                //
          suspendResumeRendering(),                                                    //
          bindPipeline(VK_COMPARE_OP_GREATER),                                         //
          draw({0, 0, 1, 1}, 0.2f),                                                    //
          endRenderPass()}},

        {"always_invalidation_before_boundary",
         {beginRenderPass(),
          bindPipeline(VK_COMPARE_OP_LESS),   //
          draw({1, 0, 0, 1}, 0.5f),           //
          bindPipeline(VK_COMPARE_OP_ALWAYS), //
          draw({0, 1, 0, 1}, 0.8f),           //
          suspendResumeRendering(),           //
          bindPipeline(VK_COMPARE_OP_LESS),   //
          draw({0, 0, 1, 1}, 0.7f),           //
          endRenderPass()}},

        // Invalidate LRZ in a segment that is both resumed and suspended.
        {"invalidation_in_middle_segment",
         {beginRenderPass(),
          bindPipeline(VK_COMPARE_OP_LESS),    //
          draw({1, 0, 0, 1}, 0.5f),            //
          suspendResumeRendering(),            //
          bindPipeline(VK_COMPARE_OP_GREATER), //
          draw({0, 1, 0, 1}, 0.8f),            //
          suspendResumeRendering(),            //
          bindPipeline(VK_COMPARE_OP_LESS),    //
          draw({0, 0, 1, 1}, 0.7f),            //
          endRenderPass()}},
    };

    const std::vector<TestParams> secondaryVect{

        // Primary sets LESS direction -> secondary draws LESS
        {"inherits_direction",
         {beginRenderPass(),
          bindPipeline(VK_COMPARE_OP_LESS), //
          draw({1, 0, 0, 1}, 0.5f),         //
          beginSecondary(),                 //
          bindPipeline(VK_COMPARE_OP_LESS), //
          draw({0, 1, 0, 1}, 0.3f),         //
          draw({0, 0, 1, 1}, 0.2f),         //
          endSecondary(),                   //
          endRenderPass()}},

        // Primary invalidates LRZ -> secondary should see it disabled
        {"inherits_invalidation",
         {beginRenderPass(),
          bindPipeline(VK_COMPARE_OP_LESS),    //
          draw({1, 0, 0, 1}, 0.5f),            //
          bindPipeline(VK_COMPARE_OP_GREATER), //
          draw({0, 1, 0, 1}, 0.3f),            //
          beginSecondary(),                    //
          bindPipeline(VK_COMPARE_OP_LESS),    //
          draw({0, 0, 1, 1}, 0.4f),            //
          endSecondary(),                      //
          endRenderPass()}},

        {"secondary_less_greater_then_load",
         {beginRenderPass(),
          bindPipeline(VK_COMPARE_OP_LESS),    //
          draw({1, 0, 0, 1}, 0.5f),            //
          beginSecondary(),                    //
          bindPipeline(VK_COMPARE_OP_GREATER), //
          draw({0, 1, 0, 1}, 0.8f),            //
          endSecondary(),                      //
          endRenderPass(),
          beginRenderPass(VK_ATTACHMENT_LOAD_OP_LOAD), //
          bindPipeline(VK_COMPARE_OP_LESS),            //
          draw({0, 0, 1, 1}, 0.7f),                    //
          endRenderPass()}},

        // Primary disables LRZ write -> secondary inherits
        {"inherits_write_disable",
         {beginRenderPass(),
          // Stencil compare != ALWAYS -> disables LRZ write
          bindPipeline(VK_COMPARE_OP_LESS, FS::BASIC, DepthTest::ENABLE, DepthWrite::ENABLE, StencilTest::ENABLE,
                       VK_COMPARE_OP_EQUAL, VK_STENCIL_OP_KEEP, VK_STENCIL_OP_KEEP, VK_STENCIL_OP_KEEP),
          draw({1, 0, 0, 1}, 0.5f),         //
          bindPipeline(VK_COMPARE_OP_LESS), //
          draw({0, 1, 0, 1}, 0.3f),         //
          beginSecondary(),                 //
          bindPipeline(VK_COMPARE_OP_LESS), //
          draw({0, 0, 1, 1}, 0.2f),         //
          endSecondary(),                   //
          endRenderPass()}},

        // Multiple sequential draws in secondary
        {"multiple_sequential_draws",
         {beginRenderPass(),
          bindPipeline(VK_COMPARE_OP_LESS), //
          beginSecondary(),                 //
          bindPipeline(VK_COMPARE_OP_LESS), //
          draw({1, 0, 0, 1}, 0.9f),         //
          draw({0, 1, 0, 1}, 0.7f),         //
          draw({0, 0, 1, 1}, 0.5f),         //
          draw({1, 1, 0, 1}, 0.3f),         //
          draw({0, 1, 1, 1}, 0.1f),         //
          endSecondary(),                   //
          endRenderPass()}},

        {"secondary_write_disable_before_primary",
         {beginRenderPass(VK_ATTACHMENT_LOAD_OP_CLEAR, 0.0f),
          bindPipeline(VK_COMPARE_OP_GREATER),                                         //
          draw({1, 0, 0, 1}, 0.1f),                                                    //
          beginSecondary(),                                                            //
          bindBlendPipeline(VK_COMPARE_OP_GREATER, DepthWrite::ENABLE, Blend::ENABLE), //
          draw({0, 1, 0, 0.5f}, 0.4f, DrawMode::EVEN_ROWS),                            //
          endSecondary(),                                                              //
          bindPipeline(VK_COMPARE_OP_GREATER),                                         //
          draw({0, 0, 1, 1}, 0.2f),                                                    //
          endRenderPass()}},

        {"depth_only_secondary_after_primary_color",
         {beginRenderPass(VK_ATTACHMENT_LOAD_OP_CLEAR, 0.0f),
          bindPipeline(VK_COMPARE_OP_GREATER),                                             //
          draw({1, 0, 0, 1}, 0.1f),                                                        //
          beginSecondary(),                                                                //
          bindBlendPipeline(VK_COMPARE_OP_GREATER, DepthWrite::ENABLE, Blend::DISABLE, 0), //
          draw({0, 1, 0, 1}, 0.4f, DrawMode::EVEN_ROWS),                                   //
          endSecondary(),                                                                  //
          bindPipeline(VK_COMPARE_OP_GREATER),                                             //
          draw({0, 0, 1, 1}, 0.2f),                                                        //
          endRenderPass()}},

        {"primary_invalidation_before_secondary",
         {beginRenderPass(),
          bindPipeline(VK_COMPARE_OP_LESS),    //
          draw({1, 0, 0, 1}, 0.5f),            //
          bindPipeline(VK_COMPARE_OP_GREATER), //
          draw({0, 1, 0, 1}, 0.8f),            //
          beginSecondary(),                    //
          bindPipeline(VK_COMPARE_OP_LESS),    //
          draw({0, 0, 1, 1}, 0.7f),            //
          endSecondary(),                      //
          endRenderPass()}},

        {"invalidation_across_two_secondaries",
         {beginRenderPass(),
          bindPipeline(VK_COMPARE_OP_LESS),    //
          draw({1, 0, 0, 1}, 0.5f),            //
          beginSecondary(),                    //
          bindPipeline(VK_COMPARE_OP_LESS),    //
          draw({1, 0, 1, 1}, 0.4f),            //
          bindPipeline(VK_COMPARE_OP_GREATER), //
          draw({0, 1, 0, 1}, 0.8f),            //
          endSecondary(),                      //
          beginSecondary(),                    //
          bindPipeline(VK_COMPARE_OP_LESS),    //
          draw({0, 0, 1, 1}, 0.7f),            //
          endSecondary(),                      //
          endRenderPass()}},

        {"write_disable_across_two_secondaries",
         {beginRenderPass(VK_ATTACHMENT_LOAD_OP_CLEAR, 0.0f),
          bindPipeline(VK_COMPARE_OP_GREATER),                                         //
          draw({1, 0, 0, 1}, 0.1f),                                                    //
          beginSecondary(),                                                            //
          bindBlendPipeline(VK_COMPARE_OP_GREATER, DepthWrite::ENABLE, Blend::ENABLE), //
          draw({0, 1, 0, 0.5f}, 0.4f, DrawMode::EVEN_ROWS),                            //
          endSecondary(),                                                              //
          beginSecondary(),                                                            //
          bindPipeline(VK_COMPARE_OP_GREATER),                                         //
          draw({0, 0, 1, 1}, 0.2f),                                                    //
          endSecondary(),                                                              //
          endRenderPass()}},
    };

    const std::vector<TestParams> crossRenderpassVect{

        {"reuse_same_direction",
         {
             beginRenderPass(),
             bindPipeline(VK_COMPARE_OP_LESS), //
             draw({1, 0, 0, 1}, 0.5f),         //
             endRenderPass(),
             beginRenderPass(VK_ATTACHMENT_LOAD_OP_LOAD),
             bindPipeline(VK_COMPARE_OP_LESS), //
             draw({0, 0, 1, 1}, 0.3f),         //
             endRenderPass(),
         }},

        {"invalidated_persists_on_load",
         {
             beginRenderPass(),
             bindPipeline(VK_COMPARE_OP_LESS),    //
             draw({1, 0, 0, 1}, 0.5f),            //
             bindPipeline(VK_COMPARE_OP_GREATER), //
             draw({0, 1, 0, 1}, 0.8f),            //
             endRenderPass(),
             beginRenderPass(VK_ATTACHMENT_LOAD_OP_LOAD),
             bindPipeline(VK_COMPARE_OP_LESS), //
             draw({0, 0, 1, 1}, 0.4f),         //
             endRenderPass(),
         }},

        {"mid_rp_clear_then_load",
         {
             beginRenderPass(),
             bindPipeline(VK_COMPARE_OP_LESS), //
             draw({1, 0, 0, 1}, 0.5f),         //
             clearDepthAttachment(0.8f),       //
             endRenderPass(),
             beginRenderPass(VK_ATTACHMENT_LOAD_OP_LOAD),
             bindPipeline(VK_COMPARE_OP_LESS), //
             draw({0, 0, 1, 1}, 0.7f),         //
             endRenderPass(),
         }},

        {"direction_change_then_load",
         {
             beginRenderPass(),
             bindPipeline(VK_COMPARE_OP_LESS),    //
             draw({1, 0, 0, 1}, 0.5f),            //
             bindPipeline(VK_COMPARE_OP_GREATER), //
             draw({0, 1, 0, 1}, 0.8f),            //
             endRenderPass(),
             beginRenderPass(VK_ATTACHMENT_LOAD_OP_LOAD),
             bindPipeline(VK_COMPARE_OP_LESS), //
             draw({0, 0, 1, 1}, 0.7f),         //
             endRenderPass(),
         }},

        {"always_write_then_load",
         {
             beginRenderPass(),
             bindPipeline(VK_COMPARE_OP_LESS),   //
             draw({1, 0, 0, 1}, 0.5f),           //
             bindPipeline(VK_COMPARE_OP_ALWAYS), //
             draw({0, 1, 0, 1}, 0.8f),           //
             endRenderPass(),
             beginRenderPass(VK_ATTACHMENT_LOAD_OP_LOAD),
             bindPipeline(VK_COMPARE_OP_LESS), //
             draw({0, 0, 1, 1}, 0.7f),         //
             endRenderPass(),
         }},

        {"clear_recovers_after_invalidation",
         {
             beginRenderPass(),
             bindPipeline(VK_COMPARE_OP_LESS),    //
             draw({1, 0, 0, 1}, 0.5f),            //
             bindPipeline(VK_COMPARE_OP_GREATER), //
             draw({0, 1, 0, 1}, 0.8f),            //
             endRenderPass(),
             beginRenderPass(),
             bindPipeline(VK_COMPARE_OP_LESS), //
             draw({0, 0, 1, 1}, 0.3f),         //
             endRenderPass(),
         }},

        // Blit overwrites depth to 0.8 (was 0.3 from first draw), making LRZ stale.
        {"blit_invalidates",
         {
             beginRenderPass(),
             bindPipeline(VK_COMPARE_OP_LESS), //
             draw({1, 0, 0, 1}, 0.3f),         //
             endRenderPass(),
             blitDepth(0.8f),
             beginRenderPass(VK_ATTACHMENT_LOAD_OP_LOAD),
             bindPipeline(VK_COMPARE_OP_LESS), //
             draw({0, 0, 1, 1}, 0.5f),         //
             endRenderPass(),
         }},

        {"clear_invalidates",
         {
             beginRenderPass(),
             bindPipeline(VK_COMPARE_OP_LESS), //
             draw({1, 0, 0, 1}, 0.5f),         //
             endRenderPass(),
             clearDepthImage(0.2f),
             beginRenderPass(VK_ATTACHMENT_LOAD_OP_LOAD),
             bindPipeline(VK_COMPARE_OP_LESS), //
             draw({0, 0, 1, 1}, 0.3f),         //
             endRenderPass(),
         }},

        {"copy_buffer_invalidates",
         {
             beginRenderPass(),
             bindPipeline(VK_COMPARE_OP_LESS), //
             draw({1, 0, 0, 1}, 0.3f),         //
             endRenderPass(),
             copyBuffer(0.8f),
             beginRenderPass(VK_ATTACHMENT_LOAD_OP_LOAD),
             bindPipeline(VK_COMPARE_OP_LESS), //
             draw({0, 0, 1, 1}, 0.5f),         //
             endRenderPass(),
         }},

        {"copy_image_invalidates",
         {
             beginRenderPass(),
             bindPipeline(VK_COMPARE_OP_LESS), //
             draw({1, 0, 0, 1}, 0.3f),         //
             endRenderPass(),
             copyImage(0.8f),
             beginRenderPass(VK_ATTACHMENT_LOAD_OP_LOAD),
             bindPipeline(VK_COMPARE_OP_LESS), //
             draw({0, 0, 1, 1}, 0.5f),         //
             endRenderPass(),
         }},

        {"different_images_ab_a",
         {
             beginRenderPass(VK_ATTACHMENT_LOAD_OP_CLEAR, 1.0f, VK_ATTACHMENT_STORE_OP_STORE, 0, 0),
             bindPipeline(VK_COMPARE_OP_LESS), //
             draw({1, 0, 0, 1}, 0.5f),         //
             endRenderPass(),
             beginRenderPass(VK_ATTACHMENT_LOAD_OP_CLEAR, 0.0f, VK_ATTACHMENT_STORE_OP_STORE, 0, 1),
             bindPipeline(VK_COMPARE_OP_GREATER), //
             draw({0, 1, 0, 1}, 0.5f),            //
             endRenderPass(),
             beginRenderPass(VK_ATTACHMENT_LOAD_OP_LOAD, 0.0f, VK_ATTACHMENT_STORE_OP_STORE, 0, 0),
             bindPipeline(VK_COMPARE_OP_LESS), //
             draw({0, 0, 1, 1}, 0.3f),         //
             endRenderPass(),
         }},

        {"direction_change",
         {
             beginRenderPass(),
             bindPipeline(VK_COMPARE_OP_LESS), //
             draw({1, 0, 0, 1}, 0.5f),         //
             endRenderPass(),
             beginRenderPass(VK_ATTACHMENT_LOAD_OP_LOAD, 0.0f),
             bindPipeline(VK_COMPARE_OP_GREATER), //
             draw({0, 0, 1, 1}, 0.8f),            //
             endRenderPass(),
         }},

        {"write_disable_resets_across_rp",
         {
             beginRenderPass(),
             bindPipeline(VK_COMPARE_OP_LESS), //
             draw({1, 0, 0, 1}, 0.5f),
             bindBlendPipeline(VK_COMPARE_OP_LESS, DepthWrite::ENABLE, Blend::ENABLE), //
             draw({0, 1, 0, 0.5f}, 0.3f),                                              //
             endRenderPass(),
             beginRenderPass(VK_ATTACHMENT_LOAD_OP_LOAD, 0.0f),
             bindPipeline(VK_COMPARE_OP_LESS), //
             draw({0, 0, 1, 1}, 0.2f),         //
             endRenderPass(),
         }},

        {"concurrent_binning_chain",
         {
             beginRenderPass(),
             bindPipeline(VK_COMPARE_OP_LESS), //
             draw({1, 0, 0, 1}, 0.5f),         //
             endRenderPass(),
             beginRenderPass(VK_ATTACHMENT_LOAD_OP_LOAD, 0.0f),
             bindPipeline(VK_COMPARE_OP_LESS), //
             draw({0, 1, 0, 1}, 0.3f),         //
             endRenderPass(),
             beginRenderPass(VK_ATTACHMENT_LOAD_OP_LOAD, 0.0f),
             bindPipeline(VK_COMPARE_OP_LESS), //
             draw({0, 0, 1, 1}, 0.2f),         //
             endRenderPass(),
         }},

        {"store_dont_care_then_load",
         {
             beginRenderPass(VK_ATTACHMENT_LOAD_OP_CLEAR, 1.0f, VK_ATTACHMENT_STORE_OP_DONT_CARE),
             bindPipeline(VK_COMPARE_OP_LESS), //
             draw({1, 0, 0, 1}, 0.5f),         //
             endRenderPass(),
             // depth loaded is undefined (storeOp was DONT_CARE), use ALWAYS
             // so draw passes regardless. Tests driver handles edge case.
             beginRenderPass(VK_ATTACHMENT_LOAD_OP_LOAD, 0.0f),
             bindPipeline(VK_COMPARE_OP_ALWAYS), //
             draw({0, 0, 1, 1}, 0.3f),           //
             endRenderPass(),
         }},

        {"three_images_rotation",
         {
             beginRenderPass(VK_ATTACHMENT_LOAD_OP_CLEAR, 1.0f, VK_ATTACHMENT_STORE_OP_STORE, 0, 0, 0),
             bindPipeline(VK_COMPARE_OP_LESS), //
             draw({1, 0, 0, 1}, 0.5f),         //
             endRenderPass(),
             beginRenderPass(VK_ATTACHMENT_LOAD_OP_CLEAR, 0.0f, VK_ATTACHMENT_STORE_OP_STORE, 0, 1, 0),
             bindPipeline(VK_COMPARE_OP_GREATER), //
             draw({0, 1, 0, 1}, 0.5f),            //
             endRenderPass(),
             beginRenderPass(VK_ATTACHMENT_LOAD_OP_CLEAR, 1.0f, VK_ATTACHMENT_STORE_OP_STORE, 0, 2, 0),
             bindPipeline(VK_COMPARE_OP_LESS), //
             draw({1, 1, 0, 1}, 0.7f),         //
             endRenderPass(),
             beginRenderPass(VK_ATTACHMENT_LOAD_OP_LOAD, 0.0f, VK_ATTACHMENT_STORE_OP_STORE, 0, 0, 0),
             bindPipeline(VK_COMPARE_OP_LESS), //
             draw({0, 0, 1, 1}, 0.3f),         //
             endRenderPass(),
         }},

        {"three_layers_rotation",
         {
             beginRenderPass(VK_ATTACHMENT_LOAD_OP_CLEAR, 1.0f, VK_ATTACHMENT_STORE_OP_STORE, 0, 0, 0),
             bindPipeline(VK_COMPARE_OP_LESS), //
             draw({1, 0, 0, 1}, 0.5f),         //
             endRenderPass(),
             beginRenderPass(VK_ATTACHMENT_LOAD_OP_CLEAR, 0.0f, VK_ATTACHMENT_STORE_OP_STORE, 0, 0, 1),
             bindPipeline(VK_COMPARE_OP_GREATER), //
             draw({0, 1, 0, 1}, 0.5f),            //
             endRenderPass(),
             beginRenderPass(VK_ATTACHMENT_LOAD_OP_CLEAR, 1.0f, VK_ATTACHMENT_STORE_OP_STORE, 0, 0, 2),
             bindPipeline(VK_COMPARE_OP_LESS), //
             draw({1, 1, 0, 1}, 0.7f),         //
             endRenderPass(),
             beginRenderPass(VK_ATTACHMENT_LOAD_OP_LOAD, 0.0f, VK_ATTACHMENT_STORE_OP_STORE, 0, 0, 0),
             bindPipeline(VK_COMPARE_OP_LESS), //
             draw({0, 0, 1, 1}, 0.3f),         //
             endRenderPass(),
         }},
    };

    const std::vector<TestParams> crossRenderpassSuspendResumeVect{

        {"sr_storeop_from_last_segment",
         {
             beginRenderPass(),
             suspendResumeRendering(),         //
             bindPipeline(VK_COMPARE_OP_LESS), //
             draw({1, 0, 0, 1}, 0.5f),         //
             draw({0, 1, 0, 1}, 0.3f),         //
             endRenderPass(),
             beginRenderPass(VK_ATTACHMENT_LOAD_OP_LOAD, 0.0f),
             bindPipeline(VK_COMPARE_OP_LESS), //
             draw({0, 0, 1, 1}, 0.2f),         //
             endRenderPass(),
         }},

        {"dont_care_load_no_reuse",
         {
             beginRenderPass(),
             suspendResumeRendering(),         //
             bindPipeline(VK_COMPARE_OP_LESS), //
             draw({1, 0, 0, 1}, 0.5f),         //
             endRenderPass(),
             // depth is undefined (loadOp=DONT_CARE), use ALWAYS so draw passes regardless
             beginRenderPass(VK_ATTACHMENT_LOAD_OP_DONT_CARE, 0.0f),
             bindPipeline(VK_COMPARE_OP_ALWAYS), //
             draw({0, 0, 1, 1}, 0.3f),           //
             endRenderPass(),
         }},

        {"rp_before_sr_chain_then_load",
         {
             beginRenderPass(),
             bindPipeline(VK_COMPARE_OP_LESS), //
             draw({1, 0, 0, 1}, 0.5f),         //
             endRenderPass(),
             beginRenderPass(VK_ATTACHMENT_LOAD_OP_LOAD),
             bindPipeline(VK_COMPARE_OP_LESS),    //
             draw({1, 0, 1, 1}, 0.4f),            //
             bindPipeline(VK_COMPARE_OP_GREATER), //
             draw({0, 1, 0, 1}, 0.8f),            //
             suspendResumeRendering(),            //
             bindPipeline(VK_COMPARE_OP_LESS),    //
             draw({1, 1, 0, 1}, 0.79f),           //
             endRenderPass(),
             beginRenderPass(VK_ATTACHMENT_LOAD_OP_LOAD),
             bindPipeline(VK_COMPARE_OP_LESS), //
             draw({0, 0, 1, 1}, 0.74f),        //
             endRenderPass(),
         }},

        {"sr_chain_blend_then_load",
         {
             beginRenderPass(),
             bindPipeline(VK_COMPARE_OP_LESS), //
             draw({1, 0, 0, 1}, 0.5f),         //
             bindBlendPipeline(VK_COMPARE_OP_GREATER, DepthWrite::ENABLE, Blend::ENABLE),
             draw({0, 1, 0, 0.5f}, 0.8f),      //
             suspendResumeRendering(),         //
             bindPipeline(VK_COMPARE_OP_LESS), //
             draw({1, 1, 0, 1}, 0.75f),        //
             endRenderPass(),
             beginRenderPass(VK_ATTACHMENT_LOAD_OP_LOAD),
             bindPipeline(VK_COMPARE_OP_LESS), //
             draw({0, 0, 1, 1}, 0.7f),         //
             endRenderPass(),
         }},

        // S/R chain (Phase 1 suspend -> Phase 2 resume) then Phase 3 loads.
        // Tests that storeOp is taken from the resuming phase (Phase 2), not the
        // suspending phase (Phase 1). This is the concurrent binning storeOp bug
        // scenario: the merged S/R chain must correctly store depth for Phase 3.
        {"sr_chain_then_load",
         {
             beginRenderPass(VK_ATTACHMENT_LOAD_OP_CLEAR, 1.0f, VK_ATTACHMENT_STORE_OP_STORE),
             suspendResumeRendering(),         //
             bindPipeline(VK_COMPARE_OP_LESS), //
             draw({1, 0, 0, 1}, 0.5f),         //
             endRenderPass(),
             beginRenderPass(VK_ATTACHMENT_LOAD_OP_LOAD, 0.0f, VK_ATTACHMENT_STORE_OP_STORE),
             bindPipeline(VK_COMPARE_OP_LESS), //
             draw({0, 1, 0, 1}, 0.3f),         //
             endRenderPass(),
             // Phase 3: separate RP that loads depth stored by the S/R chain
             beginRenderPass(VK_ATTACHMENT_LOAD_OP_LOAD, 0.0f, VK_ATTACHMENT_STORE_OP_STORE),
             bindPipeline(VK_COMPARE_OP_LESS), //
             draw({0, 0, 1, 1}, 0.2f),         //
             endRenderPass(),
         }},

        // 3-way S/R chain (Phase 1 -> Phase 2 -> Phase 3) then Phase 4 loads.
        // Exercises longer S/R chains where only the final phase's storeOp matters.
        {"sr_chain_3way_then_load",
         {
             beginRenderPass(),
             bindPipeline(VK_COMPARE_OP_LESS), //
             draw({1, 0, 0, 1}, 0.5f),         //
             suspendResumeRendering(),         //
             draw({0, 1, 0, 1}, 0.4f),         //
             suspendResumeRendering(),         //
             draw({1, 1, 0, 1}, 0.3f),         //
             endRenderPass(),
             beginRenderPass(VK_ATTACHMENT_LOAD_OP_LOAD),
             bindPipeline(VK_COMPARE_OP_LESS),
             draw({0, 0, 1, 1}, 0.2f),
             endRenderPass(),
         }},

        // Two separate S/R chains back-to-back, both loading / storing depth.
        // Chain 1: Phase 1(suspend) -> Phase 2(resume, stores).
        // Chain 2: Phase 3(suspend, loads) -> Phase 4(resume, stores).
        // Tests concurrent binning WAR tracking between two merged chains.
        {"two_sr_chains",
         {
             beginRenderPass(),
             bindPipeline(VK_COMPARE_OP_LESS), //
             draw({1, 0, 0, 1}, 0.5f),         //
             suspendResumeRendering(),         //
             draw({0, 1, 0, 1}, 0.4f),         //
             endRenderPass(),
             beginRenderPass(VK_ATTACHMENT_LOAD_OP_LOAD),
             bindPipeline(VK_COMPARE_OP_LESS), //
             draw({1, 1, 0, 1}, 0.3f),         //
             suspendResumeRendering(),         //
             draw({0, 0, 1, 1}, 0.2f),         //
             endRenderPass(),
         }},

        // Plain CLEAR RP, then two S/R chains both loading depth.
        // Phase 1: normal RP with CLEAR(establishes depth + LRZ).
        // Chain 1: Phase 2(suspend, LOAD) -> Phase 3(resume, STORE).
        // Chain 2: Phase 4(suspend, LOAD) -> Phase 5(resume, STORE).
        // Tests concurrent binning WAR tracking when initial depth comes
        // from a non - S/R renderpass followed by two merged S/R chains.
        {"clear_then_two_sr_chains",
         {
             beginRenderPass(),
             bindPipeline(VK_COMPARE_OP_LESS), //
             draw({1, 0, 0, 1}, 0.6f),         //
             endRenderPass(),
             beginRenderPass(VK_ATTACHMENT_LOAD_OP_LOAD),
             bindPipeline(VK_COMPARE_OP_LESS), //
             draw({0, 1, 0, 1}, 0.5f),         //
             suspendResumeRendering(),         //
             draw({1, 1, 0, 1}, 0.4f),         //
             endRenderPass(),
             beginRenderPass(VK_ATTACHMENT_LOAD_OP_LOAD),
             bindPipeline(VK_COMPARE_OP_LESS), //
             draw({0, 1, 1, 1}, 0.3f),         //
             suspendResumeRendering(),         //
             draw({0, 0, 1, 1}, 0.2f),         //
             endRenderPass(),
         }},

        {"always_invalidation_then_load",
         {
             beginRenderPass(),
             bindPipeline(VK_COMPARE_OP_LESS),   //
             draw({1, 0, 0, 1}, 0.25f),          //
             bindPipeline(VK_COMPARE_OP_ALWAYS), //
             draw({0, 1, 0, 1}, 0.8f),           //
             suspendResumeRendering(),           //
             bindPipeline(VK_COMPARE_OP_LESS),   //
             draw({1, 1, 0, 1}, 0.7f),           //
             endRenderPass(),
             beginRenderPass(VK_ATTACHMENT_LOAD_OP_LOAD), //
             bindPipeline(VK_COMPARE_OP_LESS),            //
             draw({0, 0, 1, 1}, 0.6f),                    //
             endRenderPass(),
         }},

        {"middle_clear_invalidation_then_load",
         {
             beginRenderPass(),
             bindPipeline(VK_COMPARE_OP_LESS), //
             draw({1, 0, 0, 1}, 0.25f),        //
             suspendResumeRendering(),         //
             clearDepthAttachment(0.8f),       //
             suspendResumeRendering(),         //
             bindPipeline(VK_COMPARE_OP_LESS), //
             draw({0, 1, 0, 1}, 0.7f),         //
             endRenderPass(),
             beginRenderPass(VK_ATTACHMENT_LOAD_OP_LOAD), //
             bindPipeline(VK_COMPARE_OP_LESS),            //
             draw({0, 0, 1, 1}, 0.6f),                    //
             endRenderPass(),
         }},
    };

    const std::vector<TestParams> renderpassExclusiveVect{

        // this test is similar as "subpass_input_color_with_blending"
        {"subpass_input_color_with_blending_and_attachment_access",
         {beginRenderPass(),
          bindPipeline(VK_COMPARE_OP_LESS), //
          draw({1, 0, 0, 1}, 0.5f),         //
          nextSubpass(),                    //
          bindPipeline(VK_COMPARE_OP_LESS, FS::SUBPASS_INPUT_COLOR_ATTACHMENT, DepthTest::ENABLE, DepthWrite::ENABLE,
                       StencilTest::DISABLE, VK_COMPARE_OP_GREATER, VK_STENCIL_OP_ZERO, VK_STENCIL_OP_ZERO,
                       VK_STENCIL_OP_ZERO, 0xFF, 0xFF, 0, Blend::DISABLE, 0xF, USE_ATTACHMENT_ACCESS),
          draw({0, 1, 0, 0.5f}, 0.3f), //
          endRenderPass()}},

        {"subpass_input_ds_with_blending_and_attachment_access",
         {beginRenderPass(),
          bindPipeline(VK_COMPARE_OP_LESS), //
          draw({1, 0, 0, 1}, 0.5f),         //
          nextSubpass(),                    //
          bindPipeline(VK_COMPARE_OP_LESS, FS::SUBPASS_INPUT_DS_ATTACHMENT, DepthTest::ENABLE, DepthWrite::ENABLE,
                       StencilTest::DISABLE, VK_COMPARE_OP_GREATER, VK_STENCIL_OP_ZERO, VK_STENCIL_OP_ZERO,
                       VK_STENCIL_OP_ZERO, 0xFF, 0xFF, 0, Blend::DISABLE, 0xF, USE_ATTACHMENT_ACCESS),
          draw({0, 1, 0, 0.5f}, 0.3f),      //
          nextSubpass(),                    //
          bindPipeline(VK_COMPARE_OP_LESS), //
          draw({0, 0, 1, 1}, 0.4f),         //

          endRenderPass()}},

        {"single_pass_input_color_with_blending_and_attachment_access",
         {beginRenderPass(),
          bindPipeline(VK_COMPARE_OP_LESS),                                     //
          draw({0, 0, 0, 1}, 0.7f),                                             //
          endRenderPass(),                                                      //
          beginRenderPass(VK_ATTACHMENT_LOAD_OP_LOAD),                          //
          bindPipeline(VK_COMPARE_OP_LESS, FS::SUBPASS_INPUT_COLOR_ATTACHMENT), //
          draw({0, 1, 0, 1}, 0.5f),                                             //
          draw({0, 0, 1, 1}, 0.4f),                                             //
          bindPipeline(VK_COMPARE_OP_LESS, FS::SUBPASS_INPUT_COLOR_ATTACHMENT, DepthTest::ENABLE, DepthWrite::ENABLE,
                       StencilTest::DISABLE, VK_COMPARE_OP_GREATER, VK_STENCIL_OP_ZERO, VK_STENCIL_OP_ZERO,
                       VK_STENCIL_OP_ZERO, 0xFF, 0xFF, 0, Blend::DISABLE, 0xF, USE_ATTACHMENT_ACCESS),
          draw({1, 0, 0, 0.5f}, 0.3f), //
          endRenderPass()}},

        {"single_pass_input_ds_with_blending_and_attachment_access",
         {beginRenderPass(),
          bindPipeline(VK_COMPARE_OP_LESS),                                  //
          draw({0, 0, 0, 1}, 0.7f),                                          //
          endRenderPass(),                                                   //
          beginRenderPass(VK_ATTACHMENT_LOAD_OP_LOAD),                       //
          bindPipeline(VK_COMPARE_OP_LESS, FS::SUBPASS_INPUT_DS_ATTACHMENT), //
          draw({0, 1, 0, 1}, 0.5f),                                          //
          draw({0, 0, 1, 1}, 0.4f),                                          //
          bindPipeline(VK_COMPARE_OP_LESS, FS::SUBPASS_INPUT_DS_ATTACHMENT, DepthTest::ENABLE, DepthWrite::ENABLE,
                       StencilTest::DISABLE, VK_COMPARE_OP_GREATER, VK_STENCIL_OP_ZERO, VK_STENCIL_OP_ZERO,
                       VK_STENCIL_OP_ZERO, 0xFF, 0xFF, 0, Blend::DISABLE, 0xF, USE_ATTACHMENT_ACCESS),
          draw({1, 0, 0, 0.5f}, 0.3f), //
          endRenderPass()}},
    };

    const std::vector<TestParams> dynamicRenderingExclusiveVect{
        {"switch_input_color_attachments",
         {beginRenderPass(),                // use first renderpass to set colors to both color atachments
          bindPipeline(VK_COMPARE_OP_LESS), //
          draw({1, 0, 0, 0.3f}, 0.7f),      //
          nextSubpass(),                    //
          bindPipeline(VK_COMPARE_OP_LESS, FS::BASIC, DepthTest::ENABLE, DepthWrite::ENABLE, StencilTest::DISABLE,
                       VK_COMPARE_OP_GREATER, VK_STENCIL_OP_ZERO, VK_STENCIL_OP_ZERO, VK_STENCIL_OP_ZERO, 0xFF, 0xFF, 0,
                       Blend::DISABLE, 0xF, 0, 1),     // clear second color attachment
          draw({0, 0, 1, 0.4f}, 0.6f),                 //
          endRenderPass(),                             //
          beginRenderPass(VK_ATTACHMENT_LOAD_OP_LOAD), // do input attachment switching in second renderpass
          bindInputPipeline(VK_COMPARE_OP_LESS, FS::SUBPASS_INPUT_COLOR_ATTACHMENT, DepthTest::ENABLE,
                            DepthWrite::ENABLE, 0, 1),
          draw({1, 0, 0, 0.7f}, 0.3f), //
          nextSubpass(),               //
          bindInputPipeline(VK_COMPARE_OP_LESS, FS::SUBPASS_INPUT_COLOR_ATTACHMENT, DepthTest::ENABLE,
                            DepthWrite::ENABLE, 1, 0),
          draw({0, 0, 1, 0.6f}, 0.2f), //
          endRenderPass()}},
    };

    auto createCaseGroup = [&](const char *groupName, const std::vector<TestParams> &testParamsVect)
    {
        de::MovePtr<tcu::TestCaseGroup> testGroup(new tcu::TestCaseGroup(m_testCtx, groupName));
        for (const auto &testParams : testParamsVect)
            testGroup->addChild(new BaseTestCase(m_testCtx, testParams.name, testParams, m_groupParams));
        addChild(testGroup.release());
    };

    createCaseGroup("direction_change", directionChangeVect);
    createCaseGroup("direction_preserve", directionPreserveVect);
    createCaseGroup("blend", blendVect);
    createCaseGroup("edge", edgeVect);
    createCaseGroup("stencil", stencilVect);
    createCaseGroup("fragment_shader", fragmentShaderVect);
    createCaseGroup("cross_renderpass", crossRenderpassVect);
    createCaseGroup("feedback_loop", feedbackLoopVect);

    if (m_groupParams->useSecondaryCmdBuffer && !m_groupParams->secondaryCmdBufferCompletelyContainsDynamicRenderpass)
        createCaseGroup("secondary", secondaryVect);

    if ((m_groupParams->renderingType == RENDERING_TYPE_DYNAMIC_RENDERING && !m_groupParams->useSecondaryCmdBuffer) ||
        (m_groupParams->useSecondaryCmdBuffer && m_groupParams->secondaryCmdBufferCompletelyContainsDynamicRenderpass))
    {
        createCaseGroup("suspend_resume", suspendResumeVect);
        createCaseGroup("cross_renderpass_suspend_resume", crossRenderpassSuspendResumeVect);
        createCaseGroup("dynamic_rendering_exclusive", dynamicRenderingExclusiveVect);
    }

    if (m_groupParams->renderingType != RENDERING_TYPE_DYNAMIC_RENDERING)
        createCaseGroup("renderpass_exclusive", renderpassExclusiveVect);

    // note different fuzz tests are created for each flag combination in groupParams
    addChild(createFuzzGroup(16, 0xba5eba11));
}

} // namespace

tcu::TestCaseGroup *createRenderPassLowResolutionZTests(tcu::TestContext &testCtx, const SharedGroupParams groupParams)
{
    return new LRZTestGroup(testCtx, "low_resolution_z", groupParams);
}

} // namespace vkt::renderpass
